//===- SafePairs.cpp - A pointer and its count, side by side --------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
///
/// \file
/// RFC 0042, amendment 51: a pointer and the count that bounds it, which a
/// block sets apart, `v->at = at; memset(at + v->n, 0, …); v->cap = cap;`, as
/// if they stood side by side. The later of the two goes up to the earlier, or
/// the earlier down to the later, where nothing between them can tell: it
/// neither leaves the block, nor names a member that the one that moves reads
/// or sets, nor changes a local that it reads, nor calls anything but the C
/// library's functions on other objects.
///
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"
#include "weavec/Frontend/SafeCheck.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/Builtins.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"

#include <algorithm>
#include <optional>

namespace weavec::frontend {

/// Whether the type of `pointer` says that `count` bounds it.
static bool isBoundedBy(const clang::FieldDecl &pointer,
                        const clang::FieldDecl &count,
                        const clang::ASTContext &ast) {
  return pointer.getType()->isPointerType() &&
         llvm::any_of(annotationsOf(pointer.getType(), ast),
                      [&](const TypeAnnotation &each) {
                        return (each.name == CountedByAnnotation ||
                                each.name == CountedByOrNullAnnotation ||
                                each.name == SizedByAnnotation ||
                                each.name == SizedByOrNullAnnotation) &&
                               each.argument == count.getName();
                      });
}

/// The member that `statement` assigns, if it is an assignment that calls
/// nothing and changes nothing else.
static const clang::MemberExpr *memberSet(const clang::Stmt *statement,
                                          const clang::ASTContext &ast) {
  const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
  if (assign == nullptr || assign->getOpcode() != clang::BO_Assign ||
      assign->getLHS()->HasSideEffects(ast) ||
      assign->getRHS()->HasSideEffects(ast))
    return nullptr;
  return llvm::dyn_cast<clang::MemberExpr>(assign->getLHS()->IgnoreParens());
}

namespace {

/// What an assignment reads and sets.
struct Names {
  llvm::SmallPtrSet<const clang::ValueDecl *, 4> members;
  llvm::SmallPtrSet<const clang::VarDecl *, 4> locals;
  /// The member it sets: nothing has the address of a count, or of a pointer
  /// that one bounds (`field-address`).
  const clang::FieldDecl *set = nullptr;
  /// Only names, members, numbers and what joins them.
  bool plain = true;
};

} // namespace

static void findNames(const clang::Stmt &statement, Names &names) {
  forEachStatement(&statement, [&](const clang::Stmt *each) {
    const auto *e = llvm::dyn_cast<clang::Expr>(each);
    if (e != nullptr &&
        (e->getType().isVolatileQualified() || e->getType()->isAtomicType()))
      names.plain = false;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(each)) {
      names.members.insert(member->getMemberDecl());
    } else if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(each)) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(name->getDecl());
      if (variable == nullptr)
        names.plain =
            names.plain && llvm::isa<clang::EnumConstantDecl>(name->getDecl());
      else if (variable->hasLocalStorage())
        names.locals.insert(variable);
      else
        // (`table.at = at;`, a global whose members are known by name.)
        names.plain = names.plain && variable->getType()->isRecordType();
    } else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each)) {
      names.plain = names.plain && unary->getOpcode() != clang::UO_Deref;
    } else if (llvm::isa<clang::ArraySubscriptExpr>(each)) {
      names.plain = false;
    }
  });
}

/// Whether an object of `type` may have one of the members in it, or be one.
static bool mayHold(clang::QualType type, const Names &names,
                    unsigned depth = 0) {
  type = type.getCanonicalType();
  if (llvm::any_of(names.members, [&](const clang::ValueDecl *each) {
        return each != names.set &&
               each->getType().getCanonicalType().getUnqualifiedType() ==
                   type.getUnqualifiedType();
      }))
    return true;
  if (const auto *array = type->getAsArrayTypeUnsafe())
    return mayHold(array->getElementType(), names, depth);
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr)
    return false;
  record = record->getDefinition();
  return record == nullptr || depth > 6 ||
         llvm::any_of(names.members,
                      [&](const clang::ValueDecl *each) {
                        return each->getDeclContext() == record;
                      }) ||
         llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
           return field->getType()->isRecordType() ||
                          field->getType()->isArrayType()
                      ? mayHold(field->getType(), names, depth + 1)
                      : false;
         });
}

