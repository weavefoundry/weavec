//===- SafeApart.cpp - Two objects that a test tells apart ------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Whether two pointers that a call is given are known to be two, by what the
// function tested on its way there (RFC 0043, amendment 294):
//
//   if (i != j)
//     merge(&v->items[i], &v->items[j]);
//
//   for (size_t i = 0; i < v->count; i++)
//     for (size_t j = i + 1; j < v->count; j++) … merge(…);
//
// Each pointer is read as a sum of names and a constant. What holds where the
// call stands is read off the statements round it, from the inside out: the
// conditions of the branches and loops that it is in, the tests before it that
// leave, and what a local was started with. It ends at the first statement
// that may change one of the names.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Casting.h"

#include <cstdint>
#include <optional>
#include <utility>

namespace weavec::frontend {

namespace {

/// Names, each so many times, and a constant.
struct Sum {
  llvm::SmallVector<std::pair<const clang::Expr *, std::int64_t>, 4> terms;
  std::int64_t constant = 0;
};

class Tests {
public:
  Tests(const clang::FunctionDecl &function, const clang::ParentMap &parents,
        const clang::ASTContext &ast,
        llvm::function_ref<bool(const clang::Stmt *)> leaves)
      : function(function), parents(parents), ast(ast), leaves(leaves) {}

  [[nodiscard]] bool apart(const clang::Expr &one, const clang::Expr &other,
                           const clang::Stmt &at) {
    if (one.HasSideEffects(ast) || other.HasSideEffects(ast))
      return false;
    if (parted(one, other, at))
      return true;
    // (`struct item *a = &v->items[i], *b = &v->items[j];`)
    const clang::Expr *whole = valueOf(one, at);
    const clang::Expr *part = valueOf(other, at);
    return (whole != &one || part != &other) && parted(*whole, *part, at);
  }

private:
  [[nodiscard]] bool parted(const clang::Expr &one, const clang::Expr &other,
                            const clang::Stmt &at) {
    first = {};
    second = {};
    if (!add(first, one, 1) || !add(second, other, 1))
      return false;
    between = less(first, second);
    if (between.terms.empty())
      return between.constant != 0;
    return llvm::all_of(
               between.terms,
               [&](const auto &term) { return steady(*term.first); }) &&
           told(at);
  }

  /// What the local pointer `named` was made with, if it still is that at
  /// `at`: itself if not.
  [[nodiscard]] const clang::Expr *valueOf(const clang::Expr &named,
                                           const clang::Stmt &at) {
    const auto *reference =
        llvm::dyn_cast<clang::DeclRefExpr>(named.IgnoreParenImpCasts());
    const auto *variable =
        reference == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
    Sum value;
    if (variable == nullptr || variable->getInit() == nullptr ||
        !steady(*reference) || variable->getInit()->HasSideEffects(ast) ||
        !add(value, *variable->getInit(), 1) ||
        !llvm::all_of(value.terms,
                      [&](const auto &term) { return steady(*term.first); }))
      return &named;
    between = std::move(value);
    const bool stays = lasts(*variable, at);
    between = {};
    add(between, reference, 1);
    return stays && lasts(*variable, at) ? variable->getInit() : &named;
  }

  /// Whether nothing between the declaration of `variable` and `at` changes
  /// one of the names in `between`.
  [[nodiscard]] bool lasts(const clang::VarDecl &variable,
                           const clang::Stmt &at) const {
    const clang::Stmt *inner = &at;
    for (const clang::Stmt *outer = parents.getParent(inner); outer != nullptr;
         inner = outer, outer = parents.getParent(inner)) {
      if (llvm::isa<clang::LabelStmt, clang::SwitchCase>(outer))
        return false;
      const auto *block = llvm::dyn_cast<clang::CompoundStmt>(outer);
      if (block == nullptr) {
        if (changes(outer))
          return false;
        continue;
      }
      for (const clang::Stmt *each : llvm::reverse(llvm::make_range(
               block->body_begin(), llvm::find(block->body(), inner)))) {
        const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each);
        if (declared != nullptr &&
            llvm::is_contained(declared->decls(), &variable))
          return true;
        if (changes(each))
          return false;
      }
    }
    return false;
  }

  /// What a comparison says of the names in `between`, added up: that it, and
  /// a constant, is not below zero, not zero, or not above zero.
  struct Fact {
    bool below = false;
    bool zero = false;
    bool above = false;
  };

