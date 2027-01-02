//===- SafeZeros.cpp - What runs where an argument is 0 ----------*- C++
//-*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// A program that allocates, resizes and releases through one function,
// `resize(pointer, old, 0)`, says with a constant which of them it wants. The
// summaries of a function's body (what it may change, what it may release,
// whether it returns null) leave out what does not run for such a call (RFC
// 0043, amendment 178). A null pointer is such a constant too: `grow(NULL, n)`
// releases nothing (amendment 270).
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/Casting.h"

#include <functional>
#include <optional>
#include <utility>

namespace weavec::frontend {

/// The parameter of `function` that `expression` reads.
static const clang::ParmVarDecl *
parameterIn(const clang::Expr *expression,
            const clang::FunctionDecl &function) {
  const auto *named =
      llvm::dyn_cast<clang::DeclRefExpr>(expression->IgnoreParenImpCasts());
  const auto *parameter =
      named == nullptr ? nullptr
                       : llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
  return parameter != nullptr &&
                 parameter->getFunctionScopeIndex() < function.getNumParams() &&
                 function.getParamDecl(parameter->getFunctionScopeIndex()) ==
                     parameter
             ? parameter
             : nullptr;
}

static bool isIn(ZeroArguments zeros, const clang::ParmVarDecl *parameter) {
  return parameter != nullptr && parameter->getFunctionScopeIndex() < 32 &&
         (zeros >> parameter->getFunctionScopeIndex() & 1U) != 0;
}

/// Whether `expression` is a pointer that is written as null.
static bool isNull(const clang::Expr *expression,
                   const clang::ASTContext &ast) {
  // (`NULL`, converted to the type that is wanted.)
  return expression->getType()->isPointerType() &&
         !expression->isValueDependent() &&
         expression->IgnoreParenCasts()->isNullPointerConstant(
             // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
             const_cast<clang::ASTContext &>(ast),
             clang::Expr::NPC_ValueDependentIsNotNull) !=
             clang::Expr::NPCK_NotNull;
}

namespace {
class Unrun {
public:
  Unrun(const clang::FunctionDecl &function, ZeroArguments zeros,
        const clang::ASTContext &ast)
      : function(function), zeros(zeros), ast(ast) {}

  std::set<const clang::Stmt *> found;
  [[nodiscard]] ZeroArguments left() const { return zeros; }

  /// The parameters that `statement` gives another value, or whose address it
  /// takes, are no constants.
  void forgetChanged(const clang::Stmt *statement) {
    if (statement == nullptr)
      return;
    const clang::Expr *changed = nullptr;
    if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
        assign != nullptr && assign->isAssignmentOp())
      changed = assign->getLHS();
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(statement);
        unary != nullptr && (unary->isIncrementDecrementOp() ||
                             unary->getOpcode() == clang::UO_AddrOf))
      changed = unary->getSubExpr();
    if (changed != nullptr)
      if (const clang::ParmVarDecl *parameter = parameterIn(changed, function);
          isIn(zeros, parameter))
        zeros &= ~(1U << parameter->getFunctionScopeIndex());
    if (llvm::isa<clang::AsmStmt>(statement))
      zeros = 0;
    for (const clang::Stmt *child : statement->children())
      forgetChanged(child);
  }

  /// Marks what does not run in `statement`; whether it never comes to what
  /// follows it.
  bool walk(const clang::Stmt *statement) {
    if (statement == nullptr)
      return false;
    if (llvm::isa<clang::ReturnStmt>(statement)) {
      walkChildren(*statement);
      return true;
    }
    if (const auto *list = llvm::dyn_cast<clang::CompoundStmt>(statement)) {
      bool ends = false;
      for (const clang::Stmt *each : list->body()) {
        if (ends && skip(each))
          continue;
        ends = walk(each);
      }
      return ends;
    }
    if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(statement)) {
      walk(branch->getInit());
      walk(branch->getCond());
      const std::optional<bool> holds = truth(branch->getCond());
      const bool noThen = holds == false && skip(branch->getThen());
      const bool noElse = holds == true && (branch->getElse() == nullptr ||
                                            skip(branch->getElse()));
      const bool first = noThen || walk(branch->getThen());
      const bool second =
          noElse || (branch->getElse() != nullptr && walk(branch->getElse()));
      return first && second;
    }
    if (const auto *choice =
            llvm::dyn_cast<clang::ConditionalOperator>(statement)) {
      walk(choice->getCond());
      const std::optional<bool> holds = truth(choice->getCond());
      if (holds != false || !skip(choice->getTrueExpr()))
        walk(choice->getTrueExpr());
      if (holds != true || !skip(choice->getFalseExpr()))
        walk(choice->getFalseExpr());
      return false;
    }
    if (const auto *both = llvm::dyn_cast<clang::BinaryOperator>(statement);
        both != nullptr && both->isLogicalOp()) {
      walk(both->getLHS());
      if (truth(both->getLHS()) != (both->getOpcode() == clang::BO_LOr) ||
          !skip(both->getRHS()))
        walk(both->getRHS());
      return false;
    }
    if (const auto *loop = llvm::dyn_cast<clang::WhileStmt>(statement);
        loop != nullptr && truth(loop->getCond()) == false &&
        skip(loop->getBody())) {
      walk(loop->getCond());
      return false;
    }
    walkChildren(*statement);
    return false;
  }