/// Whether `call` is of a function of the C library that only works on what it
/// is given, none of which may be what `names` are in.
static bool leavesAlone(const clang::CallExpr &call, const Names &names,
                        const clang::ASTContext &ast) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  const unsigned builtin = callee == nullptr ? 0 : wrappedBuiltin(*callee);
  if (callee == nullptr)
    return false;
  const auto row = libraryRowOf(*callee, call.getNumArgs());
  if (callee->isNoReturn()) {
    // (Amendment 53: `if (!t->at) abort();`, after which nothing of the
    // program runs. What `exit` runs may read the count.)
    if (!row || !row->entry->exits || row->entry->format ||
        builtin == clang::Builtin::BIexit)
      return false;
  } else if (builtin == 0) {
    // (`__printf_chk`, which a header makes of `printf`.)
    if (!row || row->alias == nullptr)
      return false;
  } else if (ast.BuiltinInfo.isReturnsTwice(builtin)) {
    return false;
  }
  return llvm::none_of(call.arguments(), [&](const clang::Expr *each) {
    const clang::QualType type = each->IgnoreParenCasts()->getType();
    if (type->isFunctionPointerType() || type->isFunctionType())
      return true;
    if (const auto *array = type->getAsArrayTypeUnsafe())
      return mayHold(array->getElementType(), names);
    return type->isPointerType() && (type->isVoidPointerType() ||
                                     mayHold(type->getPointeeType(), names));
  });
}

/// Whether a statement with `names` may stand before `statement` as well as
/// after it. `inLoop`: a `break` stays within what is asked.
// NOLINTNEXTLINE(misc-no-recursion): as deep as the statement.
static bool isApart(const clang::Stmt *statement, const Names &names,
                    const clang::ASTContext &ast, bool inLoop = false) {
  if (statement == nullptr)
    return true;
  // (A statement expression, such as glibc's `assert`, is asked as its
  // statements are.)
  if (llvm::isa<clang::ReturnStmt, clang::GotoStmt, clang::IndirectGotoStmt,
                clang::LabelStmt, clang::AsmStmt, clang::SwitchCase>(statement))
    return false;
  if (llvm::isa<clang::BreakStmt, clang::ContinueStmt>(statement))
    return inLoop;
  const auto writes = [&](const clang::Expr *to) {
    to = to->IgnoreParens();
    if (to->getType().isVolatileQualified() || to->getType()->isAtomicType())
      return false;
    if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(to)) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(name->getDecl());
      return variable != nullptr && !names.locals.contains(variable) &&
             !mayHold(variable->getType(), names);
    }
    // (A member is known by its name, which is asked below.)
    return (llvm::isa<clang::MemberExpr>(to) &&
            !to->getType()->isRecordType()) ||
           !mayHold(to->getType(), names);
  };
  if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(statement);
      op != nullptr && op->isAssignmentOp() && !writes(op->getLHS()))
    return false;
  if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(statement);
      op != nullptr &&
      (op->isIncrementDecrementOp() || op->getOpcode() == clang::UO_AddrOf) &&
      !writes(op->getSubExpr()))
    return false;
  if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement);
      call != nullptr && !leavesAlone(*call, names, ast))
    return false;
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(statement);
      member != nullptr && names.members.contains(member->getMemberDecl()))
    return false;
  if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(statement))
    for (const clang::Decl *each : declared->decls())
      if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
          variable == nullptr || !variable->hasLocalStorage() ||
          variable->getType()->isVariablyModifiedType())
        return false;
  const bool loops =
      llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt>(statement);
  return llvm::all_of(statement->children(), [&](const clang::Stmt *each) {
    return isApart(each, names, ast, inLoop || loops);
  });
}

/// Whether something in `body` has the address of one of the locals.
static bool isAddressed(const clang::Stmt &body, const Names &names) {
  bool found = false;
  forEachStatement(&body, [&](const clang::Stmt *each) {
    const auto *of = llvm::dyn_cast<clang::UnaryOperator>(each);
    if (of == nullptr || of->getOpcode() != clang::UO_AddrOf)
      return;
    const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(
        of->getSubExpr()->IgnoreParenImpCasts());
    const auto *variable =
        name == nullptr ? nullptr
                        : llvm::dyn_cast<clang::VarDecl>(name->getDecl());
    found = found || (variable != nullptr && names.locals.contains(variable) &&
                      !variable->getType()->isRecordType());
  });
  return found;
}