  /// Whether `a` and `b` are one name, as written.
  static bool same(const clang::Expr *a, const clang::Expr *b) {
    a = a->IgnoreParenImpCasts();
    b = b->IgnoreParenImpCasts();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(a)) {
      const auto *other = llvm::dyn_cast<clang::MemberExpr>(b);
      return other != nullptr && member->isArrow() == other->isArrow() &&
             member->getMemberDecl()->getCanonicalDecl() ==
                 other->getMemberDecl()->getCanonicalDecl() &&
             same(member->getBase(), other->getBase());
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(a);
    const auto *other = llvm::dyn_cast<clang::DeclRefExpr>(b);
    return named != nullptr && other != nullptr &&
           named->getDecl() == other->getDecl();
  }

  static void add(Sum &sum, const clang::Expr *name, std::int64_t times) {
    for (auto &[known, count] : sum.terms)
      if (same(known, name)) {
        count += times;
        llvm::erase_if(sum.terms, [](const auto &e) { return e.second == 0; });
        return;
      }
    sum.terms.emplace_back(name, times);
  }

  static Sum less(Sum a, const Sum &b) {
    a.constant -= b.constant;
    for (const auto &[name, count] : b.terms)
      add(a, name, -count);
    return a;
  }

  /// `e` without its parentheses and the casts that keep its value: null if
  /// one does not.
  [[nodiscard]] const clang::Expr *bare(const clang::Expr *e) const {
    for (e = e->IgnoreParens();
         const auto *cast = llvm::dyn_cast<clang::CastExpr>(e);
         e = cast->getSubExpr()->IgnoreParens()) {
      const clang::QualType to = cast->getType();
      const clang::QualType from = cast->getSubExpr()->getType();
      const bool numbers = to->isIntegerType() && from->isIntegerType() &&
                           ast.getTypeSize(to) >= ast.getTypeSize(from);
      const bool pointers =
          to->isPointerType() &&
          (from->isArrayType() ||
           (from->isPointerType() &&
            clang::ASTContext::hasSameUnqualifiedType(to->getPointeeType(),
                                                      from->getPointeeType())));
      if (!numbers && !pointers &&
          !clang::ASTContext::hasSameUnqualifiedType(to.getNonReferenceType(),
                                                     from))
        return nullptr;
    }
    return e;
  }

