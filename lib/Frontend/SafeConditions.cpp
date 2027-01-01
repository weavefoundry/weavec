//===- SafeConditions.cpp - Conditions in one form ------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
///
/// \file
/// RFC 0041 amendment 49: `if (!(a && b))`, `if (unlikely(!!p))` and the
/// `assert` of a platform say of `a`, `b` and `p` what `if (!a || !b)` and
/// `if (p)` say. Clang's CFG has a way for each operand of the latter only, so
/// each condition is brought to that form once Clang has built it. What the
/// program says of which way is likely is kept for the code that is made, and
/// out of sight while the rules read.
///
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/Stmt.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/SourceManager.h"

#include <array>

namespace weavec::frontend {

namespace {

/// Brings the conditions of one body to their form.
class Shaper {
public:
  Shaper(clang::ASTContext &ast, std::vector<BranchHints::Hint> &hints)
      : ast(ast), hints(hints) {}

  /// The conditions below `statement`.
  // NOLINTNEXTLINE(misc-no-recursion): as deep as the program nests.
  void walk(clang::Stmt *statement) {
    if (statement == nullptr)
      return;
    if (const clang::Expr *condition = conditionOf(*statement))
      for (clang::Stmt *&child : statement->children())
        if (child == condition) {
          shape(child);
          break;
        }
    // (Of `(void)(p || (fail(), 0))`, and of `n = !(a && b)`.)
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(statement);
        binary != nullptr && binary->isLogicalOp())
      for (clang::Stmt *&child : statement->children())
        shape(child);
    for (clang::Stmt *child : statement->children())
      walk(child);
  }

private:
  clang::ASTContext &ast;
  std::vector<BranchHints::Hint> &hints;

  /// What is said of a condition besides its operands.
  struct Found {
    /// Whether anything was taken out or moved.
    bool changed = false;
    /// Whether the program says that the condition holds, or does not.
    std::optional<bool> likely = std::nullopt;
    /// The function that says it.
    clang::Expr *callee = nullptr;
  };

  static clang::Expr *conditionOf(clang::Stmt &statement) {
    if (auto *branch = llvm::dyn_cast<clang::IfStmt>(&statement))
      return branch->isConstexpr() || branch->isConsteval() ? nullptr
                                                            : branch->getCond();
    if (auto *loop = llvm::dyn_cast<clang::WhileStmt>(&statement))
      return loop->getCond();
    if (auto *loop = llvm::dyn_cast<clang::ForStmt>(&statement))
      return loop->getCond();
    if (auto *loop = llvm::dyn_cast<clang::DoStmt>(&statement))
      return loop->getCond();
    if (const auto *choice =
            llvm::dyn_cast<clang::ConditionalOperator>(&statement))
      return choice->getCond();
    return nullptr;
  }

  void shape(clang::Stmt *&slot) {
    auto *condition = llvm::dyn_cast_or_null<clang::Expr>(slot);
    if (condition == nullptr || condition->isInstantiationDependent() ||
        !condition->getType()->isScalarType())
      return;
    // (The scope of a temporary stays around the whole.)
    auto *full = llvm::dyn_cast<clang::ExprWithCleanups>(condition);
    Found found;
    clang::Expr *shaped =
        truth(full != nullptr ? full->getSubExpr() : condition, false, found);
    if (!found.changed || shaped == nullptr)
      return;
    if (full != nullptr)
      full->setSubExpr(shaped);
    else
      slot = shaped;
    if (found.likely && full == nullptr)
      hints.push_back({.slot = &slot,
                       .negated = hint(*shaped, *found.likely, *found.callee)});
  }

