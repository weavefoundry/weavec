//===- SafeSpelling.cpp - Parentheses that say nothing --------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0043 amendment 156: a macro writes parentheses around each of its
// arguments, and `&(*p)` for `p`. They are taken out of the body of a C
// function once Clang has built it, so that the rules see one tree for one
// meaning. What the source says at an expression then may have half a pair,
// which the functions here give back.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Lex/Lexer.h"

#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Path.h"

namespace weavec::frontend {

/// What `statement` is with no parentheses around it, and with no `&*` or `*&`
/// before it; null when there are none.
static clang::Stmt *withoutEffect(clang::Stmt *statement) {
  if (auto *paren = llvm::dyn_cast_or_null<clang::ParenExpr>(statement))
    return paren->getSubExpr();
  const auto *outer = llvm::dyn_cast_or_null<clang::UnaryOperator>(statement);
  if (outer == nullptr || (outer->getOpcode() != clang::UO_AddrOf &&
                           outer->getOpcode() != clang::UO_Deref))
    return nullptr;
  const auto *inner =
      llvm::dyn_cast<clang::UnaryOperator>(outer->getSubExpr()->IgnoreParens());
  if (inner == nullptr || inner->getOpcode() == outer->getOpcode() ||
      (inner->getOpcode() != clang::UO_AddrOf &&
       inner->getOpcode() != clang::UO_Deref))
    return nullptr;
  clang::Expr *same = inner->getSubExpr()->IgnoreParens();
  if (same->getType() != outer->getType() ||
      same->getValueKind() != outer->getValueKind())
    return nullptr;
  return same;
}

/// `(*p).n` as `p->n`. (What the source says of it has the `(*` still:
/// `balanced`.)
static void dropDereference(clang::Stmt *statement) {
  auto *member = llvm::dyn_cast<clang::MemberExpr>(statement);
  if (member == nullptr || member->isArrow())
    return;
  const auto *of =
      llvm::dyn_cast<clang::UnaryOperator>(member->getBase()->IgnoreParens());
  if (of == nullptr || of->getOpcode() != clang::UO_Deref)
    return;
  member->setBase(of->getSubExpr()->IgnoreParens());
  member->setArrow(true);
}

/// `(void)(p->n = q);`, where a statement stands, as `p->n = q;`, and a call
/// so.
static clang::Stmt *withoutVoid(clang::Stmt *statement) {
  const auto *cast = llvm::dyn_cast_or_null<clang::CStyleCastExpr>(statement);
  if (cast == nullptr || cast->getCastKind() != clang::CK_ToVoid)
    return nullptr;
  auto *value =
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      const_cast<clang::Expr *>(cast->getSubExpr()->IgnoreParens());
  const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(value);
  const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(value);
  return llvm::isa<clang::CallExpr>(value) ||
                 (binary != nullptr && binary->isAssignmentOp()) ||
                 (unary != nullptr && unary->isIncrementDecrementOp())
             ? value
             : nullptr;
}

// NOLINTNEXTLINE(misc-no-recursion): as deep as the expression.
bool isSamePlace(const clang::Expr *a, const clang::Expr *b) {
  a = a->IgnoreParenImpCasts();
  b = b->IgnoreParenImpCasts();
  if (a->getStmtClass() != b->getStmtClass() ||
      a->getType().isVolatileQualified())
    return false;
  if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(a))
    return name->getDecl() == llvm::cast<clang::DeclRefExpr>(b)->getDecl();
  if (const auto *number = llvm::dyn_cast<clang::IntegerLiteral>(a))
    return llvm::APInt::isSameValue(
        number->getValue(), llvm::cast<clang::IntegerLiteral>(b)->getValue());
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(a)) {
    const auto *other = llvm::cast<clang::MemberExpr>(b);
    return member->getMemberDecl() == other->getMemberDecl() &&
           isSamePlace(member->getBase(), other->getBase());
  }
  if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(a)) {
    const auto *other = llvm::cast<clang::ArraySubscriptExpr>(b);
    return isSamePlace(element->getBase(), other->getBase()) &&
           isSamePlace(element->getIdx(), other->getIdx());
  }
  const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(a);
  return unary != nullptr && unary->getOpcode() == clang::UO_Deref &&
         llvm::cast<clang::UnaryOperator>(b)->getOpcode() == clang::UO_Deref &&
         isSamePlace(unary->getSubExpr(),
                     llvm::cast<clang::UnaryOperator>(b)->getSubExpr());
}

/// `i = i + 1` and `i += 1`, whose value nothing reads, as `i++`.
static clang::Stmt *asStep(clang::Stmt *statement,
                           const clang::ASTContext &ast) {
  const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(statement);
  if (assign == nullptr)
    return nullptr;
  const clang::QualType type = assign->getLHS()->getType();
  if (type.isVolatileQualified() || type->isBooleanType() ||
      !(type->isIntegerType() || type->isPointerType()) ||
      type->isEnumeralType())
    return nullptr;
  clang::BinaryOperatorKind kind = assign->getOpcode();
  const clang::Expr *by = assign->getRHS()->IgnoreParenImpCasts();
  if (kind == clang::BO_Assign) {
    const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(by);
    if (sum == nullptr || !isSamePlace(assign->getLHS(), sum->getLHS()))
      return nullptr;
    kind = sum->getOpcode();
    by = sum->getRHS()->IgnoreParenImpCasts();
  }
  const auto *one = llvm::dyn_cast<clang::IntegerLiteral>(by);
  const bool up = kind == clang::BO_Add || kind == clang::BO_AddAssign;
  if (one == nullptr || !one->getValue().isOne() ||
      (!up && kind != clang::BO_Sub && kind != clang::BO_SubAssign))
    return nullptr;
  return clang::UnaryOperator::Create(
      ast, assign->getLHS(), up ? clang::UO_PostInc : clang::UO_PostDec,
      type.getUnqualifiedType(), clang::VK_PRValue, clang::OK_Ordinary,
      assign->getEndLoc(), type->isSignedIntegerType(),
      clang::FPOptionsOverride());
}

