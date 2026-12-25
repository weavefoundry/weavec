//===- SafeElements.cpp - Local arrays of owners ----------------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0043 amendment 97: a local `T **a` or `T *a[N]` whose elements the
// function releases is an array of owners, as if it were declared
// `T *WEAVEC_OWNED *a`. The variable and the expressions that name its
// elements get that type before the rules, and the marks for the code
// generator, read them. A release of an element was an error before
// (`owner-source`), so no function that was accepted changes.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/RecursiveASTVisitor.h"

#include "llvm/ADT/EquivalenceClasses.h"
#include "llvm/ADT/STLExtras.h"

#include <map>
#include <set>
#include <vector>

namespace weavec::frontend {

/// The local array or pointer to pointers that `expression` names.
static clang::VarDecl *arrayIn(const clang::Expr *expression) {
  const auto *reference =
      llvm::dyn_cast<clang::DeclRefExpr>(expression->IgnoreParenCasts());
  // NOLINTBEGIN(cppcoreguidelines-pro-type-const-cast)
  auto *variable =
      reference == nullptr
          ? nullptr
          : const_cast<clang::VarDecl *>(
                llvm::dyn_cast<clang::VarDecl>(reference->getDecl()));
  // NOLINTEND(cppcoreguidelines-pro-type-const-cast)
  return variable != nullptr && variable->hasLocalStorage() &&
                 !llvm::isa<clang::ParmVarDecl>(variable)
             ? variable
             : nullptr;
}

/// The type of the elements of `variable`, if they are pointers to what the
/// function may change; null otherwise.
static clang::QualType elementsOf(const clang::VarDecl &variable,
                                  const clang::ASTContext &ast) {
  const clang::QualType type = variable.getType();
  clang::QualType element;
  if (const auto *array = ast.getAsConstantArrayType(type))
    element = array->getElementType();
  else if (type->isPointerType())
    element = type->getPointeeType();
  if (element.isNull() || !element->isPointerType() ||
      element->getPointeeType().isConstQualified() ||
      element->getPointeeType()->isFunctionType())
    return {};
  return element;
}

/// The local array that `value` is an element of (`a[i]`, `*a`, `*--p`).
static clang::VarDecl *elementRead(const clang::Expr *value) {
  value = value->IgnoreParenCasts();
  if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(value))
    return arrayIn(subscript->getBase());
  const auto *star = llvm::dyn_cast<clang::UnaryOperator>(value);
  if (star == nullptr || star->getOpcode() != clang::UO_Deref)
    return nullptr;
  const clang::Expr *at = star->getSubExpr()->IgnoreParenCasts();
  if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(at);
      step != nullptr && step->isIncrementDecrementOp())
    return arrayIn(step->getSubExpr());
  if (const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(at);
      sum != nullptr && sum->isAdditiveOp())
    return arrayIn(sum->getLHS());
  return arrayIn(at);
}

/// Whether `call` takes the block of its argument `index`.
static bool takes(const clang::CallExpr &call, unsigned index,
                  const clang::ASTContext &ast) {
  if (const core::LibraryMatch row = rowOf(call); row.entry != nullptr) {
    const int at = row.rowArgument(index);
    const core::LibraryParam *param =
        at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
    return param != nullptr &&
           param->effect == core::LibraryParam::Effect::Release;
  }
  const clang::FunctionDecl *callee = call.getDirectCallee();
  return callee != nullptr && index < callee->getNumParams() &&
         hasAnnotation(
             annotationsOf(callee->getParamDecl(index)->getType(), ast),
             OwnedAnnotation);
}

namespace {

/// What a function does with its local arrays of pointers.
class Elements final : public clang::RecursiveASTVisitor<Elements> {
public:
  explicit Elements(const clang::ASTContext &ast) : ast(ast) {}

