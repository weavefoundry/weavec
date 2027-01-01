//===- SafeGlobals.cpp - The globals that threads use in safe C -*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0067 §7. A global that a thread may use is safe to share, or the file
// shows why its uses never meet: threads only read it, and it is changed while
// none of them runs (the program asks); one lock of the file is held at each
// use; or one function sets it, which `pthread_once` calls before each other
// use. The flow of each function (SafeThreads.cpp) says what holds at each use;
// here is what they say together.
//
//===----------------------------------------------------------------------===//

#include "CodeVisitor.h"
#include "SafeCheckImpl.h"
#include "SafeThreads.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/ParentMapContext.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallPtrSet.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace weavec::frontend {

namespace rule {
constexpr llvm::StringLiteral ThreadShare = "thread-share";
} // namespace rule

using Does = core::LibThread::Does;
using How = GlobalFacts::How;

//===----------------------------------------------------------------------===//
// Uses
//===----------------------------------------------------------------------===//

bool sharedByAll(const clang::VarDecl &variable, ThreadKinds &kinds,
                 const clang::ASTContext &ast) {
  const clang::QualType type = ast.getBaseElementType(variable.getType());
  return !variable.hasGlobalStorage() ||
         variable.getTLSKind() != clang::VarDecl::TLS_None ||
         ast.getSourceManager().isInSystemHeader(variable.getLocation()) ||
         // (One that the program declares itself: `extern char **environ;`.)
         (variable.isExternC() && variable.getDefinition() == nullptr &&
          core::LibrarySpec::shipped().global(variable.getName())) ||
         kinds.shareable(type) ||
         (type.isConstQualified() && kinds.frozen(type));
}

namespace {
/// §5: what each pointer of the file is copied to, and which are indexed.
class IndexFinder {
public:
  explicit IndexFinder(const clang::ASTContext &ast) : ast(ast) {}

  void visit(const clang::Stmt *statement) {
    if (statement == nullptr)
      return;
    if (const auto *element =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(statement)) {
      indexes(element->getBase(), element);
    } else if (const auto *unary =
                   llvm::dyn_cast<clang::UnaryOperator>(statement)) {
      if (unary->isIncrementDecrementOp() && unary->getType()->isPointerType())
        indexes(unary->getSubExpr(), unary);
    } else if (const auto *binary =
                   llvm::dyn_cast<clang::BinaryOperator>(statement)) {
      const bool points = binary->getType()->isPointerType();
      if (points &&
          (binary->isAdditiveOp() || binary->isCompoundAssignmentOp()))
        indexes(binary->getLHS()->getType()->isPointerType() ? binary->getLHS()
                                                             : binary->getRHS(),
                binary);
      else if (points && binary->getOpcode() == clang::BO_Assign)
        copies(binary->getRHS(), named(binary->getLHS()));
    } else if (const auto *declared =
                   llvm::dyn_cast<clang::DeclStmt>(statement)) {
      for (const clang::Decl *each : declared->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
            variable != nullptr && variable->getInit() != nullptr &&
            variable->getType()->isPointerType())
          copies(variable->getInit(), variable);
    } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement)) {
      visitCall(*call);
    }
    for (const clang::Stmt *child : statement->children())
      visit(child);
  }

  /// The pointers that are indexed, or copied to one that is.
  llvm::DenseMap<const clang::ValueDecl *, const clang::Expr *> found() && {
    for (bool more = true; more;) {
      more = false;
      for (const auto &[from, to, at] : copied)
        if (indexed.contains(to) && indexed.try_emplace(from, at).second)
          more = true;
    }
    return std::move(indexed);
  }

private:
  const clang::ASTContext &ast;
  llvm::DenseMap<const clang::ValueDecl *, const clang::Expr *> indexed;
  struct Copy {
    const clang::ValueDecl *from = nullptr;
    const clang::ValueDecl *to = nullptr;
    const clang::Expr *at = nullptr;
  };
  std::vector<Copy> copied;

  /// The variable or member that the pointer is.
  static const clang::ValueDecl *named(const clang::Expr *pointer) {
    pointer = pointer->IgnoreParenCasts();
    const clang::ValueDecl *declaration = nullptr;
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(pointer))
      declaration = reference->getDecl();
    else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(pointer))
      declaration = member->getMemberDecl();
    if (declaration == nullptr || !declaration->getType()->isPointerType())
      return nullptr;
    return llvm::cast<clang::ValueDecl>(declaration->getCanonicalDecl());
  }

  void indexes(const clang::Expr *pointer, const clang::Expr *at) {
    if (const clang::ValueDecl *which = named(pointer))
      indexed.try_emplace(which, at);
  }

  void copies(const clang::Expr *value, const clang::ValueDecl *into) {
    const clang::ValueDecl *from = named(value);
    if (from != nullptr && into != nullptr)
      copied.push_back(
          {.from = from,
           .to = llvm::cast<clang::ValueDecl>(into->getCanonicalDecl()),
           .at = value});
  }

  void visitCall(const clang::CallExpr &call) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    const bool library = rowOf(call).entry != nullptr;
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      const clang::Expr *given = call.getArg(i);
      if (!given->getType()->isPointerType() || named(given) == nullptr)
        continue;
      const clang::FunctionDecl *definition =
          callee == nullptr ? nullptr : callee->getDefinition();
      if (definition != nullptr && i < definition->getNumParams())
        copies(given, definition->getParamDecl(i));
      // (A library function reads as many as it is told; one of another file
      // may.)
      if (library || definition == nullptr || i >= definition->getNumParams() ||
          llvm::any_of(annotationsOf(callee->getParamDecl(i)->getType(), ast),
                       [](const TypeAnnotation &each) {
                         return !each.argument.empty();
                       }))
        indexes(given, given);
    }
  }
};
} // namespace

llvm::DenseMap<const clang::ValueDecl *, const clang::Expr *>
findIndexed(const std::vector<const clang::FunctionDecl *> &functions,
            const clang::ASTContext &ast) {
  IndexFinder finder(ast);
  for (const clang::FunctionDecl *function : functions)
    finder.visit(function->getBody());
  return std::move(finder).found();
}

bool onlyReads(const clang::FunctionDecl &started,
               const clang::ASTContext &ast) {
  const clang::FunctionDecl *body = started.getDefinition();
  if (body == nullptr || body->getNumParams() != 1)
    return false;
  const clang::ParentMap parents(body->getBody());
  // (`const struct task *task = argument;`, and what is made of that.)
  llvm::SmallPtrSet<const clang::VarDecl *, 4> names = {body->getParamDecl(0)};
  llvm::SmallVector<const clang::DeclRefExpr *, 16> uses;
  llvm::SmallVector<const clang::Stmt *, 32> left = {body->getBody()};
  while (!left.empty()) {
    const clang::Stmt *each = left.pop_back_val();
    if (each == nullptr)
      continue;
    if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(each))
      uses.push_back(name);
    left.append(each->child_begin(), each->child_end());
  }
  const auto initialized =
      [&](const clang::DeclRefExpr &name) -> const clang::VarDecl * {
    const clang::Stmt *each = &name;
    const clang::Stmt *parent = parents.getParent(each);
    while (llvm::isa_and_nonnull<clang::CastExpr, clang::ParenExpr>(parent)) {
      each = parent;
      parent = parents.getParent(each);
    }
    const auto *declared = llvm::dyn_cast_or_null<clang::DeclStmt>(parent);
    if (declared == nullptr)
      return nullptr;
    for (const clang::Decl *one : declared->decls())
      if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(one);
          variable != nullptr && variable->getInit() == each)
        return variable;
    return nullptr;
  };
  for (bool more = true; more;) {
    more = false;
    for (const clang::DeclRefExpr *use : uses)
      if (names.contains(llvm::dyn_cast<clang::VarDecl>(use->getDecl())))
        if (const clang::VarDecl *next = initialized(*use))
          more |= names.insert(next).second;
  }
  return llvm::all_of(uses, [&](const clang::DeclRefExpr *use) {
    return !names.contains(llvm::dyn_cast<clang::VarDecl>(use->getDecl())) ||
           initialized(*use) != nullptr ||
           placeUse(*use, parents, ast) == PlaceUse::Reads;
  });
}