private:
  void walkChildren(const clang::Stmt &statement) {
    for (const clang::Stmt *child : statement.children())
      walk(child);
  }

  /// `statement` does not run, unless something may jump into it.
  bool skip(const clang::Stmt *statement) {
    if (statement == nullptr || jumpsInto(*statement))
      return false;
    add(*statement);
    return true;
  }
  void add(const clang::Stmt &statement) {
    found.insert(&statement);
    for (const clang::Stmt *child : statement.children())
      if (child != nullptr)
        add(*child);
  }
  static bool jumpsInto(const clang::Stmt &statement) {
    return llvm::isa<clang::LabelStmt, clang::SwitchCase>(statement) ||
           llvm::any_of(statement.children(), [](const clang::Stmt *child) {
             return child != nullptr && jumpsInto(*child);
           });
  }

  [[nodiscard]] std::optional<llvm::APSInt>
  valueOf(const clang::Expr *expression) const {
    if (expression->getType()->isPointerType())
      return isIn(zeros, parameterIn(expression, function)) ||
                     isNull(expression, ast)
                 ? std::optional(
                       llvm::APSInt(static_cast<unsigned>(
                                        ast.getTypeSize(expression->getType())),
                                    /*isUnsigned=*/true))
                 : std::nullopt;
    if (isIn(zeros, parameterIn(expression, function)))
      return llvm::APSInt(
          ast.getIntWidth(expression->getType()),
          expression->getType()->isUnsignedIntegerOrEnumerationType());
    clang::Expr::EvalResult value;
    if (expression->isValueDependent() ||
        !expression->getType()->isIntegralOrEnumerationType() ||
        !expression->EvaluateAsInt(value, ast))
      return std::nullopt;
    return value.Val.getInt();
  }

  /// Whether `condition` holds, where that is known.
  [[nodiscard]] std::optional<bool> truth(const clang::Expr *condition) const {
    if (condition == nullptr)
      return std::nullopt;
    condition = condition->IgnoreParens();
    if (const std::optional<llvm::APSInt> value = valueOf(condition))
      return value->getBoolValue();
    condition = condition->IgnoreParenImpCasts();
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(condition);
        unary != nullptr && unary->getOpcode() == clang::UO_LNot) {
      const std::optional<bool> inner = truth(unary->getSubExpr());
      return inner ? std::optional(!*inner) : std::nullopt;
    }
    const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(condition);
    if (binary == nullptr)
      return std::nullopt;
    if (binary->isLogicalOp()) {
      const bool decides = binary->getOpcode() == clang::BO_LOr;
      const std::optional<bool> left = truth(binary->getLHS());
      const std::optional<bool> right = truth(binary->getRHS());
      if (left == decides || right == decides)
        return decides;
      return left && right ? std::optional(!decides) : std::nullopt;
    }
    if (!binary->isComparisonOp())
      return std::nullopt;
    return compared(*binary);
  }

  [[nodiscard]] std::optional<bool>
  compared(const clang::BinaryOperator &binary) const {
    const std::optional<llvm::APSInt> left = valueOf(binary.getLHS());
    const std::optional<llvm::APSInt> right = valueOf(binary.getRHS());
    const auto is = [](const std::optional<llvm::APSInt> &value) {
      return value && value->isZero();
    };
    const bool natural =
        binary.getLHS()->getType()->isUnsignedIntegerOrEnumerationType();
    if (left && right && left->getBitWidth() == right->getBitWidth() &&
        left->isUnsigned() == right->isUnsigned())
      switch (binary.getOpcode()) {
      case clang::BO_EQ:
        return *left == *right;
      case clang::BO_NE:
        return *left != *right;
      case clang::BO_LT:
        return *left < *right;
      case clang::BO_LE:
        return *left <= *right;
      case clang::BO_GT:
        return *left > *right;
      default:
        return *left >= *right;
      }
    // (Nothing is less than 0 of an unsigned type.)
    if (!natural)
      return std::nullopt;
    if ((binary.getOpcode() == clang::BO_GT && is(left)) ||
        (binary.getOpcode() == clang::BO_LT && is(right)))
      return false;
    if ((binary.getOpcode() == clang::BO_LE && is(left)) ||
        (binary.getOpcode() == clang::BO_GE && is(right)))
      return true;
    return std::nullopt;
  }

  const clang::FunctionDecl &function;
  ZeroArguments zeros;
  const clang::ASTContext &ast;
};
} // namespace