/// Whether a `continue` below `statement` is of the loop that it is the body
/// of, or, with `breaks`, a `break`.
// NOLINTNEXTLINE(misc-no-recursion): as deep as the program nests.
static bool leavesLoop(const clang::Stmt *statement, bool breaks) {
  if (statement == nullptr)
    return false;
  if (llvm::isa<clang::ContinueStmt>(statement) ||
      (llvm::isa<clang::BreakStmt>(statement) && breaks))
    return true;
  if (llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt>(statement))
    return false;
  return llvm::any_of(statement->children(), [&](const clang::Stmt *child) {
    return leavesLoop(child,
                      breaks && !llvm::isa<clang::SwitchStmt>(statement));
  });
}

/// Whether `expression` reads `variable`.
// NOLINTNEXTLINE(misc-no-recursion): as deep as the expression.
static bool mentions(const clang::Stmt *expression,
                     const clang::ValueDecl *variable) {
  if (expression == nullptr)
    return false;
  const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(expression);
  return (name != nullptr && name->getDecl() == variable) ||
         llvm::any_of(expression->children(), [&](const clang::Stmt *child) {
           return mentions(child, variable);
         });
}

/// `while (i < n) { …; i++; }` as `for (; i < n; i++) { … }`, and a `for` that
/// steps so.
static clang::Stmt *asCounted(clang::Stmt *statement,
                              const clang::ASTContext &ast) {
  auto *loop = llvm::dyn_cast_or_null<clang::WhileStmt>(statement);
  auto *already = llvm::dyn_cast_or_null<clang::ForStmt>(statement);
  if (loop == nullptr && (already == nullptr || already->getInc() != nullptr))
    return nullptr;
  if ((loop != nullptr ? loop->getConditionVariable()
                       : already->getConditionVariable()) != nullptr)
    return nullptr;
  clang::Expr *condition =
      loop != nullptr ? loop->getCond() : already->getCond();
  auto *body = llvm::dyn_cast<clang::CompoundStmt>(
      loop != nullptr ? loop->getBody() : already->getBody());
  if (body == nullptr || body->size() < 2)
    return nullptr;
  auto *step = llvm::dyn_cast<clang::UnaryOperator>(body->body_back());
  const auto *counter = step == nullptr || !step->isIncrementDecrementOp()
                            ? nullptr
                            : llvm::dyn_cast<clang::DeclRefExpr>(
                                  step->getSubExpr()->IgnoreParens());
  if (counter == nullptr || !mentions(condition, counter->getDecl()) ||
      leavesLoop(body, /*breaks=*/false))
    return nullptr;
  const llvm::SmallVector<clang::Stmt *, 8> rest(body->body_begin(),
                                                 body->body_end() - 1);
  clang::Stmt *shorter = clang::CompoundStmt::Create(
      ast, rest, body->getStoredFPFeaturesOrDefault(), body->getLBracLoc(),
      body->getRBracLoc());
  const clang::SourceLocation at =
      loop != nullptr ? loop->getWhileLoc() : already->getForLoc();
  return new (ast) clang::ForStmt(
      ast, already == nullptr ? nullptr : already->getInit(), condition,
      nullptr, step, shorter, at,
      loop != nullptr ? loop->getLParenLoc() : already->getLParenLoc(),
      loop != nullptr ? loop->getRParenLoc() : already->getRParenLoc());
}

/// Whether `&variable` stands below `statement`.
// NOLINTNEXTLINE(misc-no-recursion): as deep as the program nests.
static bool takesAddress(const clang::Stmt *statement,
                         const clang::VarDecl &variable) {
  if (statement == nullptr)
    return false;
  if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(statement);
      unary != nullptr && unary->getOpcode() == clang::UO_AddrOf)
    if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(
            unary->getSubExpr()->IgnoreParens()))
      return name->getDecl() == &variable;
  return llvm::any_of(statement->children(), [&](const clang::Stmt *child) {
    return takesAddress(child, variable);
  });
}

/// Whether `declared` declares numbers, whose addresses nothing in `block`
/// takes: when they end says nothing then.
static bool onlyNumbers(const clang::DeclStmt &declared,
                        const clang::CompoundStmt &block) {
  return llvm::all_of(declared.decls(), [&](const clang::Decl *each) {
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
    return variable != nullptr && variable->hasLocalStorage() &&
           variable->getType()->isIntegerType() &&
           !variable->getType().isVolatileQualified() &&
           !takesAddress(&block, *variable);
  });
}

/// The block of `{ p->n = q; }`, or of a macro's
/// `do { free(p); p = NULL; } while (0)`, which declares at most numbers.
static const clang::CompoundStmt *plainBlock(const clang::Stmt *statement,
                                             const clang::ASTContext &ast) {
  const auto *block = llvm::dyn_cast<clang::CompoundStmt>(statement);
  return block != nullptr && !block->hasStoredFPFeatures() &&
                 llvm::all_of(block->body(),
                              [&](const clang::Stmt *each) {
                                const auto *declared =
                                    llvm::dyn_cast<clang::DeclStmt>(each);
                                return declared == nullptr ||
                                       onlyNumbers(*declared, *block);
                              }) &&
                 !ast.getLangOpts().CPlusPlus
             ? block
             : nullptr;
}

