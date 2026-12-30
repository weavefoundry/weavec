//===- SafeParts.cpp - Parts of one array ------------------------*- C++-*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#include "SafeParts.h"

#include "SafeCxxKinds.h"
#include "weavec/Core/LibrarySpec.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/StmtCXX.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/Casting.h"

#include <array>
#include <string>
#include <utility>

namespace weavec::frontend {

/// A view whose accesses the library checks: `std::span`.
static bool isCheckedView(clang::QualType type) {
  return CxxKinds::tableIs(type.getNonReferenceType(), "checked");
}

/// The table's `clause` for the function that `expression` calls.
static bool isCallOf(const clang::Expr *expression, const std::string &clause,
                     unsigned arguments) {
  const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(expression);
  const clang::FunctionDecl *callee =
      call == nullptr ? nullptr : call->getDirectCallee();
  return callee != nullptr && call->getNumArgs() == arguments &&
         core::LibrarySpec::shipped().functionIs(
             CxxKinds::qualifiedName(*callee), clause);
}

/// `expression` past what only passes a view on: casts, temporaries, copies of
/// a view, and a view made of a container.
static const clang::Expr *unwrapped(const clang::Expr *expression) {
  for (;;) {
    expression = expression->IgnoreParenImpCasts();
    if (const auto *made =
            llvm::dyn_cast<clang::MaterializeTemporaryExpr>(expression)) {
      expression = made->getSubExpr();
    } else if (const auto *bound =
                   llvm::dyn_cast<clang::CXXBindTemporaryExpr>(expression)) {
      expression = bound->getSubExpr();
    } else if (const auto *full =
                   llvm::dyn_cast<clang::ExprWithCleanups>(expression)) {
      expression = full->getSubExpr();
    } else if (const auto *cast =
                   llvm::dyn_cast<clang::ExplicitCastExpr>(expression);
               cast != nullptr && isCheckedView(cast->getType())) {
      expression = cast->getSubExpr();
    } else if (const auto *construct =
                   llvm::dyn_cast<clang::CXXConstructExpr>(expression);
               construct != nullptr && isCheckedView(construct->getType()) &&
               construct->getNumArgs() >= 1 &&
               llvm::all_of(llvm::drop_begin(construct->arguments()),
                            [](const clang::Expr *argument) {
                              return argument->isDefaultArgument();
                            })) {
      expression = construct->getArg(0);
    } else {
      return expression;
    }
  }
}

/// The arguments of `call` that the program wrote.
static unsigned written(const clang::CallExpr &call) {
  return static_cast<unsigned>(
      llvm::count_if(call.arguments(), [](const clang::Expr *argument) {
        return !argument->isDefaultArgument();
      }));
}

/// The loop whose variable `variable` is, if it goes over the parts that
/// `weavec::chunks` gives.
static const clang::CXXForRangeStmt *
chunksLoop(const clang::VarDecl &variable, const clang::ParentMap &parents) {
  if (variable.getInit() == nullptr)
    return nullptr;
  for (const clang::Stmt *up = variable.getInit(); up != nullptr;
       up = parents.getParent(up))
    if (const auto *loop = llvm::dyn_cast<clang::CXXForRangeStmt>(up))
      return (loop->getLoopVariable() == &variable || variable.isImplicit()) &&
                     isCallOf(unwrapped(loop->getRangeInit()), "parts", 2)
                 ? loop
                 : nullptr;
  return nullptr;
}

/// What a hidden variable of a range-based loop, or the one that it declares,
/// is made from: the range that it goes over. Null for any other variable.
static const clang::Expr *rangeOf(const clang::VarDecl &variable,
                                  const clang::ParentMap &parents) {
  const clang::Expr *init = variable.getInit();
  if (init == nullptr)
    return nullptr;
  const clang::Stmt *up = parents.getParent(init);
  while (up != nullptr && !llvm::isa<clang::CXXForRangeStmt>(up))
    up = parents.getParent(up);
  const auto *loop = llvm::dyn_cast_or_null<clang::CXXForRangeStmt>(up);
  const auto declares = [&](const clang::DeclStmt *statement) {
    return statement != nullptr && statement->isSingleDecl() &&
           statement->getSingleDecl() == &variable;
  };
  if (loop == nullptr ||
      (loop->getLoopVariable() != &variable &&
       !declares(loop->getRangeStmt()) && !declares(loop->getBeginStmt()) &&
       !declares(loop->getEndStmt())))
    return nullptr;
  init = unwrapped(init);
  if (const auto *of = llvm::dyn_cast<clang::CXXOperatorCallExpr>(init);
      of != nullptr && of->getOperator() == clang::OO_Star)
    return of->getArg(0);
  if (const auto *of = llvm::dyn_cast<clang::UnaryOperator>(init);
      of != nullptr && of->getOpcode() == clang::UO_Deref)
    return of->getSubExpr();
  if (const auto *call = llvm::dyn_cast<clang::CXXMemberCallExpr>(init);
      call != nullptr && call->getNumArgs() == 0 &&
      isCheckedView(call->getImplicitObjectArgument()->getType()))
    return call->getImplicitObjectArgument();
  return init;
}

bool ArrayParts::within(const clang::Stmt &inner,
                        const clang::Stmt &outer) const {
  for (const clang::Stmt *up = &inner; up != nullptr;
       up = parents.getParent(up))
    if (up == &outer)
      return true;
  return false;
}

/// Nothing gives `variable` another value while it lives: it is `const`, or
/// only read, or copied, where the function names it.
bool ArrayParts::stays(const clang::ValueDecl &variable) {
  const auto *local = llvm::dyn_cast<clang::VarDecl>(&variable);
  if (variable.getType()->isReferenceType() ||
      (local != nullptr ? !local->hasLocalStorage()
                        : !llvm::isa<clang::BindingDecl>(variable)))
    return false;
  if (variable.getType().isConstQualified())
    return true;
  const auto [found, isNew] =
      steady.try_emplace(variable.getCanonicalDecl(), true);
  if (!isNew)
    return found->second;
  const auto reads = [&](const clang::Expr &named, const auto &again) -> bool {
    const clang::Stmt *up = parents.getParentIgnoreParens(&named);
    if (const auto *cast = llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(up))
      return cast->getCastKind() == clang::CK_LValueToRValue ||
             cast->getType().isConstQualified();
    if (const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(up)) {
      const auto *method =
          llvm::dyn_cast<clang::CXXMethodDecl>(member->getMemberDecl());
      // (`halves.first`, of a pair.)
      return method != nullptr ? method->isStatic() || method->isConst()
                               : again(*member, again);
    }
    if (const auto *closure = llvm::dyn_cast_or_null<clang::LambdaExpr>(up))
      return llvm::any_of(closure->captures(),
                          [&](const clang::LambdaCapture &capture) {
                            return capture.capturesVariable() &&
                                   capture.getCapturedVar() == &variable;
                          });
    // (A thread object copies what it is given.)
    if (const auto *made = llvm::dyn_cast_or_null<clang::CXXConstructExpr>(up))
      return CxxKinds::tableIs(made->getType(), "thread");
    // (An algorithm of the library changes the elements, not the view.)
    if (const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(up)) {
      const clang::Decl *callee = call->getCalleeDecl();
      if (const auto *of = llvm::dyn_cast<clang::CXXOperatorCallExpr>(call);
          of != nullptr && of->getOperator() == clang::OO_Call &&
          of->getArg(0)->IgnoreParenImpCasts() != &named)
        if (const auto *algorithm = llvm::dyn_cast<clang::DeclRefExpr>(
                of->getArg(0)->IgnoreParenImpCasts()))
          callee = algorithm->getDecl();
      // (A container of thread objects copies what it gives the thread.)
      if (const auto *of = llvm::dyn_cast<clang::CXXMemberCallExpr>(call);
          of != nullptr && of->getImplicitObjectArgument() != &named)
        if (const auto *container =
                llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
                    of->getObjectType()->getAsCXXRecordDecl());
            container != nullptr && isLibrary(*container)) {
          const auto held = CxxKinds::typeArguments(*container);
          return !held.empty() && CxxKinds::tableIs(held.front(), "thread");
        }
      const auto *called = llvm::dyn_cast_or_null<clang::NamedDecl>(callee);
      return called != nullptr && isLibrary(*called) &&
             llvm::any_of(std::array{"reads", "moves", "writes", "fills",
                                     "reaches", "searches", "halves", "part",
                                     "spawns", "parts"},
                          [&](const char *clause) {
                            return core::LibrarySpec::shipped().functionIs(
                                CxxKinds::qualifiedName(*called), clause);
                          });
    }
    // (`auto &&__range = part;`)
    const auto *declared = llvm::dyn_cast_or_null<clang::DeclStmt>(up);
    const auto *range =
        declared != nullptr && declared->isSingleDecl()
            ? llvm::dyn_cast<clang::VarDecl>(declared->getSingleDecl())
            : nullptr;
    return range != nullptr && range->isImplicit();
  };
  const auto visit = [&](const clang::Stmt *statement,
                         const auto &self) -> bool {
    if (statement == nullptr)
      return true;
    // (The copy that a lambda captures is its own.)
    if (const auto *closure = llvm::dyn_cast<clang::LambdaExpr>(statement);
        closure != nullptr &&
        llvm::any_of(closure->captures(),
                     [&](const clang::LambdaCapture &capture) {
                       return capture.capturesVariable() &&
                              capture.getCapturedVar() == &variable &&
                              capture.getCaptureKind() == clang::LCK_ByCopy;
                     }))
      return llvm::all_of(
          closure->capture_inits(),
          [&](const clang::Expr *init) { return self(init, self); });
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
        named != nullptr &&
        named->getDecl()->getCanonicalDecl() == variable.getCanonicalDecl() &&
        !reads(*named, reads))
      return false;
    return llvm::all_of(statement->children(), [&](const clang::Stmt *child) {
      return self(child, self);
    });
  };
  const bool holds = visit(function.getBody(), visit);
  return steady[variable.getCanonicalDecl()] = holds;
}

