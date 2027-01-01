//===- SafeTags.cpp - What a tested tag says a union holds ----------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0043 amendment 106: `if (v->type == TEXT) return text(v->as.s); return
// *v;`. A struct whose tag has none of the values that a union's member is
// for holds nothing in that member, so that a copy of it copies no owner.
// The tests are read off the syntax, and only those with nothing but other
// tests between them and the copy: nothing can have changed the struct.
//
//===----------------------------------------------------------------------===//

#include "SafeTags.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/Stmt.h"

#include "llvm/ADT/FoldingSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/Support/MathExtras.h"

#include <utility>

namespace weavec::frontend {

static bool sameExpression(const clang::Expr &a, const clang::Expr &b,
                           const clang::ASTContext &ast) {
  llvm::FoldingSetNodeID idA;
  llvm::FoldingSetNodeID idB;
  a.IgnoreParenImpCasts()->Profile(idA, ast, /*Canonical=*/true);
  b.IgnoreParenImpCasts()->Profile(idB, ast, /*Canonical=*/true);
  return idA == idB;
}

namespace {

/// The values that the tag of one struct may have, from the tests on the way
/// to a use of it.
class TagTests {
public:
  TagTests(const clang::Expr &whole, const TaggedUnion &tagged,
           const clang::ParentMap &parents, const clang::ASTContext &ast,
           llvm::function_ref<bool(const clang::Stmt *)> leaves)
      : whole(*whole.IgnoreParens()), tagged(tagged), parents(parents),
        ast(ast), leaves(leaves) {
    const clang::Stmt *at = &whole;
    while (at != nullptr)
      at = above(at);
  }

  [[nodiscard]] bool excludes(llvm::ArrayRef<std::uint64_t> values) const {
    return llvm::any_of(only,
                        [&](const std::vector<std::uint64_t> &each) {
                          return llvm::none_of(values, [&](std::uint64_t it) {
                            return llvm::is_contained(each, it);
                          });
                        }) ||
           llvm::all_of(values, [&](std::uint64_t each) {
             return llvm::is_contained(never, each);
           });
  }

private:
  /// Whether `e` reads the struct's tag.
  [[nodiscard]] bool readsTag(const clang::Expr *e) const {
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(e->IgnoreParenImpCasts());
    if (member == nullptr || member->getMemberDecl() != tagged.tag)
      return false;
    const clang::Expr *base = member->getBase()->IgnoreParenImpCasts();
    if (!member->isArrow())
      return sameExpression(*base, whole, ast);
    // (`v->type`, of `*v`.)
    const auto *pointed = llvm::dyn_cast<clang::UnaryOperator>(&whole);
    return pointed != nullptr && pointed->getOpcode() == clang::UO_Deref &&
           sameExpression(*base, *pointed->getSubExpr(), ast);
  }

  [[nodiscard]] std::optional<std::uint64_t>
  constant(const clang::Expr *e) const {
    clang::Expr::EvalResult result;
    if (!e->EvaluateAsInt(result, ast))
      return std::nullopt;
    return static_cast<std::uint64_t>(wordOf(result.Val.getInt())) &
           tagged.mask;
  }

  /// What `condition` says of the tag where it is `truth`.
  void learn(const clang::Expr *condition, bool truth) {
    condition = condition->IgnoreParenImpCasts();
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(condition);
        unary != nullptr && unary->getOpcode() == clang::UO_LNot) {
      learn(unary->getSubExpr(), !truth);
      return;
    }
    const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(condition);
    if (binary == nullptr)
      return;
    if (binary->getOpcode() == (truth ? clang::BO_LAnd : clang::BO_LOr)) {
      learn(binary->getLHS(), truth);
      learn(binary->getRHS(), truth);
      return;
    }
    if (!binary->isEqualityOp())
      return;
    const clang::Expr *value = nullptr;
    if (readsTag(binary->getLHS()))
      value = binary->getRHS();
    else if (readsTag(binary->getRHS()))
      value = binary->getLHS();
    const std::optional<std::uint64_t> known =
        value == nullptr ? std::nullopt : constant(value);
    if (!known)
      return;
    if ((binary->getOpcode() == clang::BO_EQ) == truth)
      only.push_back({*known});
    else
      never.push_back(*known);
  }