  /// The arrays whose elements are released, and those they are copied to or
  /// from (`grown = realloc(a, …); a = grown;`).
  [[nodiscard]] std::set<clang::VarDecl *> owners() {
    for (const auto &[local, array] : read)
      if (released.contains(local) && values[local] == 1)
        freed.insert(array);
    std::set<clang::VarDecl *> found;
    for (clang::VarDecl *array : freed)
      if (llvm::any_of(same.members(array), [&](clang::VarDecl *each) {
            return refers.contains(each);
          }))
        for (clang::VarDecl *each : same.members(array))
          refers.insert(each);
    std::erase_if(freed,
                  [&](clang::VarDecl *each) { return refers.contains(each); });
    for (clang::VarDecl *array : freed)
      for (clang::VarDecl *each : same.members(array))
        if (!elementsOf(*each, ast).isNull())
          found.insert(each);
    return found;
  }

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  bool TraverseCallExpr(clang::CallExpr *call) {
    return asksObjectSize(*call) ||
           clang::RecursiveASTVisitor<Elements>::TraverseCallExpr(call);
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      if (!takes(*call, i, ast))
        continue;
      if (clang::VarDecl *array = elementRead(call->getArg(i))) {
        same.insert(array);
        freed.insert(array);
      } else if (const clang::VarDecl *local = arrayIn(call->getArg(i))) {
        released.insert(local);
      }
    }
    return true;
  }
  bool VisitVarDecl(clang::VarDecl *variable) {
    if (variable->hasInit())
      given(variable, variable->getInit());
    return true;
  }
  bool VisitBinaryOperator(clang::BinaryOperator *assign) {
    if (assign->getOpcode() == clang::BO_Assign)
      if (clang::VarDecl *variable = arrayIn(assign->getLHS()))
        given(variable, assign->getRHS());
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)

private:
  void given(clang::VarDecl *variable, const clang::Expr *value) {
    ++values[variable];
    if (clang::VarDecl *array = elementRead(value)) {
      same.insert(array);
      read.emplace_back(variable, array);
      return;
    }
    // (`a = grown`, `grown = realloc(a, n)`.)
    const clang::Expr *from = value->IgnoreParenCasts();
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(from))
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (takes(*call, i, ast))
          from = call->getArg(i);
    if (clang::VarDecl *other = arrayIn(from))
      same.unionSets(variable, other);
    if (pointsToReferences(*from))
      refers.insert(variable);
  }

  /// Whether `value` points into what a declaration says holds references: a
  /// member (`&t->buckets[i]`), or what a function returns a pointer into.
  [[nodiscard]] bool pointsToReferences(const clang::Expr &value) const {
    clang::QualType element;
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&value)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      if (callee == nullptr || rowOf(*call).entry != nullptr ||
          !callee->getReturnType()->isPointerType())
        return false;
      element = callee->getReturnType()->getPointeeType();
    } else if (const auto *address =
                   llvm::dyn_cast<clang::UnaryOperator>(&value);
               address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
      const clang::Expr *at = address->getSubExpr()->IgnoreParens();
      if (!llvm::isa<clang::MemberExpr>(at) &&
          !(llvm::isa<clang::ArraySubscriptExpr>(at) &&
            elementRead(at) == nullptr))
        return false;
      element = at->getType();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at))
        element = member->getMemberDecl()->getType();
    }
    return !element.isNull() && element->isPointerType() &&
           !hasAnnotation(annotationsOf(element, ast), OwnedAnnotation);
  }

  const clang::ASTContext &ast;
  llvm::EquivalenceClasses<clang::VarDecl *> same;
  std::set<clang::VarDecl *> freed;
  /// Those that point into what is declared to hold references.
  std::set<clang::VarDecl *> refers;
  std::set<const clang::VarDecl *> released;
  std::map<const clang::VarDecl *, unsigned> values;
  std::vector<std::pair<const clang::VarDecl *, clang::VarDecl *>> read;
};