bool ArrayParts::staysOutside(const clang::VarDecl &variable,
                              const clang::Expr &at) {
  if (!stays(variable))
    return false;
  if (variable.getInit() == nullptr)
    return llvm::isa<clang::ParmVarDecl>(variable);
  for (const clang::Stmt *up = parents.getParent(&at); up != nullptr;
       up = parents.getParent(up))
    if (llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt,
                  clang::CXXForRangeStmt>(up))
      return !within(*variable.getInit(), *up);
  return true;
}

/// `value` is a number that is the same wherever the variables that it names,
/// which `part` notes, are.
bool ArrayParts::number(const clang::Expr &value, Part &part) {
  const clang::Expr *plain = value.IgnoreParenImpCasts();
  if (plain->isValueDependent())
    return false;
  if (plain->isIntegerConstantExpr(ast))
    return true;
  if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(plain)) {
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr || !variable->getType()->isIntegerType() ||
        named->refersToEnclosingVariableOrCapture() || !stays(*variable))
      return false;
    part.through.push_back(variable->getCanonicalDecl());
    return true;
  }
  if (const auto *cast = llvm::dyn_cast<clang::ExplicitCastExpr>(plain))
    return cast->getType()->isIntegerType() &&
           number(*cast->getSubExpr(), part);
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(plain))
    return (binary->isAdditiveOp() || binary->isMultiplicativeOp()) &&
           number(*binary->getLHS(), part) && number(*binary->getRHS(), part);
  // The number of elements of the array itself (which does not change while a
  // thread has a part), or of a view that stays.
  if (const auto *call = llvm::dyn_cast<clang::CXXMemberCallExpr>(plain)) {
    const clang::CXXMethodDecl *method = call->getMethodDecl();
    if (method == nullptr || !method->getDeclName().isIdentifier() ||
        call->getNumArgs() != 0 ||
        core::LibrarySpec::shipped().countOf(
            CxxKinds::qualifiedName(*method->getParent()), "data") !=
            method->getName())
      return false;
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
        call->getImplicitObjectArgument()->IgnoreParenImpCasts());
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr || named->refersToEnclosingVariableOrCapture())
      return false;
    if (variable->getCanonicalDecl() == part.root &&
        !isCheckedView(variable->getType()))
      return true;
    if (!stays(*variable))
      return false;
    part.through.push_back(variable->getCanonicalDecl());
    return true;
  }
  return false;
}