/// What `do … while (0)` runs, once; null for another statement, and where it
/// declares a local that ends with it.
static clang::Stmt *runOnce(clang::Stmt *statement,
                            const clang::ASTContext &ast) {
  auto *loop = llvm::dyn_cast_or_null<clang::DoStmt>(statement);
  if (loop == nullptr)
    return nullptr;
  const auto *zero = llvm::dyn_cast<clang::IntegerLiteral>(
      loop->getCond()->IgnoreParenImpCasts());
  if (zero == nullptr || !zero->getValue().isZero() ||
      leavesLoop(loop->getBody(), /*breaks=*/true))
    return nullptr;
  if (!llvm::isa<clang::CompoundStmt>(loop->getBody()))
    return loop->getBody();
  const clang::CompoundStmt *block = plainBlock(loop->getBody(), ast);
  if (block == nullptr)
    return nullptr;
  return block->size() == 1 && !llvm::isa<clang::DeclStmt>(block->body_front())
             // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
             ? const_cast<clang::Stmt *>(block->body_front())
             : loop->getBody();
}

/// Whether `expression` has a call.
// NOLINTNEXTLINE(misc-no-recursion): as deep as the expression.
static bool calls(const clang::Stmt *expression) {
  return expression != nullptr &&
         (llvm::isa<clang::CallExpr>(expression) ||
          llvm::any_of(expression->children(),
                       [](const clang::Stmt *child) { return calls(child); }));
}

/// `value`, which `like` was before it was converted, converted as that was.
// NOLINTNEXTLINE(misc-no-recursion): as many conversions as there are.
static clang::Expr *convertedAs(const clang::Expr *like,
                                const clang::Expr *given, clang::Expr *value,
                                const clang::ASTContext &ast) {
  if (like == given)
    return value;
  const auto *cast = llvm::cast<clang::ImplicitCastExpr>(like);
  return clang::ImplicitCastExpr::Create(
      ast, cast->getType(), cast->getCastKind(),
      convertedAs(cast->getSubExpr(), given, value, ast), nullptr,
      cast->getValueKind(), clang::FPOptionsOverride());
}

/// Whether `type` is a struct, or a union, that holds owners.
static bool isOwningRecord(clang::QualType type, const clang::ASTContext &ast) {
  return type->isRecordType() && ownsWithin(type, ast);
}

/// Another expression for the place `of`, `r` or `p->r`; null where it is not
/// named so.
// NOLINTNEXTLINE(misc-no-recursion): as many members as it names.
static clang::Expr *samePlace(const clang::Expr *of,
                              const clang::ASTContext &ast) {
  if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(of))
    return clang::DeclRefExpr::Create(
        ast, clang::NestedNameSpecifierLoc(), clang::SourceLocation(),
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        const_cast<clang::ValueDecl *>(name->getDecl()),
        /*RefersToEnclosingVariableOrCapture=*/false, name->getLocation(),
        name->getType(), name->getValueKind());
  if (const auto *read = llvm::dyn_cast<clang::ImplicitCastExpr>(of)) {
    clang::Expr *from = read->getCastKind() == clang::CK_LValueToRValue
                            ? samePlace(read->getSubExpr(), ast)
                            : nullptr;
    return from == nullptr
               ? nullptr
               : clang::ImplicitCastExpr::Create(
                     ast, read->getType(), read->getCastKind(), from, nullptr,
                     read->getValueKind(), clang::FPOptionsOverride());
  }
  const auto *member = llvm::dyn_cast<clang::MemberExpr>(of);
  clang::Expr *base =
      member == nullptr ? nullptr : samePlace(member->getBase(), ast);
  return base == nullptr
             ? nullptr
             : clang::MemberExpr::Create(
                   ast, base, member->isArrow(), member->getOperatorLoc(),
                   clang::NestedNameSpecifierLoc(), clang::SourceLocation(),
                   member->getMemberDecl(), member->getFoundDecl(),
                   member->getMemberNameInfo(), nullptr, member->getType(),
                   member->getValueKind(), member->getObjectKind(),
                   member->isNonOdrUse());
}

/// Amendment 362: what gives the place `to` the struct `value`; for `c ? a :
/// b`, of structs with owners, `if (c) to = a; else to = b;`. Null where `to`
/// is not one that can be said twice.
// NOLINTNEXTLINE(misc-no-recursion): as many choices as the value has.
static clang::Stmt *givenApart(const clang::Expr *to, clang::Expr *value,
                               clang::SourceLocation at,
                               const clang::ASTContext &ast) {
  const auto *choice =
      llvm::dyn_cast<clang::ConditionalOperator>(value->IgnoreParens());
  if (choice == nullptr) {
    clang::Expr *place = samePlace(to, ast);
    return place == nullptr
               ? nullptr
               : clang::BinaryOperator::Create(
                     ast, place, value, clang::BO_Assign,
                     to->getType().getUnqualifiedType(), clang::VK_PRValue,
                     clang::OK_Ordinary, at, clang::FPOptionsOverride());
  }
  clang::Stmt *first = givenApart(to, choice->getTrueExpr(), at, ast);
  clang::Stmt *second = givenApart(to, choice->getFalseExpr(), at, ast);
  return first == nullptr || second == nullptr
             ? nullptr
             : clang::IfStmt::Create(ast, at, clang::IfStatementKind::Ordinary,
                                     nullptr, nullptr, choice->getCond(), at,
                                     at, first, choice->getColonLoc(), second);
}

