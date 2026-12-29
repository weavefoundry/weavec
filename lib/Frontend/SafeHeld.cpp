//===- SafeHeld.cpp - Functions that give out what a struct holds -*- C++ -*-=//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// `p->now = next(&p->lexer);` keeps in the parser what its lexer reads, which
// is right, and would keep the address of the lexer itself if `next` returned
// one, which is not. This finds the functions of a file that use a parameter
// only to read and to write what is there, so that no pointer to a part of it
// is in what they return or keep (RFC 0069, amendment 6).
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMapContext.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Casting.h"

#include <cstdint>
#include <optional>

namespace weavec::frontend {

bool holdsOwner(clang::QualType type, const clang::ASTContext &ast) {
  type = ast.getBaseElementType(type);
  if (hasAnnotation(annotationsOf(type, ast), OwnedAnnotation))
    return true;
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr)
    return false;
  record = record->getDefinition();
  return record == nullptr ||
         llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
           return holdsOwner(field->getType(), ast);
         });
}

namespace {

using Parameters = llvm::DenseSet<const clang::ParmVarDecl *>;

/// Whether the uses of a parameter let the address of what it points to out.
class Uses {
public:
  Uses(clang::ASTContext &ast, const Parameters &candidates)
      : ast(ast), candidates(candidates) {}

  /// Whether `named`, a use of a parameter, only reads or writes what it points
  /// to.
  [[nodiscard]] bool staysHere(const clang::DeclRefExpr &named) const {
    const clang::Expr *at = &named;
    enum class Of : std::uint8_t { Variable, Pointer, Place } of = Of::Variable;
    while (true) {
      const auto parents = ast.getParents(*at);
      if (parents.size() != 1)
        return false;
      const auto *next = parents[0].get<clang::Expr>();
      if (next == nullptr)
        // (`if (p)`, and `(void)p;` as a statement.)
        return parents[0].get<clang::ReturnStmt>() == nullptr &&
               parents[0].get<clang::VarDecl>() == nullptr &&
               parents[0].get<clang::Stmt>() != nullptr;
      if (llvm::isa<clang::UnaryExprOrTypeTraitExpr>(next))
        return true;
      if (llvm::isa<clang::ParenExpr>(next)) {
        at = next;
        continue;
      }
      if (of == Of::Pointer) {
        const std::optional<bool> decided = pointerIn(*next, *at);
        if (decided)
          return *decided;
        if (isPlaceOf(*next, *at))
          of = Of::Place;
        at = next;
        continue;
      }
      if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(next)) {
        if (cast->getCastKind() == clang::CK_LValueToRValue) {
          if (of == Of::Place)
            return true;
          of = Of::Pointer;
        } else if (cast->getCastKind() == clang::CK_ArrayToPointerDecay) {
          of = Of::Pointer;
        } else if (cast->getCastKind() != clang::CK_NoOp) {
          return cast->getCastKind() == clang::CK_ToVoid;
        }
        at = next;
        continue;
      }
      if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(next))
        // (Stored into: what is stored is a use of its own.)
        return op->isAssignmentOp() && op->getLHS() == at &&
               (of == Of::Place || op->getOpcode() == clang::BO_Assign);
      if (of == Of::Variable)
        return false;
      if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(next)) {
        if (op->isIncrementDecrementOp())
          return true;
        if (op->getOpcode() != clang::UO_AddrOf)
          return false;
        of = Of::Pointer;
      } else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(next);
                 member == nullptr || member->isArrow()) {
        return false;
      }
      at = next;
    }
  }