/// Two numbers that `number` accepts are the same, by how they are written.
bool ArrayParts::sameNumber(const clang::Expr &a, const clang::Expr &b,
                            unsigned depth) const {
  const clang::Expr *one = a.IgnoreParenImpCasts();
  const clang::Expr *two = b.IgnoreParenImpCasts();
  if (depth > 16)
    return false;
  const auto first = one->getIntegerConstantExpr(ast);
  const auto second = two->getIntegerConstantExpr(ast);
  if (first.has_value() || second.has_value())
    return first.has_value() && second.has_value() &&
           llvm::APSInt::isSameValue(*first, *second);
  if (one->getStmtClass() != two->getStmtClass())
    return false;
  if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(one))
    return named->getDecl()->getCanonicalDecl() ==
           llvm::cast<clang::DeclRefExpr>(two)->getDecl()->getCanonicalDecl();
  if (const auto *cast = llvm::dyn_cast<clang::ExplicitCastExpr>(one)) {
    const auto *other = llvm::cast<clang::ExplicitCastExpr>(two);
    return clang::ASTContext::hasSameUnqualifiedType(cast->getType(),
                                                     other->getType()) &&
           sameNumber(*cast->getSubExpr(), *other->getSubExpr(), depth + 1);
  }
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(one)) {
    const auto *other = llvm::cast<clang::BinaryOperator>(two);
    return binary->getOpcode() == other->getOpcode() &&
           clang::ASTContext::hasSameUnqualifiedType(binary->getType(),
                                                     other->getType()) &&
           sameNumber(*binary->getLHS(), *other->getLHS(), depth + 1) &&
           sameNumber(*binary->getRHS(), *other->getRHS(), depth + 1);
  }
  if (const auto *call = llvm::dyn_cast<clang::CXXMemberCallExpr>(one)) {
    const auto *other = llvm::cast<clang::CXXMemberCallExpr>(two);
    return call->getMethodDecl() == other->getMethodDecl() &&
           sameNumber(*call->getImplicitObjectArgument(),
                      *other->getImplicitObjectArgument(), depth + 1);
  }
  return false;
}

bool ArrayParts::sameSize(const Cut &a, const Cut &b) const {
  if (a.once != nullptr || b.once != nullptr)
    return a.once == b.once;
  if (a.size != nullptr && b.size != nullptr)
    return sameNumber(*a.size, *b.size);
  const auto fixed = [&](const Cut &cut) -> std::optional<std::uint64_t> {
    if (cut.size == nullptr)
      return cut.extent;
    const auto number = cut.size->getIntegerConstantExpr(ast);
    return number.has_value() ? std::optional(number->getLimitedValue())
                              : std::nullopt;
  };
  const std::optional<std::uint64_t> one = fixed(a);
  return one.has_value() && one == fixed(b);
}

/// The loop around `at` whose turns `counter` counts.
const clang::Stmt *ArrayParts::turnsAround(const clang::VarDecl &counter,
                                           const clang::Expr &at) const {
  for (const clang::Stmt *up = parents.getParent(&at); up != nullptr;
       up = parents.getParent(up))
    if (const auto *loop = llvm::dyn_cast<clang::ForStmt>(up);
        loop != nullptr && counts(*loop, counter))
      return loop;
  return nullptr;
}

