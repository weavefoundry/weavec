//===- SafeSteps.cpp - Members that walk an array -------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0056 amendment 75: which pointer members are where an array ends, or walk
// to it, by what the code beside the struct does with them.
//
//===----------------------------------------------------------------------===//

#include "CodeVisitor.h"
#include "SafeCheckImpl.h"

#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"

#include <utility>
#include <vector>

namespace weavec::frontend {

const clang::FieldDecl *writtenField(const clang::FieldDecl *field) {
  const auto *record = llvm::dyn_cast<clang::CXXRecordDecl>(field->getParent());
  const clang::CXXRecordDecl *pattern =
      record != nullptr ? record->getTemplateInstantiationPattern() : nullptr;
  if (pattern != nullptr)
    pattern = pattern->getDefinition();
  if (pattern == nullptr)
    return field;
  const unsigned index = field->getFieldIndex();
  for (const clang::FieldDecl *each : pattern->fields())
    if (each->getFieldIndex() == index)
      return each;
  return field;
}

/// Whether `type` is a pointer to a struct, or to what a template's parameter
/// may make one.
static bool pointsToStruct(clang::QualType type) {
  if (!type->isPointerType())
    return false;
  const clang::QualType pointee = type->getPointeeType();
  return pointee->isRecordType() || pointee->isDependentType();
}

namespace {

/// What the functions of one file do with the members of the structs that the
/// same file defines: every file that has the struct has read them.
class Steps final : public CodeVisitor<Steps> {
public:
  explicit Steps(const clang::ASTContext &ast) : ast(ast) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  bool TraverseDecl(clang::Decl *declaration) {
    if (declaration == nullptr ||
        (llvm::isa<clang::NamedDecl>(declaration) &&
         ast.getSourceManager().isInSystemHeader(declaration->getLocation())))
      return true;
    return RecursiveASTVisitor::TraverseDecl(declaration);
  }
  bool VisitUnaryOperator(clang::UnaryOperator *unary) {
    if (unary->isIncrementDecrementOp())
      steps(*unary->getSubExpr());
    return true;
  }
  bool VisitCompoundAssignOperator(clang::CompoundAssignOperator *assignment) {
    if (assignment->getOpcode() == clang::BO_AddAssign ||
        assignment->getOpcode() == clang::BO_SubAssign)
      steps(*assignment->getLHS());
    return true;
  }
  bool VisitBinaryOperator(clang::BinaryOperator *binary) {
    if (binary->getOpcode() == clang::BO_Assign)
      given(memberOf(*binary->getLHS()), *binary->getRHS());
    else if (binary->isComparisonOp() || binary->getOpcode() == clang::BO_Sub)
      compared(*binary->getLHS(), *binary->getRHS());
    return true;
  }
  bool VisitInitListExpr(clang::InitListExpr *list) {
    const clang::InitListExpr *made =
        list->isSemanticForm() ? list : list->getSemanticForm();
    const clang::RecordDecl *record =
        made != nullptr ? made->getType()->getAsRecordDecl() : nullptr;
    if (record == nullptr || record->isUnion())
      return true;
    const auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(record);
    unsigned index = cxx != nullptr ? cxx->getNumBases() : 0;
    for (const clang::FieldDecl *field : record->fields()) {
      if (field->isUnnamedBitField())
        continue;
      if (index >= made->getNumInits())
        break;
      given(field, *made->getInit(index++));
    }
    return true;
  }
  bool VisitCXXConstructorDecl(clang::CXXConstructorDecl *constructor) {
    for (const clang::CXXCtorInitializer *each : constructor->inits())
      if (each->getMember() != nullptr && each->getInit() != nullptr)
        given(each->getMember(), *each->getInit());
    return true;
  }
  bool VisitFieldDecl(clang::FieldDecl *field) {
    if (field->hasInClassInitializer() &&
        field->getInClassInitializer() != nullptr)
      given(field, *field->getInClassInitializer());
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)

  /// The members that are positions, those that others are compared with
  /// included.
  llvm::DenseSet<const clang::FieldDecl *> positions() {
    for (const auto &[field, variable] : fromLocals)
      if (locals.contains(variable))
        found.insert(field);
    for (bool grown = true; grown;) {
      grown = false;
      for (const auto &[one, other] : pairs) {
        if (found.contains(one) && found.insert(other).second)
          grown = true;
        if (found.contains(other) && found.insert(one).second)
          grown = true;
      }
    }
    return std::move(found);
  }

private:
  const clang::ASTContext &ast;
  llvm::DenseSet<const clang::FieldDecl *> found;
  /// The locals and the parameters that are stepped.
  llvm::DenseSet<const clang::VarDecl *> locals;
  std::vector<std::pair<const clang::FieldDecl *, const clang::VarDecl *>>
      fromLocals;
  std::vector<std::pair<const clang::FieldDecl *, const clang::FieldDecl *>>
      pairs;

