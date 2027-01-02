//===- SafeSwaps.cpp - Exchanges and links to owners ------------*- C++ -*-===//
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
// amendment 212). And a node that is told which one owns it.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/SourceManager.h"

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

static const clang::ValueDecl *named(const clang::Expr *value) {
  const auto *reference = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
      value == nullptr ? nullptr : value->IgnoreParenCasts());
  return reference == nullptr ? nullptr : reference->getDecl();
}

/// Whether the file releases objects one after another by `release`, each
/// left through its `link`: `head = at->next; release(at);` of `at = head`,
/// or `next = at->next; release(at); at = next;`. Who leaves such a link alone
/// only leaves it to its caller.
static bool leavesThrough(const clang::FunctionDecl &release,
                          const clang::FieldDecl &link) {
  const clang::ASTContext &ast = release.getASTContext();
  return llvm::any_of(
      ast.getTranslationUnitDecl()->decls(), [&](const clang::Decl *each) {
        const auto *function = llvm::dyn_cast<clang::FunctionDecl>(each);
        if (function == nullptr || !function->isThisDeclarationADefinition() ||
            function->getCanonicalDecl() == release.getCanonicalDecl() ||
            ast.getSourceManager().isInSystemHeader(function->getLocation()))
          return false;
        llvm::SmallVector<const clang::ValueDecl *, 2> released;
        // Where each value goes: a place, or a local that is declared.
        struct Given {
          const clang::ValueDecl *local;
          const clang::Expr *place;
          const clang::Expr *value;
        };
        llvm::SmallVector<Given, 8> given;
        forEachStatement(function->getBody(), [&](const clang::Stmt *at) {
          if (const auto *call = llvm::dyn_cast<clang::CallExpr>(at)) {
            const clang::FunctionDecl *callee = call->getDirectCallee();
            if (callee != nullptr && call->getNumArgs() == 1 &&
                callee->getCanonicalDecl() == release.getCanonicalDecl())
              if (const clang::ValueDecl *object = named(call->getArg(0)))
                released.push_back(object);
          } else if (const auto *assign =
                         llvm::dyn_cast<clang::BinaryOperator>(at)) {
            if (assign->getOpcode() == clang::BO_Assign)
              given.push_back({.local = named(assign->getLHS()),
                               .place = assign->getLHS(),
                               .value = assign->getRHS()});
          } else if (const auto *declared =
                         llvm::dyn_cast<clang::DeclStmt>(at)) {
            for (const clang::Decl *decl : declared->decls())
              if (const auto *local = llvm::dyn_cast<clang::VarDecl>(decl);
                  local != nullptr && local->getInit() != nullptr)
                given.push_back({.local = local,
                                 .place = nullptr,
                                 .value = local->getInit()});
          }
        });
        return llvm::any_of(given, [&](const Given &next) {
          const auto *member =
              llvm::dyn_cast<clang::MemberExpr>(next.value->IgnoreParenCasts());
          const clang::ValueDecl *object =
              member == nullptr || member->getMemberDecl() != &link
                  ? nullptr
                  : named(member->getBase());
          return object != nullptr && llvm::is_contained(released, object) &&
                 llvm::any_of(given, [&](const Given &first) {
                   return first.local == object &&
                          (next.local != nullptr
                               ? named(first.value) == next.local
                               : isSamePlace(first.value->IgnoreParenImpCasts(),
                                             next.place));
                 });
        });
      });
}