/// A number that `part` was made with is a variable that `loop` declares, whose
/// value the next turn does not have.
bool ArrayParts::madeWithin(const Part &part, const clang::Stmt &loop,
                            const clang::VarDecl *but) const {
  return llvm::any_of(part.through, [&](const clang::VarDecl *variable) {
    return variable != but && variable->getInit() != nullptr &&
           within(*variable->getInit(), loop);
  });
}

/// `number` past conversions that keep different values apart.
static const clang::Expr *widened(const clang::Expr *number,
                                  const clang::ASTContext &ast) {
  const auto written = [](const clang::Expr *of) {
    of = of->IgnoreParens();
    if (const auto *full = llvm::dyn_cast<clang::ExprWithCleanups>(of))
      of = full->getSubExpr()->IgnoreParens();
    // (`std::size_t{i}`)
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(of);
        list != nullptr && list->getNumInits() == 1)
      of = list->getInit(0)->IgnoreParens();
    return of;
  };
  number = written(number);
  while (const auto *cast = llvm::dyn_cast<clang::CastExpr>(number)) {
    const clang::QualType from = cast->getSubExpr()->getType();
    if (!cast->getType()->isIntegerType() || !from->isIntegerType() ||
        ast.getTypeSize(cast->getType()) < ast.getTypeSize(from))
      return number;
    number = written(cast->getSubExpr());
  }
  return number;
}

/// `number`, or what the local that it names, whose value stays, was made with.
const clang::Expr *ArrayParts::followed(const clang::Expr &number) {
  const clang::Expr *at = widened(&number, ast);
  for (unsigned depth = 0; depth < 8; ++depth) {
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(at);
    const auto *variable =
        named == nullptr || named->refersToEnclosingVariableOrCapture()
            ? nullptr
            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr || variable->getInit() == nullptr ||
        llvm::isa<clang::ParmVarDecl>(variable) || !stays(*variable))
      return at;
    at = widened(variable->getInit(), ast);
  }
  return at;
}

/// The local that `index` is, past conversions.
const clang::VarDecl *ArrayParts::counterOf(const clang::Expr &index) const {
  const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(widened(&index, ast));
  return named == nullptr || named->refersToEnclosingVariableOrCapture()
             ? nullptr
             : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
}

/// Of `i + 1 == count ? all : size`, `i` the counter `index` of a loop whose
/// condition is `i < count`, what it is in every turn but the last, after which
/// no part is made; else `number`.
const clang::Expr *ArrayParts::beforeLast(const clang::Expr &number,
                                          const clang::Expr &index) {
  const auto *choice = llvm::dyn_cast<clang::ConditionalOperator>(&number);
  const auto *asked = choice == nullptr
                          ? nullptr
                          : llvm::dyn_cast<clang::BinaryOperator>(
                                choice->getCond()->IgnoreParenImpCasts());
  const clang::VarDecl *counter = counterOf(index);
  if (asked == nullptr || counter == nullptr)
    return &number;
  const auto *loop =
      llvm::dyn_cast_or_null<clang::ForStmt>(turnsAround(*counter, index));
  const auto *goesOn = loop == nullptr || loop->getCond() == nullptr
                           ? nullptr
                           : llvm::dyn_cast<clang::BinaryOperator>(
                                 loop->getCond()->IgnoreParenImpCasts());
  Part none;
  if (goesOn == nullptr || goesOn->getOpcode() != clang::BO_LT ||
      counterOf(*goesOn->getLHS()) != counter ||
      !this->number(*goesOn->getRHS(), none))
    return &number;
  const auto isOne = [&](const clang::Expr &of) {
    const auto one = of.getIntegerConstantExpr(ast);
    return one.has_value() && *one == 1;
  };
  const auto isCount = [&](const clang::Expr &of) {
    return sameNumber(*widened(&of, ast), *widened(goesOn->getRHS(), ast));
  };
  const auto isLast = [&](const clang::Expr &one, const clang::Expr &other) {
    // `i + 1` and `count`, or `i` and `count - 1`.
    const auto *next =
        llvm::dyn_cast<clang::BinaryOperator>(widened(&one, ast));
    const auto *last =
        llvm::dyn_cast<clang::BinaryOperator>(widened(&other, ast));
    return (next != nullptr && next->getOpcode() == clang::BO_Add &&
            counterOf(*next->getLHS()) == counter && isOne(*next->getRHS()) &&
            isCount(other)) ||
           (counterOf(one) == counter && last != nullptr &&
            last->getOpcode() == clang::BO_Sub && isCount(*last->getLHS()) &&
            isOne(*last->getRHS()));
  };
  const clang::Expr &left = *asked->getLHS();
  const clang::Expr &right = *asked->getRHS();
  switch (asked->getOpcode()) {
  case clang::BO_EQ:
    return isLast(left, right) || isLast(right, left) ? choice->getFalseExpr()
                                                      : &number;
  case clang::BO_NE:
    return isLast(left, right) || isLast(right, left) ? choice->getTrueExpr()
                                                      : &number;
  case clang::BO_LT:
    return isLast(left, right) ? choice->getTrueExpr() : &number;
  default:
    return &number;
  }
}

