//===- SafeDrains.cpp - Loops that empty an object --------------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The usual way to release what a queue holds is to take its elements out
// until there are none: `while ((j = queue_pop(q))) job_free(j);`. That
// `q->head` is null then is a promise of `queue_pop`, which no annotation
// says, and where `queue_pop` is in another file its body does not either. The
// loop says what the program means, so the rules believe it, and the compiler
// compares `q->head` with null where the loop ends, if anything rests on it
// (RFC 0043, amendment 372).
//
//===----------------------------------------------------------------------===//

#include "SafeDrains.h"

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/Stmt.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/Casting.h"

#include <optional>
#include <utility>

namespace weavec::frontend {

namespace {

class Drains {
public:
  explicit Drains(const clang::ASTContext &ast) : ast(ast) {}

  void visit(const clang::Stmt &loop, const clang::Expr *condition,
             const clang::Stmt *step, const clang::Stmt *body) {
    const auto *block = llvm::dyn_cast_or_null<clang::CompoundStmt>(body);
    if (condition != nullptr && !isConstant(*condition)) {
      if (step == nullptr && block != nullptr && !block->body_empty())
        step = block->body_back();
      test(loop, loop, *condition, false, step);
      return;
    }
    // `for (;;) { job *j = queue_pop(q); if (!j) break; …`
    const clang::Stmt *before = nullptr;
    if (block != nullptr)
      for (const clang::Stmt *each : block->body()) {
        if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(each)) {
          if (leaves(branch->getThen()) && branch->getElse() == nullptr)
            test(loop, *branch, *branch->getCond(), true, before);
          return;
        }
        if (!llvm::isa<clang::Expr, clang::DeclStmt>(each))
          return;
        before = each;
      }
  }