private:
  /// Whether `next` names what the pointer `at` leads to.
  static bool isPlaceOf(const clang::Expr &next, const clang::Expr &at) {
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(&next))
      return subscript->getBase() == &at;
    const auto *op = llvm::dyn_cast<clang::UnaryOperator>(&next);
    return llvm::isa<clang::MemberExpr>(next) ||
           (op != nullptr && op->getOpcode() == clang::UO_Deref);
  }

  /// Whether the pointer `at` stays here, used by `next`; none if `next` is
  /// what it leads to, or the pointer still.
  [[nodiscard]] std::optional<bool> pointerIn(const clang::Expr &next,
                                              const clang::Expr &at) const {
    if (isPlaceOf(next, at))
      return std::nullopt;
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&next)) {
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (call->getArg(i) == &at)
          return givesNone(*call, i);
      return false;
    }
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(&next)) {
      if (cast->getType()->isPointerType())
        return std::nullopt;
      return cast->getCastKind() == clang::CK_ToVoid ||
             cast->getCastKind() == clang::CK_PointerToBoolean;
    }
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(&next)) {
      if (op->isAdditiveOp())
        return op->getType()->isPointerType() ? std::nullopt
                                              : std::optional(true);
      return op->isComparisonOp() || op->isLogicalOp() ||
             (op->getOpcode() == clang::BO_Comma && op->getLHS() == &at);
    }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(&next))
      return op->getOpcode() == clang::UO_LNot;
    const auto *conditional = llvm::dyn_cast<clang::ConditionalOperator>(&next);
    return conditional != nullptr && conditional->getCond() == &at;
  }

  /// Whether `call` neither keeps its argument `index` nor returns a pointer
  /// into what it points to.
  [[nodiscard]] bool givesNone(const clang::CallExpr &call,
                               unsigned index) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr)
      return false;
    if (const clang::FunctionDecl *defined = callee->getDefinition())
      return index < defined->getNumParams() &&
             candidates.contains(defined->getParamDecl(index));
    if (resultPointsInto(call, index) || keptAt(call, index, ast) ||
        storedInto(call, index) != nullptr)
      return false;
    if (const auto row = libraryRowOf(*callee, call.getNumArgs())) {
      const int at = row->rowArgument(index);
      const core::LibraryParam *parameter =
          at < 0 ? nullptr : row->entry->param(static_cast<unsigned>(at));
      return parameter == nullptr || !parameter->kept;
    }
    return !ast.getSourceManager().isInSystemHeader(callee->getLocation()) &&
           index < callee->getNumParams() &&
           !escapesAnywhere(callee->getParamDecl(index)->getType(), ast) &&
           !hasAnnotation(
               annotationsOf(callee->getParamDecl(index)->getType(), ast),
               OwnedAnnotation);
  }

  clang::ASTContext &ast;
  const Parameters &candidates;
};

} // namespace

/// Whether `expression` names `parameter`, or a local, which may be a pointer
/// to a part of it.
static bool mayName(const clang::Expr &expression,
                    const clang::ParmVarDecl &parameter) {
  bool names = false;
  forEachStatement(&expression, [&](const clang::Stmt *each) {
    const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(each);
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    names = names || variable == &parameter ||
            (variable != nullptr && variable->isLocalVarDecl());
  });
  return names;
}

/// Whether `cast` makes a pointer to characters of one to something else.
static bool seesBytes(const clang::CastExpr &cast) {
  if (cast.getCastKind() != clang::CK_BitCast ||
      !cast.getType()->isPointerType() ||
      !cast.getSubExpr()->getType()->isPointerType())
    return false;
  const clang::QualType from = cast.getSubExpr()->getType()->getPointeeType();
  return cast.getType()->getPointeeType()->isAnyCharacterType() &&
         !from->isAnyCharacterType();
}

void findOnlyHeld(clang::ASTContext &ast, SafeUnit &unit) {
  Parameters &found = unit.onlyHeld;
  llvm::SmallVector<const clang::FunctionDecl *, 32> functions;
  for (const clang::Decl *each : ast.getTranslationUnitDecl()->decls()) {
    const auto *function = llvm::dyn_cast<clang::FunctionDecl>(each);
    if (function == nullptr || !function->doesThisDeclarationHaveABody() ||
        ast.getSourceManager().isInSystemHeader(function->getLocation()))
      continue;
    functions.push_back(function);
    for (const clang::ParmVarDecl *parameter : function->parameters())
      if (parameter->getType()->isPointerType() &&
          !parameter->getType()->isFunctionPointerType() &&
          !holdsOwner(parameter->getType()->getPointeeType(), ast))
        found.insert(parameter);
  }
  // The uses of each, and then those that a call lets out, until none is left.
  llvm::DenseMap<const clang::FunctionDecl *,
                 llvm::SmallVector<const clang::DeclRefExpr *, 16>>
      uses;
  for (const clang::FunctionDecl *function : functions)
    forEachStatement(function->getBody(), [&](const clang::Stmt *statement) {
      const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(statement);
      const auto *parameter =
          named == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
      if (parameter != nullptr && found.contains(parameter))
        uses[function].push_back(named);
    });
  for (bool changed = true; changed;) {
    changed = false;
    const Uses here(ast, found);
    for (const clang::FunctionDecl *function : functions)
      for (const clang::DeclRefExpr *named : uses[function]) {
        const auto *parameter =
            llvm::cast<clang::ParmVarDecl>(named->getDecl());
        if (found.contains(parameter) && !here.staysHere(*named)) {
          found.erase(parameter);
          changed = true;
        }
      }
  }
  for (const clang::FunctionDecl *function : functions)
    forEachStatement(function->getBody(), [&](const clang::Stmt *statement) {
      const auto *cast = llvm::dyn_cast_or_null<clang::CastExpr>(statement);
      if (cast == nullptr || !seesBytes(*cast))
        return;
      for (const clang::ParmVarDecl *parameter : function->parameters())
        if (!found.contains(parameter) &&
            parameter->getType()->isPointerType() &&
            mayName(*cast->getSubExpr(), *parameter))
          unit.seenAsBytes.try_emplace(parameter, cast);
    });
}

} // namespace weavec::frontend