bool ArrayParts::isOffset(const clang::Expr &number, const Turn &turn) {
  Part none;
  const clang::Expr *plain = widened(&number, ast);
  return sameNumber(*plain, *widened(&turn.offset, ast)) &&
         (llvm::isa<clang::DeclRefExpr>(plain) || this->number(*plain, none));
}

/// `count` is no more than `turn.size`: it, the least of it and another number,
/// or `end - offset`. (One that is less than nothing is a large number, at
/// which `subspan` stops.)
bool ArrayParts::atMost(const clang::Expr &count, const Turn &turn,
                        unsigned depth) {
  const clang::Expr *at = widened(&count, ast);
  if (depth > 8)
    return false;
  if (sameNumber(*at, *widened(&turn.size, ast)))
    return true;
  at = followed(*at);
  if (const clang::Expr *other = beforeLast(*at, turn.index); other != at)
    return atMost(*other, turn, depth + 1);
  if (isCallOf(at, "least", 2))
    return llvm::any_of(llvm::cast<clang::CallExpr>(at)->arguments(),
                        [&](const clang::Expr *each) {
                          return atMost(*unwrapped(each), turn, depth + 1);
                        });
  const auto *taken = llvm::dyn_cast<clang::BinaryOperator>(at);
  return taken != nullptr && taken->getOpcode() == clang::BO_Sub &&
         ast.getTypeSize(taken->getType()) >= 64 &&
         isOffset(*taken->getRHS(), turn) &&
         endsWithin(*taken->getLHS(), turn, depth + 1);
}

/// `end` is no more than `offset + size`, or `(index + 1) * size`.
bool ArrayParts::endsWithin(const clang::Expr &end, const Turn &turn,
                            unsigned depth) {
  const clang::Expr *at = followed(end);
  if (depth > 8)
    return false;
  if (const clang::Expr *other = beforeLast(*at, turn.index); other != at)
    return endsWithin(*other, turn, depth + 1);
  if (isCallOf(at, "least", 2))
    return llvm::any_of(llvm::cast<clang::CallExpr>(at)->arguments(),
                        [&](const clang::Expr *each) {
                          return endsWithin(*unwrapped(each), turn, depth + 1);
                        });
  const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(at);
  if (sum == nullptr || ast.getTypeSize(sum->getType()) < 64)
    return false;
  const auto isSize = [&](const clang::Expr &number) {
    return sameNumber(*widened(&number, ast), *widened(&turn.size, ast));
  };
  const auto isNext = [&](const clang::Expr &number) {
    const auto *next =
        llvm::dyn_cast<clang::BinaryOperator>(widened(&number, ast));
    const auto one = next == nullptr
                         ? std::nullopt
                         : next->getRHS()->getIntegerConstantExpr(ast);
    return one.has_value() && *one == 1 && next->getOpcode() == clang::BO_Add &&
           counterOf(*next->getLHS()) == counterOf(turn.index);
  };
  const clang::Expr &left = *sum->getLHS();
  const clang::Expr &right = *sum->getRHS();
  if (sum->getOpcode() == clang::BO_Add)
    return (isOffset(left, turn) && isSize(right)) ||
           (isOffset(right, turn) && isSize(left));
  return sum->getOpcode() == clang::BO_Mul &&
         ((isNext(left) && isSize(right)) || (isNext(right) && isSize(left)));
}

std::optional<ArrayParts::Cut> ArrayParts::turnOf(const clang::Expr &offset,
                                                  const clang::Expr &count) {
  // (A product of 64 bits: one of fewer comes back to 0 after a few turns.)
  const auto *product = llvm::dyn_cast<clang::BinaryOperator>(followed(offset));
  if (product == nullptr || product->getOpcode() != clang::BO_Mul ||
      ast.getTypeSize(product->getType()) < 64)
    return std::nullopt;
  for (const bool second : {false, true}) {
    const clang::Expr *index = second ? product->getRHS() : product->getLHS();
    const clang::Expr *size = second ? product->getLHS() : product->getRHS();
    const clang::VarDecl *counter = counterOf(*index);
    if (counter != nullptr && turnsAround(*counter, *index) != nullptr &&
        atMost(count, {.index = *index, .size = *size, .offset = offset}, 0))
      return Cut{.kind = Cut::Kind::Chunk, .size = size, .index = index};
  }
  return std::nullopt;
}

/// The part that `by` cuts out of `whole`, in `through`'s place.
std::optional<ArrayParts::Part> ArrayParts::cut(const clang::Expr &whole,
                                                Cut by, Part *through,
                                                unsigned depth) {
  std::optional<Part> part = through != nullptr
                                 ? std::optional(std::move(*through))
                                 : find(whole, depth + 1);
  if (!part.has_value() || part->cuts.size() >= 16)
    return std::nullopt;
  const std::size_t known = part->through.size();
  // RFC 0046, amendment 65: a view that a parameter refers to (`Range &&range`)
  // may be another one at the next cut: only what one declaration cuts out of
  // it is of one array.
  const bool moves = part->cuts.empty() && part->root != nullptr &&
                     part->root->getType()->isReferenceType() &&
                     isCheckedView(part->root->getType());
  if (!moves && (by.size == nullptr || number(*by.size, *part))) {
    by.once = nullptr;
  } else if (by.once != nullptr) {
    part->through.truncate(known);
    if (by.once != by.turn)
      part->through.push_back(by.once);
  } else {
    return std::nullopt;
  }
  if (by.kind == Cut::Kind::Chunk && by.turn == nullptr &&
      !number(*by.index, *part)) {
    // (A counter, past conversions that keep different values apart.)
    const clang::VarDecl *counter = counterOf(*by.index);
    by.loop = counter == nullptr ? nullptr : turnsAround(*counter, *by.index);
    if (by.loop == nullptr)
      return std::nullopt;
    by.turn = counter->getCanonicalDecl();
  }
  if (by.loop != nullptr && madeWithin(*part, *by.loop, by.turn))
    return std::nullopt;
  by.names = part->through.size();
  part->cuts.push_back(by);
  return part;
}