  /// Whether `statement`, which comes before, changes nothing; and what it
  /// says of the tag if it is a test that is left where it holds.
  [[nodiscard]] bool passes(const clang::Stmt &statement) {
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&statement))
      return llvm::none_of(declared->children(), [&](const clang::Stmt *each) {
        const auto *value = llvm::dyn_cast_or_null<clang::Expr>(each);
        return value == nullptr || value->HasSideEffects(ast);
      });
    const auto *branch = llvm::dyn_cast<clang::IfStmt>(&statement);
    if (branch == nullptr || branch->getElse() != nullptr ||
        !leaves(branch->getThen()) || !plain(*branch))
      return false;
    learn(branch->getCond(), false);
    return true;
  }
  [[nodiscard]] bool plain(const clang::IfStmt &branch) const {
    return branch.getInit() == nullptr &&
           branch.getConditionVariable() == nullptr &&
           !branch.getCond()->HasSideEffects(ast);
  }

  /// `case A: case B: …`, or `default:`: what the labels say of the tag, if
  /// they are the only way there.
  void labels(const clang::SwitchCase &first, const clang::SwitchStmt &of) {
    if (!readsTag(of.getCond()))
      return;
    std::vector<std::uint64_t> here;
    std::vector<std::uint64_t> others;
    bool rest = false;
    llvm::SmallPtrSet<const clang::SwitchCase *, 8> mine;
    for (const auto *at = &first; at != nullptr;
         at = llvm::dyn_cast<clang::SwitchCase>(at->getSubStmt()))
      mine.insert(at);
    for (const clang::SwitchCase *each = of.getSwitchCaseList();
         each != nullptr; each = each->getNextSwitchCase()) {
      const auto *value = llvm::dyn_cast<clang::CaseStmt>(each);
      if (value == nullptr) {
        rest = rest || mine.contains(each);
        continue;
      }
      const std::optional<std::uint64_t> known =
          value->getRHS() != nullptr ? std::nullopt : constant(value->getLHS());
      if (!known)
        return;
      (mine.contains(each) ? here : others).push_back(*known);
    }
    if (rest)
      never.insert(never.end(), others.begin(), others.end());
    else
      only.push_back(std::move(here));
  }

  /// What comes before `at` in `block`; whether that is all tests.
  [[nodiscard]] bool before(const clang::CompoundStmt &block,
                            const clang::Stmt *at) {
    const auto *switched =
        llvm::dyn_cast_or_null<clang::SwitchStmt>(parents.getParent(&block));
    bool reached = false;
    const clang::Stmt *labeled = nullptr;
    for (const clang::Stmt *each : llvm::reverse(block.body())) {
      if (labeled != nullptr) {
        // (Nothing falls into the labels.)
        const clang::Stmt *last = each;
        while (const auto *label = llvm::dyn_cast<clang::SwitchCase>(last))
          last = label->getSubStmt();
        if (!leaves(last))
          return false;
        break;
      }
      const bool own = each == at;
      reached = reached || own;
      if (!reached)
        continue;
      const clang::Stmt *inner = each;
      while (const auto *label = llvm::dyn_cast<clang::SwitchCase>(inner))
        inner = label->getSubStmt();
      if (!own && !passes(*inner))
        return false;
      if (inner != each)
        labeled = each;
    }
    if (labeled != nullptr && switched != nullptr)
      labels(*llvm::cast<clang::SwitchCase>(labeled), *switched);
    return labeled == nullptr || switched != nullptr;
  }

  /// Goes from `at` to what it is in; null where the tests end.
  [[nodiscard]] const clang::Stmt *above(const clang::Stmt *at) {
    const clang::Stmt *parent = parents.getParent(at);
    if (const auto *within = llvm::dyn_cast_or_null<clang::Expr>(parent)) {
      // (Nothing else in the expression changes anything before the copy.)
      const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(within);
      const bool stored = binary != nullptr &&
                          binary->getOpcode() == clang::BO_Assign &&
                          !binary->getLHS()->HasSideEffects(ast);
      if (!stored && within->HasSideEffects(ast))
        return nullptr;
      return parent;
    }
    if (const auto *declared = llvm::dyn_cast_or_null<clang::DeclStmt>(parent))
      return declared->isSingleDecl() ? parent : nullptr;
    if (llvm::isa_and_nonnull<clang::ReturnStmt>(parent))
      return parent;
    if (llvm::isa_and_nonnull<clang::SwitchCase>(parent))
      return parent;
    if (const auto *block = llvm::dyn_cast_or_null<clang::CompoundStmt>(parent))
      return before(*block, at) ? parent : nullptr;
    if (const auto *branch = llvm::dyn_cast_or_null<clang::IfStmt>(parent)) {
      // (`if (c) case A:`: a label goes round the test.)
      if (at == branch->getCond() || llvm::isa<clang::SwitchCase>(at) ||
          !plain(*branch))
        return nullptr;
      learn(branch->getCond(), at == branch->getThen());
      return parent;
    }
    // (Its cases were read with its body.)
    if (const auto *switched =
            llvm::dyn_cast_or_null<clang::SwitchStmt>(parent))
      return at == switched->getBody() && switched->getInit() == nullptr &&
                     switched->getConditionVariable() == nullptr &&
                     !switched->getCond()->HasSideEffects(ast)
                 ? parent
                 : nullptr;
    return nullptr;
  }

  const clang::Expr &whole;
  const TaggedUnion &tagged;
  const clang::ParentMap &parents;
  const clang::ASTContext &ast;
  llvm::function_ref<bool(const clang::Stmt *)> leaves;
  /// Sets of values that it is one of, and values that it is none of.
  std::vector<std::vector<std::uint64_t>> only;
  std::vector<std::uint64_t> never;
};

} // namespace