llvm::SmallVector<const clang::FieldDecl *, 2>
sparedLinks(const clang::FunctionDecl &function) {
  llvm::SmallVector<const clang::FieldDecl *, 2> spared;
  if (function.getNumParams() != 1 || !function.getReturnType()->isVoidType() ||
      function.getASTContext().getLangOpts().CPlusPlus)
    return spared;
  const clang::ParmVarDecl *given = function.getParamDecl(0);
  const clang::QualType type = given->getType();
  const clang::RecordDecl *record =
      type->isPointerType() ? type->getPointeeType()->getAsRecordDecl()
                            : nullptr;
  record = record == nullptr ? nullptr : record->getDefinition();
  if (record == nullptr)
    return spared;
  llvm::SmallVector<const clang::ValueDecl *, 4> mentioned;
  bool walks = false;
  bool releases = false;
  forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(each))
      mentioned.push_back(member->getMemberDecl());
    const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
    const clang::FunctionDecl *callee =
        call == nullptr ? nullptr : call->getDirectCallee();
    if (callee == nullptr || call->getNumArgs() != 1)
      return;
    const clang::Expr *argument = call->getArg(0)->IgnoreParenCasts();
    if (callee->getCanonicalDecl() == function.getCanonicalDecl())
      walks = walks || llvm::isa<clang::MemberExpr>(argument);
    else
      releases =
          releases ||
          (named(argument) == given &&
           (callee->getMemoryFunctionKind() == clang::Builtin::BIfree ||
            (callee->getNumParams() == 1 &&
             hasAnnotation(annotationsOf(callee->getParamDecl(0)->getType(),
                                         function.getASTContext()),
                           OwnedAnnotation))));
  });
  if (!walks || !releases)
    return spared;
  for (const clang::FieldDecl *field : record->fields())
    if (clang::ASTContext::hasSameUnqualifiedType(field->getType(), type) &&
        !llvm::is_contained(mentioned, field) &&
        !leavesThrough(function, *field))
      spared.push_back(field);
  return spared;
}

bool storesReference(const clang::BinaryOperator &assign,
                     const clang::FunctionDecl &function) {
  const auto *link =
      llvm::dyn_cast<clang::MemberExpr>(assign.getLHS()->IgnoreParens());
  const clang::ValueDecl *owner = named(assign.getRHS());
  // (`low->left->up = low;`: an object that `low` leads to.)
  if (link != nullptr && link->isArrow() && owner != nullptr &&
      assign.getOpcode() == clang::BO_Assign)
    for (const clang::Expr *base = link->getBase();;) {
      const auto *through =
          llvm::dyn_cast<clang::MemberExpr>(base->IgnoreParenImpCasts());
      if (through == nullptr || !through->isArrow())
        break;
      base = through->getBase();
      if (named(base) == owner)
        return true;
    }
  const clang::ValueDecl *part =
      link == nullptr || !link->isArrow() ? nullptr : named(link->getBase());
  if (assign.getOpcode() != clang::BO_Assign || owner == nullptr ||
      part == nullptr || owner == part)
    return false;
  const clang::ASTContext &ast = function.getASTContext();
  if (llvm::any_of(
          ast.getTranslationUnitDecl()->decls(), [&](const clang::Decl *each) {
            const auto *other = llvm::dyn_cast<clang::FunctionDecl>(each);
            return other != nullptr && other->isThisDeclarationADefinition() &&
                   llvm::is_contained(sparedLinks(*other),
                                      link->getMemberDecl());
          }))
    return true;
  const auto owns = [&](clang::QualType type) {
    return hasAnnotation(annotationsOf(type, ast), OwnedAnnotation);
  };
  // (`owner = made(…, part, …)`, which takes it.)
  const auto takes = [&](const clang::Expr *value) {
    const auto *call =
        value == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::CallExpr>(value->IgnoreParenCasts());
    const clang::FunctionDecl *callee =
        call == nullptr ? nullptr : call->getDirectCallee();
    return callee != nullptr &&
           llvm::any_of(llvm::zip(call->arguments(), callee->parameters()),
                        [&](const auto &each) {
                          const auto &[argument, parameter] = each;
                          return named(argument) == part &&
                                 owns(parameter->getType());
                        });
  };
  bool below = false;
  forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each)) {
      for (const clang::Decl *local : declared->decls())
        if (local == owner)
          below = below || takes(llvm::cast<clang::VarDecl>(local)->getInit());
      return;
    }
    const auto *other = llvm::dyn_cast<clang::BinaryOperator>(each);
    if (other == nullptr || other->getOpcode() != clang::BO_Assign)
      return;
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(other->getLHS()->IgnoreParens());
    below = below ||
            (named(other->getLHS()) == owner && takes(other->getRHS())) ||
            (member != nullptr && named(member->getBase()) == owner &&
             named(other->getRHS()) == part && owns(member->getType()));
  });
  return below;
}

} // namespace weavec::frontend