/// What a local, or a parameter, that is a view is a part of; or the array that
/// it is.
std::optional<ArrayParts::Part>
ArrayParts::ofVariable(const clang::VarDecl &variable, unsigned depth) {
  const clang::QualType type = variable.getType();
  if (!variable.hasLocalStorage())
    return std::nullopt;
  if (const clang::CXXForRangeStmt *loop = chunksLoop(variable, parents);
      loop != nullptr && !variable.isImplicit()) {
    if (!type->isReferenceType() && !stays(variable))
      return std::nullopt;
    const auto *call =
        llvm::cast<clang::CallExpr>(unwrapped(loop->getRangeInit()));
    return cut(*call->getArg(0),
               {.kind = Cut::Kind::Chunk,
                .size = call->getArg(1),
                .once = variable.getCanonicalDecl(),
                .turn = variable.getCanonicalDecl(),
                .loop = loop},
               nullptr, depth);
  }
  if (const clang::Expr *range = rangeOf(variable, parents))
    return find(*range, depth + 1);
  if (!isCheckedView(type)) {
    if (type->isReferenceType() && !llvm::isa<clang::ParmVarDecl>(variable))
      return std::nullopt;
    if (type.getNonReferenceType()->isPointerType())
      return std::nullopt;
    return Part{.root = variable.getCanonicalDecl(), .cuts = {}, .through = {}};
  }
  const bool given = llvm::isa<clang::ParmVarDecl>(variable);
  if (type->isReferenceType() ? !given : !stays(variable))
    return std::nullopt;
  if (given)
    return Part{.root = variable.getCanonicalDecl(), .cuts = {}, .through = {}};
  return variable.getInit() == nullptr ? std::nullopt
                                       : find(*variable.getInit(), depth + 1);
}

