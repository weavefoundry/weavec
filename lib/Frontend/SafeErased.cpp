//===- SafeErased.cpp - Blocks that threads take as void * ------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0067 amendment 30. A pool of threads that any program can use takes its
// jobs as `void *WEAVEC_OWNED`: the file of the pool shows that a thread takes
// them, and only the file that gives one knows its type. Each file records its
// part, and the link puts them together: where a block of a type that is not
// safe to send becomes a `void *`, which parameters, members and results such a
// pointer goes through, and which members a thread takes them from.
//
//===----------------------------------------------------------------------===//

#include "CodeVisitor.h"
#include "SafeCheckImpl.h"
#include "SafeThreads.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringExtras.h"

#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace weavec::frontend {

namespace {

/// What one function does with the blocks that it has as `void *`.
class ErasedBlocks : public CodeVisitor<ErasedBlocks> {
public:
  ErasedBlocks(const clang::ASTContext &ast, ThreadKinds &kinds, SafeUnit &unit,
               const clang::FunctionDecl &function,
               std::set<std::pair<std::string, std::string>> &seen)
      : ast(ast), kinds(kinds), unit(unit), function(function), seen(seen) {}

  void run() {
    for (const clang::ParmVarDecl *parameter : function.parameters())
      if (isOwner(parameter->getType()))
        moves(ofParameter(function, parameter->getFunctionScopeIndex()),
              ofVariable(*parameter));
    TraverseStmt(function.getBody());
  }

  // NOLINTNEXTLINE(readability-identifier-naming)
  bool VisitVarDecl(const clang::VarDecl *variable) {
    if (variable->hasInit() && isErased(variable->getType()))
      goes(*variable->getInit(), ofVariable(*variable));
    return true;
  }
  // NOLINTNEXTLINE(readability-identifier-naming)
  bool VisitBinaryOperator(const clang::BinaryOperator *assignment) {
    if (assignment->getOpcode() == clang::BO_Assign &&
        isErased(assignment->getType()))
      goes(*assignment->getRHS(), placeOf(*assignment->getLHS()));
    return true;
  }
  // NOLINTNEXTLINE(readability-identifier-naming)
  bool VisitInitListExpr(const clang::InitListExpr *list) {
    if (const clang::InitListExpr *semantic = list->getSemanticForm())
      list = semantic;
    const clang::RecordDecl *record = list->getType()->getAsRecordDecl();
    if (record == nullptr || record->isUnion())
      return true;
    unsigned index = 0;
    for (const clang::FieldDecl *field : record->fields()) {
      if (field->isUnnamedBitField())
        continue;
      if (index >= list->getNumInits())
        break;
      if (isOwner(field->getType()))
        goes(*list->getInit(index), ofMember(*field));
      ++index;
    }
    return true;
  }
  // NOLINTNEXTLINE(readability-identifier-naming)
  bool VisitReturnStmt(const clang::ReturnStmt *statement) {
    if (statement->getRetValue() != nullptr &&
        isOwner(function.getReturnType()))
      goes(*statement->getRetValue(), ofResult(function));
    return true;
  }
  // NOLINTNEXTLINE(readability-identifier-naming)
  bool VisitCallExpr(const clang::CallExpr *call) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (callee == nullptr || rowOf(*call).entry != nullptr ||
        ast.getSourceManager().isInSystemHeader(callee->getLocation()))
      return true;
    for (const clang::ParmVarDecl *parameter : callee->parameters())
      if (const unsigned index = parameter->getFunctionScopeIndex();
          index < call->getNumArgs() && isOwner(parameter->getType()))
        goes(*call->getArg(index), ofParameter(*callee, index));
    return true;
  }

private:
  const clang::ASTContext &ast;
  ThreadKinds &kinds;
  SafeUnit &unit;
  const clang::FunctionDecl &function;
  std::set<std::pair<std::string, std::string>> &seen;

  static bool isErased(clang::QualType type) {
    return type->isPointerType() && type->getPointeeType()->isVoidType();
  }
  bool isOwner(clang::QualType type) const { return ownsErased(type, ast); }