const clang::VarDecl *fileObject(const clang::Expr *pointer) {
  const auto *address =
      llvm::dyn_cast<clang::UnaryOperator>(pointer->IgnoreParenCasts());
  if (address == nullptr || address->getOpcode() != clang::UO_AddrOf)
    return nullptr;
  const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(
      address->getSubExpr()->IgnoreParenCasts());
  const auto *variable =
      reference == nullptr
          ? nullptr
          : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
  return variable != nullptr && variable->hasGlobalStorage()
             ? variable->getCanonicalDecl()
             : nullptr;
}

/// What a call does with argument `whole`, a pointer to what it may change.
static PlaceUse passedUse(const clang::CallExpr &call, const clang::Expr &whole,
                          const clang::ASTContext &ast) {
  const core::LibraryMatch row = rowOf(call);
  const clang::FunctionDecl *callee = call.getDirectCallee();
  for (unsigned i = 0; i < call.getNumArgs(); ++i) {
    if (call.getArg(i)->IgnoreParens() != whole.IgnoreParens())
      continue;
    if (row.entry != nullptr) {
      const int at = row.rowArgument(i);
      const core::LibraryParam *param =
          at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
      if (param == nullptr)
        return row.entry->format &&
                       row.entry->format->kind == core::LibFormat::Kind::Printf
                   ? PlaceUse::Reads
                   : PlaceUse::Passed;
      if (param->kept)
        return PlaceUse::Keeps;
      return param->effect == core::LibraryParam::Effect::Borrow &&
                     (param->access == core::LibraryParam::Access::Read ||
                      param->access == core::LibraryParam::Access::None)
                 ? PlaceUse::Reads
                 : PlaceUse::Passed;
    }
    if (callee == nullptr || i >= callee->getNumParams())
      return PlaceUse::Passed;
    return hasAnnotation(annotationsOf(callee->getParamDecl(i)->getType(), ast),
                         EscapesAnnotation)
               ? PlaceUse::Keeps
               : PlaceUse::Passed;
  }
  return PlaceUse::Reads; // (The function called.)
}

PlaceUse placeUse(const clang::Expr &named, const clang::ParentMap &parents,
                  const clang::ASTContext &ast) {
  const clang::Expr *place = &named;
  // (As soon as what is left of the global is a value, it is read; a pointer
  // that something could be changed through goes on.)
  const auto leads = [](const clang::Expr &value) {
    if (!value.isPRValue())
      return true;
    const clang::QualType type = value.getType();
    return type->isPointerType() && !type->isFunctionPointerType() &&
           !type->getPointeeType().isConstQualified();
  };
  for (unsigned step = 0; step < 64; ++step) {
    const clang::Expr *whole = place;
    const clang::Stmt *parent = parents.getParent(whole);
    while (parent != nullptr && llvm::isa<clang::ParenExpr>(parent)) {
      whole = llvm::cast<clang::Expr>(parent);
      parent = parents.getParent(whole);
    }
    if (parent == nullptr || !leads(*whole))
      return PlaceUse::Reads;
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(parent)) {
      if (cast->getCastKind() == clang::CK_ToVoid)
        return PlaceUse::Reads;
      place = cast;
    } else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(parent)) {
      place = member;
    } else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(parent)) {
      if (element->getBase()->IgnoreParens() != whole->IgnoreParens())
        return PlaceUse::Reads;
      place = element;
    } else if (const auto *unary =
                   llvm::dyn_cast<clang::UnaryOperator>(parent)) {
      if (unary->isIncrementDecrementOp())
        return PlaceUse::Changes;
      if (unary->getOpcode() != clang::UO_AddrOf &&
          unary->getOpcode() != clang::UO_Deref &&
          unary->getOpcode() != clang::UO_Extension)
        return PlaceUse::Reads;
      place = unary;
    } else if (const auto *binary =
                   llvm::dyn_cast<clang::BinaryOperator>(parent)) {
      const bool left =
          binary->getLHS()->IgnoreParens() == whole->IgnoreParens();
      if (binary->isAssignmentOp() && left)
        return PlaceUse::Changes;
      if (binary->isAssignmentOp())
        return PlaceUse::Keeps;
      if (binary->getOpcode() == clang::BO_Comma ? left
                                                 : !binary->isAdditiveOp())
        return PlaceUse::Reads;
      place = binary;
    } else if (const auto *choice =
                   llvm::dyn_cast<clang::AbstractConditionalOperator>(parent)) {
      if (choice->getCond()->IgnoreParens() == whole->IgnoreParens())
        return PlaceUse::Reads;
      place = choice;
    } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(parent)) {
      const PlaceUse passed = passedUse(*call, *whole, ast);
      // (`strchr(line, ',')`: what the function does with that counts too.)
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (call->getArg(i) == whole && resultPointsInto(*call, i))
          return std::max(passed, placeUse(*call, parents, ast));
      return passed;
    } else if (llvm::isa<clang::DeclStmt, clang::InitListExpr,
                         clang::ReturnStmt, clang::Expr>(parent)) {
      return PlaceUse::Keeps;
    } else {
      return PlaceUse::Reads;
    }
  }
  return PlaceUse::Keeps;
}

//===----------------------------------------------------------------------===//
// What each function reaches
//===----------------------------------------------------------------------===//

static std::string typeText(clang::QualType type) {
  if (type->isPointerType())
    type = type->getPointeeType();
  return type.getCanonicalType().getUnqualifiedType().getAsString();
}

