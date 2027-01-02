//===- SafeInlined.cpp - Calls that only store an element -----------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
///
/// \file
/// RFC 0043 amendment 369. A heap whose elements know where they are has a
/// function that puts one in its place:
///
///   static void put(queue *q, size_t i, job *WEAVEC_OWNED j) {
///     q->heap[i] = j;
///     j->place = i;
///   }
///
/// and its sift is `put(q, i, q->heap[parent]); i = parent;`. Which element is
/// there twice, and which store fills it, only the function's body says. For
/// ownership's rules such a call is what its body does, `q->heap[i] =
/// q->heap[parent]; q->heap[i]->place = i;`. The code that is made has the
/// call.
///
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Casting.h"

#include <optional>
#include <utility>

namespace weavec::frontend {

namespace {

/// What the body of `put` does.
struct Setter {
  /// `q->heap[i]`, as the body writes it, and the parameter it is given.
  const clang::ArraySubscriptExpr *element = nullptr;
  const clang::ParmVarDecl *value = nullptr;
  /// `j->place = i`, of numbers.
  llvm::SmallVector<const clang::BinaryOperator *, 2> numbers;
};

} // namespace

/// The parameter whose value `e` is.
static const clang::ParmVarDecl *parameterRead(const clang::Expr &e) {
  const auto *name =
      llvm::dyn_cast<clang::DeclRefExpr>(e.IgnoreParenImpCasts());
  return name == nullptr ? nullptr
                         : llvm::dyn_cast<clang::ParmVarDecl>(name->getDecl());
}

static std::optional<Setter> setterOf(const clang::FunctionDecl *callee) {
  const clang::FunctionDecl *definition =
      callee == nullptr ? nullptr : callee->getDefinition();
  const auto *body =
      definition == nullptr
          ? nullptr
          : llvm::dyn_cast_or_null<clang::CompoundStmt>(definition->getBody());
  constexpr unsigned Most = 4;
  if (body == nullptr || definition->isVariadic() || body->body_empty() ||
      body->size() > Most || !definition->getReturnType()->isVoidType())
    return std::nullopt;
  Setter found;
  for (const clang::Stmt *each : body->body()) {
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
    if (assign == nullptr || assign->getOpcode() != clang::BO_Assign)
      return std::nullopt;
    const clang::Expr *to = assign->getLHS()->IgnoreParens();
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(to)) {
      const clang::Expr *array = element->getBase()->IgnoreParenImpCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(array))
        array = member->isArrow() ? member->getBase() : nullptr;
      found.value = parameterRead(*assign->getRHS());
      if (found.element != nullptr || array == nullptr ||
          !element->getType()->isPointerType() ||
          element->getType().isVolatileQualified() || found.value == nullptr ||
          parameterRead(*array) == nullptr ||
          parameterRead(*element->getIdx()) == nullptr ||
          parameterRead(*array) == found.value)
        return std::nullopt;
      found.element = element;
      continue;
    }
    if (!to->getType()->isArithmeticType() ||
        to->getType().isVolatileQualified() ||
        !llvm::isa<clang::MemberExpr>(to))
      return std::nullopt;
    found.numbers.push_back(assign);
  }
  if (found.element == nullptr)
    return std::nullopt;
  // Each number goes to the block that is stored, and is one that the function
  // is given.
  for (const clang::BinaryOperator *each : found.numbers) {
    const auto *member =
        llvm::cast<clang::MemberExpr>(each->getLHS()->IgnoreParens());
    if (!member->isArrow() || parameterRead(*member->getBase()) != found.value)
      return std::nullopt;
    const clang::Expr *given = each->getRHS()->IgnoreParenImpCasts();
    if (!llvm::isa<clang::IntegerLiteral>(given) &&
        (parameterRead(*given) == nullptr ||
         !given->getType()->isArithmeticType()))
      return std::nullopt;
  }
  return found;
}

namespace {

/// Makes the statements that stand for one call.
class Maker {
public:
  Maker(clang::ASTContext &ast, const clang::CallExpr &call,
        const Setter &setter)
      : ast(ast), call(call), setter(setter) {}

  [[nodiscard]] bool make(llvm::SmallVectorImpl<clang::Stmt *> &out) {
    const clang::Expr *value = argument(*setter.value);
    if (value == nullptr || value->HasSideEffects(ast))
      return false;
    clang::Expr *place = element();
    if (place == nullptr)
      return false;
    // (The value itself: what the rules say of it is said of the argument.)
    out.push_back(
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        assign(place, const_cast<clang::Expr *>(value)));
    for (const clang::BinaryOperator *each : setter.numbers) {
      const auto *member =
          llvm::cast<clang::MemberExpr>(each->getLHS()->IgnoreParens());
      clang::Expr *again = element();
      clang::Expr *number = copy(*each->getRHS(), /*ours=*/false);
      if (again == nullptr || number == nullptr || names(member))
        return false;
      clang::Expr *block = clang::ImplicitCastExpr::Create(
          ast, again->getType().getUnqualifiedType(), clang::CK_LValueToRValue,
          again, nullptr, clang::VK_PRValue, clang::FPOptionsOverride());
      out.push_back(
          assign(clang::MemberExpr::CreateImplicit(
                     ast, block, /*IsArrow=*/true, member->getMemberDecl(),
                     member->getType(), clang::VK_LValue, clang::OK_Ordinary),
                 number));
    }
    return true;
  }

private:
  clang::ASTContext &ast;
  const clang::CallExpr &call;
  const Setter &setter;