  std::string ofFunction(const clang::FunctionDecl &named) const {
    return named.isExternallyVisible()
               ? named.getName().str()
               : named.getName().str() + "@" +
                     placeIn(ast, ast.getSourceManager().getLocForStartOfFile(
                                      ast.getSourceManager().getMainFileID()));
  }
  std::string ofParameter(const clang::FunctionDecl &named,
                          unsigned index) const {
    return ofFunction(named) + "#" + std::to_string(index);
  }
  std::string ofResult(const clang::FunctionDecl &named) const {
    return ofFunction(named) + "#";
  }
  std::string ofVariable(const clang::VarDecl &variable) const {
    if (variable.hasGlobalStorage() && variable.isExternallyVisible())
      return "=" + variable.getName().str();
    return "=" + placeIn(ast, variable.getCanonicalDecl()->getLocation());
  }
  std::string ofMember(const clang::FieldDecl &field) const {
    return erasedMember(field, ast);
  }
  /// Where an assignment to `place` puts a pointer; empty where no name says.
  std::string placeOf(const clang::Expr &place) const {
    const clang::Expr *named = place.IgnoreParenImpCasts();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(named))
      if (const auto *field =
              llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl()))
        return ofMember(*field);
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(named))
      return placeOf(*element->getBase());
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(named))
      if (const auto *variable =
              llvm::dyn_cast<clang::VarDecl>(reference->getDecl()))
        return ofVariable(*variable);
    return {};
  }

  void moves(const std::string &from, const std::string &to) {
    if (from.empty() || to.empty() || from == to ||
        !seen.emplace(from, to).second)
      return;
    unit.erasedMoves.push_back(
        {.subject = to, .key = from, .place = {}, .message = {}});
  }

  /// `value`, a pointer, goes to `to`, which is a `void *`.
  void goes(const clang::Expr &value, const std::string &to) {
    if (to.empty())
      return;
    const clang::Expr *given = unmarked(&value)->IgnoreParens();
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(given)) {
      goes(*cast->getSubExpr(), to);
      return;
    }
    if (const auto *choice =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(given)) {
      goes(*choice->getTrueExpr(), to);
      goes(*choice->getFalseExpr(), to);
      return;
    }
    if (!isErased(given->getType())) {
      gives(*given, to);
      return;
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(given)) {
      if (const clang::FunctionDecl *callee = call->getDirectCallee();
          callee != nullptr && rowOf(*call).entry == nullptr)
        moves(ofResult(*callee), to);
      return;
    }
    moves(placeOf(*given), to);
  }

  /// A block becomes a `void *` here, which goes to `to`.
  void gives(const clang::Expr &given, const std::string &to) {
    if (!given.getType()->isPointerType())
      return;
    const clang::QualType type = given.getType()->getPointeeType();
    if (kinds.shareable(type))
      return;
    // (What its threads may only read counts where a thread takes it.)
    std::map<std::string, clang::SourceLocation> others =
        std::exchange(kinds.read, {});
    const std::optional<ThreadKinds::Stays> stays = kinds.stays(type);
    std::swap(others, kinds.read);
    if (!stays && !others.empty() &&
        seen.emplace(to, type.getCanonicalType().getAsString()).second)
      unit.threadReads.push_back(
          {.subject = llvm::join(llvm::make_first_range(others), "\t"),
           .key = to,
           .place = placeIn(ast, given.getExprLoc()),
           .message = {}});
    if (!stays || stays->field == nullptr ||
        !seen.emplace(to, type.getCanonicalType().getAsString()).second)
      return;
    const clang::QualType points =
        stays->type->isPointerType()
            ? ast.getPointerType(stays->type->getPointeeType())
            : stays->type;
    const bool numbers = stays->type->isPointerType() &&
                         stays->type->getPointeeType()->isArithmeticType();
    unit.erasedGiven.push_back(
        {.subject = placeIn(ast, stays->field->getLocation()) + "\n" +
                    (numbers ? "give it a buffer of its own ('WEAVEC_OWNED'), "
                               "which this thread copies when it has the block "
                               "back, or make it a pointer to 'const'"
                             : "own what it points to ('WEAVEC_OWNED'), give "
                               "its struct a lock, or make it a pointer to "
                               "'const'"),
         .key = to,
         .place = placeIn(ast, given.getExprLoc()),
         .message = "a thread cannot have '" + stays->field->getName().str() +
                    "' in a '" + shownType(type, ast) +
                    "' that another may take: this thread may go on using what "
                    "that '" +
                    shownType(points, ast) + "' points to"});
  }
};

} // namespace

bool ownsErased(clang::QualType type, const clang::ASTContext &ast) {
  return type->isPointerType() && type->getPointeeType()->isVoidType() &&
         hasAnnotation(annotationsOf(type, ast), OwnedAnnotation);
}