namespace {
/// What the bodies and the initializers of a file say of functions.
class ReachFinder final : public CodeVisitor<ReachFinder> {
public:
  ReachFinder(const clang::ASTContext &ast, ThreadKinds &kinds,
              ThreadFacts &facts)
      : ast(ast), kinds(kinds), facts(facts) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool TraverseDecl(clang::Decl *declaration) {
    if (declaration == nullptr ||
        (!llvm::isa<clang::TranslationUnitDecl>(declaration) &&
         ast.getSourceManager().isInSystemHeader(declaration->getLocation())))
      return true;
    const auto *function = llvm::dyn_cast<clang::FunctionDecl>(declaration);
    ThreadFacts::Reach *outer = into;
    if (function != nullptr && function->doesThisDeclarationHaveABody())
      into = &facts.reach[function->getCanonicalDecl()];
    const bool more = RecursiveASTVisitor::TraverseDecl(declaration);
    into = outer;
    return more;
  }
  static bool
  TraverseUnaryExprOrTypeTraitExpr(clang::UnaryExprOrTypeTraitExpr * /*size*/) {
    return true;
  }
  bool VisitDeclRefExpr(clang::DeclRefExpr *reference) {
    if (const auto *function =
            llvm::dyn_cast<clang::FunctionDecl>(reference->getDecl())) {
      if (!called.contains(reference))
        facts.taken[typeText(function->getType())].insert(
            function->getCanonicalDecl());
    } else if (const auto *variable =
                   llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
               variable != nullptr && !sharedByAll(*variable, kinds, ast)) {
      if (into != nullptr)
        into->uses.try_emplace(variable->getCanonicalDecl(),
                               reference->getLocation());
      else if (!isWithin(*reference))
        facts.globals[variable->getCanonicalDecl()].kept =
            reference->getLocation();
    }
    return true;
  }
  bool VisitMemberExpr(clang::MemberExpr *member) {
    if (into == nullptr)
      return true;
    if (const auto *field =
            llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
        field != nullptr && pointsToNumbers(field->getType(), ast) &&
        !onlyRead.contains(member))
      into->changes.try_emplace(numbersKey(*field, ast), member->getExprLoc());
    into->parts.insert(member->getMemberDecl()->getCanonicalDecl());
    if (const auto *field =
            llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl()))
      for (const clang::FieldDecl *each : readWith(*field, ast))
        into->parts.insert(each->getCanonicalDecl());
    return true;
  }
  bool VisitBinaryOperator(clang::BinaryOperator *assignment) {
    if (into != nullptr && assignment->isAssignmentOp())
      changes(*assignment->getLHS());
    if (assignment->isComparisonOp() || assignment->isLogicalOp()) {
      compares(assignment->getLHS());
      compares(assignment->getRHS());
    }
    return true;
  }
  bool VisitUnaryOperator(clang::UnaryOperator *unary) {
    if (into == nullptr)
      return true;
    if (unary->getOpcode() == clang::UO_LNot)
      compares(unary->getSubExpr());
    if (unary->isIncrementDecrementOp())
      changes(*unary->getSubExpr());
    else if (unary->getOpcode() == clang::UO_AddrOf &&
             !onlyRead.contains(unary))
      addressed(*unary->getSubExpr());
    return true;
  }
  bool VisitIfStmt(clang::IfStmt *statement) {
    compares(statement->getCond());
    return true;
  }
  bool VisitWhileStmt(clang::WhileStmt *statement) {
    compares(statement->getCond());
    return true;
  }
  bool VisitForStmt(clang::ForStmt *statement) {
    compares(statement->getCond());
    return true;
  }
  bool VisitConditionalOperator(clang::ConditionalOperator *choice) {
    compares(choice->getCond());
    return true;
  }
  bool VisitArraySubscriptExpr(clang::ArraySubscriptExpr *element) {
    indexed.insert(element->getBase()->IgnoreParens());
    return true;
  }
  bool VisitCastExpr(clang::CastExpr *cast) {
    if (into == nullptr)
      return true;
    clang::QualType from = cast->getSubExpr()->getType();
    if (const clang::QualType to = cast->getType(), was = from;
        to->isPointerType() && was->isPointerType() &&
        !onlyRead.contains(cast) && was->getPointeeType().isConstQualified() &&
        !to->getPointeeType().isConstQualified())
      if (const clang::RecordDecl *record =
              was->getPointeeType()->getAsRecordDecl();
          record != nullptr && record->getDefinition() != nullptr)
        into->changes.try_emplace("const " +
                                      recordKey(*record->getDefinition(), ast),
                                  cast->getExprLoc());
    // (`&s->count` as a pointer to `const` changes nothing.)
    if (cast->getType()->isPointerType() &&
        (cast->getType()->getPointeeType().isConstQualified() ||
         onlyRead.contains(cast)) &&
        cast->getCastKind() != clang::CK_ArrayToPointerDecay)
      compares(cast->getSubExpr());
    if (cast->getCastKind() == clang::CK_PointerToBoolean)
      compares(cast->getSubExpr());
    // (`s->data[i]`, `*s->data`: read)
    if (cast->getCastKind() == clang::CK_LValueToRValue &&
        !cast->getType()->isPointerType()) {
      const clang::Expr *read = cast->getSubExpr()->IgnoreParens();
      if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(read))
        compares(element->getBase());
      else if (const auto *at = llvm::dyn_cast<clang::UnaryOperator>(read);
               at != nullptr && at->getOpcode() == clang::UO_Deref)
        compares(at->getSubExpr());
    }
    if (cast->getCastKind() == clang::CK_ArrayToPointerDecay &&
        !onlyRead.contains(cast) && !indexed.contains(cast))
      addressed(*cast->getSubExpr());
    // A copy of a struct, or its bytes.
    if (from->isPointerType() && cast->getType()->isPointerType() &&
        cast->getCastKind() == clang::CK_BitCast)
      from = from->getPointeeType();
    else if (cast->getCastKind() != clang::CK_LValueToRValue)
      return true;
    if (const clang::RecordDecl *record = from->getAsRecordDecl())
      into->parts.insert(record->getCanonicalDecl());
    return true;
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    if (into == nullptr)
      return true;
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (callee == nullptr) {
      into->through.insert(typeText(call->getCallee()->getType()));
      return true;
    }
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
            call->getCallee()->IgnoreParenImpCasts()))
      called.insert(named);
    const core::LibraryMatch row = rowOf(*call);
    if (row.entry == nullptr) {
      if (callee->getBuiltinID() == 0)
        into->calls.insert(callee->getCanonicalDecl());
      return true;
    }
    for (unsigned i = 0;
         i < std::min(call->getNumArgs(), callee->getNumParams()); ++i)
      if (const clang::QualType type = callee->getParamDecl(i)->getType();
          type->isPointerType() && !type->getPointeeType().isConstQualified())
        written(*call->getArg(i));
    // (`printf("%s", p->name)`)
    if (row.entry->format &&
        row.entry->format->kind == core::LibFormat::Kind::Printf)
      for (const clang::Expr *each : llvm::drop_begin(
               call->arguments(),
               std::min(call->getNumArgs(), callee->getNumParams())))
        compares(each);
    if (row.entry->thread && row.entry->thread->does == Does::Joins)
      if (const clang::ParmVarDecl *parameter =
              rootParameter(call->getArg(row.entry->thread->argument)))
        facts.joins.insert(parameter);
    if (row.entry->thread && row.entry->thread->does == Does::Once) {
      const clang::VarDecl *flag =
          fileObject(call->getArg(row.entry->thread->argument));
      for (const clang::Expr *each : call->arguments())
        if (const clang::FunctionDecl *first = functionNamed(each)) {
          if (const auto *name =
                  llvm::dyn_cast<clang::DeclRefExpr>(each->IgnoreParenCasts()))
            called.insert(name);
          into->firsts.insert(first->getCanonicalDecl());
          facts.onces[flag].insert(first->getCanonicalDecl());
          return true;
        }
    }
    if (row.entry->unshared)
      into->uses.try_emplace(callee, call->getExprLoc());
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      if (!call->getArg(i)->getType()->isFunctionPointerType())
        continue;
      const clang::FunctionDecl *given = functionNamed(call->getArg(i));
      if (row.entry->spawn && row.entry->spawn->function == i) {
        if (given != nullptr)
          facts.started.try_emplace(given->getCanonicalDecl(),
                                    call->getExprLoc());
      } else if (given != nullptr) {
        // (`qsort(…, compare)` calls it.)
        into->calls.insert(given->getCanonicalDecl());
      } else {
        into->through.insert(typeText(call->getArg(i)->getType()));
      }
    }
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  /// Amendment 31: `pointer` is compared, or read through: nothing is changed.
  void compares(const clang::Expr *pointer) {
    while (pointer != nullptr) {
      pointer = pointer->IgnoreParens();
      onlyRead.insert(pointer);
      if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(pointer)) {
        pointer = cast->getSubExpr();
      } else if (const auto *sum =
                     llvm::dyn_cast<clang::BinaryOperator>(pointer);
                 sum != nullptr && sum->isAdditiveOp()) {
        pointer = sum->getLHS()->getType()->isPointerType() ? sum->getLHS()
                                                            : sum->getRHS();
      } else if (const auto *element =
                     llvm::dyn_cast<clang::ArraySubscriptExpr>(pointer)) {
        pointer = element->getBase();
      } else if (const auto *at = llvm::dyn_cast<clang::UnaryOperator>(pointer);
                 at != nullptr && at->getOpcode() == clang::UO_Deref) {
        pointer = at->getSubExpr();
      } else {
        break;
      }
    }
  }

  /// Amendment 31: an object of `type` is changed, with what is in it.
  void changesWhole(clang::QualType type, clang::SourceLocation at,
                    unsigned depth = 0) {
    type = ast.getBaseElementType(type);
    if (type->isAtomicType() || libraryType(type, ast) || depth > 8)
      return;
    const clang::RecordDecl *record = type->getAsRecordDecl();
    record = record == nullptr ? nullptr : record->getDefinition();
    if (record == nullptr ||
        ast.getSourceManager().isInSystemHeader(record->getLocation()))
      return;
    into->changes.try_emplace(recordKey(*record, ast), at);
    for (const clang::FieldDecl *field : record->fields())
      if (field->getType()->isRecordType() || field->getType()->isArrayType())
        changesWhole(field->getType(), at, depth + 1);
  }

  /// `place` is changed: the objects that it is in, but in the function's own
  /// locals.
  void changes(const clang::Expr &place) {
    const clang::Expr *at = place.IgnoreParens();
    if (at->getType()->isAtomicType())
      return;
    std::vector<const clang::RecordDecl *> within;
    for (;;) {
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at)) {
        within.push_back(llvm::cast<clang::RecordDecl>(
            member->getMemberDecl()->getDeclContext()));
        if (member->isArrow())
          break;
        at = member->getBase()->IgnoreParens();
        continue;
      }
      if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(at)) {
        const clang::Expr *base = element->getBase()->IgnoreParens();
        const auto *decay = llvm::dyn_cast<clang::ImplicitCastExpr>(base);
        if (decay == nullptr ||
            decay->getCastKind() != clang::CK_ArrayToPointerDecay)
          break;
        at = decay->getSubExpr()->IgnoreParens();
        continue;
      }
      if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(at))
        if (const auto *variable =
                llvm::dyn_cast<clang::VarDecl>(name->getDecl());
            variable != nullptr && variable->hasLocalStorage())
          return;
      if (llvm::isa<clang::CompoundLiteralExpr>(at))
        return;
      break;
    }
    if (place.getType()->isRecordType() || within.empty())
      changesWhole(place.getType(), place.getExprLoc());
    for (const clang::RecordDecl *record : within)
      into->changes.try_emplace(recordKey(*record, ast), place.getExprLoc());
  }

  /// The address of `place` goes where something may change it. (Of a struct,
  /// what does so names its type.)
  void addressed(const clang::Expr &place) {
    if (!ast.getBaseElementType(place.getType())->isRecordType() &&
        !libraryType(place.getType(), ast) &&
        llvm::isa<clang::MemberExpr, clang::ArraySubscriptExpr>(
            place.IgnoreParens()))
      changes(place);
  }

  /// The library may write to what `given` points to.
  void written(const clang::Expr &given) {
    const clang::Expr *pointer = given.IgnoreParenCasts();
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(pointer);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
      changes(*address->getSubExpr());
      return;
    }
    if (pointer->getType()->isArrayType()) {
      changes(*pointer);
      return;
    }
    if (pointer->getType()->isPointerType())
      changesWhole(pointer->getType()->getPointeeType(), given.getExprLoc());
  }

  /// (In an initializer of the file: `sizeof table / sizeof table[0]`.)
  [[nodiscard]] static bool isWithin(const clang::DeclRefExpr &reference) {
    return reference.isNonOdrUse() != clang::NOUR_None;
  }

  /// `pool` of `pool->threads[i]`.
  static const clang::ParmVarDecl *rootParameter(const clang::Expr *e) {
    for (unsigned step = 0; step < 32; ++step) {
      e = e->IgnoreParenCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
        e = member->getBase();
      else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
        e = element->getBase();
      else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e))
        e = unary->getSubExpr();
      else
        break;
    }
    const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(e);
    return name == nullptr
               ? nullptr
               : llvm::dyn_cast<clang::ParmVarDecl>(name->getDecl());
  }

  const clang::ASTContext &ast;
  ThreadKinds &kinds;
  ThreadFacts &facts;
  ThreadFacts::Reach *into = nullptr;
  llvm::SmallPtrSet<const clang::DeclRefExpr *, 16> called;
  /// The addresses that only a reader has.
  llvm::SmallPtrSet<const clang::Expr *, 32> onlyRead;
  /// The arrays that a subscript names an element of.
  llvm::SmallPtrSet<const clang::Expr *, 16> indexed;
};
} // namespace