/// Adds `r = c ? a : b;`, or `struct s r = c ? a : b;`, to `all` with a way for
/// each (`givenApart`), if `statement` is one.
static bool choiceApart(clang::Stmt *statement, const clang::ASTContext &ast,
                        std::vector<clang::Stmt *> &all) {
  const auto chooses = [&](const clang::Expr *value) {
    return value != nullptr &&
           llvm::isa<clang::ConditionalOperator>(value->IgnoreParens()) &&
           isOwningRecord(value->getType(), ast);
  };
  if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement)) {
    if (assign->getOpcode() != clang::BO_Assign || !chooses(assign->getRHS()))
      return false;
    clang::Stmt *apart =
        givenApart(assign->getLHS()->IgnoreParens(), assign->getRHS(),
                   assign->getOperatorLoc(), ast);
    if (apart != nullptr)
      all.push_back(apart);
    return apart != nullptr;
  }
  const auto *declared = llvm::dyn_cast<clang::DeclStmt>(statement);
  auto *local =
      declared == nullptr || !declared->isSingleDecl()
          ? nullptr
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          : const_cast<clang::VarDecl *>(
                llvm::dyn_cast<clang::VarDecl>(declared->getSingleDecl()));
  if (local == nullptr || !local->hasLocalStorage() ||
      local->getType().isConstQualified() || !chooses(local->getInit()))
    return false;
  const clang::Expr *name = clang::DeclRefExpr::Create(
      ast, clang::NestedNameSpecifierLoc(), clang::SourceLocation(), local,
      /*RefersToEnclosingVariableOrCapture=*/false, local->getLocation(),
      local->getType(), clang::VK_LValue);
  clang::Stmt *apart =
      givenApart(name, local->getInit(), local->getLocation(), ast);
  local->setInit(nullptr);
  all.push_back(statement);
  all.push_back(apart);
  return true;
}

/// `return a && f(b);` as `if (!a) return 0; return f(b);`, `return a || f(b);`
/// and `return a ? f(b) : c;` so too: what the function did with each result
/// is known then. Null for another statement.
static std::pair<clang::Stmt *, clang::ReturnStmt *>
returnApart(const clang::Stmt *statement, const clang::ASTContext &ast) {
  const auto *given = llvm::dyn_cast<clang::ReturnStmt>(statement);
  if (given == nullptr || given->getRetValue() == nullptr)
    return {};
  const clang::Expr *value = given->getRetValue();
  const clang::Expr *chosen = value;
  while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(chosen))
    chosen = cast->getSubExpr();
  const clang::SourceLocation at = given->getReturnLoc();
  const auto gives = [&](clang::Expr *result) {
    return clang::ReturnStmt::Create(ast, at, result, nullptr);
  };
  const auto branch = [&](clang::Expr *condition, clang::Stmt *then) {
    return clang::IfStmt::Create(ast, at, clang::IfStatementKind::Ordinary,
                                 nullptr, nullptr, condition, at, at, then);
  };
  const auto opposite = [&](clang::Expr *of) {
    return clang::UnaryOperator::Create(
        ast, of, clang::UO_LNot, ast.getLogicalOperationType(),
        clang::VK_PRValue, clang::OK_Ordinary, of->getBeginLoc(),
        /*CanOverflow=*/false, clang::FPOptionsOverride());
  };
  if (const auto *choice = llvm::dyn_cast<clang::ConditionalOperator>(chosen)) {
    if (!choice->isPRValue() ||
        (!calls(choice) && !isOwningRecord(choice->getType(), ast)))
      return {};
    return {
        branch(choice->getCond(),
               gives(convertedAs(value, chosen, choice->getTrueExpr(), ast))),
        gives(convertedAs(value, chosen, choice->getFalseExpr(), ast))};
  }
  const auto *both = llvm::dyn_cast<clang::BinaryOperator>(chosen);
  if (both == nullptr || !both->isLogicalOp() || !calls(both->getRHS()))
    return {};
  const bool either = both->getOpcode() == clang::BO_LOr;
  clang::Expr *first = both->getLHS();
  clang::Expr *second = both->getRHS();
  const clang::QualType number = both->getType();
  clang::Expr *constant =
      convertedAs(value, chosen,
                  clang::IntegerLiteral::Create(
                      ast, llvm::APInt(ast.getIntWidth(number), either ? 1 : 0),
                      number, at),
                  ast);
  // (The value is 0 or 1, whatever the second operand's is.)
  clang::Expr *result = second;
  if (!second->getType()->isBooleanType()) {
    if (!second->isKnownToHaveBooleanValue() ||
        !clang::ASTContext::hasSameType(second->getType(), number))
      result = opposite(opposite(second));
    result = convertedAs(value, chosen, result, ast);
  } else if (!value->getType()->isBooleanType()) {
    result =
        convertedAs(value, chosen,
                    clang::ImplicitCastExpr::Create(
                        ast, number, clang::CK_IntegralCast, second, nullptr,
                        clang::VK_PRValue, clang::FPOptionsOverride()),
                    ast);
  }
  return {branch(either ? first : opposite(first), gives(constant)),
          gives(result)};
}

/// `a = b, c = d;`: each of them, a statement of its own.
// NOLINTNEXTLINE(misc-no-recursion): as many as the statement has.
static void eachOf(clang::Stmt *statement, const clang::ASTContext &ast,
                   std::vector<clang::Stmt *> &all) {
  if (const auto [first, rest] = returnApart(statement, ast);
      first != nullptr) {
    all.push_back(first);
    eachOf(rest, ast, all);
    return;
  }
  if (choiceApart(statement, ast, all))
    return;
  if (const auto *both = llvm::dyn_cast<clang::BinaryOperator>(statement);
      both != nullptr && both->getOpcode() == clang::BO_Comma) {
    eachOf(both->getLHS()->IgnoreParens(), ast, all);
    eachOf(both->getRHS()->IgnoreParens(), ast, all);
    return;
  }
  all.push_back(statement);
}