std::optional<ArrayParts::Part> ArrayParts::find(const clang::Expr &view,
                                                 unsigned depth) {
  if (depth > 16)
    return std::nullopt;
  const clang::Expr *at = unwrapped(&view);
  const auto half = [&](const clang::Expr &cuts, bool second,
                        const clang::VarDecl *once) {
    const auto &call = llvm::cast<clang::CallExpr>(cuts);
    return cut(*call.getArg(0),
               {.kind = second ? Cut::Kind::High : Cut::Kind::Low,
                .size = call.getArg(1),
                .once = once},
               nullptr, depth);
  };
  if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(at)) {
    if (named->refersToEnclosingVariableOrCapture())
      return std::nullopt;
    if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl()))
      return ofVariable(*variable, depth);
    // `const auto [low, high] = weavec::split_at(v, n);`
    const auto *binding = llvm::dyn_cast<clang::BindingDecl>(named->getDecl());
    const auto *whole = binding == nullptr
                            ? nullptr
                            : llvm::dyn_cast_or_null<clang::DecompositionDecl>(
                                  binding->getDecomposedDecl());
    if (whole == nullptr || whole->getInit() == nullptr || !stays(*binding) ||
        !isCallOf(unwrapped(whole->getInit()), "halves", 2))
      return std::nullopt;
    return half(*unwrapped(whole->getInit()),
                whole->bindings().front() != binding,
                whole->getCanonicalDecl());
  }
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(at)) {
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    const clang::Expr *base = unwrapped(member->getBase());
    if (field == nullptr)
      return std::nullopt;
    if (llvm::isa<clang::CXXThisExpr>(base))
      return isCheckedView(field->getType()) ||
                     field->getType()->isReferenceType() ||
                     field->getType()->isPointerType()
                 ? std::nullopt
                 : std::optional(Part{.member = field->getCanonicalDecl(),
                                      .cuts = {},
                                      .through = {}});
    // `weavec::split_at(v, n).first`, or of a local that is one.
    const clang::VarDecl *once = nullptr;
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(base)) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      if (variable == nullptr || variable->getInit() == nullptr ||
          llvm::isa<clang::ParmVarDecl>(variable) || !stays(*variable))
        return std::nullopt;
      base = unwrapped(variable->getInit());
      once = variable->getCanonicalDecl();
    }
    return isCallOf(base, "halves", 2)
               ? half(*base, field->getFieldIndex() != 0, once)
               : std::nullopt;
  }
  if (const auto *call = llvm::dyn_cast<clang::CXXMemberCallExpr>(at)) {
    const clang::CXXMethodDecl *method = call->getMethodDecl();
    const clang::Expr *object = call->getImplicitObjectArgument();
    if (method == nullptr || object == nullptr)
      return std::nullopt;
    const unsigned given = written(*call);
    // `v.first<4>()`, `v.subspan<4>()`, `v.subspan<4, 2>()`.
    if (given == 0) {
      const clang::TemplateArgumentList *extents =
          method->getTemplateSpecializationArgs();
      const auto extent = [&](unsigned index) -> std::optional<std::uint64_t> {
        if (extents == nullptr || extents->size() <= index ||
            extents->get(index).getKind() != clang::TemplateArgument::Integral)
          return std::nullopt;
        const llvm::APSInt &number = extents->get(index).getAsIntegral();
        // (All of the rest: `std::dynamic_extent`.)
        return number.isMaxValue() ? std::nullopt
                                   : std::optional(number.getLimitedValue());
      };
      const std::optional<std::uint64_t> size = extent(0);
      if (!size.has_value())
        return std::nullopt;
      if (CxxKinds::memberIs(*method, object->getType(), "heads"))
        return cut(*object, {.kind = Cut::Kind::Low, .extent = *size}, nullptr,
                   depth);
      if (!CxxKinds::memberIs(*method, object->getType(), "tails"))
        return std::nullopt;
      std::optional<Part> rest = cut(
          *object, {.kind = Cut::Kind::High, .extent = *size}, nullptr, depth);
      const std::optional<std::uint64_t> count = extent(1);
      return rest.has_value() && count.has_value()
                 ? cut(*object, {.kind = Cut::Kind::Low, .extent = *count},
                       &*rest, depth)
                 : rest;
    }
    if (given == 1 && CxxKinds::memberIs(*method, object->getType(), "heads")) {
      // `v.subspan(i * size).first(size)`
      if (const auto *rest =
              llvm::dyn_cast<clang::CXXMemberCallExpr>(unwrapped(object));
          rest != nullptr && written(*rest) == 1 &&
          rest->getMethodDecl() != nullptr &&
          CxxKinds::memberIs(*rest->getMethodDecl(),
                             rest->getImplicitObjectArgument()->getType(),
                             "tails"))
        if (const std::optional<Cut> turn =
                turnOf(*rest->getArg(0), *call->getArg(0)))
          return cut(*rest->getImplicitObjectArgument(), *turn, nullptr, depth);
      return cut(*object, {.kind = Cut::Kind::Low, .size = call->getArg(0)},
                 nullptr, depth);
    }
    if ((given != 1 && given != 2) ||
        !CxxKinds::memberIs(*method, object->getType(), "tails"))
      return std::nullopt;
    if (given == 2)
      if (const std::optional<Cut> turn =
              turnOf(*call->getArg(0), *call->getArg(1)))
        return cut(*object, *turn, nullptr, depth);
    std::optional<Part> rest =
        cut(*object, {.kind = Cut::Kind::High, .size = call->getArg(0)},
            nullptr, depth);
    if (given == 1 || !rest.has_value())
      return rest;
    return cut(*object, {.kind = Cut::Kind::Low, .size = call->getArg(1)},
               &*rest, depth);
  }
  if (isCallOf(at, "part", 3)) {
    const auto *call = llvm::cast<clang::CallExpr>(at);
    return cut(*call->getArg(0),
               {.kind = Cut::Kind::Chunk,
                .size = call->getArg(2),
                .index = call->getArg(1)},
               nullptr, depth);
  }
  return std::nullopt;
}

unsigned ArrayParts::partOf(const clang::Expr &view) {
  if (const auto found = numbers.find(&view); found != numbers.end())
    return found->second;
  std::optional<Part> part = find(view, 0);
  unsigned number = 0;
  if (part.has_value() && !part->cuts.empty()) {
    parts.push_back(std::move(*part));
    number = static_cast<unsigned>(parts.size());
  }
  return numbers[&view] = number;
}

/// The largest expression that `named` is the array of and that is still a view
/// of it: `std::span(v).first(n)` of `v`.
const clang::Expr &ArrayParts::outermost(const clang::Expr &named) {
  const clang::Expr *view = &named;
  for (const clang::Stmt *up = parents.getParent(view); up != nullptr;
       up = parents.getParent(up)) {
    const auto *expression = llvm::dyn_cast<clang::Expr>(up);
    if (expression == nullptr)
      break;
    if (llvm::isa<clang::ParenExpr, clang::ImplicitCastExpr,
                  clang::MaterializeTemporaryExpr, clang::CXXBindTemporaryExpr,
                  clang::ExprWithCleanups>(expression))
      continue;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(expression)) {
      // (`v.first` of the call `v.first(n)`; `next_` of `this->next_`.)
      if (llvm::isa<clang::CXXMethodDecl>(member->getMemberDecl()))
        continue;
      if (llvm::isa<clang::CXXThisExpr>(view) || partOf(*member) != 0) {
        view = expression;
        continue;
      }
      break;
    }
    const auto *call = llvm::dyn_cast<clang::CallExpr>(expression);
    const bool first =
        call != nullptr && call->getNumArgs() > 0 &&
        unwrapped(call->getArg(0)) == unwrapped(view) &&
        (isCallOf(call, "halves", 2) || isCallOf(call, "part", 3) ||
         isCallOf(call, "parts", 2));
    const auto *of = llvm::dyn_cast<clang::CXXMemberCallExpr>(expression);
    const bool cuts =
        of != nullptr && of->getMethodDecl() != nullptr &&
        of->getImplicitObjectArgument() != nullptr &&
        unwrapped(of->getImplicitObjectArgument()) == unwrapped(view) &&
        (CxxKinds::memberIs(*of->getMethodDecl(),
                            of->getImplicitObjectArgument()->getType(),
                            "heads") ||
         CxxKinds::memberIs(*of->getMethodDecl(),
                            of->getImplicitObjectArgument()->getType(),
                            "tails"));
    if (!first && !cuts && unwrapped(expression) != unwrapped(view))
      break;
    view = expression;
  }
  return *view;
}