  /// `!__builtin_expect(!condition, likely ? 0 : 1)`: what says the same, as
  /// the inner `!`, whose operand is the condition.
  BranchHints::Said hint(clang::Expr &condition, bool likely,
                         clang::Expr &callee) const {
    const clang::SourceLocation at = condition.getBeginLoc();
    clang::UnaryOperator *inner = negation(condition);
    const std::array<clang::Expr *, 2> arguments = {
        clang::ImplicitCastExpr::Create(ast, ast.LongTy, clang::CK_IntegralCast,
                                        inner, nullptr, clang::VK_PRValue,
                                        clang::FPOptionsOverride()),
        clang::IntegerLiteral::Create(
            ast, llvm::APInt(ast.getIntWidth(ast.LongTy), likely ? 0 : 1),
            ast.LongTy, at)};
    clang::Expr *call = clang::CallExpr::Create(ast, &callee, arguments,
                                                ast.LongTy, clang::VK_PRValue,
                                                at, clang::FPOptionsOverride());
    return {.inner = inner, .whole = negation(*asCondition(call))};
  }

  [[nodiscard]] clang::QualType boolean() const {
    return ast.getLangOpts().CPlusPlus ? ast.BoolTy : ast.IntTy;
  }

  [[nodiscard]] clang::UnaryOperator *negation(clang::Expr &operand) const {
    return clang::UnaryOperator::Create(
        ast, &operand, clang::UO_LNot, boolean(), clang::VK_PRValue,
        clang::OK_Ordinary, operand.getBeginLoc(), false,
        clang::FPOptionsOverride());
  }

  /// `operand` as Clang writes it where a condition stands.
  [[nodiscard]] clang::Expr *asCondition(clang::Expr *operand) const {
    const clang::QualType type = operand->getType();
    if (!ast.getLangOpts().CPlusPlus || type->isBooleanType())
      return operand;
    clang::CastKind kind = clang::CK_IntegralToBoolean;
    if (type->isMemberPointerType())
      kind = clang::CK_MemberPointerToBoolean;
    else if (type->hasPointerRepresentation())
      kind = clang::CK_PointerToBoolean;
    else if (type->isRealFloatingType())
      kind = clang::CK_FloatingToBoolean;
    return clang::ImplicitCastExpr::Create(ast, ast.BoolTy, kind, operand,
                                           nullptr, clang::VK_PRValue,
                                           clang::FPOptionsOverride());
  }

  /// `expression` with no parentheses, and with no conversion that leaves
  /// whether it is zero.
  [[nodiscard]] clang::Expr *within(clang::Expr *expression) const {
    while (true) {
      expression = expression->IgnoreParens();
      auto *cast = llvm::dyn_cast<clang::CastExpr>(expression);
      if (cast == nullptr ||
          (!llvm::isa<clang::ImplicitCastExpr, clang::CStyleCastExpr,
                      clang::CXXStaticCastExpr, clang::CXXFunctionalCastExpr>(
              cast)) ||
          cast->getConversionFunction() != nullptr)
        return expression;
      clang::Expr *operand = cast->getSubExpr();
      const clang::QualType from = operand->getType();
      const bool same =
          cast->getCastKind() == clang::CK_IntegralToBoolean ||
          (cast->getCastKind() == clang::CK_IntegralCast &&
           (operand->isKnownToHaveBooleanValue() ||
            (from->isIntegerType() && cast->getType()->isIntegerType() &&
             ast.getIntWidth(from) <= ast.getIntWidth(cast->getType()))));
      if (!same)
        return expression;
      expression = operand;
    }
  }