/// What gives `counter` its first value, in `statement`: the initializer of
/// its declaration, or what is assigned to it.
static clang::Expr *startOf(const clang::VarDecl &counter,
                            clang::Stmt *statement) {
  if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(statement))
    return declared->isSingleDecl() && declared->getSingleDecl() == &counter &&
                   counter.hasLocalStorage() &&
                   !counter.getType().isConstQualified()
               // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
               ? const_cast<clang::Expr *>(counter.getInit())
               : nullptr;
  const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
  const auto *name = assign == nullptr ? nullptr
                                       : llvm::dyn_cast<clang::DeclRefExpr>(
                                             assign->getLHS()->IgnoreParens());
  return name != nullptr && assign->getOpcode() == clang::BO_Assign &&
                 name->getDecl() == &counter &&
                 !mentions(assign->getRHS(), &counter)
             ? assign->getRHS()
             : nullptr;
}

/// `i = 0; for (; i < n; i++)`, which a `while` was, as `for (i = 0; …)`.
static bool startInLoops(std::vector<clang::Stmt *> &all,
                         const clang::ASTContext &ast) {
  bool changed = false;
  for (std::size_t at = 1; at < all.size(); ++at) {
    auto *loop = llvm::dyn_cast<clang::ForStmt>(all[at]);
    const auto *step =
        loop == nullptr || loop->getInit() != nullptr
            ? nullptr
            : llvm::dyn_cast_or_null<clang::UnaryOperator>(loop->getInc());
    const auto *named = step == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::DeclRefExpr>(
                                  step->getSubExpr()->IgnoreParens());
    auto *counter =
        named == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::VarDecl>(
                  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
                  const_cast<clang::ValueDecl *>(named->getDecl()));
    if (counter == nullptr || !(counter->getType()->isIntegerType() ||
                                counter->getType()->isPointerType()))
      continue;
    const auto declares = [&](const clang::Stmt *statement) {
      const auto *declared = llvm::dyn_cast<clang::DeclStmt>(statement);
      return declared != nullptr &&
             llvm::is_contained(declared->decls(), counter);
    };
    std::size_t before = at - 1;
    while (before > 0 && !declares(all[before]) &&
           !mentions(all[before], counter) &&
           !llvm::isa<clang::LabelStmt, clang::SwitchCase>(all[before]))
      --before;
    clang::Expr *start = startOf(*counter, all[before]);
    if (start == nullptr ||
        (before + 1 != at &&
         !llvm::isa<clang::IntegerLiteral>(start->IgnoreParenImpCasts())))
      continue;
    clang::Stmt *first = all[before];
    if (declares(first)) {
      counter->setInit(nullptr);
      auto *place = clang::DeclRefExpr::Create(
          ast, clang::NestedNameSpecifierLoc(), clang::SourceLocation(),
          counter, /*RefersToEnclosingVariableOrCapture=*/false,
          counter->getLocation(), counter->getType(), clang::VK_LValue);
      first = clang::BinaryOperator::Create(
          ast, place, start, clang::BO_Assign,
          counter->getType().getUnqualifiedType(), clang::VK_PRValue,
          clang::OK_Ordinary, counter->getLocation(),
          clang::FPOptionsOverride());
    } else {
      all[before] = nullptr;
    }
    all[at] = new (ast) clang::ForStmt(
        ast, first, loop->getCond(), loop->getConditionVariable(),
        loop->getInc(), loop->getBody(), loop->getForLoc(),
        loop->getLParenLoc(), loop->getRParenLoc());
    std::erase(all, nullptr);
    changed = true;
  }
  return changed;
}

/// The statements of `block`, each on its own; null if they are already.
/// `valued`: the last has the value of a statement expression.
static clang::Stmt *eachApart(const clang::CompoundStmt &block, bool valued,
                              const clang::ASTContext &ast,
                              std::vector<clang::SourceRange> &joined) {
  std::vector<clang::Stmt *> all;
  bool changed = false;
  for (clang::Stmt *each : block.body()) {
    if (const clang::CompoundStmt *plain = valued && each == block.body_back()
                                               ? nullptr
                                               : plainBlock(each, ast)) {
      llvm::append_range(all, plain->body());
      changed = true;
      continue;
    }
    // (Behind a label too.)
    clang::Stmt *labeled = nullptr;
    clang::Stmt *within = each;
    while (llvm::isa<clang::LabelStmt, clang::SwitchCase>(within)) {
      labeled = within;
      within = llvm::isa<clang::LabelStmt>(within)
                   ? llvm::cast<clang::LabelStmt>(within)->getSubStmt()
                   : llvm::cast<clang::SwitchCase>(within)->getSubStmt();
    }
    std::vector<clang::Stmt *> parts;
    const clang::CompoundStmt *plain =
        labeled == nullptr ? nullptr : plainBlock(within, ast);
    if (plain != nullptr && plain->size() == 1 &&
        (!valued || each != block.body_back()))
      llvm::append_range(parts, plain->body());
    else
      eachOf(within, ast, parts);
    if (parts.size() == 1 && parts.front() == within) {
      all.push_back(each);
      continue;
    }
    changed = true;
    if (parts.size() > 1)
      joined.push_back(within->getSourceRange());
    if (labeled != nullptr) {
      for (clang::Stmt *&child : labeled->children())
        if (child == within)
          child = parts.front();
      parts.front() = each;
    }
    llvm::append_range(all, parts);
  }
  changed = startInLoops(all, ast) || changed;
  return !changed ? nullptr
                  : clang::CompoundStmt::Create(
                        ast, all, block.getStoredFPFeaturesOrDefault(),
                        block.getLBracLoc(), block.getRBracLoc());
}

/// `while (n) next = n->next, free(n), n = next;`: with a block.
static clang::Stmt *asBlock(clang::Stmt *statement,
                            const clang::ASTContext &ast,
                            std::vector<clang::SourceRange> &joined) {
  std::vector<clang::Stmt *> all;
  eachOf(statement, ast, all);
  if (all.size() < 2)
    return nullptr;
  // (A fix before it would need the braces.)
  const clang::SourceLocation begin = statement->getBeginLoc();
  joined.emplace_back(begin.isFileID() ? begin.getLocWithOffset(-1) : begin,
                      statement->getEndLoc());
  return clang::CompoundStmt::Create(ast, all, clang::FPOptionsOverride(),
                                     begin, statement->getEndLoc());
}

