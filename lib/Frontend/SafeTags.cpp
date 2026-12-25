//===- SafeTags.cpp - What a tested tag says a union holds ----------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0043 amendment 107: `if (v->type == TEXT) return text(v->as.s); return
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
    return static_cast<std::uint64_t>(result.Val.getInt().getExtValue()) &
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

} // namespace weavec::frontend