/// What a use of a global, or of a function with a state of its own, says.
static std::string usedText(const clang::NamedDecl &used,
                            llvm::StringRef user) {
  if (llvm::isa<clang::FunctionDecl>(used))
    return ("'" + used.getName() +
            "' keeps a state of its own between calls, and two threads may "
            "call it at once, in '" +
            user + "'")
        .str();
  return ("'" + used.getName() + "' may be used by two threads at once, in '" +
          user + "'")
      .str();
}

/// From `first`: calls `then` for the functions of the file; what is not in it
/// goes to `elsewhere`.
static void follow(const ThreadFacts &facts,
                   llvm::ArrayRef<const clang::FunctionDecl *> first,
                   llvm::function_ref<void(const clang::FunctionDecl *)> then,
                   std::set<std::string> &elsewhere) {
  std::vector<const clang::FunctionDecl *> left(first.begin(), first.end());
  DeclSet<const clang::FunctionDecl *> seen(first.begin(), first.end());
  const auto add = [&](const clang::FunctionDecl *each) {
    if (seen.insert(each).second)
      left.push_back(each);
  };
  while (!left.empty()) {
    const clang::FunctionDecl *each = left.back();
    left.pop_back();
    const auto found = facts.reach.find(each);
    if (found == facts.reach.end()) {
      if (each->getIdentifier() != nullptr)
        elsewhere.insert(each->getName().str());
      continue;
    }
    then(each);
    for (const clang::FunctionDecl *next : found->second.calls)
      add(next);
    for (const clang::FunctionDecl *next : found->second.firsts)
      add(next);
    for (const std::string &type : found->second.through) {
      elsewhere.insert("*" + type);
      if (const auto same = facts.taken.find(type); same != facts.taken.end())
        for (const clang::FunctionDecl *next : same->second)
          add(next);
    }
  }
}

void findThreadReach(const clang::ASTContext &ast,
                     const std::vector<const clang::FunctionDecl *> &safe,
                     ThreadKinds &kinds, ThreadFacts &facts, SafeUnit &unit) {
  ReachFinder(ast, kinds, facts).TraverseDecl(ast.getTranslationUnitDecl());
  for (const clang::FunctionDecl *function : safe)
    facts.reach[function->getCanonicalDecl()].safe = true;
  unit.startsThreads = !facts.started.empty();
  DeclMap<const clang::FunctionDecl *, std::vector<const clang::FunctionDecl *>>
      callers;
  std::vector<const clang::FunctionDecl *> left;
  for (const auto &[function, each] : facts.reach) {
    for (const clang::FunctionDecl *callee : each.calls)
      callers[callee].push_back(function);
    if (!each.uses.empty())
      left.push_back(function);
  }
  while (!left.empty()) {
    const clang::FunctionDecl *each = left.back();
    left.pop_back();
    if (facts.wanted.insert(each).second)
      left.insert(left.end(), callers[each].begin(), callers[each].end());
  }
  for (const auto &[start, at] : facts.started) {
    // (One of this file that is not safe may give its argument on.)
    if (const auto body = facts.reach.find(start);
        (body == facts.reach.end() || body->second.safe) &&
        start->getNumParams() == 1 &&
        !hasAnnotation(annotationsOf(start->getParamDecl(0)->getType(), ast),
                       OwnedAnnotation))
      unit.threadBorrows.insert(start->getName());
    std::set<std::string> elsewhere;
    const clang::FunctionDecl *from = start;
    follow(
        facts, {start},
        [&](const clang::FunctionDecl *each) {
          facts.run.try_emplace(each, from);
          const DeclSet<const clang::Decl *> &parts = facts.reach[each].parts;
          facts.threadParts.insert(parts.begin(), parts.end());
        },
        elsewhere);
  }
}

//===----------------------------------------------------------------------===//
// Numbers that threads are given, and return
//===----------------------------------------------------------------------===//