/// `if (p) ; else f();` as `if (!p) f();`.
static clang::Stmt *withNoElse(clang::Stmt *statement,
                               const clang::ASTContext &ast) {
  auto *branch = llvm::dyn_cast_or_null<clang::IfStmt>(statement);
  if (branch == nullptr || branch->getElse() == nullptr ||
      branch->getInit() != nullptr ||
      branch->getConditionVariable() != nullptr ||
      branch->getStatementKind() != clang::IfStatementKind::Ordinary)
    return nullptr;
  const auto *block = llvm::dyn_cast<clang::CompoundStmt>(branch->getThen());
  if (!llvm::isa<clang::NullStmt>(branch->getThen()) &&
      (block == nullptr || !block->body_empty()))
    return nullptr;
  clang::Expr *condition = clang::UnaryOperator::Create(
      ast, branch->getCond(), clang::UO_LNot, ast.getLogicalOperationType(),
      clang::VK_PRValue, clang::OK_Ordinary, branch->getCond()->getBeginLoc(),
      /*CanOverflow=*/false, clang::FPOptionsOverride());
  return clang::IfStmt::Create(ast, branch->getIfLoc(),
                               clang::IfStatementKind::Ordinary, nullptr,
                               nullptr, condition, branch->getLParenLoc(),
                               branch->getRParenLoc(), branch->getElse());
}

/// Whether the statement or the expression `child` of `parent` is there for
/// what it does, and nothing reads its value.
static bool isOnlyDone(const clang::Stmt &parent, const clang::Stmt *child) {
  if (const auto *loop = llvm::dyn_cast<clang::ForStmt>(&parent))
    return child == loop->getInc() || child == loop->getInit() ||
           child == loop->getBody();
  if (const auto *loop = llvm::dyn_cast<clang::WhileStmt>(&parent))
    return child == loop->getBody();
  if (const auto *loop = llvm::dyn_cast<clang::DoStmt>(&parent))
    return child == loop->getBody();
  if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(&parent))
    return child == branch->getThen() || child == branch->getElse();
  if (const auto *both = llvm::dyn_cast<clang::BinaryOperator>(&parent))
    return both->getOpcode() == clang::BO_Comma && child == both->getLHS();
  return llvm::isa<clang::CompoundStmt, clang::LabelStmt, clang::SwitchCase>(
      parent);
}

/// Whether the place `read`, which an expression reads, may be `target`, which
/// is assigned.
static bool mayBeTarget(const clang::Expr *read, const clang::Expr *target) {
  if (!clang::ASTContext::hasSameUnqualifiedType(
          read->getType().getCanonicalType(),
          target->getType().getCanonicalType()))
    return false;
  const auto *one = llvm::dyn_cast<clang::MemberExpr>(read);
  const auto *other = llvm::dyn_cast<clang::MemberExpr>(target);
  if (one != nullptr && other != nullptr) {
    const auto *field = llvm::dyn_cast<clang::FieldDecl>(one->getMemberDecl());
    return field == nullptr || one->getMemberDecl() == other->getMemberDecl() ||
           field->getParent()->isUnion();
  }
  const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(read);
  const auto *local = name == nullptr
                          ? nullptr
                          : llvm::dyn_cast<clang::VarDecl>(name->getDecl());
  // (Its address is given to nothing that a member could be.)
  return local == nullptr || !local->hasLocalStorage() || other == nullptr;
}

/// Whether finding the place `where` reads what may be `target`.
static bool readsTarget(const clang::Stmt *where, const clang::Expr *target) {
  if (where == nullptr)
    return false;
  const auto *load = llvm::dyn_cast<clang::ImplicitCastExpr>(where);
  return (load != nullptr && load->getCastKind() == clang::CK_LValueToRValue &&
          mayBeTarget(load->getSubExpr()->IgnoreParens(), target)) ||
         llvm::any_of(where->children(), [&](const clang::Stmt *child) {
           return readsTarget(child, target);
         });
}

/// RFC 0043, amendment 349: `w->root = w->focus = make();` as `w->focus =
/// w->root = make();`, where the first is the owner: what the call made goes to
/// it, and the other reads it there. Null for anything else.
static clang::Stmt *ownerFirst(const clang::Stmt *statement,
                               const clang::ASTContext &ast) {
  const auto assignOf = [](const clang::Stmt *each) {
    const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(each);
    return assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
                   assign->getType()->isPointerType()
               ? assign
               : nullptr;
  };
  const auto *outer = assignOf(statement);
  const auto *inner =
      outer == nullptr ? nullptr : assignOf(outer->getRHS()->IgnoreParens());
  // (`l->head = l->tail = NULL;` gives neither a block.)
  if (inner == nullptr ||
      inner->getRHS()->isNullPointerConstant(
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          const_cast<clang::ASTContext &>(ast),
          clang::Expr::NPC_ValueDependentIsNotNull) !=
          clang::Expr::NPCK_NotNull)
    return nullptr;
  clang::Expr *owner = outer->getLHS()->IgnoreParens();
  clang::Expr *other = inner->getLHS()->IgnoreParens();
  const auto owns = [&](const clang::Expr *place) {
    return hasAnnotation(annotationsOf(place->getType(), ast), OwnedAnnotation);
  };
  const auto *global = llvm::dyn_cast<clang::DeclRefExpr>(other);
  const auto *variable =
      global == nullptr ? nullptr
                        : llvm::dyn_cast<clang::VarDecl>(global->getDecl());
  const bool outlives = llvm::isa<clang::MemberExpr>(other) ||
                        (variable != nullptr && variable->hasGlobalStorage());
  if (!llvm::isa<clang::MemberExpr>(owner) || !owns(owner) || owns(other) ||
      !outlives ||
      !clang::ASTContext::hasSameUnqualifiedType(
          owner->getType().getCanonicalType(),
          other->getType().getCanonicalType()) ||
      owner->getType().isVolatileQualified() ||
      other->getType().isVolatileQualified() || owner->HasSideEffects(ast) ||
      other->HasSideEffects(ast) ||
      // NOLINTNEXTLINE(readability-suspicious-call-argument): each in the other
      readsTarget(owner, other) || readsTarget(other, owner))
    return nullptr;
  const auto assign = [&](clang::Expr *to, clang::Expr *value,
                          const clang::BinaryOperator &from) {
    return clang::BinaryOperator::Create(
        ast, to, value, clang::BO_Assign, to->getType().getUnqualifiedType(),
        clang::VK_PRValue, clang::OK_Ordinary, from.getOperatorLoc(),
        clang::FPOptionsOverride());
  };
  return assign(other, assign(owner, inner->getRHS(), *outer), *inner);
}

