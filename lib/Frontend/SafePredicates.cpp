//===- SafePredicates.cpp - What a function's result says -------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// A test that several places need gets a name: `if (topic_empty(t))`, where the
// function returns `!t->children && !t->subs`. The rules decide everything in
// one function, and a caller learned nothing from such a call. What its result
// says is in its body, which is a few tests and nothing else: it is read here
// once for each of the two results, in terms of the parameters, and the caller
// refines what it knows of its arguments as its own test would (RFC 0043,
// amendment 354).
//
//===----------------------------------------------------------------------===//

#include "SafePredicates.h"

#include "SafeCheckImpl.h"

#include "clang/AST/Stmt.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/Casting.h"

#include <algorithm>
#include <utility>

namespace weavec::frontend {

namespace {

class Predicate {
public:
  Predicate(
      const clang::FunctionDecl &function, const clang::ASTContext &ast,
      llvm::function_ref<const clang::FunctionDecl *(const clang::CallExpr &)>
          callee,
      llvm::function_ref<bool(const clang::CallExpr &)> harmless,
      unsigned depth)
      : function(function), ast(ast), callee(callee), harmless(harmless),
        depth(depth) {}

  /// Whether the body only tests, and changes nothing but its own locals.
  [[nodiscard]] bool onlyTests() const {
    bool only = true;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      if (!only || each == nullptr)
        return;
      if (llvm::isa<clang::GotoStmt, clang::LabelStmt, clang::IndirectGotoStmt,
                    clang::AsmStmt, clang::AtomicExpr, clang::SwitchStmt>(
              each)) {
        only = false;
      } else if (const auto *store =
                     llvm::dyn_cast<clang::BinaryOperator>(each)) {
        only = !store->isAssignmentOp() || isOwn(*store->getLHS());
      } else if (const auto *step =
                     llvm::dyn_cast<clang::UnaryOperator>(each)) {
        only = !step->isIncrementDecrementOp() || isOwn(*step->getSubExpr());
      } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each)) {
        only = harmless(*call);
      }
    });
    return only;
  }

  /// What holds where the function returns `truth`, if it ever does.
  [[nodiscard]] std::optional<ToldFacts> where(bool truth) {
    wanted = truth;
    result.reset();
    run(*function.getBody(), {});
    return result;
  }