bool ArrayParts::onlyCuts(const clang::Expr &named) {
  if (const auto *of = llvm::dyn_cast<clang::DeclRefExpr>(&named))
    if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(of->getDecl());
        variable != nullptr && variable->isImplicit() &&
        chunksLoop(*variable, parents) != nullptr)
      return true;
  // (What the names of `auto [low, high]` are made from.)
  if (const auto *of = llvm::dyn_cast<clang::DeclRefExpr>(&named))
    if (const auto *whole =
            llvm::dyn_cast<clang::DecompositionDecl>(of->getDecl());
        whole != nullptr && whole->getInit() != nullptr &&
        isCallOf(unwrapped(whole->getInit()), "halves", 2))
      return true;
  const clang::Expr &view = outermost(named);
  if (&view == &named && !isCheckedView(named.getType()))
    return false;
  const clang::Stmt *up = parents.getParent(&view);
  while (llvm::isa_and_nonnull<clang::ParenExpr, clang::ImplicitCastExpr,
                               clang::MaterializeTemporaryExpr,
                               clang::CXXBindTemporaryExpr,
                               clang::ExprWithCleanups>(up))
    up = parents.getParent(up);
  const auto *declared = llvm::dyn_cast_or_null<clang::DeclStmt>(up);
  if (declared == nullptr || !declared->isSingleDecl())
    return false;
  // (The hidden variable of a loop over the elements of a part is a use.)
  const auto *variable =
      llvm::dyn_cast<clang::VarDecl>(declared->getSingleDecl());
  return variable != nullptr && (!variable->isImplicit() ||
                                 chunksLoop(*variable, parents) != nullptr ||
                                 llvm::isa<clang::DecompositionDecl>(variable));
}

bool ArrayParts::isOf(unsigned part, const clang::VarDecl *variable,
                      const clang::FieldDecl *member) const {
  return part != 0 && parts[part - 1].root == variable &&
         parts[part - 1].member == member;
}

bool ArrayParts::apart(const Given &given, const clang::Expr &named) {
  if (given.part == 0)
    return false;
  const unsigned used = partOf(outermost(named));
  if (used == 0)
    return false;
  const Part &theirs = parts[given.part - 1];
  const Part &ours = parts[used - 1];
  if (theirs.root != ours.root || theirs.member != ours.member)
    return false;
  unsigned turned = given.earlier;
  for (const auto &[a, b] : llvm::zip(theirs.cuts, ours.cuts)) {
    const bool earlier = (turned & 1U) != 0;
    turned >>= 1U;
    if (!sameSize(a, b))
      return false;
    if (a.kind != Cut::Kind::Chunk || b.kind != Cut::Kind::Chunk) {
      if (a.kind == Cut::Kind::Chunk || b.kind == Cut::Kind::Chunk)
        return false;
      if (a.kind != b.kind)
        return true;
      continue;
    }
    if (a.turn != nullptr || b.turn != nullptr) {
      if (a.turn != b.turn || a.loop != b.loop)
        return false;
      if (earlier)
        return true;
      continue;
    }
    if (sameNumber(*a.index, *b.index))
      continue;
    const auto one = a.index->getIntegerConstantExpr(ast);
    const auto two = b.index->getIntegerConstantExpr(ast);
    return one.has_value() && two.has_value() &&
           !llvm::APSInt::isSameValue(*one, *two);
  }
  return false;
}

void ArrayParts::turn(Given &given, const clang::VarDecl &variable,
                      bool stepped) const {
  if (given.part == 0)
    return;
  const Part &of = parts[given.part - 1];
  const clang::VarDecl *declared = variable.getCanonicalDecl();
  const auto *const at = llvm::find(of.through, declared);
  const auto named = static_cast<std::size_t>(at - of.through.begin());
  unsigned bit = 1;
  for (const Cut &cut : of.cuts) {
    const auto *ranged =
        llvm::dyn_cast_or_null<clang::CXXForRangeStmt>(cut.loop);
    const bool isTurn = cut.turn == declared;
    if (isTurn && (stepped || ranged != nullptr)) {
      given.earlier |= bit;
      return;
    }
    // Its loop begins again (the range of one is made once for all turns), or
    // one of its numbers has another value: nothing tells its parts from those
    // that are made now, unless a cut before it does.
    const bool again =
        isTurn || (!stepped && at != of.through.end() && named < cut.names) ||
        (ranged != nullptr && variable.isImplicit() &&
         variable.getInit() != nullptr &&
         ranged->getRangeStmt() == parents.getParent(variable.getInit()));
    if (again) {
      if ((given.earlier & (bit - 1)) == 0)
        given = {};
      return;
    }
    bit <<= 1U;
  }
}

} // namespace weavec::frontend