/// The place that `reference` is read for, as a number or in no way at all:
/// `(long)result`, `result == NULL`, `(void)result`, `results[i]`; or where
/// `isPlace` says that its address may go.
static bool
isOnlyNumber(const clang::DeclRefExpr &reference, clang::ASTContext &ast,
             llvm::function_ref<bool(const clang::CallExpr &)> isPlace) {
  const clang::Expr *at = &reference;
  bool address = false;
  for (;;) {
    const auto parents = ast.getParents(*at);
    if (parents.size() != 1)
      return false;
    const auto *parent = parents[0].get<clang::Expr>();
    // (`result;`)
    if (parent == nullptr)
      return false;
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(parent)) {
      if (cast->getType()->isVoidType() ||
          cast->getCastKind() == clang::CK_PointerToIntegral)
        return !address;
      if (!cast->getType()->isVoidPointerType() && !address &&
          cast->getCastKind() != clang::CK_ArrayToPointerDecay)
        return false;
    } else if (const auto *unary =
                   llvm::dyn_cast<clang::UnaryOperator>(parent)) {
      if (unary->getOpcode() != clang::UO_AddrOf || address)
        return !address && unary->getOpcode() == clang::UO_LNot;
      address = true;
    } else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(parent)) {
      if (element->getBase() != at || element->getType()->isRecordType())
        return false;
    } else if (const auto *binary =
                   llvm::dyn_cast<clang::BinaryOperator>(parent)) {
      return !address &&
             (binary->isEqualityOp() ||
              (binary->getOpcode() == clang::BO_Assign &&
               binary->getLHS() == at && ast.getParents(*binary).size() == 1 &&
               ast.getParents(*binary)[0].get<clang::Expr>() == nullptr));
    } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(parent)) {
      return address && isPlace(*call);
    } else if (!llvm::isa<clang::ParenExpr>(parent)) {
      return false;
    }
    at = parent;
  }
}

namespace {
/// Which threads the functions of the file start and join, by their handles.
class NumberFinder : public CodeVisitor<NumberFinder> {
public:
  struct Handle {
    /// How often it is named, and how often to start, join or detach.
    unsigned named = 0;
    unsigned used = 0;
    /// Where the results of those that are joined go, each with the handle.
    std::vector<std::pair<const clang::Expr *, const clang::Expr *>> results;
  };
  struct Started {
    unsigned named = 0;
    /// The handles, and the locals they are in; null: one that is no local.
    std::vector<std::pair<const clang::Expr *, const clang::VarDecl *>> by;
  };
  DeclMap<const clang::VarDecl *, Handle> handles;
  DeclMap<const clang::FunctionDecl *, Started> functions;
  DeclMap<const clang::ValueDecl *, std::vector<const clang::DeclRefExpr *>>
      names;

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitDeclRefExpr(clang::DeclRefExpr *reference) {
    if (const auto *function =
            llvm::dyn_cast<clang::FunctionDecl>(reference->getDecl()))
      ++functions[function->getCanonicalDecl()].named;
    if (const auto *variable =
            llvm::dyn_cast<clang::VarDecl>(reference->getDecl())) {
      ++handles[variable].named;
      if (variable->hasLocalStorage())
        names[variable].push_back(reference);
    }
    return true;
  }
  bool VisitCallExpr(clang::CallExpr *call) {
    const core::LibraryMatch row = rowOf(*call);
    if (row.entry == nullptr)
      return true;
    if (row.entry->spawn) {
      const clang::VarDecl *handle =
          rootOf(call->getArg(row.entry->spawn->handle));
      if (handle != nullptr)
        ++handles[handle].used;
      if (const clang::FunctionDecl *runs =
              functionNamed(call->getArg(row.entry->spawn->function)))
        functions[runs->getCanonicalDecl()].by.emplace_back(
            call->getArg(row.entry->spawn->handle), handle);
    } else if (row.entry->thread &&
               (row.entry->thread->does == core::LibThread::Does::Joins ||
                row.entry->thread->does == core::LibThread::Does::Detaches)) {
      if (const clang::VarDecl *handle =
              rootOf(call->getArg(row.entry->thread->argument))) {
        ++handles[handle].used;
        if (row.entry->thread->result)
          handles[handle].results.emplace_back(
              call->getArg(row.entry->thread->argument),
              call->getArg(*row.entry->thread->result));
      }
    }
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

  /// The index of `handle` in an array, if it is a constant.
  static std::optional<std::int64_t> indexOf(const clang::Expr *handle,
                                             const clang::ASTContext &ast) {
    handle = handle->IgnoreParenCasts();
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(handle);
        unary != nullptr && unary->getOpcode() == clang::UO_AddrOf)
      handle = unary->getSubExpr()->IgnoreParenCasts();
    const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(handle);
    clang::Expr::EvalResult index;
    if (element == nullptr || !element->getIdx()->EvaluateAsInt(index, ast))
      return std::nullopt;
    return index.Val.getInt().tryExtValue();
  }

  /// The local that `place` is, or an element of.
  static const clang::VarDecl *rootOf(const clang::Expr *place) {
    for (;;) {
      place = place->IgnoreParenCasts();
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(place);
          unary != nullptr && unary->getOpcode() == clang::UO_AddrOf) {
        place = unary->getSubExpr();
      } else if (const auto *element =
                     llvm::dyn_cast<clang::ArraySubscriptExpr>(place)) {
        place = element->getBase();
      } else {
        const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(place);
        const auto *variable =
            reference == nullptr
                ? nullptr
                : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
        return variable != nullptr && variable->hasLocalStorage() &&
                       !llvm::isa<clang::ParmVarDecl>(variable)
                   ? variable
                   : nullptr;
      }
    }
  }
};
} // namespace

