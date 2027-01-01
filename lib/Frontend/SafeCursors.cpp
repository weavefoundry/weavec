//===- SafeCursors.cpp - Iterators that a program writes ------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0053, amendment 181: an object of a class that owns nothing and gives
// access (an iterator, a row of a matrix) borrows what its constructor stored a
// pointer into. Where every caller sees the constructor's body, that is read
// there, as if the parameter said WEAVEC_LIFETIMEBOUND.
//
//===----------------------------------------------------------------------===//

#include "CodeVisitor.h"
#include "SafeCheckImpl.h"
#include "SafeCxxKinds.h"

#include "clang/AST/Attr.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/Basic/OperatorKinds.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/Casting.h"

using namespace weavec;
using namespace weavec::frontend;

/// Whether `method` gives access to what its object points to, or moves it on:
/// `*it`, `it->x`, `row[i]`, `++it`, or `begin()` for a range-based `for`.
static bool givesAccess(const clang::CXXMethodDecl &method) {
  if (const clang::IdentifierInfo *name = method.getIdentifier())
    return !method.isStatic() && method.getNumParams() == 0 &&
           name->isStr("begin");
  switch (method.getOverloadedOperator()) {
  case clang::OO_Star:
    return method.getNumParams() == 0;
  case clang::OO_Arrow:
  case clang::OO_PlusPlus:
  case clang::OO_Subscript:
    return true;
  default:
    return false;
  }
}

/// Whether an object of `record` owns nothing and gives access.
static bool isCursor(const clang::CXXRecordDecl &record) {
  return !record.isLambda() && !record.isDependentContext() &&
         !isLibrary(record) && !record.isPolymorphic() &&
         record.hasTrivialDestructor() &&
         llvm::any_of(record.decls(), [](const clang::Decl *each) {
           if (const auto *made =
                   llvm::dyn_cast<clang::FunctionTemplateDecl>(each))
             each = made->getTemplatedDecl();
           const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(each);
           return method != nullptr && givesAccess(*method);
         });
}

/// Whether the pointer that `value` makes may point into what `parameter`
/// names: not a number read there, nor a pointer that is only copied.
static bool pointsInto(const clang::Stmt *value,
                       const clang::ParmVarDecl &parameter) {
  const auto *expression = llvm::dyn_cast_or_null<clang::Expr>(value);
  if (expression == nullptr ||
      (expression->isPRValue() && expression->getType()->isArithmeticType()))
    return false;
  if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(expression))
    return named->getDecl() == &parameter;
  return llvm::any_of(expression->children(), [&](const clang::Stmt *each) {
    return pointsInto(each, parameter);
  });
}

/// Whether what a parameter of `type` leads to can be borrowed from: not a
/// pointer or a view (a copy of it is of what it is of), nor an object that
/// others change through references (RFC 0068).
static bool lends(clang::QualType type) {
  if (!type->isLValueReferenceType() && !type->isPointerType())
    return false;
  const clang::QualType to = type->getPointeeType();
  const clang::CXXRecordDecl *record = to->getAsCXXRecordDecl();
  return !to->isPointerType() && !to->isFunctionType() && !to->isVoidType() &&
         !CxxKinds::pointerClass(to) && !CxxKinds::aliased(record) &&
         (record == nullptr || record->getDefinition() == nullptr ||
          !isCursor(*record->getDefinition()));
}

namespace {

class CursorFinder final : public CodeVisitor<CursorFinder> {
public:
  explicit CursorFinder(clang::ASTContext &ast) : ast(ast) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  [[nodiscard]] static bool shouldVisitTemplateInstantiations() { return true; }

  bool VisitCXXConstructorDecl(clang::CXXConstructorDecl *made) {
    if (made->isThisDeclarationADefinition() && made->isUserProvided() &&
        !made->isCopyOrMoveConstructor() && isCursor(*made->getParent()) &&
        everyCallerSees(*made) && saysNothing(*made))
      for (unsigned i = 0; i < made->getNumParams(); ++i)
        if (lends(made->getParamDecl(i)->getType()) &&
            keeps(*made, *made->getParamDecl(i)))
          for (clang::FunctionDecl *each : made->redecls())
            each->getParamDecl(i)->addAttr(
                clang::LifetimeBoundAttr::CreateImplicit(ast));
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)

private:
  /// Whether every file that calls `made` has its body.
  [[nodiscard]] bool
  everyCallerSees(const clang::CXXConstructorDecl &made) const {
    return made.isInlined() ||
           made.getTemplatedKind() != clang::FunctionDecl::TK_NonTemplate ||
           inSourceFile(ast.getSourceManager(),
                        made.getParent()->getLocation());
  }

  /// Whether no parameter says what the object does with it.
  [[nodiscard]] bool saysNothing(const clang::CXXConstructorDecl &made) const {
    return llvm::none_of(made.redecls(), [&](const clang::FunctionDecl *each) {
      return llvm::any_of(
          each->parameters(), [&](const clang::ParmVarDecl *parameter) {
            return parameter->hasAttr<clang::LifetimeBoundAttr>() ||
                   escapesAnywhere(parameter->getType(), ast);
          });
    });
  }

  /// Whether `made` stores a pointer into what `parameter` names in a member.
  [[nodiscard]] static bool keeps(const clang::CXXConstructorDecl &made,
                                  const clang::ParmVarDecl &parameter) {
    const auto pointer = [](clang::QualType type) {
      return type->isPointerType() || type->isReferenceType();
    };
    if (llvm::any_of(made.inits(), [&](const clang::CXXCtorInitializer *each) {
          return each->isMemberInitializer() &&
                 pointer(each->getMember()->getType()) &&
                 pointsInto(each->getInit(), parameter);
        }))
      return true;
    bool found = false;
    forEachStatement(made.getBody(), [&](const clang::Stmt *each) {
      const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(each);
      if (assign == nullptr || assign->getOpcode() != clang::BO_Assign ||
          !assign->getType()->isPointerType())
        return;
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(
          assign->getLHS()->IgnoreParenImpCasts());
      found = found || (member != nullptr &&
                        llvm::isa<clang::CXXThisExpr>(
                            member->getBase()->IgnoreParenImpCasts()) &&
                        pointsInto(assign->getRHS(), parameter));
    });
    return found;
  }

  clang::ASTContext &ast;
};

} // namespace

void weavec::frontend::findCursors(clang::ASTContext &ast) {
  CursorFinder finder(ast);
  for (clang::Decl *each : ast.getTranslationUnitDecl()->decls())
    if (!ast.getSourceManager().isInSystemHeader(each->getLocation()))
      finder.TraverseDecl(each);
}