std::string recordKey(const clang::RecordDecl &record,
                      const clang::ASTContext &ast) {
  std::string name = record.getName().str();
  if (const clang::TypedefNameDecl *alias = record.getTypedefNameForAnonDecl())
    name = alias->getName().str();
  // (Two files may each have a `struct task` of their own.)
  if (name.empty() ||
      inSourceFile(ast.getSourceManager(), record.getLocation()))
    name += "@" + placeIn(ast, record.getLocation());
  return name;
}

bool pointsToNumbers(clang::QualType type, const clang::ASTContext &ast) {
  type = ast.getBaseElementType(type);
  if (!type->isPointerType() || type->isFunctionPointerType())
    return false;
  while (type->isPointerType()) {
    type = type->getPointeeType();
    if (type.isConstQualified())
      return false;
  }
  return type->isArithmeticType() || type->isVoidType();
}

std::string numbersKey(const clang::FieldDecl &field,
                       const clang::ASTContext &ast) {
  return field.getName().str() + "' of '" + recordKey(*field.getParent(), ast);
}

std::string erasedMember(const clang::FieldDecl &field,
                         const clang::ASTContext &ast) {
  return recordKey(*field.getParent(), ast) + "." + field.getName().str();
}

/// The members of `type`, and of what it owns, that own a `void *`.
static void findErased(clang::QualType type, const clang::ASTContext &ast,
                       llvm::SmallPtrSetImpl<const clang::RecordDecl *> &seen,
                       std::vector<const clang::FieldDecl *> &found) {
  while (const clang::ArrayType *array = ast.getAsArrayType(type))
    type = array->getElementType();
  while (type->isPointerType())
    type = type->getPointeeType();
  const clang::RecordDecl *record = type->getAsRecordDecl();
  record = record == nullptr ? nullptr : record->getDefinition();
  if (record == nullptr || !seen.insert(record).second ||
      ast.getSourceManager().isInSystemHeader(record->getLocation()))
    return;
  for (const clang::FieldDecl *field : record->fields())
    if (ownsErased(field->getType(), ast))
      found.push_back(field);
    else
      findErased(field->getType(), ast, seen, found);
}

void recordErased(const clang::ASTContext &ast, ThreadKinds &kinds,
                  const ThreadFacts &facts,
                  llvm::ArrayRef<const clang::FunctionDecl *> safe,
                  SafeUnit &unit) {
  for (const auto &[type, at] : kinds.read)
    unit.threadReads.push_back(
        {.subject = type, .key = {}, .place = placeIn(ast, at), .message = {}});
  std::set<std::pair<std::string, std::string>> seen;
  for (const clang::FunctionDecl *function : safe)
    if (function->hasBody())
      ErasedBlocks(ast, kinds, unit, *function, seen).run();
  const auto takes = [&](clang::QualType type, const std::string &why) {
    llvm::SmallPtrSet<const clang::RecordDecl *, 16> visited;
    std::vector<const clang::FieldDecl *> members;
    findErased(type, ast, visited, members);
    for (const clang::FieldDecl *member : members)
      unit.erasedTaken.push_back({.subject = {},
                                  .key = erasedMember(*member, ast),
                                  .place = placeIn(ast, member->getLocation()),
                                  .message = "a thread takes it from '" +
                                             member->getName().str() + "' " +
                                             why});
  };
  for (const clang::RecordDecl *record : facts.checked)
    if (const clang::FieldDecl *lock = kinds.lockOf(*record))
      takes(ast.getCanonicalTagType(record),
            "in what '" + lock->getName().str() + "' of '" +
                shownType(ast.getCanonicalTagType(record), ast) + "' guards");
  for (const clang::RecordDecl *record : facts.sent)
    takes(ast.getCanonicalTagType(record), "in what it is given");
  for (const auto &[variable, global] : facts.globals) {
    if (global.how != GlobalFacts::How::Locked)
      continue;
    const std::string why =
        "which '" + global.lock->getName().str() + "' guards";
    if (ownsErased(ast.getBaseElementType(variable->getType()), ast))
      unit.erasedTaken.push_back(
          {.subject = {},
           .key = "=" +
                  (variable->isExternallyVisible()
                       ? variable->getName().str()
                       : placeIn(ast,
                                 variable->getCanonicalDecl()->getLocation())),
           .place = placeIn(ast, variable->getLocation()),
           .message = "a thread takes it from '" + variable->getName().str() +
                      "', " + why});
    else
      takes(variable->getType(), why);
  }
}

} // namespace weavec::frontend