/// The member that `statement` sets, and what it names, if it may move.
static std::optional<Names> movable(const clang::Stmt &statement,
                                    const clang::Stmt &body,
                                    const clang::ASTContext &ast) {
  const clang::MemberExpr *member = memberSet(&statement, ast);
  const auto *field =
      member == nullptr
          ? nullptr
          : llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
  if (field == nullptr)
    return std::nullopt;
  Names names;
  names.set = field;
  findNames(statement, names);
  if (!names.plain || isAddressed(body, names))
    return std::nullopt;
  return names;
}

/// The member that `statement` assigns, whatever it is given.
static const clang::MemberExpr *memberAssigned(const clang::Stmt *statement) {
  const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
  return assign == nullptr || assign->getOpcode() != clang::BO_Assign
             ? nullptr
             : llvm::dyn_cast<clang::MemberExpr>(
                   assign->getLHS()->IgnoreParens());
}

/// Whether `a` and `b` set a pointer and the count that bounds it.
static bool arePair(const clang::Stmt *a, const clang::Stmt *b,
                    const clang::ASTContext &ast) {
  const clang::MemberExpr *one = memberAssigned(a);
  const clang::MemberExpr *other = memberAssigned(b);
  if (one == nullptr || other == nullptr)
    return false;
  const auto *x = llvm::dyn_cast<clang::FieldDecl>(one->getMemberDecl());
  const auto *y = llvm::dyn_cast<clang::FieldDecl>(other->getMemberDecl());
  return x != nullptr && y != nullptr && x->getParent() == y->getParent() &&
         (isBoundedBy(*x, *y, ast) || isBoundedBy(*y, *x, ast)) &&
         isSamePlace(one->getBase(), other->getBase());
}

/// Whether `a` and `b` set the same member of one object.
static bool areAlike(const clang::Stmt *a, const clang::Stmt *b) {
  const clang::MemberExpr *one = memberAssigned(a);
  const clang::MemberExpr *other = memberAssigned(b);
  return one != nullptr && other != nullptr &&
         one->getMemberDecl() == other->getMemberDecl() &&
         isSamePlace(one->getBase(), other->getBase());
}

/// Puts the later statement of each pair in `block` after the earlier, or the
/// earlier before the later.
static void joinPairs(clang::CompoundStmt &block, const clang::Stmt &body,
                      const clang::ASTContext &ast) {
  const llvm::MutableArrayRef<clang::Stmt *> list(block.body_begin(),
                                                  block.size());
  for (std::size_t i = 1; i < list.size(); ++i) {
    const clang::MemberExpr *later = memberSet(list[i], ast);
    if (later == nullptr)
      continue;
    std::size_t j = i;
    while (j > 0 && !arePair(list[j - 1], list[i], ast))
      --j;
    // (`list[j - 1]` is the other one.)
    if (j == 0 || j == i)
      continue;
    // (`v->at = a; v->n = 64; … v->at = b; v->n = 2;`: each has its own.)
    if ((j > 1 && areAlike(list[j - 2], list[i])) ||
        (i + 1 < list.size() && areAlike(list[i + 1], list[j - 1])))
      continue;
    const llvm::ArrayRef<clang::Stmt *> between = list.slice(j, i - j);
    const auto passes = [&](const clang::Stmt &statement) {
      const std::optional<Names> names = movable(statement, body, ast);
      return names && llvm::all_of(between, [&](const clang::Stmt *each) {
               return isApart(each, *names, ast);
             });
    };
    if (passes(*list[i]))
      std::rotate(list.begin() + j, list.begin() + i, list.begin() + i + 1);
    else if (passes(*list[j - 1]))
      std::rotate(list.begin() + j - 1, list.begin() + j, list.begin() + i);
  }
}

// NOLINTNEXTLINE(misc-const-correctness): its body changes
void joinPairs(clang::FunctionDecl &function) {
  const clang::ASTContext &ast = function.getASTContext();
  if (ast.getLangOpts().CPlusPlus || !function.doesThisDeclarationHaveABody())
    return;
  llvm::SmallVector<clang::Stmt *, 32> work{function.getBody()};
  while (!work.empty()) {
    clang::Stmt *statement = work.pop_back_val();
    if (statement == nullptr)
      continue;
    if (auto *block = llvm::dyn_cast<clang::CompoundStmt>(statement))
      joinPairs(*block, *function.getBody(), ast);
    work.append(statement->child_begin(), statement->child_end());
  }
}

} // namespace weavec::frontend