  [[nodiscard]] const clang::Expr *
  argument(const clang::ParmVarDecl &parameter) const {
    const unsigned index = parameter.getFunctionScopeIndex();
    return index < call.getNumArgs() ? call.getArg(index) : nullptr;
  }

  /// Whether an argument reads the member that a number goes to: it is read
  /// again after that.
  [[nodiscard]] bool names(const clang::MemberExpr *member) const {
    bool found = false;
    for (const clang::Expr *each : call.arguments())
      forEachStatement(each, [&](const clang::Stmt *inner) {
        const auto *read = llvm::dyn_cast<clang::MemberExpr>(inner);
        found = found || (read != nullptr &&
                          read->getMemberDecl() == member->getMemberDecl());
      });
    return found;
  }

  [[nodiscard]] clang::Stmt *assign(clang::Expr *to, clang::Expr *value) const {
    return clang::BinaryOperator::Create(
        ast, to, value, clang::BO_Assign, to->getType().getUnqualifiedType(),
        clang::VK_PRValue, clang::OK_Ordinary, call.getBeginLoc(),
        clang::FPOptionsOverride());
  }

  /// `q->heap[i]`, of the arguments.
  [[nodiscard]] clang::Expr *element() const {
    const clang::ArraySubscriptExpr &of = *setter.element;
    clang::Expr *base = copy(*of.getBase(), /*ours=*/false);
    clang::Expr *index = copy(*of.getIdx(), /*ours=*/false);
    return base == nullptr || index == nullptr
               ? nullptr
               : new (ast) clang::ArraySubscriptExpr(
                     base, index, of.getType(), clang::VK_LValue,
                     clang::OK_Ordinary, call.getBeginLoc());
  }

  /// A copy of `e`, which the function's body has, with its parameters
  /// replaced by the arguments; or of an argument (`ours`). Null if it is none
  /// of the few forms that an index and a place have.
  // NOLINTNEXTLINE(misc-no-recursion)
  [[nodiscard]] clang::Expr *copy(const clang::Expr &e, bool ours) const {
    const clang::SourceLocation at = call.getBeginLoc();
    if (const auto *parens = llvm::dyn_cast<clang::ParenExpr>(&e))
      return copy(*parens->getSubExpr(), ours);
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(&e)) {
      if (!ours && cast->getCastKind() == clang::CK_LValueToRValue)
        if (const clang::ParmVarDecl *parameter =
                llvm::isa<clang::DeclRefExpr>(
                    cast->getSubExpr()->IgnoreParens())
                    ? parameterRead(*cast->getSubExpr())
                    : nullptr) {
          const clang::Expr *given = argument(*parameter);
          return given == nullptr || given->HasSideEffects(ast)
                     ? nullptr
                     : copy(*given, /*ours=*/true);
        }
      clang::Expr *of = copy(*cast->getSubExpr(), ours);
      return of == nullptr
                 ? nullptr
                 : clang::ImplicitCastExpr::Create(
                       ast, cast->getType(), cast->getCastKind(), of, nullptr,
                       cast->getValueKind(), clang::FPOptionsOverride());
    }
    if (const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(&e)) {
      if (!ours || !llvm::isa<clang::VarDecl>(name->getDecl()))
        return nullptr;
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      auto *variable = const_cast<clang::VarDecl *>(
          llvm::cast<clang::VarDecl>(name->getDecl()));
      return clang::DeclRefExpr::Create(
          ast, clang::NestedNameSpecifierLoc(), clang::SourceLocation(),
          variable, /*RefersToEnclosingVariableOrCapture=*/false, at,
          name->getType(), name->getValueKind());
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(&e)) {
      bool arrow = member->isArrow();
      clang::Expr *base = copy(*member->getBase(), ours);
      // (`put(&t->jobs, …)`: of `t->jobs`.)
      if (const auto *address =
              arrow ? llvm::dyn_cast_or_null<clang::UnaryOperator>(base)
                    : nullptr;
          address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
        base = address->getSubExpr();
        arrow = false;
      }
      return base == nullptr ? nullptr
                             : clang::MemberExpr::CreateImplicit(
                                   ast, base, arrow, member->getMemberDecl(),
                                   member->getType(), member->getValueKind(),
                                   member->getObjectKind());
    }
    if (const auto *number = llvm::dyn_cast<clang::IntegerLiteral>(&e))
      return clang::IntegerLiteral::Create(ast, number->getValue(),
                                           number->getType(), at);
    if (!ours)
      return nullptr;
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(&e);
        unary != nullptr && unary->getOpcode() == clang::UO_AddrOf) {
      clang::Expr *of = copy(*unary->getSubExpr(), ours);
      return of == nullptr ? nullptr
                           : clang::UnaryOperator::Create(
                                 ast, of, clang::UO_AddrOf, unary->getType(),
                                 clang::VK_PRValue, clang::OK_Ordinary, at,
                                 false, clang::FPOptionsOverride());
    }
    if (const auto *both = llvm::dyn_cast<clang::BinaryOperator>(&e);
        both != nullptr &&
        (both->isAdditiveOp() || both->isMultiplicativeOp()) &&
        both->getType()->isIntegerType()) {
      clang::Expr *left = copy(*both->getLHS(), ours);
      clang::Expr *right = copy(*both->getRHS(), ours);
      return left == nullptr || right == nullptr
                 ? nullptr
                 : clang::BinaryOperator::Create(
                       ast, left, right, both->getOpcode(), both->getType(),
                       clang::VK_PRValue, clang::OK_Ordinary, at,
                       clang::FPOptionsOverride());
    }
    return nullptr;
  }
};

} // namespace