void findThreadNumbers(clang::ASTContext &ast, const ThreadFacts &facts,
                       SafeUnit &unit) {
  if (facts.started.empty())
    return;
  NumberFinder finder;
  finder.TraverseDecl(ast.getTranslationUnitDecl());
  const auto isRead = [&](const clang::ValueDecl *variable, bool joined) {
    return llvm::all_of(
        finder.names[variable], [&](const clang::DeclRefExpr *each) {
          return isOnlyNumber(*each, ast, [&](const clang::CallExpr &call) {
            const core::LibraryMatch row = rowOf(call);
            return joined && row.entry != nullptr && row.entry->thread &&
                   row.entry->thread->result;
          });
        });
  };
  for (const auto &[start, at] : facts.started) {
    const clang::FunctionDecl *body = start->getDefinition();
    if (body == nullptr)
      continue;
    if (body->getNumParams() == 1 &&
        isRead(body->getParamDecl(0), /*joined=*/false))
      unit.takesNumber.insert(body->getCanonicalDecl());
    const NumberFinder::Started &found =
        finder.functions[start->getCanonicalDecl()];
    if (body->isExternallyVisible() || found.named != found.by.size() ||
        !body->getReturnType()->isVoidPointerType())
      continue;
    // Each thread is joined where it is started, and what it returned is read
    // as a number there.
    if (llvm::all_of(found.by, [&](const auto &started) {
          if (started.second == nullptr)
            return false;
          const NumberFinder::Handle &handle = finder.handles[started.second];
          const auto index = NumberFinder::indexOf(started.first, ast);
          return handle.named == handle.used &&
                 llvm::all_of(handle.results, [&](const auto &each) {
                   const clang::Expr *result = each.second;
                   const auto other = NumberFinder::indexOf(each.first, ast);
                   const clang::VarDecl *into = NumberFinder::rootOf(result);
                   return (index && other && *index != *other) ||
                          result->isNullPointerConstant(
                              ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
                              clang::Expr::NPCK_NotNull ||
                          (into != nullptr && isRead(into, /*joined=*/true));
                 });
        }))
      unit.givesNumber.insert(body->getCanonicalDecl());
  }
}

bool passesNumber(const clang::CastExpr &cast,
                  const clang::FunctionDecl &function, clang::ASTContext &ast,
                  const SafeUnit &unit) {
  if (!cast.getType()->isVoidPointerType())
    return false;
  const clang::Expr *at = &cast;
  for (;;) {
    const auto parents = ast.getParents(*at);
    if (parents.size() != 1)
      return false;
    if (const auto *call = parents[0].get<clang::CallExpr>()) {
      const core::LibraryMatch row = rowOf(*call);
      if (row.entry != nullptr && row.entry->thread &&
          row.entry->thread->does == core::LibThread::Does::Quits)
        return unit.givesNumber.contains(function.getCanonicalDecl());
      if (row.entry == nullptr || !row.entry->spawn ||
          row.entry->spawn->argument >= call->getNumArgs() ||
          call->getArg(row.entry->spawn->argument) != at)
        return false;
      const clang::FunctionDecl *runs =
          functionNamed(call->getArg(row.entry->spawn->function));
      return runs != nullptr &&
             unit.takesNumber.contains(runs->getCanonicalDecl());
    }
    if (parents[0].get<clang::ReturnStmt>() != nullptr)
      return unit.givesNumber.contains(function.getCanonicalDecl());
    const auto *parent = parents[0].get<clang::Expr>();
    if (parent == nullptr || !parent->getType()->isVoidPointerType() ||
        !llvm::isa<clang::ParenExpr, clang::CastExpr,
                   clang::ConditionalOperator>(parent))
      return false;
    at = parent;
  }
}

//===----------------------------------------------------------------------===//
// What the functions say together
//===----------------------------------------------------------------------===//

bool isOnlyCalled(const clang::FunctionDecl &function,
                  const ThreadFacts &facts) {
  if (function.isExternallyVisible() ||
      facts.started.contains(function.getCanonicalDecl()))
    return false;
  const auto taken = facts.taken.find(typeText(function.getType()));
  return taken == facts.taken.end() ||
         !taken->second.contains(function.getCanonicalDecl());
}

bool ThreadFacts::advance() {
  DeclMap<const clang::FunctionDecl *, Entry> next;
  DeclSet<const clang::FunctionDecl *> unknown;
  for (const auto &[caller, each] : reach) {
    unknown.insert(each.firsts.begin(), each.firsts.end());
    if (!each.safe)
      unknown.insert(each.calls.begin(), each.calls.end());
  }
  for (const auto &[callee, each] : calledWith) {
    if (unknown.contains(callee) || !isOnlyCalled(*callee, *this))
      continue;
    Entry all = each.front();
    for (const Entry &one : each) {
      all.alone &= one.alone;
      std::erase_if(all.held, [&](const clang::VarDecl *lock) {
        return !one.held.contains(lock);
      });
    }
    if (all.alone || !all.held.empty())
      next.emplace(callee, std::move(all));
  }
  std::erase_if(leaves, [&](const auto &each) {
    return !isOnlyCalled(*each.first, *this);
  });
  const auto keeping = static_cast<std::size_t>(
      llvm::count_if(keeps, [](const auto &each) { return each.second; }));
  const bool same = next == entries && leaves == left && keeping == kept;
  kept = keeping;
  entries = std::move(next);
  left = std::move(leaves);
  leaves.clear();
  calledWith.clear();
  return !same;
}

namespace {

/// What the uses of one global have in common.
class Decision {
public:
  /// What the globals that each lock guards own.
  using Owned = DeclMap<const clang::VarDecl *, ThreadKinds::Types>;

  Decision(const clang::VarDecl &variable, GlobalFacts &global,
           ThreadKinds &kinds, ThreadFacts &facts,
           const DeclSet<const clang::FunctionDecl *> &shared)
      : variable(variable), global(global), kinds(kinds), facts(facts),
        shared(shared) {}

  /// `queue_tail`, which points to what `queue_head` owns, under one lock.
  void beside(const Owned &owned) {
    if (global.how != How::Open || variable.isExternallyVisible() ||
        global.kept.isValid())
      return;
    const GlobalFacts before = global;
    if (locked(/*all=*/true) || locked(/*all=*/false))
      if (const auto own = owned.find(global.lock);
          own == owned.end() || kinds.stays(variable.getType(), own->second))
        global = before;
  }

  void run() {
    using Use = GlobalFacts::Use;
    global.how = How::Own;
    global.lock = nullptr;
    global.obstacle = {};
    const bool visible = variable.isExternallyVisible();
    const bool used = llvm::any_of(
        global.uses, [&](const Use &use) { return shared.contains(use.in); });
    if (!used && !visible)
      return;
    const clang::QualType type = variable.getType();
    const bool sends = !kinds.stays(type);
    if (!visible && global.kept.isInvalid() && sends && locked(/*all=*/true))
      return;
    const auto keeps = llvm::find_if(
        global.uses, [](const Use &use) { return use.how == PlaceUse::Keeps; });
    const bool onlyRead = llvm::none_of(global.uses, [&](const Use &use) {
      return facts.run.contains(use.in) && use.how != PlaceUse::Reads;
    });
    if (!visible && global.kept.isInvalid() && sends && locked(/*all=*/false))
      return;
    // (Amendment 28: `checks++` in `check`, which no thread of this file calls:
    // for one of another file, the link says so.)
    if (!visible && keeps == global.uses.end() && global.kept.isInvalid() &&
        llvm::all_of(global.uses, [&](const Use &use) {
          return !facts.run.contains(use.in) &&
                 (!shared.contains(use.in) ||
                  llvm::any_of(global.uses, [&](const Use &other) {
                    return other.in == use.in && other.how != PlaceUse::Reads;
                  }));
        }))
      return;
    if (onlyRead && kinds.frozen(type) && keeps == global.uses.end() &&
        global.kept.isInvalid()) {
      global.how = How::Settled;
      return;
    }
    if (!visible && global.kept.isInvalid() && kinds.frozen(type) && once())
      return;
    // (`static struct job *current;`, under a lock, of a job that something
    // else owns.)
    const bool behind = !visible && global.kept.isInvalid() && !sends &&
                        type->isPointerType() && locked(/*all=*/true);
    global.how = How::Open;
    global.lock = nullptr;
    global.obstacle = {};
    if (behind) {
      global.obstacle = {.at = variable.getLocation(),
                         .what = Obstacle::Behind};
      return;
    }
    if (!onlyRead)
      return;
    if (!kinds.frozen(type))
      global.obstacle = {.at = variable.getLocation(), .what = Obstacle::Type};
    else if (global.kept.isValid())
      global.obstacle = {.at = global.kept, .what = Obstacle::Address};
    else if (keeps != global.uses.end())
      global.obstacle = {.at = keeps->at->getExprLoc(),
                         .what = Obstacle::Address};
  }

private:
  using Obstacle = GlobalFacts::Obstacle::What;

  static bool holds(const GlobalFacts::Use &use, const clang::VarDecl *lock) {
    return use.held.contains(lock) ||
           (use.how == PlaceUse::Reads && use.reading.contains(lock));
  }

  /// (`table_init`, which makes the lock and then the table.)
  [[nodiscard]] bool makesLock(const GlobalFacts::Use &use) const {
    return llvm::any_of(facts.fileMakes,
                        [&](const auto &each) { return each.first == use.in; });
  }

  /// Finds the lock that is held at each use, or (`!all`) where some function
  /// changes the global.
  bool locked(bool all) {
    DeclMap<const clang::VarDecl *, unsigned> counts;
    unsigned uses = 0;
    bool changes = false;
    for (const GlobalFacts::Use &use : global.uses) {
      if (use.alone || makesLock(use))
        continue;
      ++uses;
      for (const auto &locks : {use.held, use.reading})
        for (const clang::VarDecl *lock : locks)
          counts[lock] += holds(use, lock) ? 1 : 0;
      changes = changes || (use.how != PlaceUse::Reads && !use.held.empty());
    }
    if (counts.empty() || !changes)
      return false;
    const auto best =
        llvm::max_element(counts, [](const auto &a, const auto &b) {
          return a.second != b.second
                     ? a.second < b.second
                     : b.first->getLocation() < a.first->getLocation();
        });
    if (all && best->second != uses)
      return false;
    global.how = How::Locked;
    global.lock = best->first;
    for (const GlobalFacts::Use &use : global.uses)
      if (holds(use, global.lock) && !use.alone) {
        global.obstacle = {.at = use.at->getExprLoc(), .what = Obstacle::None};
        break;
      }
    return true;
  }

  /// Finds the flag of `pthread_once` whose function alone changes it.
  bool once() {
    for (const auto &[flag, functions] : facts.onces) {
      if (flag == nullptr)
        continue;
      const GlobalFacts::Use *set = nullptr;
      const bool every =
          llvm::all_of(global.uses, [&](const GlobalFacts::Use &use) {
            if (use.how == PlaceUse::Reads)
              return true;
            if (!isWithin(*use.in, functions, 0))
              return use.alone;
            facts.setsOnce.insert(use.in);
            set = &use;
            return true;
          });
      if (every && set != nullptr) {
        global.how = How::Once;
        global.lock = flag;
        global.obstacle = {.at = set->at->getExprLoc(), .what = Obstacle::None};
        return true;
      }
    }
    return false;
  }

  /// `function` is one of `functions`, or is called by them alone.
  bool isWithin(const clang::FunctionDecl &function,
                const DeclSet<const clang::FunctionDecl *> &functions,
                unsigned depth) {
    if (depth > 16 || !isOnlyCalled(function, facts))
      return false;
    bool some = functions.contains(&function);
    for (const auto &[caller, each] : facts.reach) {
      if (caller == &function || !each.calls.contains(&function))
        continue;
      if (!isWithin(*caller, functions, depth + 1))
        return false;
      some = true;
    }
    return some;
  }

  const clang::VarDecl &variable;
  GlobalFacts &global;
  ThreadKinds &kinds;
  ThreadFacts &facts;
  const DeclSet<const clang::FunctionDecl *> &shared;
};

} // namespace

/// Another file may name `variable`: a header, or an `extern`, says so.
static bool isDeclaredForOthers(const clang::VarDecl &variable,
                                const clang::ASTContext &ast) {
  const clang::SourceManager &sources = ast.getSourceManager();
  return variable.isExternallyVisible() &&
         llvm::any_of(variable.redecls(), [&](const clang::VarDecl *each) {
           return each->getStorageClass() == clang::SC_Extern ||
                  !inSourceFile(sources, each->getLocation());
         });
}

void settleGlobals(const clang::ASTContext &ast, ThreadKinds &kinds,
                   ThreadFacts &facts, SafeUnit &unit) {
  // What a thread runs, or may: other files can start one with it, or call it
  // from what one runs.
  std::vector<const clang::FunctionDecl *> first;
  for (const auto &[function, each] : facts.reach)
    if (function->isExternallyVisible() && !function->isMain())
      first.push_back(function);
  for (const auto &[type, functions] : facts.taken)
    first.insert(first.end(), functions.begin(), functions.end());
  DeclSet<const clang::FunctionDecl *> shared;
  std::set<std::string> elsewhere;
  follow(
      facts, first,
      [&](const clang::FunctionDecl *each) { shared.insert(each); }, elsewhere);
  for (const auto &[function, start] : facts.run)
    shared.insert(function);
  Decision::Owned owned;
  // (A function that is not safe is trusted, as any code that is not checked.)
  for (auto &[variable, global] : facts.globals) {
    Decision(*variable, global, kinds, facts, shared).run();
    if (global.how == How::Locked)
      kinds.owns(variable->getType(), owned[global.lock]);
    global.checked =
        isDeclaredForOthers(*variable, ast) ||
        llvm::any_of(global.uses, [&](const GlobalFacts::Use &use) {
          return shared.contains(use.in);
        });
  }
  for (auto &[variable, global] : facts.globals) {
    Decision(*variable, global, kinds, facts, shared).beside(owned);
    if (global.how == How::Locked) {
      facts.guarding.insert(global.lock);
      unit.lockGuards[global.lock].push_back(global.uses.front().at);
    }
  }
}

//===----------------------------------------------------------------------===//
// For the link, and `weavec check`
//===----------------------------------------------------------------------===//

std::string placeIn(const clang::ASTContext &ast, clang::SourceLocation at) {
  const clang::PresumedLoc presumed = ast.getSourceManager().getPresumedLoc(at);
  return presumed.isInvalid()
             ? std::string()
             : presumed.getFilename() +
                   (":" + std::to_string(presumed.getLine()) + ":" +
                    std::to_string(presumed.getColumn()));
}

void recordThreadMembers(const clang::ASTContext &ast, ThreadKinds &kinds,
                         const ThreadFacts &facts, SafeUnit &unit) {
  const auto nameOf = [](const clang::RecordDecl &record) {
    if (const clang::TypedefNameDecl *alias =
            record.getTypedefNameForAnonDecl())
      return alias->getName().str();
    return record.getName().str();
  };
  const auto subject = [&](const clang::FieldDecl &field) {
    return "'" + field.getName().str() + "' of '" +
           shownType(ast.getCanonicalTagType(field.getParent()), ast) + "'";
  };
  const auto keyOf = [&](const clang::FieldDecl &field) {
    return nameOf(*field.getParent()) + "." + field.getName().str();
  };
  const clang::SourceManager &sources = ast.getSourceManager();
  for (const auto &[field, at] : facts.changed) {
    if (inSourceFile(sources,
                     field->getParent()->getDefinition()->getLocation()))
      continue;
    const clang::FieldDecl *lock =
        kinds.lockOf(*field->getParent()->getDefinition());
    std::string message =
        "it is changed here, where other threads may have the object: declare "
        "the parameter 'WEAVEC_UNSHARED' if none has it yet; otherwise ";
    message += lock == nullptr ? "make the member '_Atomic', or give the "
                                 "struct a lock"
                               : "take '" + lock->getName().str() +
                                     "' where it is read too";
    unit.memberChanges.push_back({.subject = subject(*field),
                                  .key = keyOf(*field),
                                  .place = placeIn(ast, at),
                                  .message = std::move(message)});
  }
  for (const auto &[field, at] : facts.unlocked)
    unit.memberReads.push_back(
        {.subject = subject(*field),
         .key = keyOf(*field),
         .place = placeIn(ast, at),
         .message = subject(*field) + " is read without '" +
                    kinds.lockOf(*field->getParent()->getDefinition())
                        ->getName()
                        .str() +
                    "', and another file changes it"});
  for (const auto &[record, at] : facts.loosened)
    unit.sharedStructs.push_back({.subject = {},
                                  .key = nameOf(*record),
                                  .place = placeIn(ast, at),
                                  .message = "threads share this one"});
  for (const auto &[record, at] : facts.assumed)
    unit.assumedStructs.push_back(
        {.subject = "'" + shownType(ast.getCanonicalTagType(record), ast) + "'",
         .key = nameOf(*record),
         .place = placeIn(ast, at),
         .message = "several threads have one here"});
  if (ast.getLangOpts().CPlusPlus)
    return;
  DeclSet<const clang::RecordDecl *> seen;
  for (const clang::Decl *each : ast.getTranslationUnitDecl()->decls()) {
    // (Amendment 31: what is in one that other files may only name.)
    if (const auto *record = llvm::dyn_cast<clang::RecordDecl>(each);
        record != nullptr && record->isThisDeclarationADefinition() &&
        !record->getName().empty() &&
        !sources.isInSystemHeader(record->getLocation()) &&
        llvm::any_of(record->redecls(), [&](const clang::TagDecl *other) {
          return sources.getFileID(
                     sources.getExpansionLoc(other->getLocation())) !=
                 sources.getFileID(
                     sources.getExpansionLoc(record->getLocation()));
        }))
      for (const bool changes : {false, true})
        unit.threadReads.push_back(
            {.subject = llvm::join(
                 kinds.readIn(ast.getCanonicalTagType(record), changes), "\t"),
             .key = (changes ? "=hidden " : "=hidden const ") +
                    record->getName().str(),
             .place = placeIn(ast, record->getLocation()),
             .message = {}});
    const auto *function = llvm::dyn_cast<clang::FunctionDecl>(each);
    if (function == nullptr || !function->doesThisDeclarationHaveABody() ||
        !function->isExternallyVisible())
      continue;
    for (const clang::ParmVarDecl *parameter : function->parameters()) {
      const clang::QualType type = parameter->getType();
      const clang::RecordDecl *record =
          type->isPointerType() ? type->getPointeeType()->getAsRecordDecl()
                                : nullptr;
      if (record == nullptr || record->getDefinition() == nullptr ||
          sources.isInSystemHeader(record->getLocation()) ||
          nameOf(*record).empty() || !seen.insert(record).second ||
          kinds.shareable(ast.getCanonicalTagType(record)))
        continue;
      unit.unsharedStructs.push_back(
          {.subject = {},
           .key = nameOf(*record),
           .place = placeIn(ast, record->getDefinition()->getLocation()),
           .message = "it has no lock, and members that are not '_Atomic'"});
    }
  }
}

void recordThreadReach(const clang::ASTContext &ast, ThreadFacts &facts,
                       SafeUnit &unit) {
  const auto placeOf = [&](clang::SourceLocation at) {
    return placeIn(ast, at);
  };
  // What `function` does that its callers' threads must not.
  const auto uses = [&](const clang::FunctionDecl *function, bool started,
                        SafeUnit::ThreadReach &reach) {
    const ThreadFacts::Reach &found = facts.reach[function];
    if (!found.safe)
      return;
    for (const auto &[used, where] : found.uses) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(used);
      const auto global = variable == nullptr ? facts.globals.end()
                                              : facts.globals.find(variable);
      if (global == facts.globals.end()) {
        if (!started)
          reach.uses.push_back({.message = usedText(*used, function->getName()),
                                .place = placeOf(where),
                                .global = {}});
        continue;
      }
      const GlobalFacts &each = global->second;
      if (each.how == How::Locked || each.how == How::Once)
        continue;
      const auto change =
          llvm::find_if(each.uses, [&](const GlobalFacts::Use &use) {
            return use.in == function && use.how != PlaceUse::Reads;
          });
      const bool changes = change != each.uses.end();
      if (each.how == How::Settled && !changes &&
          !global->first->isExternallyVisible())
        continue;
      if (started && (changes || each.how != How::Settled))
        continue; // (An error of this file.)
      SafeUnit::ThreadReach::Use use;
      use.message = usedText(*used, function->getName());
      use.place = placeOf(changes ? change->at->getExprLoc() : where);
      if (each.how == How::Settled && !changes)
        use.global = global->first->getName().str();
      reach.uses.push_back(std::move(use));
    }
  };
  const auto record = [&](std::string name, clang::SourceLocation at,
                          llvm::ArrayRef<const clang::FunctionDecl *> first,
                          bool started) {
    SafeUnit::ThreadReach reach;
    std::set<std::string> elsewhere;
    std::set<std::string> changed;
    follow(
        facts, first,
        [&](const clang::FunctionDecl *each) {
          uses(each, started, reach);
          const ThreadFacts::Reach &found = facts.reach[each];
          if (!found.safe)
            return;
          for (const auto &[type, where] : found.changes)
            if (changed.insert(type).second)
              reach.changes.push_back({.message = each->getName().str(),
                                       .place = placeOf(where),
                                       .global = type});
        },
        elsewhere);
    if (!started)
      elsewhere.erase(name);
    if (elsewhere.empty() && reach.uses.empty() && reach.changes.empty())
      return;
    reach.name = std::move(name);
    reach.place = placeOf(at);
    reach.started = started;
    reach.calls.assign(elsewhere.begin(), elsewhere.end());
    unit.threadReach.push_back(std::move(reach));
  };
  for (const auto &[start, at] : facts.started)
    record(start->getName().str(), at, {start}, /*started=*/true);
  std::map<std::string, const clang::FunctionDecl *> shared;
  for (const auto &[function, reach] : facts.reach)
    if (function->getIdentifier() != nullptr && function->isExternallyVisible())
      shared.emplace(function->getName().str(), function);
  for (const auto &[name, function] : shared)
    record(name, function->getLocation(), {function}, /*started=*/false);
  for (const auto &[type, functions] : facts.taken) {
    const std::vector<const clang::FunctionDecl *> each(functions.begin(),
                                                        functions.end());
    record("*" + type, each.front()->getLocation(), each, /*started=*/false);
  }
  // The globals that no thread may read without a lock, whatever it sees.
  for (const auto &[variable, global] : facts.globals) {
    if (!variable->isExternallyVisible())
      continue;
    const std::string name = variable->getName().str();
    const auto keeps =
        llvm::find_if(global.uses, [](const GlobalFacts::Use &use) {
          return use.how == PlaceUse::Keeps;
        });
    const auto changes =
        llvm::find_if(global.uses, [](const GlobalFacts::Use &use) {
          return use.how != PlaceUse::Reads;
        });
    if (global.kept.isValid() || keeps != global.uses.end())
      unit.threadKept.push_back(
          {.message = "its address is kept here, and something may change it "
                      "through that while a thread runs: assign to '" +
                      name + "' by its name",
           .place = placeOf(global.kept.isValid() ? global.kept
                                                  : keeps->at->getExprLoc()),
           .global = name});
    else if (!global.checked && changes != global.uses.end())
      unit.threadKept.push_back(
          {.message = "it is changed here, and nothing in the file says that "
                      "others use it: declare '" +
                      name + "' in a header that both include",
           .place = placeOf(changes->at->getExprLoc()),
           .global = name});
  }
}