/// A conversion that the program writes, and that Clang would make without
/// being told, as Clang writes that one: `free((void *)p)`.
static clang::Stmt *asImplicit(clang::Stmt *argument,
                               const clang::ASTContext &ast) {
  auto *cast = llvm::dyn_cast_or_null<clang::CStyleCastExpr>(argument);
  if (cast == nullptr || cast->getCastKind() != clang::CK_BitCast ||
      !cast->getType()->isVoidPointerType())
    return nullptr;
  const clang::QualType from = cast->getSubExpr()->getType();
  if (!from->isPointerType() || from->isFunctionPointerType() ||
      !cast->getType()->getPointeeType().isAtLeastAsQualifiedAs(
          from->getPointeeType(), ast))
    return nullptr;
  return clang::ImplicitCastExpr::Create(
      ast, cast->getType(), clang::CK_BitCast, cast->getSubExpr(), nullptr,
      clang::VK_PRValue, clang::FPOptionsOverride());
}

/// The operators of a condition with a temporary, `n && (v = next()).kind`, so
/// that Clang's CFG has a way for each. (The statement is a scope that ends the
/// temporary; not a `do`, whose condition is in none.)
static void dropCleanups(clang::Stmt *statement) {
  clang::Expr *condition = nullptr;
  if (auto *branch = llvm::dyn_cast<clang::IfStmt>(statement))
    condition = branch->getCond();
  else if (auto *loop = llvm::dyn_cast<clang::WhileStmt>(statement))
    condition = loop->getCond();
  else if (auto *counted = llvm::dyn_cast<clang::ForStmt>(statement))
    condition = counted->getCond();
  auto *full = llvm::dyn_cast_or_null<clang::ExprWithCleanups>(condition);
  if (full == nullptr || full->getNumObjects() != 0)
    return;
  const auto *binary =
      llvm::dyn_cast<clang::BinaryOperator>(full->getSubExpr()->IgnoreParens());
  if (binary == nullptr || !binary->isLogicalOp())
    return;
  for (clang::Stmt *&child : statement->children())
    if (child == condition)
      child = full->getSubExpr();
}

/// Takes the parentheses out below `statement`, `(a)->n` as `a->n`: two names
/// of one place are then one, whichever macro wrote them.
static void dropParentheses(clang::Stmt *statement,
                            const clang::ASTContext &ast,
                            std::vector<clang::SourceRange> &joined) {
  if (statement == nullptr)
    return;
  if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(statement);
      list != nullptr && list->isSemanticForm() &&
      list->getSyntacticForm() != nullptr)
    dropParentheses(list->getSyntacticForm(), ast, joined);
  // (`a ?: b` names its first operand twice.)
  const bool keeps =
      llvm::isa<clang::BinaryConditionalOperator, clang::PseudoObjectExpr>(
          statement);
  dropCleanups(statement);
  dropDereference(statement);
  const bool call = llvm::isa<clang::CallExpr>(statement);
  if (auto *declared = llvm::dyn_cast<clang::DeclStmt>(statement))
    for (clang::Decl *each : declared->decls())
      if (auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
          variable != nullptr && variable->hasInit())
        while (const auto *paren = llvm::dyn_cast<clang::ParenExpr>(
                   *variable->getInitAddress()))
          *variable->getInitAddress() =
              // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
              const_cast<clang::Expr *>(paren->getSubExpr());
  for (clang::Stmt *&child : statement->children()) {
    if (!keeps)
      while (clang::Stmt *within = withoutEffect(child))
        child = within;
    if (clang::Stmt *other = withNoElse(child, ast))
      child = other;
    const bool done = child != nullptr && isOnlyDone(*statement, child);
    if (done) {
      while (clang::Stmt *once = runOnce(child, ast))
        child = once;
      if (clang::Stmt *within = withoutVoid(child))
        child = within;
      if (clang::Stmt *step = asStep(child, ast))
        child = step;
      if (clang::Stmt *swapped = ownerFirst(child, ast)) {
        joined.push_back(child->getSourceRange());
        child = swapped;
      }
    }
    if (call)
      if (clang::Stmt *made = asImplicit(child, ast))
        child = made;
    dropParentheses(child, ast, joined);
    if (child == nullptr)
      continue;
    if (clang::Stmt *counted = asCounted(child, ast))
      child = counted;
    if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(child)) {
      if (clang::Stmt *apart = eachApart(
              *block, llvm::isa<clang::StmtExpr>(statement), ast, joined))
        child = apart;
    } else if (done &&
               llvm::isa<clang::IfStmt, clang::WhileStmt, clang::DoStmt,
                         clang::ForStmt>(statement) &&
               (!llvm::isa<clang::ForStmt>(statement) ||
                child == llvm::cast<clang::ForStmt>(statement)->getBody())) {
      if (clang::Stmt *made = asBlock(child, ast, joined))
        child = made;
    }
  }
}