/// The expressions that name some variables, given their new types.
class Retyped final : public clang::RecursiveASTVisitor<Retyped> {
public:
  Retyped(clang::ASTContext &ast, const std::set<clang::VarDecl *> &variables,
          const clang::ParentMap &parents)
      : ast(ast), variables(variables), parents(parents) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  bool VisitDeclRefExpr(clang::DeclRefExpr *reference) {
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto *variable = const_cast<clang::VarDecl *>(
        llvm::dyn_cast<clang::VarDecl>(reference->getDecl()));
    if (variable == nullptr || !variables.contains(variable))
      return true;
    reference->setType(variable->getType().getNonReferenceType());
    for (clang::Expr *at = reference; at != nullptr;) {
      auto *above = llvm::dyn_cast_or_null<clang::Expr>(parents.getParent(at));
      const clang::QualType type =
          above == nullptr ? clang::QualType() : typeAbove(*above, *at);
      if (type.isNull() ||
          !clang::ASTContext::hasSameType(type, above->getType()))
        break;
      above->setType(type);
      at = above;
    }
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)

private:
  /// The type of `above`, of whose operands `at` has a new type.
  [[nodiscard]] clang::QualType typeAbove(const clang::Expr &above,
                                          const clang::Expr &at) const {
    const clang::QualType type = at.getType();
    if (llvm::isa<clang::ParenExpr>(above))
      return type;
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(&above)) {
      if (cast->getCastKind() == clang::CK_LValueToRValue)
        return type.getUnqualifiedType();
      if (cast->getCastKind() == clang::CK_ArrayToPointerDecay)
        return ast.getArrayDecayedType(type);
      return {};
    }
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(&above))
      return subscript->getBase() == &at && type->isPointerType()
                 ? type->getPointeeType()
                 : clang::QualType();
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(&above)) {
      if (unary->getOpcode() == clang::UO_Deref && type->isPointerType())
        return type->getPointeeType();
      if (unary->getOpcode() == clang::UO_AddrOf)
        return ast.getPointerType(type);
      return unary->isIncrementDecrementOp() ? type : clang::QualType();
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(&above)) {
      if (binary->isAdditiveOp() || binary->isCompoundAssignmentOp())
        return type;
      if (binary->getOpcode() == clang::BO_Assign && binary->getLHS() == &at)
        return type.getUnqualifiedType();
    }
    return {};
  }

  clang::ASTContext &ast;
  const std::set<clang::VarDecl *> &variables;
  const clang::ParentMap &parents;
};

} // namespace

void findElementOwners(const clang::FunctionDecl &function) {
  clang::Stmt *body = function.getBody();
  if (body == nullptr)
    return;
  clang::ASTContext &ast = function.getASTContext();
  Elements elements(ast);
  elements.TraverseStmt(body);
  std::set<clang::VarDecl *> found;
  for (clang::VarDecl *variable : elements.owners()) {
    const clang::QualType element = elementsOf(*variable, ast);
    if (hasAnnotation(annotationsOf(element, ast), OwnedAnnotation) ||
        hasAnnotation(annotationsOf(element, ast), BorrowedAnnotation))
      continue;
    const auto *owned = clang::AnnotateTypeAttr::CreateImplicit(
        ast, OwnedAnnotation, nullptr, 0);
    const clang::QualType type = ast.getAttributedType(owned, element, element);
    const clang::QualType before = variable->getType();
    if (const auto *array = ast.getAsConstantArrayType(before))
      variable->setType(ast.getConstantArrayType(
          type, array->getSize(), array->getSizeExpr(),
          array->getSizeModifier(), array->getIndexTypeCVRQualifiers()));
    else
      variable->setType(ast.getQualifiedType(ast.getPointerType(type),
                                             before.getLocalQualifiers()));
    found.insert(variable);
  }
  if (found.empty())
    return;
  const clang::ParentMap parents(body);
  Retyped(ast, found, parents).TraverseStmt(body);
}

} // namespace weavec::frontend
