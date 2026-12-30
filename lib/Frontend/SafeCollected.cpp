//===- SafeCollected.cpp - Objects that a collector marks and sweeps ------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0068 amendment 10: the structs that the objects of a collected heap
// begin with, found by the two functions that every collector that marks and
// sweeps has: one sets a member of what it reaches, and one walks all of the
// objects, clears the member of those that have it set and releases the
// others.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/STLFunctionalExtras.h"

#include <tuple>
#include <utility>

namespace weavec::frontend {

/// The member that `assign` sets to a constant, and whether that is not 0.
static std::pair<const clang::FieldDecl *, bool>
flagSet(const clang::Stmt &statement, const clang::ASTContext &ast) {
  const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(&statement);
  const auto *member =
      assign == nullptr || assign->getOpcode() != clang::BO_Assign
          ? nullptr
          : llvm::dyn_cast<clang::MemberExpr>(assign->getLHS()->IgnoreParens());
  const auto *field =
      member == nullptr
          ? nullptr
          : llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
  if (field == nullptr || !field->getType()->isIntegralOrEnumerationType())
    return {};
  const auto value = assign->getRHS()->getIntegerConstantExpr(ast);
  if (!value)
    return {};
  return {field, !value->isZero()};
}

static bool mentions(const clang::Stmt *statement,
                     const clang::FieldDecl *field) {
  bool found = false;
  if (statement != nullptr)
    forEachStatement(statement, [&](const clang::Stmt *each) {
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(each);
      found = found || (member != nullptr && member->getMemberDecl() == field);
    });
  return found;
}

/// Whether an object of `type`, a pointer's, begins with a `record`.
static bool beginsWith(clang::QualType type, const clang::RecordDecl *record) {
  const clang::RecordDecl *each =
      type->isPointerType() ? type->getPointeeType()->getAsRecordDecl()
                            : nullptr;
  for (each = each == nullptr ? nullptr : each->getDefinition();
       each != nullptr;) {
    if (each->getCanonicalDecl() == record->getCanonicalDecl())
      return true;
    const auto fields = each->fields();
    const clang::RecordDecl *first =
        fields.empty() || each->isUnion()
            ? nullptr
            : (*fields.begin())->getType()->getAsRecordDecl();
    each = first == nullptr ? nullptr : first->getDefinition();
  }
  return false;
}

/// Whether `call` releases the block of an object that begins with a `record`:
/// a call of `free`, or of a function of this file that passes what it is
/// given on to one.
// NOLINTNEXTLINE(misc-no-recursion)
static bool releases(const clang::CallExpr &call,
                     llvm::function_ref<bool(const clang::Expr &)> object,
                     unsigned depth = 0) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  if (callee == nullptr || depth > 3)
    return false;
  const clang::FunctionDecl *body = nullptr;
  std::ignore = callee->getBody(body);
  for (unsigned i = 0; i < call.getNumArgs() && i < callee->getNumParams();
       ++i) {
    if (!object(*call.getArg(i)->IgnoreParenCasts()))
      continue;
    if (callee->getMemoryFunctionKind() == clang::Builtin::BIfree)
      return true;
    if (body == nullptr)
      continue;
    const clang::ParmVarDecl *given = body->getParamDecl(i);
    bool found = false;
    forEachStatement(body->getBody(), [&](const clang::Stmt *each) {
      const auto *inner = llvm::dyn_cast<clang::CallExpr>(each);
      found =
          found || (inner != nullptr &&
                    releases(
                        *inner,
                        [&](const clang::Expr &argument) {
                          const auto *named =
                              llvm::dyn_cast<clang::DeclRefExpr>(&argument);
                          return named != nullptr && named->getDecl() == given;
                        },
                        depth + 1));
    });
    if (found)
      return true;
  }
  return false;
}

/// Whether `loop` tests `flag` of each object, clears it in some, and releases
/// others: those where it was not set.
static bool sweeps(const clang::Stmt &loop, const clang::FieldDecl &flag,
                   const clang::ASTContext &ast) {
  const auto clears = [&](const clang::Stmt *within) {
    bool found = false;
    if (within != nullptr)
      forEachStatement(within, [&](const clang::Stmt *each) {
        const auto [field, set] = flagSet(*each, ast);
        found = found || (field == &flag && !set);
      });
    return found;
  };
  const auto released = [&](const clang::Stmt *within) {
    unsigned count = 0;
    forEachStatement(within, [&](const clang::Stmt *each) {
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      if (call != nullptr && releases(*call, [&](const clang::Expr &argument) {
            return beginsWith(argument.getType(), flag.getParent());
          }))
        ++count;
    });
    return count;
  };
  bool found = false;
  forEachStatement(&loop, [&](const clang::Stmt *each) {
    const auto *test = llvm::dyn_cast<clang::IfStmt>(each);
    if (found || test == nullptr || !mentions(test->getCond(), &flag))
      return;
    if (clears(test->getThen()))
      found = released(&loop) > released(test->getThen());
    else if (test->getElse() != nullptr && clears(test->getElse()))
      found = released(&loop) > released(test->getElse());
    else // (`if (!o->marked) { …; free(o); continue; } o->marked = false;`)
      found = released(test) != 0 && clears(&loop);
  });
  return found;
}

void findCollected(const clang::ASTContext &ast,
                   llvm::function_ref<void(const clang::RecordDecl &,
                                           const clang::FunctionDecl &marks,
                                           const clang::FunctionDecl &sweeps)>
                       found) {
  if (ast.getLangOpts().CPlusPlus)
    return;
  DeclMap<const clang::FieldDecl *, const clang::FunctionDecl *> marked;
  DeclMap<const clang::FieldDecl *, const clang::FunctionDecl *> swept;
  for (const clang::Decl *each : ast.getTranslationUnitDecl()->decls()) {
    const auto *function = llvm::dyn_cast<clang::FunctionDecl>(each);
    if (function == nullptr || !function->isThisDeclarationADefinition() ||
        ast.getSourceManager().isInSystemHeader(function->getLocation()))
      continue;
    forEachStatement(function->getBody(), [&](const clang::Stmt *statement) {
      const auto [field, set] = flagSet(*statement, ast);
      if (field != nullptr && set)
        marked.try_emplace(field, function);
      if (!llvm::isa<clang::WhileStmt, clang::ForStmt>(statement))
        return;
      forEachStatement(statement, [&](const clang::Stmt *inside) {
        const auto [cleared, nonzero] = flagSet(*inside, ast);
        if (cleared != nullptr && !nonzero && !swept.contains(cleared) &&
            sweeps(*statement, *cleared, ast))
          swept.try_emplace(cleared, function);
      });
    });
  }
  for (const auto &[flag, function] : swept)
    if (const auto by = marked.find(flag);
        by != marked.end() && by->second != function)
      found(*flag->getParent(), *by->second, *function);
}

} // namespace weavec::frontend