  /// Adds `times` times `e` to `sum`; whether it is such a sum.
  [[nodiscard]] bool add(Sum &sum, const clang::Expr &expression,
                         std::int64_t times) const {
    const clang::Expr *e = bare(&expression);
    if (e == nullptr)
      return false;
    clang::Expr::EvalResult value;
    if (e->getType()->isIntegerType() && e->EvaluateAsInt(value, ast)) {
      if (value.Val.getInt().getSignificantBits() > 31)
        return false;
      sum.constant += times * value.Val.getInt().getExtValue();
      return true;
    }
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
      const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(
          address->getSubExpr()->IgnoreParens());
      return element != nullptr && add(sum, *element->getBase(), times) &&
             add(sum, *element->getIdx(), times);
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e))
      // (Not the distance of two pointers, which is one of its own.)
      return binary->isAdditiveOp() &&
             (binary->getType()->isPointerType() ||
              !binary->getLHS()->getType()->isPointerType()) &&
             add(sum, *binary->getLHS(), times) &&
             add(sum, *binary->getRHS(),
                 binary->getOpcode() == clang::BO_Add ? times : -times);
    if (!llvm::isa<clang::DeclRefExpr, clang::MemberExpr>(e))
      return false;
    add(sum, e, times);
    return true;
  }

  /// Whether `name` is a local variable whose address nothing takes, or a
  /// member that is reached from one.
  [[nodiscard]] bool steady(const clang::Expr &name) const {
    const clang::Expr *e = name.IgnoreParenImpCasts();
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      e = member->getBase()->IgnoreParenImpCasts();
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr || !variable->hasLocalStorage())
      return false;
    bool taken = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *address = llvm::dyn_cast<clang::UnaryOperator>(each);
      const auto *of =
          address == nullptr || address->getOpcode() != clang::UO_AddrOf
              ? nullptr
              : llvm::dyn_cast<clang::DeclRefExpr>(
                    address->getSubExpr()->IgnoreParens());
      taken = taken || (of != nullptr && of->getDecl() == variable);
    });
    return !taken;
  }

  /// Whether `statement` may give one of the names another value.
  [[nodiscard]] bool changes(const clang::Stmt *statement) const {
    bool found = false;
    if (statement != nullptr)
      forEachStatement(statement, [&](const clang::Stmt *each) {
        found = found || llvm::any_of(between.terms, [&](const auto &term) {
                  return changes(*each, term.first);
                });
      });
    return found;
  }

  [[nodiscard]] bool changes(const clang::Stmt &statement,
                             const clang::Expr *name) const {
    const clang::Expr *assigned = nullptr;
    if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(&statement);
        assign != nullptr && assign->isAssignmentOp())
      assigned = assign->getLHS();
    if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(&statement);
        step != nullptr && step->isIncrementDecrementOp())
      assigned = step->getSubExpr();
    // (Another program part, or a jump into the middle.)
    if (llvm::isa<clang::AsmStmt, clang::LabelStmt>(statement))
      return true;
    const auto *call = llvm::dyn_cast<clang::CallExpr>(&statement);
    const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&statement);
    for (const clang::Expr *e = name->IgnoreParenImpCasts(); e != nullptr;) {
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(e);
      if (member == nullptr) {
        const clang::ValueDecl *variable =
            llvm::cast<clang::DeclRefExpr>(e)->getDecl();
        const auto *target = assigned == nullptr
                                 ? nullptr
                                 : llvm::dyn_cast<clang::DeclRefExpr>(
                                       assigned->IgnoreParenImpCasts());
        return (target != nullptr && target->getDecl() == variable) ||
               (declared != nullptr &&
                llvm::is_contained(declared->decls(), variable));
      }
      if ((call != nullptr && !onlyLooks(*call, *member)) ||
          (assigned != nullptr && mayBe(*assigned, *member)))
        return true;
      e = member->getBase()->IgnoreParenImpCasts();
    }
    return true;
  }

  /// Whether the assignment to `target` may change `member`.
  static bool mayBe(const clang::Expr &target,
                    const clang::MemberExpr &member) {
    const clang::Expr *e = target.IgnoreParenImpCasts();
    if (llvm::isa<clang::DeclRefExpr>(e))
      return e->getType()->isRecordType();
    const auto *other = llvm::dyn_cast<clang::MemberExpr>(e);
    return other == nullptr || other->getType()->isRecordType() ||
           other->getMemberDecl()->getCanonicalDecl() ==
               member.getMemberDecl()->getCanonicalDecl();
  }

  /// Whether `call` leaves `member` alone: the function is given only pointers
  /// to `const`, and is one of the C library or `member` is an array, whose
  /// elements would be gone too.
  [[nodiscard]] bool onlyLooks(const clang::CallExpr &call,
                               const clang::MemberExpr &member) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    return callee != nullptr &&
           (member.getType()->isPointerType() ||
            ast.getSourceManager().isInSystemHeader(callee->getLocation())) &&
           llvm::all_of(callee->parameters(),
                        [](const clang::ParmVarDecl *parameter) {
                          const clang::QualType type = parameter->getType();
                          return !type->isAnyPointerType() ||
                                 type->getPointeeType().isConstQualified();
                        });
  }

  /// Whether `fact`, which holds for `sum`, says that the two are not one.
  [[nodiscard]] bool parts(const Sum &sum, Fact fact) const {
    if (sum.terms.size() != between.terms.size())
      return false;
    std::int64_t sign = 0;
    for (const auto &[name, times] : sum.terms) {
      const auto *const known =
          llvm::find_if(between.terms, [&, name = name](const auto &term) {
            return same(term.first, name);
          });
      if (known == between.terms.end() ||
          (times != known->second && times != -known->second))
        return false;
      const std::int64_t way = times == known->second ? 1 : -1;
      if (sign != 0 && sign != way)
        return false;
      sign = way;
    }
    // (If they were one, the names would add up to the constant's opposite.)
    const std::int64_t then = sum.constant - (sign * between.constant);
    if (then == 0)
      return !fact.zero;
    return then < 0 ? !fact.below : !fact.above;
  }

  /// Whether `left op right`, which is `truth`, says that they are not one.
  [[nodiscard]] bool compared(clang::BinaryOperatorKind op,
                              const clang::Expr &left, const clang::Expr &right,
                              bool truth) const {
    if (!clang::BinaryOperator::isComparisonOp(op) || op == clang::BO_Cmp ||
        left.HasSideEffects(ast) || right.HasSideEffects(ast))
      return false;
    if (!truth)
      op = clang::BinaryOperator::negateComparisonOp(op);
    Sum one;
    Sum other;
    if (!add(one, left, 1) || !add(other, right, 1))
      return false;
    const Sum sum = less(one, other);
    if (op == clang::BO_NE)
      return parts(sum, {.below = true, .zero = false, .above = true});
    // A sum may wrap, unless both indexes are elements' and so are the names.
    const auto small = [](const Sum &index) { return index.constant <= 0; };
    const bool wraps = left.getType()->isUnsignedIntegerType() &&
                       (one.constant < 0 || other.constant < 0);
    if ((sum.constant != 0 || between.constant != 0) &&
        (wraps || between.terms.size() > 2 || !small(first) || !small(second)))
      return false;
    return parts(sum, {.below = op == clang::BO_LT || op == clang::BO_LE,
                       .zero = op == clang::BO_LE || op == clang::BO_GE ||
                               op == clang::BO_EQ,
                       .above = op == clang::BO_GT || op == clang::BO_GE});
  }

  /// Whether `condition`, which is `truth`, says so.
  [[nodiscard]] bool says(const clang::Expr *condition, bool truth) const {
    if (condition == nullptr)
      return false;
    const clang::Expr *e = condition->IgnoreParenImpCasts();
    if (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(e))
      return negated->getOpcode() == clang::UO_LNot &&
             says(negated->getSubExpr(), !truth);
    const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
    if (binary == nullptr)
      return false;
    if (binary->isLogicalOp()) {
      const bool both = (binary->getOpcode() == clang::BO_LAnd) == truth;
      const bool left = says(binary->getLHS(), truth);
      const bool right = says(binary->getRHS(), truth);
      return both ? left || right : left && right;
    }
    return compared(binary->getOpcode(), *binary->getLHS(), *binary->getRHS(),
                    truth);
  }

  static bool mentions(const clang::Expr &value,
                       const clang::ValueDecl *variable) {
    bool found = false;
    forEachStatement(&value, [&](const clang::Stmt *each) {
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
      found = found || (named != nullptr && named->getDecl() == variable);
    });
    return found;
  }

  /// `variable`, one of the names, is `op` what `value` is.
  [[nodiscard]] bool started(const clang::ValueDecl *variable,
                             clang::BinaryOperatorKind op,
                             const clang::Expr *value) const {
    if (value == nullptr || mentions(*value, variable))
      return false;
    for (const auto &[name, times] : between.terms)
      if (const auto *named =
              llvm::dyn_cast<clang::DeclRefExpr>(name->IgnoreParenImpCasts());
          named != nullptr && named->getDecl() == variable)
        return compared(op, *name, *value, /*truth=*/true);
    return false;
  }

  /// Whether what `statement` gives a local, `op` what it holds now, says so.
  [[nodiscard]] bool started(const clang::Stmt *statement,
                             clang::BinaryOperatorKind op) const {
    if (const auto *declared =
            llvm::dyn_cast_or_null<clang::DeclStmt>(statement))
      return llvm::any_of(declared->decls(), [&](const clang::Decl *each) {
        const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
        return variable != nullptr &&
               started(variable, op, variable->getInit());
      });
    const auto *assign =
        llvm::dyn_cast_or_null<clang::BinaryOperator>(statement);
    if (assign == nullptr)
      return false;
    if (assign->getOpcode() == clang::BO_Comma)
      return !changes(assign->getRHS())
                 ? started(assign->getLHS(), op)
                 : started(assign->getRHS(), op) && !changes(assign->getLHS());
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(assign->getLHS()->IgnoreParens());
    return assign->getOpcode() == clang::BO_Assign && named != nullptr &&
           started(named->getDecl(), op, assign->getRHS());
  }

  /// `for (j = i + 1; j < n; j++)`: `j` is `i + 1` or more, unless the loop
  /// does something else to one of the names.
  [[nodiscard]] bool counts(const clang::ForStmt &loop) const {
    const auto *step =
        llvm::dyn_cast_or_null<clang::UnaryOperator>(loop.getInc());
    const auto *counter = step == nullptr || !step->isIncrementOp()
                              ? nullptr
                              : llvm::dyn_cast<clang::DeclRefExpr>(
                                    step->getSubExpr()->IgnoreParens());
    const auto *until = loop.getCond() == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::BinaryOperator>(
                                  loop.getCond()->IgnoreParenImpCasts());
    // (One that has an end does not come round to small numbers again.)
    while (until != nullptr && until->getOpcode() == clang::BO_LAnd)
      until = llvm::dyn_cast<clang::BinaryOperator>(
          until->getLHS()->IgnoreParenImpCasts());
    if (counter == nullptr || until == nullptr ||
        until->getOpcode() != clang::BO_LT || !same(until->getLHS(), counter) ||
        changes(loop.getCond()) || changes(loop.getBody()))
      return false;
    return started(loop.getInit(), clang::BO_GE);
  }

  /// Whether something on the way to `at` says so.
  [[nodiscard]] bool told(const clang::Stmt &at) const {
    const clang::Stmt *inner = &at;
    for (const clang::Stmt *outer = parents.getParent(inner); outer != nullptr;
         inner = outer, outer = parents.getParent(inner)) {
      const std::optional<bool> answer = within(*inner, *outer);
      if (answer)
        return *answer;
    }
    return false;
  }

  /// What `outer` says of `inner`, a part of it: nothing where the search is
  /// to go on.
  [[nodiscard]] std::optional<bool> within(const clang::Stmt &inner,
                                           const clang::Stmt &outer) const {
    // (Another way there.)
    if (llvm::isa<clang::LabelStmt, clang::SwitchCase>(outer))
      return false;
    if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(&outer)) {
      const auto *const end = llvm::find(block->body(), &inner);
      for (const clang::Stmt *each :
           llvm::reverse(llvm::make_range(block->body_begin(), end))) {
        if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(each);
            branch != nullptr && !changes(branch->getCond())) {
          const bool stays = leaves(branch->getThen());
          const bool other =
              branch->getElse() != nullptr && leaves(branch->getElse());
          if (stays != other && says(branch->getCond(), other))
            return true;
          if (stays && !changes(branch->getElse()) && !hasLabel(*branch))
            continue;
        }
        if (started(each, clang::BO_EQ))
          return true;
        if (changes(each) || llvm::isa<clang::SwitchCase>(each))
          return false;
      }
      return std::nullopt;
    }
    const auto after = [&](const clang::Expr *condition,
                           bool truth) -> std::optional<bool> {
      if (changes(condition))
        return false;
      if (says(condition, truth))
        return true;
      return std::nullopt;
    };
    if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(&outer))
      return &inner == branch->getCond()
                 ? std::nullopt
                 : after(branch->getCond(), &inner == branch->getThen());
    if (const auto *chosen = llvm::dyn_cast<clang::ConditionalOperator>(&outer))
      return &inner == chosen->getCond()
                 ? std::nullopt
                 : after(chosen->getCond(), &inner == chosen->getTrueExpr());
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(&outer);
        binary != nullptr && binary->isLogicalOp())
      return &inner == binary->getLHS()
                 ? std::nullopt
                 : after(binary->getLHS(),
                         binary->getOpcode() == clang::BO_LAnd);
    const clang::Expr *condition = nullptr;
    const clang::ForStmt *counted = nullptr;
    if (const auto *loop = llvm::dyn_cast<clang::WhileStmt>(&outer);
        loop != nullptr && &inner == loop->getBody())
      condition = loop->getCond();
    if (const auto *loop = llvm::dyn_cast<clang::ForStmt>(&outer);
        loop != nullptr && &inner == loop->getBody()) {
      condition = loop->getCond();
      counted = loop;
    }
    if (condition != nullptr)
      if (const std::optional<bool> answer = after(condition, true))
        return answer;
    if (counted != nullptr && counts(*counted))
      return true;
    // (A loop: whatever is in it may have run before.)
    if (changes(&outer))
      return false;
    return std::nullopt;
  }

  static bool hasLabel(const clang::Stmt &statement) {
    bool found = false;
    forEachStatement(&statement, [&](const clang::Stmt *each) {
      found = found || llvm::isa<clang::LabelStmt>(each);
    });
    return found;
  }

  const clang::FunctionDecl &function;
  const clang::ParentMap &parents;
  const clang::ASTContext &ast;
  llvm::function_ref<bool(const clang::Stmt *)> leaves;
  /// The two, and the one less the other.
  Sum first;
  Sum second;
  Sum between;
};

} // namespace

bool toldApart(const clang::Expr &one, const clang::Expr &other,
               const clang::Stmt &at, const clang::FunctionDecl &function,
               const clang::ParentMap &parents, const clang::ASTContext &ast,
               llvm::function_ref<bool(const clang::Stmt *)> leaves) {
  return Tests(function, parents, ast, leaves).apart(one, other, at);
}

} // namespace weavec::frontend
