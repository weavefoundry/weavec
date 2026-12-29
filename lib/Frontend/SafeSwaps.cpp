//===- SafeSwaps.cpp - Functions that exchange two objects ------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// `swap(&heap[i], &heap[parent])` gives a function two elements that may be
// one. A function that only copies what two parameters point to between them
// and its locals, each part to the same part, is right for one object too: each
// of its owners has one place, and what was there is there again (RFC 0043,
// amendment 212).
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Casting.h"

#include <optional>

namespace weavec::frontend {

namespace {

/// The members on the way from an object to a part of it.
using Part = llvm::SmallVector<const clang::ValueDecl *, 4>;

class Exchange {
public:
  Exchange(const clang::ParmVarDecl &one, const clang::ParmVarDecl &other,
           const clang::ASTContext &ast)
      : one(one), other(other), ast(ast) {}

  /// Whether `statement` does nothing but copy parts to the same parts.
  [[nodiscard]] bool only(const clang::Stmt *statement) {
    if (statement == nullptr || llvm::isa<clang::NullStmt>(statement))
      return true;
    if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(statement))
      return llvm::all_of(block->body(),
                          [&](const clang::Stmt *each) { return only(each); });
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(statement))
      return llvm::all_of(declared->decls(), [&](const clang::Decl *each) {
        const auto *local = llvm::dyn_cast<clang::VarDecl>(each);
        return local != nullptr && local->hasLocalStorage() &&
               (local->getInit() == nullptr || copy(*local, *local->getInit()));
      });
    if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(statement))
      return branch->getInit() == nullptr && reads(branch->getCond()) &&
             only(branch->getThen()) && only(branch->getElse());
    if (const auto *leaves = llvm::dyn_cast<clang::ReturnStmt>(statement))
      return leaves->getRetValue() == nullptr;
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
    if (assign == nullptr)
      return false;
    if (assign->getOpcode() == clang::BO_Comma)
      return only(assign->getLHS()) && only(assign->getRHS());
    if (assign->getOpcode() != clang::BO_Assign)
      return false;
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(assign->getLHS()->IgnoreParens());
    if (const auto *local =
            named == nullptr ? nullptr
                             : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
        local != nullptr)
      return local->hasLocalStorage() &&
             !llvm::isa<clang::ParmVarDecl>(local) &&
             copy(*local, *assign->getRHS());
    const std::optional<Part> to = partOf(*assign->getLHS());
    const std::optional<Part> from = partOf(*assign->getRHS());
    return to && from && *to == *from;
  }

private:
  /// `local` is given `value`, a part that it has from then on.
  bool copy(const clang::VarDecl &local, const clang::Expr &value) {
    const std::optional<Part> from = partOf(value);
    if (!from)
      return false;
    const auto [known, added] = held.try_emplace(&local, *from);
    return added || known->second == *from;
  }

  /// Which part of an object `expression` names.
  [[nodiscard]] std::optional<Part>
  partOf(const clang::Expr &expression) const {
    const clang::Expr *e = expression.IgnoreParens();
    if (const auto *load = llvm::dyn_cast<clang::ImplicitCastExpr>(e);
        load != nullptr && (load->getCastKind() == clang::CK_LValueToRValue ||
                            load->getCastKind() == clang::CK_NoOp))
      return partOf(*load->getSubExpr());
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      if (member->isArrow() && !isGiven(*member->getBase()))
        return std::nullopt;
      std::optional<Part> of =
          member->isArrow() ? Part{} : partOf(*member->getBase());
      if (of)
        of->push_back(member->getMemberDecl());
      return of;
    }
    if (const auto *star = llvm::dyn_cast<clang::UnaryOperator>(e))
      return star->getOpcode() == clang::UO_Deref &&
                     isGiven(*star->getSubExpr())
                 ? std::optional(Part{})
                 : std::nullopt;
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
      clang::Expr::EvalResult index;
      return isGiven(*element->getBase()) &&
                     element->getIdx()->EvaluateAsInt(index, ast) &&
                     index.Val.getInt().isZero()
                 ? std::optional(Part{})
                 : std::nullopt;
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const auto *local = named == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    const auto known = held.find(local);
    return known == held.end() ? std::nullopt : std::optional(known->second);
  }

  /// Whether `pointer` is one of the two parameters.
  [[nodiscard]] bool isGiven(const clang::Expr &pointer) const {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(pointer.IgnoreParenImpCasts());
    return named != nullptr &&
           (named->getDecl() == &one || named->getDecl() == &other);
  }

  /// Whether `condition` calls nothing and stores nothing.
  [[nodiscard]] static bool reads(const clang::Stmt *condition) {
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(condition);
        binary != nullptr && binary->isAssignmentOp())
      return false;
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(condition);
        unary != nullptr && unary->isIncrementDecrementOp())
      return false;
    return !llvm::isa<clang::CallExpr, clang::StmtExpr>(condition) &&
           llvm::all_of(condition->children(),
                        [](const clang::Stmt *each) { return reads(each); });
  }

  const clang::ParmVarDecl &one;
  const clang::ParmVarDecl &other;
  const clang::ASTContext &ast;
  llvm::DenseMap<const clang::VarDecl *, Part> held;
};

} // namespace

bool exchanges(const clang::CallExpr &call, unsigned one, unsigned other,
               const clang::ASTContext &ast) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  const clang::FunctionDecl *definition =
      callee == nullptr ? nullptr : callee->getDefinition();
  if (definition == nullptr || definition->getBody() == nullptr ||
      one >= definition->getNumParams() || other >= definition->getNumParams())
    return false;
  const clang::ParmVarDecl &first = *definition->getParamDecl(one);
  const clang::ParmVarDecl &second = *definition->getParamDecl(other);
  return first.getType()->isPointerType() &&
         second.getType()->isPointerType() &&
         clang::ASTContext::hasSameUnqualifiedType(
             first.getType()->getPointeeType(),
             second.getType()->getPointeeType()) &&
         Exchange(first, second, ast).only(definition->getBody());
}

} // namespace weavec::frontend