  std::vector<Drain> found;

private:
  /// The object that `argument` points to: the pointer, or `x` of `&x`.
  [[nodiscard]] static const clang::Expr *
  objectOf(const clang::Expr &argument) {
    const clang::Expr *plain = argument.IgnoreParenCasts();
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(plain);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf)
      return address->getSubExpr()->IgnoreParens();
    return argument.IgnoreParens();
  }
  /// Whether `objectOf` gives the pointer.
  [[nodiscard]] static bool isPointer(const clang::Expr &argument) {
    return objectOf(argument) == argument.IgnoreParens();
  }
  [[nodiscard]] static const clang::RecordDecl *
  recordOf(const clang::Expr &object) {
    const clang::QualType type = object.getType();
    const clang::RecordDecl *record =
        type->isPointerType() ? type->getPointeeType()->getAsRecordDecl()
                              : type->getAsRecordDecl();
    return record == nullptr ? nullptr : record->getDefinition();
  }
  [[nodiscard]] static bool leaves(const clang::Stmt *then) {
    if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(then))
      return block->size() == 1 && leaves(block->body_front());
    return llvm::isa<clang::BreakStmt>(then);
  }
  [[nodiscard]] bool isConstant(const clang::Expr &condition) const {
    clang::Expr::EvalResult value;
    return condition.EvaluateAsInt(value, ast);
  }

  /// The only owner in `record` of blocks of `node`; null for `node`: of
  /// nodes, which have links to nodes.
  [[nodiscard]] const clang::FieldDecl *
  ownerOf(const clang::RecordDecl &record,
          const clang::RecordDecl *node) const {
    const clang::FieldDecl *only = nullptr;
    for (const clang::FieldDecl *field : record.fields()) {
      const clang::QualType type = field->getType();
      if (!type->isPointerType() ||
          !hasAnnotation(annotationsOf(type, ast), OwnedAnnotation))
        continue;
      const clang::RecordDecl *held = type->getPointeeType()->getAsRecordDecl();
      if (held == nullptr)
        continue;
      if (node != nullptr
              ? held->getCanonicalDecl() != node->getCanonicalDecl()
              : held->getDefinition() == nullptr ||
                    llvm::none_of(held->getDefinition()->fields(),
                                  [&](const clang::FieldDecl *link) {
                                    return ownerLink(*link, ast);
                                  }))
        continue;
      if (only != nullptr)
        return nullptr;
      only = field;
    }
    return only;
  }

  /// Whether the loop gives the object to a function that may empty it.
  [[nodiscard]] static bool isGiven(const clang::Stmt &loop,
                                    const clang::Expr &object) {
    bool given = false;
    forEachStatement(&loop, [&](const clang::Stmt *each) {
      if (const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(each))
        given =
            given ||
            llvm::any_of(call->arguments(), [&](const clang::Expr *argument) {
              const clang::QualType type = argument->getType();
              return type->isPointerType() &&
                     !type->getPointeeType().isConstQualified() &&
                     isSamePlace(objectOf(*argument)->IgnoreParenImpCasts(),
                                 object.IgnoreParenImpCasts());
            });
    });
    return given;
  }

  void add(const Drain &drain) {
    if (!drain.object->HasSideEffects(ast))
      found.push_back(drain);
  }

  /// The call that `step`, `j = queue_pop(q)`, gives `variable` the result of.
  [[nodiscard]] static const clang::CallExpr *
  givenBy(const clang::Stmt *step, const clang::Decl &variable) {
    const clang::Expr *value = nullptr;
    if (const auto *declared = llvm::dyn_cast_or_null<clang::DeclStmt>(step)) {
      if (declared->isSingleDecl() && declared->getSingleDecl() == &variable)
        value = llvm::cast<clang::VarDecl>(variable).getInit();
    } else if (const auto *assign =
                   llvm::dyn_cast_or_null<clang::BinaryOperator>(step);
               assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
      const auto *named =
          llvm::dyn_cast<clang::DeclRefExpr>(assign->getLHS()->IgnoreParens());
      if (named != nullptr && named->getDecl() == &variable)
        value = assign->getRHS();
    }
    return value == nullptr
               ? nullptr
               : llvm::dyn_cast<clang::CallExpr>(value->IgnoreParenCasts());
  }

  void test(const clang::Stmt &loop, const clang::Stmt &holder,
            const clang::Expr &condition, bool ends, const clang::Stmt *step) {
    Drain drain{.loop = &loop,
                .holder = &holder,
                .condition = &condition,
                .ends = ends};
    // Whether `condition` is true where `tested` is zero.
    bool whenZero = false;
    const clang::Expr *tested = condition.IgnoreParenImpCasts();
    while (true) {
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(tested);
          unary != nullptr && unary->getOpcode() == clang::UO_LNot) {
        whenZero = !whenZero;
        tested = unary->getSubExpr()->IgnoreParenImpCasts();
        continue;
      }
      const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(tested);
      if (binary == nullptr || !binary->isComparisonOp())
        break;
      const bool zeroRight = isZero(*binary->getRHS());
      const bool zeroLeft = isZero(*binary->getLHS());
      const clang::BinaryOperatorKind op = binary->getOpcode();
      const bool equality = binary->isEqualityOp() && (zeroRight || zeroLeft);
      const bool above =
          (op == clang::BO_GT && zeroRight) || (op == clang::BO_LT && zeroLeft);
      if (!equality && !above)
        return;
      if (op == clang::BO_EQ)
        whenZero = !whenZero;
      tested = (zeroRight ? binary->getLHS() : binary->getRHS())
                   ->IgnoreParenImpCasts();
    }
    // `q->n`, the number of them.
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(tested)) {
      const clang::RecordDecl *record = recordOf(*member->getBase());
      if (whenZero != ends || !member->getType()->isIntegerType() ||
          record == nullptr)
        return;
      drain.object = member->getBase()->IgnoreParens();
      drain.field = ownerOf(*record, nullptr);
      if (drain.field != nullptr && isGiven(loop, *drain.object))
        add(drain);
      return;
    }
    const auto *call = llvm::dyn_cast<clang::CallExpr>(tested);
    if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(tested);
        assign != nullptr && assign->getOpcode() == clang::BO_Assign)
      call =
          llvm::dyn_cast<clang::CallExpr>(assign->getRHS()->IgnoreParenCasts());
    else if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(tested))
      call = givenBy(step, *named->getDecl());
    if (call == nullptr)
      return;
    const bool pointer = call->getType()->isPointerType();
    const clang::RecordDecl *node =
        pointer ? call->getType()->getPointeeType()->getAsRecordDecl()
                : nullptr;
    if (pointer ? node == nullptr || whenZero != ends
                : !call->getType()->isIntegerType())
      return;
    for (const clang::Expr *argument : call->arguments()) {
      if (!argument->getType()->isPointerType())
        continue;
      const clang::Expr *object = objectOf(*argument);
      // (`&j`, where the element goes.)
      if (object->getType()->isPointerType() && !isPointer(*argument))
        continue;
      const clang::RecordDecl *record = recordOf(*object);
      const clang::FieldDecl *field =
          record == nullptr ? nullptr : ownerOf(*record, node);
      if (field == nullptr || (!pointer && !isGiven(loop, *object)))
        continue;
      // (Two objects: which one is empty, nothing says.)
      if (drain.field != nullptr)
        return;
      drain.object = object;
      drain.field = field;
    }
    if (drain.field != nullptr)
      add(drain);
  }

  [[nodiscard]] bool isZero(const clang::Expr &value) const {
    // (`NULL` is `((void *)0)`.)
    const clang::Expr *plain =
        value.getType()->isPointerType() ? value.IgnoreParenCasts() : &value;
    clang::Expr::EvalResult constant;
    return plain->getType()->isIntegerType() &&
           plain->EvaluateAsInt(constant, ast) &&
           constant.Val.getInt().isZero();
  }

  const clang::ASTContext &ast;
};

} // namespace