bool excludedByTag(const clang::Expr &whole, const TaggedUnion &tagged,
                   const clang::FieldDecl &member,
                   const clang::ParentMap &parents,
                   const clang::ASTContext &ast,
                   llvm::function_ref<bool(const clang::Stmt *)> leaves) {
  const auto values = tagged.when.find(&member);
  if (!tagged.problem.empty() || tagged.tag == nullptr ||
      values == tagged.when.end() || values->second.empty() ||
      whole.HasSideEffects(ast))
    return false;
  // (`WEAVEC_TAGGED_BY("flags,0xf")`: `flags == 3` says less.)
  const std::uint64_t full =
      tagged.tagWidth >= 8 ? ~std::uint64_t{0}
                           : (std::uint64_t{1} << (tagged.tagWidth * 8)) - 1;
  if (tagged.mask != full)
    return false;
  return TagTests(whole, tagged, parents, ast, leaves).excludes(values->second);
}

bool TagTest::allows(std::uint64_t masked, std::uint64_t mask,
                     bool truth) const {
  // (What `mask` leaves out may be anything.)
  if (less) {
    const std::uint64_t tested = masked & bits;
    const bool told = (bits & ~mask) == 0 && (tested & sign) == 0;
    return !told || (tested < value) == (truth == equal);
  }
  const bool may =
      (value & ~bits) == 0 && ((value ^ masked) & bits & mask) == 0;
  const bool must = may && (bits & ~mask) == 0;
  return truth == equal ? may : !must;
}

/// What the function that `call` calls returns, where that is all it does.
static const clang::Expr *returnedBy(const clang::CallExpr &call) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  const clang::FunctionDecl *definition = nullptr;
  if (callee == nullptr || !callee->hasBody(definition) ||
      definition->isWeak() || definition->getNumParams() != call.getNumArgs())
    return nullptr;
  const auto *body =
      llvm::dyn_cast_or_null<clang::CompoundStmt>(definition->getBody());
  const auto *made =
      body == nullptr || body->size() != 1
          ? nullptr
          : llvm::dyn_cast<clang::ReturnStmt>(body->body_front());
  return made == nullptr ? nullptr : made->getRetValue();
}