ZeroArguments zeroArguments(const clang::CallExpr &call,
                            const clang::FunctionDecl &callee,
                            const clang::ASTContext &ast,
                            const clang::FunctionDecl *caller,
                            ZeroArguments given) {
  ZeroArguments zeros = 0;
  for (unsigned i = 0;
       i < call.getNumArgs() && i < callee.getNumParams() && i < 32; ++i) {
    const clang::Expr *argument = call.getArg(i);
    const clang::QualType type = callee.getParamDecl(i)->getType();
    if ((!type->isIntegerType() && !type->isPointerType()) ||
        argument->isValueDependent())
      continue;
    clang::Expr::EvalResult value;
    if ((caller != nullptr && isIn(given, parameterIn(argument, *caller))) ||
        (argument->getType()->isIntegralOrEnumerationType() &&
         argument->EvaluateAsInt(value, ast) && value.Val.getInt().isZero()) ||
        (type->isPointerType() && isNull(argument, ast)))
      zeros |= 1U << i;
  }
  return zeros;
}

ZeroArguments keptZeros(const clang::FunctionDecl &function,
                        ZeroArguments zeros, const clang::ASTContext &ast) {
  if (zeros == 0 || function.getBody() == nullptr)
    return 0;
  Unrun walker(function, zeros, ast);
  walker.forgetChanged(function.getBody());
  return walker.left();
}

bool stillZero(const clang::FunctionDecl &function, ZeroArguments zeros,
               const clang::CallExpr &call, const clang::Expr &argument) {
  const clang::ParmVarDecl *parameter = parameterIn(&argument, function);
  if (!isIn(zeros, parameter))
    return false;
  if (isIn(keptZeros(function, zeros, function.getASTContext()), parameter))
    return true;
  bool still = true;
  const std::function<bool(const clang::Stmt *)> holds =
      [&](const clang::Stmt *at) {
        return at == &call ||
               llvm::any_of(at->children(), [&](const clang::Stmt *child) {
                 return child != nullptr && holds(child);
               });
      };
  const std::function<void(const clang::Stmt *)> look =
      [&](const clang::Stmt *at) {
        // (What is assigned after the call is so before it in the next turn.)
        still =
            still && !llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt,
                                clang::LabelStmt, clang::AsmStmt>(at);
        const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(at);
        const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(at);
        if (assign != nullptr && assign->isAssignmentOp())
          still =
              still && (parameterIn(assign->getLHS(), function) != parameter ||
                        holds(assign->getRHS()));
        if (unary != nullptr && (unary->isIncrementDecrementOp() ||
                                 unary->getOpcode() == clang::UO_AddrOf))
          still =
              still && parameterIn(unary->getSubExpr(), function) != parameter;
        for (const clang::Stmt *child : at->children())
          if (child != nullptr)
            look(child);
      };
  look(function.getBody());
  return still;
}

std::set<const clang::Stmt *> notRun(const clang::FunctionDecl &function,
                                     ZeroArguments zeros,
                                     const clang::ASTContext &ast) {
  if (zeros == 0 || function.getBody() == nullptr)
    return {};
  Unrun walker(function, zeros, ast);
  walker.forgetChanged(function.getBody());
  walker.walk(function.getBody());
  return std::move(walker.found);
}

} // namespace weavec::frontend