void dropParentheses(clang::FunctionDecl &function,
                     std::vector<clang::SourceRange> &joined) {
  const clang::ASTContext &ast = function.getASTContext();
  if (ast.getLangOpts().CPlusPlus || !function.doesThisDeclarationHaveABody() ||
      ast.getSourceManager().isInSystemHeader(function.getLocation()))
    return;
  dropParentheses(function.getBody(), ast, joined);
  if (const auto *block =
          llvm::dyn_cast_or_null<clang::CompoundStmt>(function.getBody()))
    if (clang::Stmt *apart = eachApart(*block, /*valued=*/false, ast, joined))
      function.setBody(apart);
}

/// The file `at` is in, and how far into it.
static std::pair<llvm::StringRef, unsigned>
bufferAt(clang::SourceLocation at, const clang::SourceManager &sources) {
  const auto [file, offset] = sources.getDecomposedLoc(at);
  return {sources.getBufferData(file), offset};
}

clang::CharSourceRange balanced(clang::CharSourceRange range,
                                const clang::SourceManager &sources,
                                const clang::LangOptions &options) {
  const clang::CharSourceRange whole =
      clang::Lexer::makeFileCharRange(range, sources, options);
  if (whole.isInvalid())
    return range;
  const auto [buffer, from] = bufferAt(whole.getBegin(), sources);
  const unsigned to = sources.getFileOffset(whole.getEnd());
  unsigned open = 0;
  unsigned closed = 0;
  for (unsigned i = from; i < to; ++i) {
    const char c = buffer[i];
    if (c == '"' || c == '\'') {
      for (++i; i < to && buffer[i] != c; ++i)
        if (buffer[i] == '\\')
          ++i;
    } else if (c == '(') {
      ++open;
    } else if (c == ')') {
      if (open > 0)
        --open;
      else
        ++closed;
    }
  }
  if (open == 0 && closed == 0)
    return range;
  unsigned begin = from;
  for (; closed > 0; --closed) {
    // (Of `(*p).n`, which is read as `p->n`.)
    const llvm::StringRef before = buffer.take_front(begin).rtrim(" \t\r\n*&");
    if (!before.ends_with("("))
      return range;
    begin = static_cast<unsigned>(before.size()) - 1;
  }
  unsigned end = to;
  for (; open > 0; --open) {
    const llvm::StringRef after = buffer.drop_front(end).ltrim();
    if (!after.starts_with(")"))
      return range;
    end = static_cast<unsigned>(buffer.size() - after.size()) + 1;
  }
  const clang::FileID file = sources.getFileID(whole.getBegin());
  return clang::CharSourceRange::getCharRange(
      sources.getComposedLoc(file, begin), sources.getComposedLoc(file, end));
}

/// `text` without the `(void)` that it ends with, if it does.
static llvm::StringRef beforeVoid(llvm::StringRef text) {
  llvm::StringRef left = text.rtrim();
  const auto drop = [&left](llvm::StringRef token) {
    if (!left.consume_back(token))
      return false;
    left = left.rtrim();
    return true;
  };
  return drop(")") && drop("void") && left.ends_with("(") ? left.drop_back()
                                                          : text;
}

clang::SourceLocation beforeParentheses(clang::SourceLocation at,
                                        const clang::SourceManager &sources) {
  if (at.isInvalid() || at.isMacroID())
    return at;
  const auto [buffer, offset] = bufferAt(at, sources);
  unsigned begin = offset;
  for (;;) {
    llvm::StringRef before = buffer.take_front(begin).rtrim();
    if (const llvm::StringRef cast = beforeVoid(before);
        cast.size() < before.size()) {
      begin = static_cast<unsigned>(cast.size());
      continue;
    }
    // (Of `(*p).n = q;` too.)
    before = before.rtrim(" \t\r\n*&");
    if (!before.ends_with("("))
      break;
    // (`if (`, `f(`.)
    const llvm::StringRef left = before.drop_back().rtrim();
    if (!left.empty() && (llvm::isAlnum(left.back()) || left.back() == '_'))
      break;
    begin = static_cast<unsigned>(before.size()) - 1;
  }
  return sources.getComposedLoc(sources.getFileID(at), begin);
}

llvm::StringRef sourceText(clang::CharSourceRange range,
                           const clang::SourceManager &sources,
                           const clang::LangOptions &options, bool *invalid) {
  return clang::Lexer::getSourceText(balanced(range, sources, options), sources,
                                     options, invalid);
}

const clang::Expr *unmarked(const clang::Expr *expression) {
  while (true) {
    expression = expression->IgnoreParenImpCasts();
    const auto *mark = llvm::dyn_cast<clang::CallExpr>(expression);
    const clang::FunctionDecl *marker =
        mark != nullptr ? mark->getDirectCallee() : nullptr;
    const auto *label =
        marker != nullptr ? marker->getAttr<clang::AsmLabelAttr>() : nullptr;
    if (label == nullptr || !label->getLabel().starts_with("__weavec.") ||
        mark->getNumArgs() == 0)
      return expression;
    expression = mark->getArg(0);
  }
}

} // namespace weavec::frontend

bool weavec::frontend::inSourceFile(const clang::SourceManager &sources,
                                    clang::SourceLocation at) {
  at = sources.getExpansionLoc(at);
  if (sources.isInMainFile(at))
    return true;
  const llvm::StringRef type =
      llvm::sys::path::extension(sources.getFilename(at));
  return type == ".c" || type == ".cc" || type == ".cpp" || type == ".cxx";
}
