//===- SafeValues.cpp - What a local may have where it is used --*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The statements of the body are walked in the order in which they run. Only
// an assignment that is a statement of its own replaces what the local had;
// one within a larger expression, in a loop or in a `switch` adds to it, from
// before the first of it.
//
//===----------------------------------------------------------------------===//

#include "SafeValues.h"

#include "SafeCheckImpl.h"

#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/Stmt.h"
#include "clang/AST/StmtCXX.h"

#include "llvm/Support/SaveAndRestore.h"

#include <optional>
#include <utility>

namespace weavec::frontend {
namespace {

class ValueWalk {
public:
  ValueWalk(const clang::VarDecl &local, const clang::DeclRefExpr &use)
      : local(local), use(use) {}

  // NOLINTNEXTLINE(misc-no-recursion)
  void run(const clang::Stmt *statement) {
    if (statement == nullptr || known)
      return;
    if (const auto *list = llvm::dyn_cast<clang::CompoundStmt>(statement)) {
      for (const clang::Stmt *each : list->body())
        run(each);
    } else if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(statement)) {
      run(branch->getInit());
      run(branch->getConditionVariableDeclStmt());
      run(branch->getCond());
      const ValueSet before = values;
      run(branch->getThen());
      if (known)
        return;
      const ValueSet then = std::exchange(values, before);
      run(branch->getElse());
      values.insert(then.begin(), then.end());
    } else if (llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt,
                         clang::CXXForRangeStmt, clang::SwitchStmt>(
                   statement)) {
      const auto *loop = llvm::dyn_cast<clang::ForStmt>(statement);
      if (loop != nullptr)
        run(loop->getInit());
      addAll(statement);
      const ValueSet all = values;
      const llvm::SaveAndRestore<bool> within(
          adds, adds || llvm::isa<clang::SwitchStmt>(statement));
      if (loop != nullptr) {
        run(loop->getConditionVariableDeclStmt());
        run(loop->getCond());
        run(loop->getBody());
        run(loop->getInc());
      } else {
        for (const clang::Stmt *child : statement->children())
          run(child);
      }
      if (!known)
        values = all;
    } else if (const auto *declared =
                   llvm::dyn_cast<clang::DeclStmt>(statement)) {
      for (const clang::Decl *each : declared->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each)) {
          evaluate(variable->getInit());
          if (variable == &local)
            give(variable->getInit());
        }
    } else if (const auto *expression =
                   llvm::dyn_cast<clang::Expr>(statement)) {
      evaluate(expression);
    } else {
      for (const clang::Stmt *child : statement->children())
        run(child);
      // (Nothing runs after `return`, but in the next turn of a loop, which
      // has all of its values.)
      if (!adds && !known &&
          llvm::isa<clang::ReturnStmt, clang::BreakStmt, clang::ContinueStmt>(
              statement))
        values.clear();
    }
  }

  /// What the local may have where it is used.
  std::optional<ValueSet> known;

private:
  const clang::VarDecl &local;
  const clang::DeclRefExpr &use;
  /// What it may have where the walk is.
  ValueSet values;
  /// Whether no assignment replaces that.
  bool adds = false;

  /// The value of an assignment to the local.
  [[nodiscard]] const clang::Expr *assigned(const clang::Stmt &expression) {
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(&expression);
    const auto *target =
        assign == nullptr || assign->getOpcode() != clang::BO_Assign
            ? nullptr
            : llvm::dyn_cast<clang::DeclRefExpr>(
                  assign->getLHS()->IgnoreParens());
    return target != nullptr && target->getDecl() == &local ? assign->getRHS()
                                                            : nullptr;
  }

  void give(const clang::Expr *value) {
    if (!adds)
      values.clear();
    if (value != nullptr)
      values.insert(value);
  }

  void addAll(const clang::Stmt *statement) {
    forEachStatement(statement, [&](const clang::Stmt *each) {
      if (const clang::Expr *value = assigned(*each))
        values.insert(value);
      else if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each))
        for (const clang::Decl *one : declared->decls())
          if (one == &local && local.getInit() != nullptr)
            values.insert(local.getInit());
    });
  }

  // NOLINTNEXTLINE(misc-no-recursion)
  void evaluate(const clang::Expr *expression) {
    if (expression == nullptr || known)
      return;
    const clang::Expr *plain = expression->IgnoreParens();
    if (const auto *both = llvm::dyn_cast<clang::BinaryOperator>(plain);
        both != nullptr && both->getOpcode() == clang::BO_Comma) {
      evaluate(both->getLHS());
      evaluate(both->getRHS());
      return;
    }
    if (const clang::Expr *value = assigned(*plain)) {
      evaluate(value);
      if (!known)
        give(value);
      return;
    }
    addAll(expression);
    forEachStatement(expression, [&](const clang::Stmt *each) {
      if (each == &use)
        known = values;
    });
  }
};

} // namespace

std::optional<ValueSet> valuesAt(const clang::VarDecl &local,
                                 const clang::DeclRefExpr &use,
                                 const clang::Stmt &body) {
  bool jumps = false;
  forEachStatement(&body, [&](const clang::Stmt *each) {
    jumps =
        jumps ||
        llvm::isa<clang::LabelStmt, clang::AsmStmt, clang::CXXTryStmt>(each);
  });
  if (jumps)
    return std::nullopt;
  ValueWalk walk(local, use);
  walk.run(&body);
  return walk.known;
}

} // namespace weavec::frontend