// NOLINTNEXTLINE(misc-no-recursion)
static std::optional<TagTest> tagTest(const clang::Expr &condition,
                                      const clang::ASTContext &ast,
                                      unsigned calls) {
  const auto constant =
      [&](const clang::Expr *e) -> std::optional<std::int64_t> {
    clang::Expr::EvalResult result;
    if (e->isValueDependent() || !e->getType()->isIntegerType() ||
        !e->EvaluateAsInt(result, ast) ||
        result.Val.getInt().getActiveBits() > 63)
      return std::nullopt;
    return wordOf(result.Val.getInt());
  };
  TagTest test;
  const clang::Expr *tested = condition.IgnoreParenImpCasts();
  std::int64_t against = 0;
  // (As a condition, `e` is `e != 0`.)
  test.equal = false;
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(tested);
      binary != nullptr && binary->isComparisonOp() &&
      binary->getOpcode() != clang::BO_Cmp) {
    clang::BinaryOperatorKind op = binary->getOpcode();
    auto known = constant(binary->getRHS());
    tested = binary->getLHS()->IgnoreParenImpCasts();
    if (!known) {
      known = constant(binary->getLHS());
      tested = binary->getRHS()->IgnoreParenImpCasts();
      op = clang::BinaryOperator::reverseComparisonOp(op);
    }
    if (!known)
      return std::nullopt;
    against = *known;
    test.less = binary->isRelationalOp();
    test.equal = op == clang::BO_EQ || op == clang::BO_LT || op == clang::BO_LE;
    // (`kind <= LIST` is `kind < LIST + 1`.)
    if (test.less && (against < 0 || against == INT64_MAX))
      return std::nullopt;
    if (op == clang::BO_LE || op == clang::BO_GT)
      ++against;
  }
  // (`kind_of(v) == TEXT`, `is_text(v)`.)
  while (const auto *call = llvm::dyn_cast<clang::CallExpr>(tested)) {
    const clang::Expr *returned =
        test.through.size() + calls >= 4 ? nullptr : returnedBy(*call);
    if (returned == nullptr || returned->getType()->isPointerType())
      return std::nullopt;
    test.through.push_back(call);
    tested = returned->IgnoreParenImpCasts();
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(tested);
        binary != nullptr && binary->isComparisonOp()) {
      std::optional<TagTest> inner =
          against != 0 || test.less
              ? std::nullopt
              : tagTest(*tested, ast,
                        calls + static_cast<unsigned>(test.through.size()));
      if (!inner)
        return std::nullopt;
      inner->equal = inner->equal != test.equal;
      inner->through.insert(inner->through.begin(), test.through.begin(),
                            test.through.end());
      return inner;
    }
    // (`return (enum kind)(v.flags & 0xf);`)
    while (const auto *cast = llvm::dyn_cast<clang::CStyleCastExpr>(tested)) {
      const clang::QualType from = cast->getSubExpr()->getType();
      if (!from->isIntegralOrEnumerationType() ||
          !cast->getType()->isIntegralOrEnumerationType() ||
          cast->getType()->isBooleanType() ||
          ast.getTypeSize(cast->getType()) < ast.getTypeSize(from))
        return std::nullopt;
      tested = cast->getSubExpr()->IgnoreParenImpCasts();
    }
  }
  std::optional<std::int64_t> bits;
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(tested);
      binary != nullptr && binary->getOpcode() == clang::BO_And) {
    bits = constant(binary->getRHS());
    tested = binary->getLHS()->IgnoreParenImpCasts();
    if (!bits) {
      bits = constant(binary->getLHS());
      tested = binary->getRHS()->IgnoreParenImpCasts();
    }
    if (!bits)
      return std::nullopt;
  }
  test.member = llvm::dyn_cast<clang::MemberExpr>(tested);
  if (test.member == nullptr ||
      !llvm::isa<clang::FieldDecl>(test.member->getMemberDecl()) ||
      !test.member->getType()->isIntegralOrEnumerationType())
    return std::nullopt;
  const std::uint64_t width = ast.getTypeSize(test.member->getType());
  if (width > 64)
    return std::nullopt;
  const std::uint64_t full =
      width == 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << width) - 1;
  // (A value that the member's type does not have equals nothing: not read.)
  const auto fits = [&](std::int64_t value) {
    const auto whole = static_cast<std::uint64_t>(value);
    const std::uint64_t kept = whole & full;
    if (!test.member->getType()->isSignedIntegerOrEnumerationType() ||
        width == 64)
      return kept == whole;
    return llvm::SignExtend64(kept, static_cast<unsigned>(width)) == value;
  };
  // (Nor bits above it, which a negative value has.)
  if (bits ? !fits(*bits) && (static_cast<std::uint64_t>(*bits) & ~full) != 0
           : !fits(against))
    return std::nullopt;
  test.bits = bits ? static_cast<std::uint64_t>(*bits) & full : full;
  if (width != 0 && test.member->getType()->isSignedIntegerOrEnumerationType())
    test.sign = std::uint64_t{1} << (width - 1);
  const auto whole = static_cast<std::uint64_t>(against);
  test.value = whole & full;
  if (bits && test.value != whole)
    return std::nullopt;
  return test;
}

std::optional<TagTest> tagTest(const clang::Expr &condition,
                               const clang::ASTContext &ast) {
  return tagTest(condition, ast, 0);
}

} // namespace weavec::frontend