std::vector<Drain> drainsIn(const clang::Stmt &body,
                            const clang::ASTContext &ast) {
  Drains drains(ast);
  if (ast.getLangOpts().CPlusPlus)
    return {};
  forEachStatement(&body, [&](const clang::Stmt *each) {
    if (const auto *loop = llvm::dyn_cast_or_null<clang::WhileStmt>(each))
      drains.visit(*loop, loop->getCond(), nullptr, loop->getBody());
    else if (const auto *turns = llvm::dyn_cast_or_null<clang::ForStmt>(each))
      drains.visit(*turns, turns->getCond(), turns->getInc(), turns->getBody());
  });
  return std::move(drains.found);
}

/// Whether nothing in `statement` leaves the statements that it is among.
static bool goesOn(const clang::Stmt &statement, bool returns) {
  bool on = true;
  forEachStatement(&statement, [&](const clang::Stmt *each) {
    if (llvm::isa_and_nonnull<clang::GotoStmt, clang::IndirectGotoStmt,
                              clang::LabelStmt, clang::BreakStmt,
                              clang::ContinueStmt>(each) ||
        (!returns && llvm::isa_and_nonnull<clang::ReturnStmt>(each)))
      on = false;
  });
  return on;
}

bool alwaysReaches(const clang::Stmt &loop, const clang::Stmt *use,
                   bool returns, const clang::ParentMap &parents) {
  // (One that leaves the loop before it has ended is not among these paths,
  // but a loop around it would come back to it.)
  const clang::Stmt *at = &loop;
  while (const clang::Stmt *around = parents.getParent(at)) {
    if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(around)) {
      const auto *const from = llvm::find(block->body(), at);
      for (const clang::Stmt *each :
           llvm::make_range(std::next(from), block->body_end())) {
        if (each == use ||
            (llvm::isa<clang::ReturnStmt>(each) && (returns || use == nullptr)))
          return true;
        if (use != nullptr &&
            llvm::isa<clang::Expr, clang::ReturnStmt, clang::DeclStmt>(each)) {
          bool within = false;
          forEachStatement(each, [&](const clang::Stmt *part) {
            within = within || part == use;
          });
          if (within)
            return true;
        }
        if (!goesOn(*each, returns))
          return false;
      }
      if (use == block)
        return true;
    } else if (!llvm::isa<clang::IfStmt>(around)) {
      return false;
    }
    at = around;
  }
  return use == nullptr || returns;
}

} // namespace weavec::frontend