  /// `field`, as its struct was written, if `at` is code of the same file and
  /// it is a pointer to one struct for all that its declaration says.
  [[nodiscard]] const clang::FieldDecl *beside(const clang::FieldDecl *field,
                                               clang::SourceLocation at) const {
    if (field == nullptr || !pointsToStruct(field->getType()))
      return nullptr;
    const clang::SourceManager &sources = ast.getSourceManager();
    const clang::FieldDecl &written = *writtenField(field);
    if (llvm::any_of(annotationsOf(written.getType(), ast),
                     [](const TypeAnnotation &each) {
                       return each.name != BorrowedAnnotation &&
                              each.name != EscapesAnnotation &&
                              each.name != EndedByAnnotation;
                     }))
      return nullptr;
    return sources.getFileID(sources.getExpansionLoc(at)) ==
                   sources.getFileID(
                       sources.getExpansionLoc(written.getLocation()))
               ? &written
               : nullptr;
  }
  [[nodiscard]] const clang::FieldDecl *
  memberOf(const clang::Expr &expression) const {
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(expression.IgnoreParenImpCasts());
    return member != nullptr ? beside(llvm::dyn_cast<clang::FieldDecl>(
                                          member->getMemberDecl()),
                                      expression.getExprLoc())
                             : nullptr;
  }
  [[nodiscard]] static const clang::VarDecl *
  localOf(const clang::Expr &expression) {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(expression.IgnoreParenImpCasts());
    const auto *variable =
        named != nullptr ? llvm::dyn_cast<clang::VarDecl>(named->getDecl())
                         : nullptr;
    return variable != nullptr && variable->hasLocalStorage() ? variable
                                                              : nullptr;
  }

  void steps(const clang::Expr &place) {
    if (const clang::FieldDecl *field = memberOf(place))
      found.insert(field);
    else if (const clang::VarDecl *variable = localOf(place))
      locals.insert(variable);
  }
  /// `field` is given `value`.
  void given(const clang::FieldDecl *field, const clang::Expr &value) {
    field = beside(field, value.getExprLoc());
    if (field == nullptr)
      return;
    const clang::Expr *inner = value.IgnoreParenImpCasts();
    // `end_(data + size)`, `end_{data + size}`.
    while (true) {
      if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(inner);
          list != nullptr && list->getNumInits() == 1)
        inner = list->getInit(0)->IgnoreParenImpCasts();
      else if (const auto *listed = llvm::dyn_cast<clang::ParenListExpr>(inner);
               listed != nullptr && listed->getNumExprs() == 1)
        inner = listed->getExpr(0)->IgnoreParenImpCasts();
      else
        break;
    }
    if (const auto *either =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(inner)) {
      given(field, *either->getTrueExpr());
      given(field, *either->getFalseExpr());
      return;
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(inner);
        binary != nullptr && binary->isAdditiveOp())
      found.insert(field);
    else if (const clang::FieldDecl *other = memberOf(*inner))
      pairs.emplace_back(field, other);
    else if (const clang::VarDecl *variable = localOf(*inner))
      fromLocals.emplace_back(field, variable);
  }
  /// `one != other`: a pointer is compared with the end of what it walks.
  void compared(const clang::Expr &one, const clang::Expr &other) {
    const clang::FieldDecl *first = memberOf(one);
    const clang::FieldDecl *second = memberOf(other);
    if (first != nullptr && second != nullptr)
      pairs.emplace_back(first, second);
    else if (first != nullptr && localOf(other) != nullptr)
      fromLocals.emplace_back(first, localOf(other));
    else if (second != nullptr && localOf(one) != nullptr)
      fromLocals.emplace_back(second, localOf(one));
  }
};

} // namespace

bool isPositionMember(const clang::FieldDecl &field, const SafeUnit &unit,
                      const clang::ASTContext &ast) {
  if (unit.steppedMembers.contains(writtenField(&field)) ||
      hasAnnotation(annotationsOf(field.getType(), ast), EndedByAnnotation))
    return true;
  return llvm::any_of(field.getParent()->fields(), [&](const auto *other) {
    return llvm::any_of(
        annotationsOf(other->getType(), ast), [&](const TypeAnnotation &each) {
          return each.name == EndedByAnnotation &&
                 field.getName() == llvm::StringRef(each.argument);
        });
  });
}

void findSteppedMembers(const clang::ASTContext &ast, SafeUnit &unit) {
  Steps steps(ast);
  steps.TraverseDecl(ast.getTranslationUnitDecl());
  unit.steppedMembers = steps.positions();
}

} // namespace weavec::frontend