  /// What is true where `expression` is, or where it is not (`no`).
  // NOLINTNEXTLINE(misc-no-recursion): as deep as the program nests.
  clang::Expr *truth(clang::Expr *expression, bool no, Found &found) {
    clang::Expr *e = within(expression);
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
        unary != nullptr && unary->getOpcode() == clang::UO_LNot) {
      clang::Expr *operand = unary->getSubExpr();
      const clang::Expr *inner = within(operand);
      const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(inner);
      // (`!p` stays as it is.)
      const bool simple =
          !no && (binary == nullptr || !binary->isLogicalOp()) &&
          !llvm::isa<clang::UnaryOperator>(inner) && !isHint(*inner) &&
          comparedWithZero(*inner) == nullptr;
      if (simple)
        return found.changed ? asCondition(stripped(expression, e))
                             : expression;
      found.changed = true;
      return truth(operand, !no, found);
    }
    if (isHint(*e)) {
      auto *call = llvm::cast<clang::CallExpr>(e);
      clang::Expr::EvalResult value;
      if (call->getArg(1)->EvaluateAsInt(value, ast) && !found.likely) {
        found.likely = value.Val.getInt().getBoolValue() != no;
        found.callee = call->getCallee();
      }
      found.changed = true;
      return truth(call->getArg(0), no, found);
    }
    if (clang::Expr *compared = comparedWithZero(*e)) {
      found.changed = true;
      return truth(compared,
                   no != (llvm::cast<clang::BinaryOperator>(e)->getOpcode() ==
                          clang::BO_EQ),
                   found);
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
        binary != nullptr && binary->isLogicalOp() && no) {
      // (De Morgan's: what each operand says of the program is a way of its
      // own. What is said there of which way is likely goes.)
      found.changed = true;
      Found left;
      Found right;
      clang::Expr *first = truth(binary->getLHS(), true, left);
      clang::Expr *second = truth(binary->getRHS(), true, right);
      return clang::BinaryOperator::Create(
          ast, first, second,
          binary->getOpcode() == clang::BO_LAnd ? clang::BO_LOr
                                                : clang::BO_LAnd,
          boolean(), clang::VK_PRValue, clang::OK_Ordinary,
          binary->getOperatorLoc(), clang::FPOptionsOverride());
    }
    clang::Expr *operand =
        found.changed || no ? asCondition(stripped(expression, e)) : expression;
    return no ? negation(*operand) : operand;
  }

  /// `expression`, if its type is one that a condition has, or else what is
  /// converted in it.
  [[nodiscard]] clang::Expr *stripped(clang::Expr *expression,
                                      clang::Expr *inner) const {
    return ast.getLangOpts().CPlusPlus && expression->getType()->isBooleanType()
               ? expression
               : inner;
  }

  static bool isHint(const clang::Expr &e) {
    const auto *call = llvm::dyn_cast<clang::CallExpr>(&e);
    const unsigned id = call == nullptr ? 0 : call->getBuiltinCallee();
    return (id == clang::Builtin::BI__builtin_expect ||
            id == clang::Builtin::BI__builtin_expect_with_probability) &&
           call->getNumArgs() >= 2;
  }

  /// `e` of `(e) != 0` and `(e) == 0`, where `e` says yes or no itself.
  [[nodiscard]] clang::Expr *comparedWithZero(clang::Expr &e) const {
    const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(&e);
    if (binary == nullptr || !binary->isEqualityOp())
      return nullptr;
    const auto *zero = llvm::dyn_cast<clang::IntegerLiteral>(
        binary->getRHS()->IgnoreParenImpCasts());
    clang::Expr *left = binary->getLHS();
    const clang::Expr *said = within(left);
    return zero != nullptr && zero->getValue().isZero() &&
                   left->getType()->isIntegerType() &&
                   (said->isKnownToHaveBooleanValue() || isHint(*said))
               ? left
               : nullptr;
  }
  [[nodiscard]] clang::Expr *comparedWithZero(const clang::Expr &e) const {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    return comparedWithZero(const_cast<clang::Expr &>(e));
  }
};

} // namespace

void BranchHints::take(const clang::FunctionDecl &function) {
  clang::ASTContext &ast = function.getASTContext();
  if (!function.doesThisDeclarationHaveABody() ||
      function.isDependentContext() ||
      ast.getSourceManager().isInSystemHeader(function.getLocation()))
    return;
  Shaper shaper(ast, hints);
  shaper.walk(function.getBody());
  if (const auto *constructor =
          llvm::dyn_cast<clang::CXXConstructorDecl>(&function))
    for (const clang::CXXCtorInitializer *each : constructor->inits())
      shaper.walk(each->getInit());
}

void BranchHints::hide() {
  if (depth++ == 0)
    for (const Hint &hint : hints)
      if (*hint.slot == hint.negated.whole)
        *hint.slot = hint.negated.inner->getSubExpr();
}

void BranchHints::show() {
  if (--depth == 0)
    for (const Hint &hint : hints)
      if (auto *condition = llvm::dyn_cast<clang::Expr>(*hint.slot)) {
        hint.negated.inner->setSubExpr(condition);
        *hint.slot = hint.negated.whole;
      }
}

} // namespace weavec::frontend