void checkThreadGlobals(const clang::FunctionDecl &function,
                        const ThreadFacts &facts, const RuleReport &report,
                        FixPlanner *fixes) {
  const auto run = facts.run.find(function.getCanonicalDecl());
  const auto reach = facts.reach.find(function.getCanonicalDecl());
  if (run == facts.run.end() || reach == facts.reach.end())
    return;
  const std::string first = run->second->getName().str();
  const std::string why =
      run->second == function.getCanonicalDecl()
          ? "a thread runs '" + first + "'"
          : "a thread runs '" + first + "', which may call this function";
  for (const auto &[used, at] : reach->second.uses) {
    if (llvm::isa<clang::FunctionDecl>(used)) {
      report(at, rule::ThreadShare, usedText(*used, function.getName()), {},
             why + ": use the form that is given its state ('strtok_r', "
                   "'localtime_r', 'strerror_r', 'rand_r')");
      continue;
    }
    const auto global = facts.globals.find(llvm::cast<clang::VarDecl>(used));
    if (global != facts.globals.end() && global->second.how != How::Open)
      continue;
    if (fixes != nullptr) {
      Want want;
      want.kind = Want::Kind::Const;
      want.declaration = used;
      fixes->want(at, std::move(want));
    }
    clang::SourceLocation where = used->getLocation();
    std::string note = why;
    using Obstacle = GlobalFacts::Obstacle::What;
    const Obstacle obstacle = global == facts.globals.end()
                                  ? Obstacle::None
                                  : global->second.obstacle.what;
    if (obstacle == Obstacle::Address) {
      where = global->second.obstacle.at;
      note += ", which only reads it: that needs no lock where each change is "
              "an assignment to '" +
              used->getName().str() +
              "' by its name, before the thread is started or after it was "
              "joined; here its address is kept";
    } else if (obstacle == Obstacle::Type) {
      note += ", which only reads it: that needs no lock if what it points to "
              "is 'const' or is its own ('WEAVEC_OWNED')";
    } else if (obstacle == Obstacle::Behind) {
      note += ": the lock guards the pointer, but not what it points to, which "
              "is not its own: let the global own that ('WEAVEC_OWNED'), or "
              "keep a copy of what is read from it";
    } else if (used->isExternallyVisible()) {
      note += ": put it in a struct with the lock that guards it, make it "
              "'_Atomic' or 'const', or '_Thread_local' if each thread is to "
              "have its own";
    } else {
      note += ": hold one lock of the file at each use of it ('static "
              "pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;'), make it "
              "'_Atomic' or 'const', or '_Thread_local' if each thread is to "
              "have its own";
    }
    report(at, rule::ThreadShare, usedText(*used, function.getName()), where,
           note);
  }
}

} // namespace weavec::frontend