InlinedStores::InlinedStores(clang::ASTContext &ast,
                             const clang::FunctionDecl &function)
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    : ast(ast), function(const_cast<clang::FunctionDecl &>(function)) {
  if (ast.getLangOpts().CPlusPlus || !function.hasBody())
    return;
  forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
    const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
    if (call == nullptr || call->getBeginLoc().isMacroID() ||
        call->getDirectCallee() == nullptr ||
        call->getDirectCallee()->getDefinition() == &function)
      return;
    const std::optional<Setter> setter = setterOf(call->getDirectCallee());
    llvm::SmallVector<clang::Stmt *, 3> made;
    if (setter && Maker(ast, *call, *setter).make(made))
      calls.try_emplace(call, std::move(made));
  });
}

InlinedStores::~InlinedStores() {
  undo();
}

// NOLINTNEXTLINE(misc-no-recursion)
void InlinedStores::walk(clang::Stmt *&slot) {
  for (clang::Stmt *&child : slot->children())
    if (child != nullptr && !llvm::isa<clang::Expr, clang::DeclStmt>(child))
      walk(child);
  auto *block = llvm::dyn_cast<clang::CompoundStmt>(slot);
  const auto made = [&](const clang::Stmt *each) {
    const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(each);
    return call == nullptr ? calls.end() : calls.find(call);
  };
  llvm::SmallVector<clang::Stmt *, 16> rest;
  clang::SourceLocation begin;
  clang::SourceLocation end;
  if (block != nullptr) {
    if (llvm::all_of(block->body(), [&](const clang::Stmt *each) {
          return made(each) == calls.end();
        }))
      return;
    for (clang::Stmt *each : block->body())
      if (auto *const found = made(each); found != calls.end())
        rest.append(found->second.begin(), found->second.end());
      else
        rest.push_back(each);
    begin = block->getLBracLoc();
    end = block->getRBracLoc();
  } else {
    // (`if (i) put(q, i, j);`)
    const auto arm = [&](clang::Stmt *statement) {
      if (const auto *const found = made(statement); found != calls.end()) {
        clang::Stmt *one = clang::CompoundStmt::Create(
            ast, found->second, clang::FPOptionsOverride(),
            statement->getBeginLoc(), statement->getEndLoc());
        for (clang::Stmt *&child : slot->children())
          if (child == statement) {
            changed.emplace_back(&child, statement);
            child = one;
          }
      }
    };
    if (auto *test = llvm::dyn_cast<clang::IfStmt>(slot)) {
      arm(test->getThen());
      arm(test->getElse());
    } else if (auto *loop = llvm::dyn_cast<clang::WhileStmt>(slot)) {
      arm(loop->getBody());
    } else if (auto *counted = llvm::dyn_cast<clang::ForStmt>(slot)) {
      arm(counted->getBody());
    } else if (auto *once = llvm::dyn_cast<clang::DoStmt>(slot)) {
      arm(once->getBody());
    }
    return;
  }
  changed.emplace_back(&slot, slot);
  slot = clang::CompoundStmt::Create(
      ast, rest, block->getStoredFPFeaturesOrDefault(), begin, end);
}

void InlinedStores::apply() {
  if (applied || calls.empty())
    return;
  applied = true;
  whole = function.getBody();
  clang::Stmt *body = whole;
  walk(body);
  // (The body's own block is the last, and stands in no slot.)
  if (body != whole)
    changed.pop_back();
  function.setBody(body);
}

void InlinedStores::undo() {
  if (!applied)
    return;
  applied = false;
  function.setBody(whole);
  for (const auto &[slot, statement] : llvm::reverse(changed))
    *slot = statement;
  changed.clear();
}

std::vector<std::pair<clang::SourceRange, clang::SourceRange>>
InlinedStores::ranges() const {
  std::vector<std::pair<clang::SourceRange, clang::SourceRange>> found;
  for (const auto &[call, made] : calls)
    found.emplace_back(call->getSourceRange(), call->getSourceRange());
  return found;
}

bool InlinedStores::made(const clang::Stmt *statement) const {
  return statement != nullptr && llvm::any_of(calls, [&](const auto &each) {
           return llvm::is_contained(each.second, statement);
         });
}

} // namespace weavec::frontend