private:
  /// A local of the function that is no parameter.
  [[nodiscard]] static bool isOwn(const clang::Expr &place) {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(place.IgnoreParens());
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return variable != nullptr && variable->isLocalVarDecl() &&
           variable->hasLocalStorage();
  }

  /// Whether `fact` holds where all of `known` does. (`!s || !s->top`: nothing
  /// is below a pointer that is null, so that nothing is there either.)
  static bool holdsIn(const ToldFacts &known, const Told &fact) {
    return llvm::any_of(known, [&](const Told &each) {
      if (each == fact)
        return true;
      return each.against == nullptr && !each.holds &&
             fact.against == nullptr && !fact.holds &&
             each.parameter == fact.parameter &&
             each.path.size() < fact.path.size() &&
             std::equal(each.path.begin(), each.path.end(), fact.path.begin());
    });
  }

  /// What the facts of two ways have in common.
  static std::optional<ToldFacts>
  either(const std::optional<ToldFacts> &one,
         const std::optional<ToldFacts> &other) {
    if (!one || !other)
      return one ? one : other;
    ToldFacts common;
    for (const auto &[from, in] :
         {std::pair(&*one, &*other), std::pair(&*other, &*one)})
      for (const Told &each : *from)
        if (holdsIn(*in, each) && !llvm::is_contained(common, each))
          common.push_back(each);
    return common;
  }
  static std::optional<ToldFacts> both(std::optional<ToldFacts> one,
                                       const std::optional<ToldFacts> &other) {
    if (!one || !other)
      return std::nullopt;
    for (const Told &each : *other)
      if (!llvm::is_contained(*one, each))
        one->push_back(each);
    return one;
  }

  /// Follows `statement`, which runs where `known` holds: each `return` that
  /// may give what is wanted adds to the result. What holds after it, if the
  /// function goes on there.
  // NOLINTNEXTLINE(misc-no-recursion)
  std::optional<ToldFacts> run(const clang::Stmt &statement, ToldFacts known) {
    if (const auto *returned = llvm::dyn_cast<clang::ReturnStmt>(&statement)) {
      if (returned->getRetValue() == nullptr)
        return std::nullopt;
      if (auto facts =
              both(std::move(known), test(*returned->getRetValue(), wanted)))
        result = either(facts, result);
      return std::nullopt;
    }
    if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(&statement)) {
      for (const clang::Stmt *each : block->body()) {
        auto after = run(*each, std::move(known));
        if (!after)
          return std::nullopt;
        known = std::move(*after);
      }
      return known;
    }
    if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(&statement)) {
      const auto way = [&](const clang::Stmt *then,
                           bool truth) -> std::optional<ToldFacts> {
        auto here = both(known, test(*branch->getCond(), truth));
        return here && then != nullptr ? run(*then, std::move(*here)) : here;
      };
      const auto then = way(branch->getThen(), true);
      return either(then, way(branch->getElse(), false));
    }
    // (`assert(s != NULL);` and `abort();`.)
    if (const auto *value = llvm::dyn_cast<clang::Expr>(&statement)) {
      value = value->IgnoreParenCasts();
      const auto *call = llvm::dyn_cast<clang::CallExpr>(value);
      if (call != nullptr && call->getDirectCallee() != nullptr &&
          neverReturns(*call->getDirectCallee()))
        return std::nullopt;
      const auto *inner = llvm::dyn_cast<clang::StmtExpr>(value);
      return inner != nullptr ? run(*inner->getSubStmt(), std::move(known))
                              : std::optional(std::move(known));
    }
    // A loop: it may return, and says nothing of what comes after it.
    forEachStatement(&statement, [&](const clang::Stmt *each) {
      if (const auto *returned =
              llvm::dyn_cast_or_null<clang::ReturnStmt>(each))
        run(*returned, known);
    });
    return known;
  }

  /// What holds where `condition` is `truth`, if it ever is.
  // NOLINTNEXTLINE(misc-no-recursion)
  std::optional<ToldFacts> test(const clang::Expr &condition, bool truth) {
    const clang::Expr *e = condition.IgnoreParens();
    while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
      if (cast->getCastKind() != clang::CK_IntegralToBoolean &&
          cast->getCastKind() != clang::CK_PointerToBoolean &&
          cast->getCastKind() != clang::CK_IntegralCast &&
          cast->getCastKind() != clang::CK_NoOp)
        break;
      e = cast->getSubExpr()->IgnoreParens();
    }
    clang::Expr::EvalResult value;
    if (e->getType()->isIntegralOrEnumerationType() && !e->isValueDependent() &&
        e->EvaluateAsInt(value, ast))
      return (value.Val.getInt() != 0) == truth ? std::optional(ToldFacts{})
                                                : std::nullopt;
    if (const auto *chosen = llvm::dyn_cast<clang::ConditionalOperator>(e))
      return either(both(test(*chosen->getCond(), true),
                         test(*chosen->getTrueExpr(), truth)),
                    both(test(*chosen->getCond(), false),
                         test(*chosen->getFalseExpr(), truth)));
    if (const auto *turned = llvm::dyn_cast<clang::UnaryOperator>(e);
        turned != nullptr && turned->getOpcode() == clang::UO_LNot)
      return test(*turned->getSubExpr(), !truth);
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (op->isLogicalOp()) {
        // (`a && b` is true where both are, and false where one is not.)
        const bool every = op->getOpcode() == clang::BO_LAnd;
        const auto first = test(*op->getLHS(), truth);
        if (every == truth)
          return both(first, test(*op->getRHS(), truth));
        return either(first, both(test(*op->getLHS(), !truth),
                                  test(*op->getRHS(), truth)));
      }
      if (op->getOpcode() == clang::BO_EQ || op->getOpcode() == clang::BO_NE)
        for (const auto &[side, against] :
             {std::pair(op->getLHS(), op->getRHS()),
              std::pair(op->getRHS(), op->getLHS())}) {
          const bool equal = (op->getOpcode() == clang::BO_EQ) == truth;
          if (side->getType()->isPointerType()) {
            if (isNull(*against))
              return ToldFacts(place(*side, nullptr, !equal));
          } else if (!against->isValueDependent() &&
                     against->EvaluateAsInt(value, ast)) {
            return ToldFacts(
                place(*side, against->IgnoreParenImpCasts(), equal));
          }
        }
      return ToldFacts{};
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e))
      return told(*call, truth);
    if (e->getType()->isPointerType())
      return place(*e, nullptr, truth);
    return ToldFacts{};
  }

  /// What the function that `call` runs says of this one's parameters.
  // NOLINTNEXTLINE(misc-no-recursion)
  std::optional<ToldFacts> told(const clang::CallExpr &call, bool truth) {
    const clang::FunctionDecl *other = depth < 4 ? callee(call) : nullptr;
    if (other == nullptr)
      return ToldFacts{};
    const auto facts = toldBy(*other, truth, ast, callee, harmless, depth + 1);
    if (!facts)
      return std::nullopt;
    ToldFacts here;
    for (const Told &each : *facts) {
      if (each.parameter >= call.getNumArgs())
        continue;
      // (`is_empty(&b->root)`.)
      const clang::Expr *given =
          call.getArg(each.parameter)->IgnoreParenImpCasts();
      if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(given);
          address != nullptr && address->getOpcode() == clang::UO_AddrOf &&
          !each.path.empty())
        given = address->getSubExpr();
      for (Told &of : place(*given, nullptr, true)) {
        of.path.insert(of.path.end(), each.path.begin(), each.path.end());
        of.against = each.against;
        of.holds = each.holds;
        here.push_back(std::move(of));
      }
    }
    return here;
  }

  [[nodiscard]] static bool isNull(const clang::Expr &expression) {
    const auto *cast =
        llvm::dyn_cast<clang::CastExpr>(expression.IgnoreParens());
    while (cast != nullptr) {
      if (cast->getCastKind() == clang::CK_NullToPointer)
        return true;
      cast =
          llvm::dyn_cast<clang::CastExpr>(cast->getSubExpr()->IgnoreParens());
    }
    return false;
  }

  /// The fact that the place `expression` reads `holds`, if it is a parameter
  /// or is reached from one through members.
  [[nodiscard]] ToldFacts place(const clang::Expr &expression,
                                const clang::Expr *against, bool holds) const {
    Told fact;
    fact.against = against;
    fact.holds = holds;
    const clang::Expr *at = expression.IgnoreParenImpCasts();
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at)) {
      const auto *field =
          llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      if (field == nullptr || field->isBitField() ||
          field->getType().isVolatileQualified())
        return {};
      fact.path.insert(fact.path.begin(), field);
      at = member->getBase()->IgnoreParenImpCasts();
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(at);
    const auto *parameter =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
    if (parameter == nullptr ||
        parameter->getFunctionScopeIndex() >= function.getNumParams() ||
        function.getParamDecl(parameter->getFunctionScopeIndex()) != parameter)
      return {};
    fact.parameter = parameter->getFunctionScopeIndex();
    return {std::move(fact)};
  }

  const clang::FunctionDecl &function;
  const clang::ASTContext &ast;
  llvm::function_ref<const clang::FunctionDecl *(const clang::CallExpr &)>
      callee;
  llvm::function_ref<bool(const clang::CallExpr &)> harmless;
  unsigned depth;
  bool wanted = false;
  std::optional<ToldFacts> result;
};

} // namespace

// NOLINTNEXTLINE(misc-no-recursion)
std::optional<ToldFacts>
toldBy(const clang::FunctionDecl &function, bool truth,
       const clang::ASTContext &ast,
       llvm::function_ref<const clang::FunctionDecl *(const clang::CallExpr &)>
           callee,
       llvm::function_ref<bool(const clang::CallExpr &)> harmless,
       unsigned depth) {
  if (function.getBody() == nullptr || function.isVariadic())
    return ToldFacts{};
  Predicate predicate(function, ast, callee, harmless, depth);
  if (!predicate.onlyTests())
    return ToldFacts{};
  return predicate.where(truth);
}

} // namespace weavec::frontend
