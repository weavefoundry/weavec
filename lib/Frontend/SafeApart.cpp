//===- SafeApart.cpp - Two objects that a test tells apart ------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Whether two pointers that a call is given are known to be two, by what the
// function tested on its way there (RFC 0043, amendment 294):
//
//   if (i != j)
//     merge(&v->items[i], &v->items[j]);
//
//   for (size_t i = 0; i < v->count; i++)
//     for (size_t j = i + 1; j < v->count; j++) … merge(…);
//
// Each pointer is read as a sum of names and a constant. What holds where the
// call stands is read off the statements round it, from the inside out: the
// conditions of the branches and loops that it is in, the tests before it that
// leave, and what a local was started with. It ends at the first statement
// that may change one of the names.
//
// In C++ the two are places: `v[i]`, `*it`, `m[key].rows`, or references (RFC
// 0053, amendment 263). Each is read as a name and what leads from there to a
// part, and two places are apart where the first indexes, iterators or keys
// that may differ do.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"
#include "SafeCxxKinds.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/Stmt.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/SaveAndRestore.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>

namespace weavec::frontend {

static const core::LibrarySpec &table() {
  return core::LibrarySpec::shipped();
}

namespace {

/// A name: its value, or (of a reference) where its object is.
struct Name {
  const clang::Expr *expression = nullptr;
  bool address = false;
};
/// Names, each so many times, and a constant.
struct Sum {
  llvm::SmallVector<std::pair<Name, std::int64_t>, 4> terms;
  std::int64_t constant = 0;
};

class Tests {
public:
  Tests(const clang::FunctionDecl &function, const clang::ParentMap &parents,
        const clang::ASTContext &ast,
        llvm::function_ref<bool(const clang::Stmt *)> leaves,
        llvm::function_ref<bool(clang::QualType)> position = nullptr)
      : function(function), parents(parents), ast(ast), leaves(leaves),
        position(position), cxx(ast.getLangOpts().CPlusPlus) {}

  [[nodiscard]] bool apart(const clang::Expr &one, const clang::Expr &other,
                           const clang::Stmt &at) {
    // (In C++ every call has some: `add` knows the ones that have none.)
    if (!cxx && (one.HasSideEffects(ast) || other.HasSideEffects(ast)))
      return false;
    if (parted(one, other, at))
      return true;
    // (`struct item *a = &v->items[i], *b = &v->items[j];`)
    const clang::Expr *whole = valueOf(one, at);
    const clang::Expr *part = valueOf(other, at);
    return (whole != &one || part != &other) && parted(*whole, *part, at);
  }

  /// An index or a key: `last`, the last index of that container; the first
  /// where both are null.
  struct Index {
    const clang::Expr *written = nullptr;
    const clang::Expr *last = nullptr;
  };
  [[nodiscard]] bool indexes(const Index &one, const Index &other,
                             const clang::Stmt &at) {
    if (one.written != nullptr && other.written != nullptr)
      return apart(*one.written, *other.written, at);
    first = {};
    second = {};
    const auto sum = [&](Sum &into, const Index &index) {
      if (index.last != nullptr) {
        add(into, {.expression = index.last}, 1);
        into.constant = -1;
      }
      return index.written == nullptr || add(into, *index.written, 1);
    };
    return sum(first, one) && sum(second, other) && settled(at);
  }

  /// Whether a test of the two would tell something, by what is in them.
  [[nodiscard]] bool comparable(const clang::Expr &one,
                                const clang::Expr &other) {
    Sum left;
    Sum right;
    if (!add(left, one, 1) || !add(right, other, 1))
      return false;
    const Sum both = less(left, right);
    return !both.terms.empty() &&
           llvm::all_of(both.terms,
                        [&](const auto &term) { return steady(term.first); });
  }

  /// Whether the objects that two references name are two.
  [[nodiscard]] bool objects(const clang::Expr &one, const clang::Expr &other,
                             const clang::Stmt &at) {
    first = {};
    second = {};
    add(first, {.expression = &one, .address = true}, 1);
    add(second, {.expression = &other, .address = true}, 1);
    return settled(at);
  }

  /// Whether what is written in `value`, which declared `variable`, means the
  /// same at `at`.
  [[nodiscard]] bool standsFor(const clang::VarDecl &variable,
                               llvm::ArrayRef<const clang::Expr *> values,
                               const clang::Stmt &at) {
    // (One at a time: `g[i][n - i]`.)
    return llvm::all_of(values, [&](const clang::Expr *value) {
      between = {};
      if (!add(between, *value, 1))
        return false;
      llvm::erase_if(between.terms,
                     [](const auto &term) { return term.first.address; });
      return llvm::all_of(
                 between.terms,
                 [&](const auto &term) { return steady(term.first); }) &&
             lasts(variable, at);
    });
  }

  /// Whether the local pointer `named` has what it was made with at `at`.
  [[nodiscard]] bool asMade(const clang::DeclRefExpr &named,
                            const clang::VarDecl &variable,
                            const clang::Stmt &at) {
    between = {};
    add(between, {.expression = &named}, 1);
    return steady({.expression = &named}) && lasts(variable, at);
  }

private:
  [[nodiscard]] bool parted(const clang::Expr &one, const clang::Expr &other,
                            const clang::Stmt &at) {
    first = {};
    second = {};
    return add(first, one, 1) && add(second, other, 1) && settled(at);
  }
  [[nodiscard]] bool settled(const clang::Stmt &at) {
    between = less(first, second);
    if (between.terms.empty())
      return between.constant != 0;
    if (!llvm::all_of(between.terms,
                      [&](const auto &term) { return steady(term.first); }))
      return false;
    const llvm::SaveAndRestore<bool> both(
        exchangeable, between.terms.size() == 2 && between.constant == 0 &&
                          between.terms[0].second == -between.terms[1].second);
    return told(at);
  }

  /// Whether `call` is `std::swap(x, y)` with `use` as one of the two.
  static bool swaps(const clang::CallExpr &call, const clang::Expr &use) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    return callee != nullptr && isLibrary(*callee) && call.getNumArgs() == 2 &&
           table().functionIs(CxxKinds::qualifiedName(*callee), "swaps") &&
           llvm::any_of(call.arguments(), [&](const clang::Expr *each) {
             return same(each, &use);
           });
  }

  /// What the local pointer `named` was made with, if it still is that at
  /// `at`: itself if not.
  [[nodiscard]] const clang::Expr *valueOf(const clang::Expr &named,
                                           const clang::Stmt &at) {
    const auto *reference =
        llvm::dyn_cast<clang::DeclRefExpr>(named.IgnoreParenImpCasts());
    const auto *variable =
        reference == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
    Sum value;
    if (variable == nullptr || variable->getInit() == nullptr ||
        !steady({.expression = reference}) ||
        (!cxx && variable->getInit()->HasSideEffects(ast)) ||
        !add(value, *variable->getInit(), 1) ||
        !llvm::all_of(value.terms,
                      [&](const auto &term) { return steady(term.first); }))
      return &named;
    between = std::move(value);
    const bool stays = lasts(*variable, at);
    between = {};
    add(between, {.expression = reference}, 1);
    return stays && lasts(*variable, at) ? variable->getInit() : &named;
  }

  /// Whether nothing between the declaration of `variable` and `at` changes
  /// one of the names in `between`.
  [[nodiscard]] bool lasts(const clang::VarDecl &variable,
                           const clang::Stmt &at) const {
    const clang::Stmt *inner = &at;
    for (const clang::Stmt *outer = parents.getParent(inner); outer != nullptr;
         inner = outer, outer = parents.getParent(inner)) {
      if (llvm::isa<clang::LabelStmt, clang::SwitchCase>(outer))
        return false;
      const auto *block = llvm::dyn_cast<clang::CompoundStmt>(outer);
      if (block == nullptr) {
        if (changes(outer))
          return false;
        continue;
      }
      for (const clang::Stmt *each : llvm::reverse(llvm::make_range(
               block->body_begin(), llvm::find(block->body(), inner)))) {
        const auto *declared = llvm::dyn_cast<clang::DeclStmt>(each);
        if (declared != nullptr &&
            llvm::is_contained(declared->decls(), &variable))
          return true;
        if (changes(each))
          return false;
      }
    }
    return false;
  }

  /// What a comparison says of the names in `between`, added up: that it, and
  /// a constant, is not below zero, not zero, or not above zero.
  struct Fact {
    bool below = false;
    bool zero = false;
    bool above = false;
  };

  static bool same(const Name &a, const Name &b) {
    return a.address == b.address && same(a.expression, b.expression);
  }
  /// The pointer or the library's iterator in `*at` or `at->`: null if `e` is
  /// neither.
  static const clang::Expr *behind(const clang::Expr &e) {
    if (const auto *target = llvm::dyn_cast<clang::UnaryOperator>(&e))
      return target->getOpcode() == clang::UO_Deref
                 ? target->getSubExpr()->IgnoreParenImpCasts()
                 : nullptr;
    const auto *call = llvm::dyn_cast<clang::CXXOperatorCallExpr>(&e);
    return call != nullptr && call->getNumArgs() == 1 &&
                   (call->getOperator() == clang::OO_Arrow ||
                    call->getOperator() == clang::OO_Star) &&
                   call->getDirectCallee() != nullptr &&
                   isLibrary(*call->getDirectCallee())
               ? call->getArg(0)->IgnoreParenImpCasts()
               : nullptr;
  }
  /// The container and the index in `rows[i]`, of an array or a container of
  /// the library: null if `e` is no such element.
  static std::pair<const clang::Expr *, const clang::Expr *>
  elementIn(const clang::Expr &e) {
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(&e))
      return {element->getBase()->IgnoreParenImpCasts(),
              element->getIdx()->IgnoreParenImpCasts()};
    const auto *call = llvm::dyn_cast<clang::CXXOperatorCallExpr>(&e);
    return call != nullptr && call->getNumArgs() == 2 &&
                   call->getOperator() == clang::OO_Subscript &&
                   call->getDirectCallee() != nullptr &&
                   isLibrary(*call->getDirectCallee())
               ? std::pair{call->getArg(0)->IgnoreParenImpCasts(),
                           call->getArg(1)->IgnoreParenImpCasts()}
               : std::pair<const clang::Expr *, const clang::Expr *>{};
  }
  /// What the name `e` goes on with, one step nearer to the local that it
  /// begins with: null at that.
  static const clang::Expr *before(const clang::Expr &e) {
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(&e))
      return member->getBase()->IgnoreParenImpCasts();
    if (const clang::Expr *at = behind(e))
      return at;
    return elementIn(e).first;
  }
  /// Whether the name `e` leads through an element.
  static bool inElement(const clang::Expr &e) {
    for (const clang::Expr *part = &e; part != nullptr; part = before(*part))
      if (elementIn(*part).first != nullptr)
        return true;
    return false;
  }
  /// Whether `call` is given nothing beside its parameters that it may write:
  /// `scanf("%zu", &edge->from)`.
  static bool leavesOthers(const clang::CallExpr &call,
                           const clang::FunctionDecl &callee) {
    return !callee.isVariadic() ||
           llvm::all_of(llvm::drop_begin(
                            call.arguments(),
                            std::min(call.getNumArgs(), callee.getNumParams())),
                        [](const clang::Expr *given) {
                          const clang::QualType type = given->getType();
                          return !type->isAnyPointerType() ||
                                 type->getPointeeType().isConstQualified() ||
                                 type->getPointeeType()->isCharType();
                        });
  }
  /// Whether `a` and `b` are one name, as written.
  static bool same(const clang::Expr *a, const clang::Expr *b) {
    a = a->IgnoreParenImpCasts();
    b = b->IgnoreParenImpCasts();
    if (const clang::Expr *from = behind(*a)) {
      const clang::Expr *other = behind(*b);
      return other != nullptr && same(from, other);
    }
    if (const auto [in, index] = elementIn(*a); in != nullptr) {
      const auto [other, second] = elementIn(*b);
      return other != nullptr && same(in, other) && same(index, second);
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(a)) {
      const auto *other = llvm::dyn_cast<clang::MemberExpr>(b);
      return other != nullptr && member->isArrow() == other->isArrow() &&
             member->getMemberDecl()->getCanonicalDecl() ==
                 other->getMemberDecl()->getCanonicalDecl() &&
             same(member->getBase(), other->getBase());
    }
    if (llvm::isa<clang::CXXThisExpr>(a))
      return llvm::isa<clang::CXXThisExpr>(b);
    if (const auto *number = llvm::dyn_cast<clang::IntegerLiteral>(a)) {
      const auto *other = llvm::dyn_cast<clang::IntegerLiteral>(b);
      return other != nullptr && number->getValue().getZExtValue() ==
                                     other->getValue().getZExtValue();
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(a);
    const auto *other = llvm::dyn_cast<clang::DeclRefExpr>(b);
    return named != nullptr && other != nullptr &&
           named->getDecl() == other->getDecl();
  }

  static void add(Sum &sum, const Name &name, std::int64_t times) {
    for (auto &[known, count] : sum.terms)
      if (same(known, name)) {
        count += times;
        llvm::erase_if(sum.terms, [](const auto &e) { return e.second == 0; });
        return;
      }
    sum.terms.emplace_back(name, times);
  }

  static Sum less(Sum a, const Sum &b) {
    a.constant -= b.constant;
    for (const auto &[name, count] : b.terms)
      add(a, name, -count);
    return a;
  }

  /// `e` without its parentheses and, in C++, what makes a copy of it.
  static const clang::Expr *plain(const clang::Expr *e) {
    for (;;) {
      e = e->IgnoreParens();
      const auto *copy = llvm::dyn_cast<clang::CXXConstructExpr>(e);
      if (const auto *made = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(e))
        e = made->getSubExpr();
      else if (const auto *bound =
                   llvm::dyn_cast<clang::CXXBindTemporaryExpr>(e))
        e = bound->getSubExpr();
      else if (const auto *cleanups =
                   llvm::dyn_cast<clang::ExprWithCleanups>(e))
        e = cleanups->getSubExpr();
      else if (copy != nullptr && copy->getNumArgs() == 1 &&
               copy->getConstructor()->isCopyOrMoveConstructor())
        e = copy->getArg(0);
      else
        return e;
    }
  }
  /// `e` without its parentheses and the casts that keep its value: null if
  /// one does not.
  [[nodiscard]] const clang::Expr *bare(const clang::Expr *e) const {
    for (e = plain(e); const auto *cast = llvm::dyn_cast<clang::CastExpr>(e);
         e = plain(cast->getSubExpr())) {
      const clang::QualType to = cast->getType();
      const clang::QualType from = cast->getSubExpr()->getType();
      const bool numbers = to->isIntegerType() && from->isIntegerType() &&
                           ast.getTypeSize(to) >= ast.getTypeSize(from);
      const bool pointers =
          to->isPointerType() &&
          (from->isArrayType() ||
           (from->isPointerType() &&
            clang::ASTContext::hasSameUnqualifiedType(to->getPointeeType(),
                                                      from->getPointeeType())));
      if (!numbers && !pointers &&
          !clang::ASTContext::hasSameUnqualifiedType(to.getNonReferenceType(),
                                                     from))
        return nullptr;
    }
    return e;
  }

  /// Adds `times` times `e` to `sum`; whether it is such a sum.
  [[nodiscard]] bool add(Sum &sum, const clang::Expr &expression,
                         std::int64_t times) const {
    const clang::Expr *e = bare(&expression);
    if (e == nullptr)
      return false;
    clang::Expr::EvalResult value;
    if (e->getType()->isIntegerType() && e->EvaluateAsInt(value, ast)) {
      if (value.Val.getInt().getSignificantBits() > 31)
        return false;
      sum.constant += times * value.Val.getInt().getExtValue();
      return true;
    }
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
      if (const auto *object = llvm::dyn_cast<clang::DeclRefExpr>(
              address->getSubExpr()->IgnoreParens());
          object != nullptr && cxx) {
        add(sum, {.expression = object, .address = true}, times);
        return true;
      }
      const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(
          address->getSubExpr()->IgnoreParens());
      return element != nullptr && add(sum, *element->getBase(), times) &&
             add(sum, *element->getIdx(), times);
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e))
      // (Not the distance of two pointers, which is one of its own.)
      return binary->isAdditiveOp() &&
             (binary->getType()->isPointerType() ||
              !binary->getLHS()->getType()->isPointerType()) &&
             add(sum, *binary->getLHS(), times) &&
             add(sum, *binary->getRHS(),
                 binary->getOpcode() == clang::BO_Add ? times : -times);
    const bool element = elementIn(*e).first != nullptr;
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e);
        call != nullptr && !element)
      return addCall(sum, *call, times);
    if (!element && !llvm::isa<clang::DeclRefExpr, clang::MemberExpr>(e))
      return false;
    add(sum, {.expression = e}, times);
    return true;
  }
  /// The same of `std::next(it)`, `it + 2`, `v.size()`.
  [[nodiscard]] bool addCall(Sum &sum, const clang::CallExpr &call,
                             std::int64_t times) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr || !isLibrary(*callee))
      return false;
    const auto isPosition = [&](const clang::Expr &given) {
      return given.getType()->isPointerType() ||
             (position && position(given.getType()));
    };
    if (const auto *step = llvm::dyn_cast<clang::CXXOperatorCallExpr>(&call))
      return (step->getOperator() == clang::OO_Plus ||
              step->getOperator() == clang::OO_Minus) &&
             step->getNumArgs() == 2 && isPosition(*step->getArg(0)) &&
             step->getArg(1)->getType()->isIntegerType() &&
             add(sum, *step->getArg(0), times) &&
             add(sum, *step->getArg(1),
                 step->getOperator() == clang::OO_Plus ? times : -times);
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call)) {
      const clang::Expr *object = member->getImplicitObjectArgument();
      if (call.getNumArgs() != 0 || object == nullptr ||
          !CxxKinds::memberIs(*member->getMethodDecl(), object->getType(),
                              "extent"))
        return false;
      object = object->IgnoreParenImpCasts();
      if (!llvm::isa<clang::DeclRefExpr, clang::MemberExpr>(object))
        return false;
      add(sum, {.expression = object}, times);
      return true;
    }
    const std::string name = CxxKinds::qualifiedName(*callee);
    if (!table().functionIs(name, "steps") || call.getNumArgs() == 0 ||
        !isPosition(*call.getArg(0)))
      return false;
    const std::int64_t way =
        table().functionIs(name, "backward") ? -times : times;
    const bool counted = call.getNumArgs() > 1 &&
                         !llvm::isa<clang::CXXDefaultArgExpr>(call.getArg(1));
    if (!counted)
      sum.constant += way;
    return add(sum, *call.getArg(0), times) &&
           (!counted || (call.getArg(1)->getType()->isIntegerType() &&
                         add(sum, *call.getArg(1), way)));
  }

  /// Whether `name` is a local variable whose address nothing takes, or a
  /// member that is reached from one.
  [[nodiscard]] bool steady(const Name &name) const {
    // (A reference is to one object as long as it is there.)
    if (name.address)
      return true;
    const clang::Expr *e = name.expression->IgnoreParenImpCasts();
    if (cxx || inElement(*e))
      return onlyRead(*e);
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      e = member->getBase()->IgnoreParenImpCasts();
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr || !variable->hasLocalStorage())
      return false;
    bool taken = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *address = llvm::dyn_cast<clang::UnaryOperator>(each);
      const auto *of =
          address == nullptr || address->getOpcode() != clang::UO_AddrOf
              ? nullptr
              : llvm::dyn_cast<clang::DeclRefExpr>(
                    address->getSubExpr()->IgnoreParens());
      taken = taken || (of != nullptr && of->getDecl() == variable);
    });
    return !taken;
  }

  /// Whether the name `e`, in C++, is a local number, pointer, iterator or
  /// string that nothing changes but what is written as a change of it.
  [[nodiscard]] bool onlyRead(const clang::Expr &e) const {
    if (inMemory(e)) {
      const clang::QualType type = e.getType();
      return (type->isIntegerType() || isText(type)) && rootOf(e) != nullptr;
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(&e);
    // (`auto [from, to] = edge;`, which are locals too.)
    if (const auto *part =
            named == nullptr
                ? nullptr
                : llvm::dyn_cast<clang::BindingDecl>(named->getDecl()))
      return !named->refersToEnclosingVariableOrCapture() &&
             (part->getType()->isIntegerType() || isText(part->getType())) &&
             eachUse(*part, [&](const clang::DeclRefExpr &use) {
               return use.getType().isConstQualified() || readsOrSteps(use);
             });
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr || !variable->hasLocalStorage() ||
        named->refersToEnclosingVariableOrCapture())
      return false;
    const clang::QualType type = variable->getType();
    const bool text = isText(type);
    if (type->isReferenceType()
            ? !text || !type->getPointeeType().isConstQualified()
            : !text && !type->isIntegerType() && !type->isPointerType() &&
                  !(position && position(type)))
      return false;
    return eachUse(*variable, [&](const clang::DeclRefExpr &use) {
      return use.getType().isConstQualified() || readsOrSteps(use);
    });
  }
  [[nodiscard]] bool
  eachUse(const clang::ValueDecl &variable,
          llvm::function_ref<bool(const clang::DeclRefExpr &)> holds) const {
    bool all = true;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(each);
      all =
          all && (use == nullptr || use->getDecl() != &variable || holds(*use));
    });
    return all;
  }

  /// Whether the name `e`, in C++, is a member (`edge.from`), or a name of
  /// one (`const auto &[from, to] = edge;`): what is in memory that other
  /// names may lead to.
  static bool inMemory(const clang::Expr &e) {
    if (before(e) != nullptr)
      return true;
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(&e);
    const auto *part =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::BindingDecl>(named->getDecl());
    if (part == nullptr)
      return false;
    const auto *whole =
        llvm::dyn_cast_or_null<clang::VarDecl>(part->getDecomposedDecl());
    // (`std::tuple<int &, int &>`.)
    const clang::VarDecl *held = part->getHoldingVar();
    const auto *member =
        llvm::dyn_cast_or_null<clang::MemberExpr>(part->getBinding());
    return whole == nullptr || whole->getType()->isReferenceType() ||
           (held != nullptr && !held->getType()->isRValueReferenceType()) ||
           (member != nullptr &&
            member->getMemberDecl()->getType()->isReferenceType());
  }
  /// The local that such a name begins with, as it is used in `e`: null where
  /// there is none, or where another member's reference leads on.
  [[nodiscard]] const clang::DeclRefExpr *rootOf(const clang::Expr &e) const {
    const clang::Expr *base = &e;
    for (const clang::Expr *next = before(e); next != nullptr;
         base = next, next = before(*next)) {
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(base);
      if (member != nullptr &&
          (!llvm::isa<clang::FieldDecl>(member->getMemberDecl()) ||
           member->getMemberDecl()->getType()->isReferenceType()))
        return nullptr;
      const clang::Expr *place = elementIn(*base).second;
      const auto *index = llvm::dyn_cast_or_null<clang::DeclRefExpr>(place);
      if (place != nullptr && !llvm::isa<clang::IntegerLiteral>(place) &&
          (index == nullptr || !index->getType()->isIntegerType() ||
           inMemory(*index) || !onlyRead(*index)))
        return nullptr;
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(base);
    if (named == nullptr || named->refersToEnclosingVariableOrCapture())
      return nullptr;
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return llvm::isa<clang::BindingDecl>(named->getDecl()) ||
                   (variable != nullptr && variable->hasLocalStorage())
               ? named
               : nullptr;
  }
  /// Whether nothing but what is written in the function as a change of it
  /// changes the member `e`: of a local that has no other name.
  [[nodiscard]] bool ownMember(const clang::Expr &e) const {
    for (const clang::Expr *base = &e; before(*base) != nullptr;
         base = before(*base)) {
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(base);
      if (member == nullptr || member->isArrow())
        return false;
    }
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(rootOf(e)->getDecl());
    if (variable == nullptr || variable->getType()->isReferenceType())
      return false;
    if (variable->getType().isConstQualified())
      return true;
    return eachUse(*variable, [&](const clang::DeclRefExpr &use) {
      const clang::Expr *at = &use;
      const auto *member =
          llvm::dyn_cast_or_null<clang::MemberExpr>(parents.getParent(at));
      for (; member != nullptr &&
             llvm::isa<clang::FieldDecl>(member->getMemberDecl());
           member =
               llvm::dyn_cast_or_null<clang::MemberExpr>(parents.getParent(at)))
        at = member;
      return at->getType().isConstQualified() || readsOrSteps(*at);
    });
  }
  /// Whether `statement` may change the member `e`.
  [[nodiscard]] bool changesMember(const clang::Stmt &statement,
                                   const clang::Expr &e) const {
    const clang::ValueDecl *root = rootOf(e)->getDecl();
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&statement))
      return llvm::any_of(declared->decls(), [&](const clang::Decl *each) {
        const auto *whole = llvm::dyn_cast<clang::DecompositionDecl>(each);
        return each == root || (whole != nullptr &&
                                llvm::is_contained(whole->bindings(), root));
      });
    // (The function that awaits something is not the only one that runs.)
    const bool own = ownMember(e);
    if (llvm::isa<clang::CoroutineSuspendExpr, clang::CXXDeleteExpr>(statement))
      return !own;
    if (const auto *made = llvm::dyn_cast<clang::CXXConstructExpr>(&statement))
      return !own && !isLibrary(*made->getConstructor()) &&
             !(made->getConstructor()->isDefaulted() &&
               made->getConstructor()->getParent()->hasTrivialDestructor());
    const clang::Expr *assigned = changedBy(statement);
    const bool moves = assigned != nullptr && position &&
                       position(assigned->getType().getNonReferenceType());
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&statement);
        call != nullptr && !own && !moves && !leavesMemory(*call))
      return true;
    if (assigned == nullptr)
      return false;
    assigned = assigned->IgnoreParenImpCasts();
    if (const auto *target = llvm::dyn_cast<clang::DeclRefExpr>(assigned)) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(target->getDecl());
      // (A local number that has no other name is not `e`.)
      for (const clang::Expr *part = &e; part != nullptr; part = before(*part))
        if (const auto *index = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
                elementIn(*part).second);
            index != nullptr && index->getDecl() == target->getDecl())
          return true;
      return target->getDecl() == root ||
             (!own && (variable == nullptr || !variable->hasLocalStorage() ||
                       !(variable->getType()->isScalarType() ||
                         (position && position(variable->getType()))) ||
                       !eachUse(*variable, [&](const clang::DeclRefExpr &use) {
                         return readsOrSteps(use);
                       })));
    }
    const auto *target = llvm::dyn_cast<clang::MemberExpr>(assigned);
    if (target == nullptr || target->getType()->isRecordType())
      return !own || target != nullptr;
    for (const clang::Expr *part = &e; part != nullptr; part = before(*part))
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(part);
          member != nullptr && member->getMemberDecl()->getCanonicalDecl() ==
                                   target->getMemberDecl()->getCanonicalDecl())
        return true;
    return !own && !llvm::isa<clang::MemberExpr>(e);
  }
  /// Whether `call`, in C++, changes nothing that the function did not make:
  /// one of the library's that is given only values and references to `const`.
  static bool leavesMemory(const clang::CallExpr &call) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr || !isLibrary(*callee) ||
        !leavesOthers(call, *callee))
      return false;
    if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(callee);
        method != nullptr && !method->isStatic() && !method->isConst()) {
      const auto is = [&](llvm::StringRef clause) {
        return CxxKinds::memberIs(*method, clang::QualType(), clause);
      };
      if (method->getOverloadedOperator() != clang::OO_Subscript &&
          !is("element") && !is("first") && !is("last") && !is("starts") &&
          !is("ends"))
        return false;
    }
    return llvm::all_of(callee->parameters(),
                        [](const clang::ParmVarDecl *parameter) {
                          const clang::QualType type = parameter->getType();
                          return type->isPointerType() ||
                                         type->isLValueReferenceType()
                                     ? type->getPointeeType().isConstQualified()
                                     : type->isArithmeticType() ||
                                           type->isEnumeralType();
                        }) &&
           llvm::none_of(call.arguments(), [](const clang::Expr *given) {
             return CxxKinds::anyCallable(given->getType());
           });
  }
  static bool isText(clang::QualType type) {
    const clang::CXXRecordDecl *record =
        type.getNonReferenceType()->getAsCXXRecordDecl();
    return record != nullptr &&
           table().classMember(CxxKinds::qualifiedName(*record), "strings",
                               "c_str");
  }
  [[nodiscard]] bool readsOrSteps(const clang::Expr &use) const {
    // (Another function's code, which may run at any time.)
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(&use);
    if (named != nullptr && named->refersToEnclosingVariableOrCapture())
      return false;
    const clang::Expr *at = &use;
    const clang::Stmt *up = parents.getParent(at);
    while (const auto *paren = llvm::dyn_cast_or_null<clang::ParenExpr>(up)) {
      at = paren;
      up = parents.getParent(up);
    }
    if (up == nullptr)
      return false;
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(up))
      return cast->getCastKind() == clang::CK_LValueToRValue ||
             (cast->getCastKind() == clang::CK_NoOp &&
              cast->getType().isConstQualified());
    // (`std::swap(x, y)`, which `changes` knows.)
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(up);
        call != nullptr && swaps(*call, use))
      return true;
    return changedBy(*up) == at;
  }
  /// What `statement` assigns to or steps, by an operator.
  static const clang::Expr *changedBy(const clang::Stmt &statement) {
    if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(&statement))
      return assign->isAssignmentOp() ? assign->getLHS() : nullptr;
    if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(&statement))
      return step->isIncrementDecrementOp() ? step->getSubExpr() : nullptr;
    const auto *call = llvm::dyn_cast<clang::CXXOperatorCallExpr>(&statement);
    return call != nullptr && call->getNumArgs() != 0 &&
                   (call->isAssignmentOp() ||
                    call->getOperator() == clang::OO_PlusPlus ||
                    call->getOperator() == clang::OO_MinusMinus)
               ? call->getArg(0)
               : nullptr;
  }

  /// Whether `statement` may give one of the names another value.
  [[nodiscard]] bool changes(const clang::Stmt *statement) const {
    bool found = false;
    if (statement != nullptr)
      forEachStatement(statement, [&](const clang::Stmt *each) {
        // (`if (x == y) return; if (…) std::swap(x, y);`: they are two still.)
        if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
            call != nullptr && cxx && exchangeable &&
            llvm::all_of(between.terms, [&](const auto &term) {
              return !term.first.address &&
                     swaps(*call, *term.first.expression);
            }))
          return;
        found = found || llvm::any_of(between.terms, [&](const auto &term) {
                  return changes(*each, term.first);
                });
      });
    return found;
  }

  [[nodiscard]] bool changes(const clang::Stmt &statement,
                             const Name &changed) const {
    const clang::Expr *name = changed.expression;
    const clang::Expr *assigned =
        changed.address ? nullptr : changedBy(statement);
    // (Another program part, or a jump into the middle.)
    if (llvm::isa<clang::AsmStmt, clang::LabelStmt>(statement))
      return true;
    const auto *call = llvm::dyn_cast<clang::CallExpr>(&statement);
    // (What the caller's string is, a call may change through another name.)
    if (call != nullptr && !changed.address &&
        name->IgnoreParenImpCasts()->getType()->isRecordType() &&
        isText(name->IgnoreParenImpCasts()->getType()) &&
        (call->getDirectCallee() == nullptr ||
         !isLibrary(*call->getDirectCallee())))
      return true;
    if (call != nullptr && cxx && !changed.address && swaps(*call, *name))
      return true;
    if (!changed.address && (cxx ? inMemory(*name->IgnoreParenImpCasts())
                                 : inElement(*name->IgnoreParenImpCasts())))
      return changesMember(statement, *name->IgnoreParenImpCasts());
    const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&statement);
    for (const clang::Expr *e = name->IgnoreParenImpCasts(); e != nullptr;) {
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(e);
      if (member == nullptr) {
        const clang::ValueDecl *variable =
            llvm::cast<clang::DeclRefExpr>(e)->getDecl();
        const auto *target = assigned == nullptr
                                 ? nullptr
                                 : llvm::dyn_cast<clang::DeclRefExpr>(
                                       assigned->IgnoreParenImpCasts());
        return (target != nullptr && target->getDecl() == variable) ||
               (declared != nullptr &&
                llvm::is_contained(declared->decls(), variable));
      }
      if ((call != nullptr && !onlyLooks(*call, *member)) ||
          (assigned != nullptr && mayBe(*assigned, *member)))
        return true;
      e = member->getBase()->IgnoreParenImpCasts();
    }
    return true;
  }

  /// Whether the assignment to `target` may change `member`.
  static bool mayBe(const clang::Expr &target,
                    const clang::MemberExpr &member) {
    const clang::Expr *e = target.IgnoreParenImpCasts();
    if (llvm::isa<clang::DeclRefExpr>(e))
      return e->getType()->isRecordType();
    const auto *other = llvm::dyn_cast<clang::MemberExpr>(e);
    return other == nullptr || other->getType()->isRecordType() ||
           other->getMemberDecl()->getCanonicalDecl() ==
               member.getMemberDecl()->getCanonicalDecl();
  }

  /// Whether `call` leaves `member` alone: the function is given only pointers
  /// to `const`, and is one of the C library or `member` is an array, whose
  /// elements would be gone too.
  [[nodiscard]] bool onlyLooks(const clang::CallExpr &call,
                               const clang::MemberExpr &member) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    return callee != nullptr && leavesOthers(call, *callee) &&
           (member.getType()->isPointerType() ||
            ast.getSourceManager().isInSystemHeader(callee->getLocation())) &&
           llvm::all_of(callee->parameters(),
                        [](const clang::ParmVarDecl *parameter) {
                          const clang::QualType type = parameter->getType();
                          return !type->isAnyPointerType() ||
                                 type->getPointeeType().isConstQualified();
                        });
  }

  /// Whether `fact`, which holds for `sum`, says that the two are not one.
  [[nodiscard]] bool parts(const Sum &sum, Fact fact) const {
    if (sum.terms.size() != between.terms.size())
      return false;
    std::int64_t sign = 0;
    for (const auto &[name, times] : sum.terms) {
      const auto *const known =
          llvm::find_if(between.terms, [&, name = name](const auto &term) {
            return same(term.first, name);
          });
      if (known == between.terms.end() ||
          (times != known->second && times != -known->second))
        return false;
      const std::int64_t way = times == known->second ? 1 : -1;
      if (sign != 0 && sign != way)
        return false;
      sign = way;
    }
    // (If they were one, the names would add up to the constant's opposite.)
    const std::int64_t then = sum.constant - (sign * between.constant);
    if (then == 0)
      return !fact.zero;
    return then < 0 ? !fact.below : !fact.above;
  }

  /// Whether `left op right`, which is `truth`, says that they are not one.
  [[nodiscard]] bool compared(clang::BinaryOperatorKind op,
                              const clang::Expr &left, const clang::Expr &right,
                              bool truth) const {
    if (!clang::BinaryOperator::isComparisonOp(op) || op == clang::BO_Cmp ||
        (!cxx && (left.HasSideEffects(ast) || right.HasSideEffects(ast))))
      return false;
    if (!truth)
      op = clang::BinaryOperator::negateComparisonOp(op);
    Sum one;
    Sum other;
    if (!add(one, left, 1) || !add(other, right, 1))
      return false;
    const Sum sum = less(one, other);
    if (op == clang::BO_NE)
      return parts(sum, {.below = true, .zero = false, .above = true});
    // A sum may wrap, unless both indexes are elements' and so are the names.
    // (Nor does `i + 1`, where a loop counts while that is below something.)
    const auto small = [&](const Sum &index) {
      return index.constant <= ahead;
    };
    const bool wraps = left.getType()->isUnsignedIntegerType() &&
                       (one.constant < 0 || other.constant < 0);
    if ((sum.constant != 0 || between.constant != 0) &&
        (wraps || between.terms.size() > 2 || !small(first) || !small(second)))
      return false;
    return parts(sum, {.below = op == clang::BO_LT || op == clang::BO_LE,
                       .zero = op == clang::BO_LE || op == clang::BO_GE ||
                               op == clang::BO_EQ,
                       .above = op == clang::BO_GT || op == clang::BO_GE});
  }

  /// Whether `condition`, which is `truth`, says so.
  [[nodiscard]] bool says(const clang::Expr *condition, bool truth) const {
    if (condition == nullptr)
      return false;
    const clang::Expr *e = plain(condition->IgnoreParenImpCasts());
    e = plain(e->IgnoreParenImpCasts());
    if (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(e))
      return negated->getOpcode() == clang::UO_LNot &&
             says(negated->getSubExpr(), !truth);
    // (`a != b`, of iterators or strings, is `!(a == b)` since C++20.)
    if (const auto *written =
            llvm::dyn_cast<clang::CXXRewrittenBinaryOperator>(e)) {
      const auto parts = written->getDecomposedForm();
      return isValue(parts.LHS->getType()) &&
             compared(parts.Opcode, *parts.LHS, *parts.RHS, truth);
    }
    if (const auto *call = llvm::dyn_cast<clang::CXXOperatorCallExpr>(e))
      return call->isComparisonOp() && call->getNumArgs() == 2 &&
             isValue(call->getArg(0)->getType()) &&
             compared(clang::BinaryOperator::getOverloadedOpcode(
                          call->getOperator()),
                      *call->getArg(0), *call->getArg(1), truth);
    const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
    if (binary == nullptr)
      return false;
    if (binary->isLogicalOp()) {
      const bool both = (binary->getOpcode() == clang::BO_LAnd) == truth;
      const bool left = says(binary->getLHS(), truth);
      const bool right = says(binary->getRHS(), truth);
      return both ? left || right : left && right;
    }
    return compared(binary->getOpcode(), *binary->getLHS(), *binary->getRHS(),
                    truth);
  }

  /// Whether two objects of `type` that are not equal are not one.
  [[nodiscard]] bool isValue(clang::QualType type) const {
    return type->isPointerType() || isText(type) ||
           (position && position(type));
  }

  static bool mentions(const clang::Expr &value,
                       const clang::ValueDecl *variable) {
    bool found = false;
    forEachStatement(&value, [&](const clang::Stmt *each) {
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(each);
      found = found || (named != nullptr && named->getDecl() == variable);
    });
    return found;
  }

  /// `variable`, one of the names, is `op` what `value` is.
  [[nodiscard]] bool started(const clang::ValueDecl *variable,
                             clang::BinaryOperatorKind op,
                             const clang::Expr *value) const {
    if (value == nullptr || mentions(*value, variable))
      return false;
    for (const auto &[name, times] : between.terms)
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
              name.expression->IgnoreParenImpCasts());
          named != nullptr && named->getDecl() == variable && !name.address)
        return compared(op, *name.expression, *value, /*truth=*/true);
    return false;
  }

  /// Whether what `statement` gives a local, `op` what it holds now, says so.
  [[nodiscard]] bool started(const clang::Stmt *statement,
                             clang::BinaryOperatorKind op) const {
    if (const auto *declared =
            llvm::dyn_cast_or_null<clang::DeclStmt>(statement))
      return llvm::any_of(declared->decls(), [&](const clang::Decl *each) {
        const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
        return variable != nullptr &&
               started(variable, op, variable->getInit());
      });
    const auto *assign =
        llvm::dyn_cast_or_null<clang::BinaryOperator>(statement);
    if (assign == nullptr)
      return false;
    if (assign->getOpcode() == clang::BO_Comma)
      return !changes(assign->getRHS())
                 ? started(assign->getLHS(), op)
                 : started(assign->getRHS(), op) && !changes(assign->getLHS());
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(assign->getLHS()->IgnoreParens());
    return assign->getOpcode() == clang::BO_Assign && named != nullptr &&
           started(named->getDecl(), op, assign->getRHS());
  }

  /// `for (j = i + 1; j < n; j++)`: `j` is `i + 1` or more, unless the loop
  /// does something else to one of the names.
  [[nodiscard]] bool counts(const clang::ForStmt &loop) const {
    const clang::Expr *inc = loop.getInc() == nullptr
                                 ? nullptr
                                 : plain(loop.getInc()->IgnoreParenImpCasts());
    const auto *step = llvm::dyn_cast_or_null<clang::UnaryOperator>(inc);
    const auto *next = llvm::dyn_cast_or_null<clang::CXXOperatorCallExpr>(inc);
    const bool steps =
        (step != nullptr && step->isIncrementOp()) ||
        (next != nullptr && next->getOperator() == clang::OO_PlusPlus);
    const auto *counter = !steps ? nullptr
                                 : llvm::dyn_cast<clang::DeclRefExpr>(
                                       changedBy(*inc)->IgnoreParens());
    // (An iterator does not go past the end that it is compared with.)
    if (next != nullptr && counter != nullptr && loop.getCond() != nullptr &&
        position && position(counter->getType()))
      return comparesFirst(*loop.getCond(), *counter) &&
             !changes(loop.getCond()) && !changes(loop.getBody()) &&
             started(loop.getInit(), clang::BO_GE);
    const auto *until = loop.getCond() == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::BinaryOperator>(
                                  loop.getCond()->IgnoreParenImpCasts());
    // (One that has an end does not come round to small numbers again.)
    while (until != nullptr && until->getOpcode() == clang::BO_LAnd)
      until = llvm::dyn_cast<clang::BinaryOperator>(
          until->getLHS()->IgnoreParenImpCasts());
    // (`i + 1 < n` too.)
    Sum below;
    if (counter == nullptr || until == nullptr ||
        until->getOpcode() != clang::BO_LT ||
        !add(below, *until->getLHS(), 1) || below.terms.size() != 1 ||
        below.constant < 0 || below.terms.front().second != 1 ||
        !same(below.terms.front().first, {.expression = counter}) ||
        changes(loop.getCond()) || changes(loop.getBody()))
      return false;
    const llvm::SaveAndRestore<std::int64_t> further(ahead, below.constant);
    return started(loop.getInit(), clang::BO_GE);
  }

  /// `it != v.end()`, first in `condition`.
  static bool comparesFirst(const clang::Expr &condition,
                            const clang::DeclRefExpr &counter) {
    const clang::Expr *e = plain(condition.IgnoreParenImpCasts());
    e = e->IgnoreParenImpCasts();
    if (const auto *both = llvm::dyn_cast<clang::BinaryOperator>(e))
      return both->getOpcode() == clang::BO_LAnd &&
             comparesFirst(*both->getLHS(), counter);
    if (const auto *written =
            llvm::dyn_cast<clang::CXXRewrittenBinaryOperator>(e)) {
      const auto parts = written->getDecomposedForm();
      return parts.Opcode == clang::BO_NE && same(parts.LHS, &counter);
    }
    const auto *call = llvm::dyn_cast<clang::CXXOperatorCallExpr>(e);
    return call != nullptr && call->getOperator() == clang::OO_ExclaimEqual &&
           call->getNumArgs() == 2 && same(call->getArg(0), &counter);
  }

  /// Whether something on the way to `at` says so.
  [[nodiscard]] bool told(const clang::Stmt &at) const {
    const clang::Stmt *inner = &at;
    for (const clang::Stmt *outer = parents.getParent(inner); outer != nullptr;
         inner = outer, outer = parents.getParent(inner)) {
      const std::optional<bool> answer = within(*inner, *outer);
      if (answer)
        return *answer;
    }
    return false;
  }

  /// What `outer` says of `inner`, a part of it: nothing where the search is
  /// to go on.
  [[nodiscard]] std::optional<bool> within(const clang::Stmt &inner,
                                           const clang::Stmt &outer) const {
    // (Another way there, or code that runs later.)
    if (llvm::isa<clang::LabelStmt, clang::SwitchCase, clang::LambdaExpr>(
            outer))
      return false;
    if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(&outer)) {
      const auto *const end = llvm::find(block->body(), &inner);
      for (const clang::Stmt *each :
           llvm::reverse(llvm::make_range(block->body_begin(), end))) {
        if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(each);
            branch != nullptr && !changes(branch->getCond())) {
          const bool stays = leaves(branch->getThen());
          const bool other =
              branch->getElse() != nullptr && leaves(branch->getElse());
          if (stays != other && says(branch->getCond(), other))
            return true;
          if (stays && !changes(branch->getElse()) && !hasLabel(*branch))
            continue;
        }
        if (started(each, clang::BO_EQ))
          return true;
        if (changes(each) || llvm::isa<clang::SwitchCase>(each))
          return false;
      }
      return std::nullopt;
    }
    const auto after = [&](const clang::Expr *condition,
                           bool truth) -> std::optional<bool> {
      if (changes(condition))
        return false;
      if (says(condition, truth))
        return true;
      return std::nullopt;
    };
    if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(&outer)) {
      if (&inner == branch->getInit())
        return std::nullopt;
      if (&inner != branch->getCond())
        if (const std::optional<bool> answer =
                after(branch->getCond(), &inner == branch->getThen()))
          return answer;
      // (`if (auto next = std::next(it); next != l.end())`)
      if (branch->getInit() == nullptr)
        return std::nullopt;
      if (started(branch->getInit(), clang::BO_EQ))
        return true;
      if (changes(branch->getInit()))
        return false;
      return std::nullopt;
    }
    if (const auto *chosen = llvm::dyn_cast<clang::ConditionalOperator>(&outer))
      return &inner == chosen->getCond()
                 ? std::nullopt
                 : after(chosen->getCond(), &inner == chosen->getTrueExpr());
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(&outer);
        binary != nullptr && binary->isLogicalOp())
      return &inner == binary->getLHS()
                 ? std::nullopt
                 : after(binary->getLHS(),
                         binary->getOpcode() == clang::BO_LAnd);
    const clang::Expr *condition = nullptr;
    const clang::ForStmt *counted = nullptr;
    if (const auto *loop = llvm::dyn_cast<clang::WhileStmt>(&outer);
        loop != nullptr && &inner == loop->getBody())
      condition = loop->getCond();
    if (const auto *loop = llvm::dyn_cast<clang::ForStmt>(&outer);
        loop != nullptr && &inner == loop->getBody()) {
      condition = loop->getCond();
      counted = loop;
    }
    if (condition != nullptr)
      if (const std::optional<bool> answer = after(condition, true))
        return answer;
    if (counted != nullptr && counts(*counted))
      return true;
    // (A call runs once it has what it is given.)
    if (llvm::isa<clang::CallExpr>(outer)) {
      if (llvm::any_of(outer.children(),
                       [&](const clang::Stmt *each) { return changes(each); }))
        return false;
      return std::nullopt;
    }
    // (A loop: whatever is in it may have run before.)
    if (changes(&outer))
      return false;
    return std::nullopt;
  }

  static bool hasLabel(const clang::Stmt &statement) {
    bool found = false;
    forEachStatement(&statement, [&](const clang::Stmt *each) {
      found = found || llvm::isa<clang::LabelStmt>(each);
    });
    return found;
  }

  const clang::FunctionDecl &function;
  const clang::ParentMap &parents;
  const clang::ASTContext &ast;
  llvm::function_ref<bool(const clang::Stmt *)> leaves;
  llvm::function_ref<bool(clang::QualType)> position;
  bool cxx;
  /// What may be added to the counter of the loop that is looked at.
  mutable std::int64_t ahead = 0;
  /// What is asked is whether two names are different, each way.
  bool exchangeable = false;
  /// The two, and the one less the other.
  Sum first;
  Sum second;
  Sum between;
};

/// Places of C++, and how each is written.
class Places {
public:
  Places(Tests &tests, const clang::Stmt &at, const clang::ASTContext &ast,
         llvm::function_ref<bool(clang::QualType)> position)
      : tests(tests), at(at), ast(ast), position(position) {}

  [[nodiscard]] PlacesApart apart(const PlaceGiven &one,
                                  const PlaceGiven &other) {
    Written left;
    Written right;
    const auto reads = [&](const PlaceGiven &given, Written &into) {
      return given.pointed ? readTarget(given.expression, into)
                           : read(given.expression, into);
    };
    if (!reads(one, left) || !reads(other, right))
      return PlacesApart::No;
    if (const PlacesApart found = compare(left, right);
        found != PlacesApart::No)
      return found;
    // (`Row &a = rows[i], &b = rows[j];`)
    const bool first = expand(left);
    const bool second = expand(right);
    return first || second ? compare(left, right) : PlacesApart::No;
  }

  /// The test that would tell them apart, `i != j`, and what it would say.
  [[nodiscard]] const std::string &wanted() const { return test; }
  [[nodiscard]] PlacesApart would() const { return telling; }

private:
  /// Notes that `one` and `other`, which no test tells apart, may be compared.
  void wants(const clang::Expr &one, const clang::Expr &other,
             PlacesApart apart, bool addresses = false) {
    const auto written = [&](const clang::Expr &each) {
      const llvm::StringRef text = sourceText(
          clang::CharSourceRange::getTokenRange(each.getSourceRange()),
          ast.getSourceManager(), ast.getLangOpts());
      return (addresses ? "&" : "") + text.str();
    };
    if (!test.empty() || (!addresses && !tests.comparable(one, other)))
      return;
    const std::string first = written(one);
    const std::string second = written(other);
    if (first == second || first.empty() || second.empty())
      return;
    test = first + " != " + second;
    telling = apart;
  }

  /// One step to a part: a member, an element by its index or key, what an
  /// iterator or a pointer points to, or what a `std::unique_ptr` owns.
  struct Step {
    enum class Kind : std::uint8_t { Member, Element, Target, Owned };
    Kind kind;
    const clang::ValueDecl *member = nullptr;
    Tests::Index index = {};
    /// An element of a `std::span`, which may be one of another span too.
    bool viewed = false;
  };
  struct Written {
    /// The name that it begins with: null for `this`, and for a `Target`.
    const clang::DeclRefExpr *root = nullptr;
    llvm::SmallVector<Step, 4> steps;
  };

  /// `expression` without what hands it on: `std::move(rows[i])`.
  static const clang::Expr *handed(const clang::Expr *expression) {
    for (;;) {
      expression = expression->IgnoreParenImpCasts();
      const auto *call = llvm::dyn_cast<clang::CallExpr>(expression);
      const unsigned builtin = call == nullptr ? 0 : call->getBuiltinCallee();
      if (call == nullptr || call->getNumArgs() != 1 ||
          (builtin != clang::Builtin::BImove &&
           builtin != clang::Builtin::BIforward &&
           builtin != clang::Builtin::BIas_const))
        return expression;
      expression = call->getArg(0);
    }
  }

  [[nodiscard]] bool read(const clang::Expr &expression, Written &into) const {
    const clang::Expr *e = handed(&expression);
    if (llvm::isa<clang::CXXThisExpr>(e))
      return true;
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      into.root = named;
      return llvm::isa<clang::VarDecl>(named->getDecl());
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      if (!llvm::isa<clang::FieldDecl>(member->getMemberDecl()) ||
          member->getMemberDecl()->getType()->isReferenceType() ||
          !(member->isArrow() ? readTarget(*member->getBase(), into)
                              : read(*member->getBase(), into)))
        return false;
      into.steps.push_back(
          {.kind = Step::Kind::Member, .member = member->getMemberDecl()});
      return true;
    }
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
      const clang::Expr *array = element->getBase()->IgnoreParenImpCasts();
      return array->getType()->isArrayType() && read(*array, into) &&
             addElement(into, *element->getIdx());
    }
    if (const auto *star = llvm::dyn_cast<clang::UnaryOperator>(e))
      return star->getOpcode() == clang::UO_Deref &&
             readTarget(*star->getSubExpr(), into);
    const auto *call = llvm::dyn_cast<clang::CallExpr>(e);
    return call != nullptr && readCall(*call, into);
  }

  static bool addElement(Written &into, const clang::Expr &index,
                         bool viewed = false) {
    into.steps.push_back({.kind = Step::Kind::Element,
                          .index = {.written = &index},
                          .viewed = viewed});
    return true;
  }
  static bool isView(clang::QualType container) {
    return CxxKinds::tableIs(container.getNonReferenceType(), "checked");
  }

  /// What the pointer, iterator or owner `expression` leads to.
  [[nodiscard]] bool readTarget(const clang::Expr &expression,
                                Written &into) const {
    const clang::Expr *e = handed(&expression);
    if (llvm::isa<clang::CXXThisExpr>(e))
      return true;
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf)
      return read(*address->getSubExpr(), into);
    if (const auto *arrow = llvm::dyn_cast<clang::CXXOperatorCallExpr>(e);
        arrow != nullptr && arrow->getOperator() == clang::OO_Arrow)
      return readTarget(*arrow->getArg(0), into);
    if (CxxKinds::tableIs(e->getType(), "apart")) {
      if (!read(*e, into))
        return false;
      into.steps.push_back({.kind = Step::Kind::Owned});
      return true;
    }
    if (!e->getType()->isPointerType() && !position(e->getType()))
      return false;
    into.steps.push_back({.kind = Step::Kind::Target, .index = {.written = e}});
    return true;
  }

  [[nodiscard]] bool readCall(const clang::CallExpr &call,
                              Written &into) const {
    const auto *method =
        llvm::dyn_cast_or_null<clang::CXXMethodDecl>(call.getDirectCallee());
    if (method == nullptr || !isLibrary(*method) || !call.isLValue())
      return false;
    if (const auto *operation =
            llvm::dyn_cast<clang::CXXOperatorCallExpr>(&call)) {
      const clang::Expr *object = operation->getArg(0);
      if (operation->getOperator() == clang::OO_Star &&
          operation->getNumArgs() == 1)
        return readTarget(*object, into);
      return operation->getOperator() == clang::OO_Subscript &&
             operation->getNumArgs() == 2 && byKey(object->getType()) &&
             read(*object, into) &&
             addElement(into, *operation->getArg(1), isView(object->getType()));
    }
    const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call);
    const clang::Expr *object =
        member == nullptr ? nullptr : member->getImplicitObjectArgument();
    if (object == nullptr || object->getType()->isPointerType())
      return false;
    if (call.getNumArgs() == 1)
      return CxxKinds::memberIs(*method, object->getType(), "element") &&
             byKey(object->getType()) && read(*object, into) &&
             addElement(into, *call.getArg(0), isView(object->getType()));
    const bool front = CxxKinds::memberIs(*method, object->getType(), "first");
    if ((!front && !CxxKinds::memberIs(*method, object->getType(), "last")) ||
        !read(*object, into))
      return false;
    // (Of a container that is a name: `rows.back()`.)
    object = object->IgnoreParenImpCasts();
    if (!front && !llvm::isa<clang::DeclRefExpr, clang::MemberExpr>(object))
      return false;
    into.steps.push_back({.kind = Step::Kind::Element,
                          .index = {.last = front ? nullptr : object},
                          .viewed = isView(object->getType())});
    return true;
  }

  /// Whether two keys that are not equal name two elements of `container`: not
  /// where the program says which are.
  static bool byKey(clang::QualType container) {
    const auto *made =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            container.getNonReferenceType()->getAsCXXRecordDecl());
    if (made == nullptr || !isLibrary(*made))
      return false;
    const auto types = CxxKinds::typeArguments(*made);
    return llvm::all_of(
        llvm::drop_begin(types, std::min<std::size_t>(2, types.size())),
        [](clang::QualType each) {
          const clang::CXXRecordDecl *record = each->getAsCXXRecordDecl();
          return record == nullptr || isLibrary(*record);
        });
  }

  [[nodiscard]] PlacesApart compare(const Written &left, const Written &right) {
    // (`spans[i][k]` and `spans[j][k]` may be one element of what both view, as
    // may what two pointers point to.)
    const auto viewedFrom = [&](std::size_t next) {
      const auto isViewed = [](const Step &step) {
        return step.viewed || step.kind == Step::Kind::Target;
      };
      return llvm::any_of(llvm::drop_begin(left.steps, next), isViewed) ||
             llvm::any_of(llvm::drop_begin(right.steps, next), isViewed);
    };
    if ((left.root == nullptr) != (right.root == nullptr))
      return PlacesApart::No;
    if (left.root != nullptr && left.root->getDecl() != right.root->getDecl()) {
      if (left.root->refersToEnclosingVariableOrCapture() ||
          right.root->refersToEnclosingVariableOrCapture())
        return PlacesApart::No;
      if (!viewedFrom(0) && tests.objects(*left.root, *right.root, at))
        return PlacesApart::Objects;
      if (left.steps.empty() && right.steps.empty() &&
          left.root->getDecl()->getType()->isReferenceType() &&
          right.root->getDecl()->getType()->isReferenceType())
        wants(*left.root, *right.root, PlacesApart::Objects,
              /*addresses=*/true);
      return PlacesApart::No;
    }
    std::size_t next = 0;
    for (const auto &[one, other] : llvm::zip(left.steps, right.steps)) {
      if (one.kind != other.kind || one.member != other.member ||
          viewedFrom(++next))
        return PlacesApart::No;
      if (one.kind == Step::Kind::Target && differ(one, other))
        return PlacesApart::Objects;
      if (one.kind == Step::Kind::Element && differ(one, other))
        return PlacesApart::Elements;
      if (one.index.written != nullptr && other.index.written != nullptr)
        wants(*one.index.written, *other.index.written,
              one.kind == Step::Kind::Element ? PlacesApart::Elements
                                              : PlacesApart::Objects);
    }
    return PlacesApart::No;
  }

  [[nodiscard]] bool differ(const Step &one, const Step &other) {
    const clang::StringLiteral *first = literal(one);
    const clang::StringLiteral *second = literal(other);
    return first != nullptr && second != nullptr
               ? first->getBytes() != second->getBytes()
               : tests.indexes(one.index, other.index, at);
  }
  static const clang::StringLiteral *literal(const Step &step) {
    return step.index.written == nullptr
               ? nullptr
               : llvm::dyn_cast<clang::StringLiteral>(
                     step.index.written->IgnoreUnlessSpelledInSource());
  }

  /// Puts what a local reference was made to in its place, if that is the
  /// same place still.
  [[nodiscard]] bool expand(Written &written) {
    // (`Row *a = &rows[i];`.)
    const bool pointer = written.root == nullptr && !written.steps.empty() &&
                         written.steps.front().kind == Step::Kind::Target;
    const auto *named = pointer ? llvm::dyn_cast<clang::DeclRefExpr>(
                                      written.steps.front().index.written)
                                : written.root;
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr || llvm::isa<clang::ParmVarDecl>(variable) ||
        !variable->hasInit() || !variable->hasLocalStorage() ||
        !(pointer ? variable->getType()->isPointerType()
                  : variable->getType()->isReferenceType()))
      return false;
    Written made;
    if (pointer) {
      const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
          variable->getInit()->IgnoreParenImpCasts());
      if (address == nullptr || address->getOpcode() != clang::UO_AddrOf ||
          !tests.asMade(*named, *variable, at) ||
          !read(*address->getSubExpr(), made))
        return false;
      written.steps.erase(written.steps.begin());
    } else if (!read(*variable->getInit(), made)) {
      return false;
    }
    llvm::SmallVector<const clang::Expr *, 4> indexes;
    for (const Step &step : made.steps)
      if (step.index.last != nullptr)
        return false;
      else if (step.index.written != nullptr && literal(step) == nullptr)
        indexes.push_back(step.index.written);
    if (!tests.standsFor(*variable, indexes, at))
      return false;
    made.steps.append(written.steps);
    written = std::move(made);
    return true;
  }

  Tests &tests;
  const clang::Stmt &at;
  const clang::ASTContext &ast;
  std::string test;
  PlacesApart telling = PlacesApart::No;
  llvm::function_ref<bool(clang::QualType)> position;
};

} // namespace

PlacesApart placesApart(const PlaceGiven &one, const PlaceGiven &other,
                        const clang::FunctionDecl &function,
                        const clang::ParentMap &parents,
                        const clang::ASTContext &ast,
                        llvm::function_ref<bool(clang::QualType)> position,
                        std::string *test) {
  // (Whether nothing after `statement` runs once it did.)
  const auto leaves = [](const clang::Stmt *statement) {
    while (const auto *block =
               llvm::dyn_cast_or_null<clang::CompoundStmt>(statement))
      statement = block->body_empty() ? nullptr : block->body_back();
    if (statement == nullptr)
      return false;
    if (const auto *value = llvm::dyn_cast<clang::Expr>(statement))
      statement = value->IgnoreUnlessSpelledInSource();
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement))
      return call->getDirectCallee() != nullptr &&
             call->getDirectCallee()->isNoReturn();
    return llvm::isa<clang::ReturnStmt, clang::BreakStmt, clang::ContinueStmt,
                     clang::GotoStmt, clang::CXXThrowExpr>(statement);
  };
  Tests tests(function, parents, ast, leaves, position);
  Places places(tests, one.expression, ast, position);
  const PlacesApart apart = places.apart(one, other);
  if (apart != PlacesApart::No || test == nullptr)
    return apart;
  *test = places.wanted();
  return test->empty() ? apart : places.would();
}

bool toldApart(const clang::Expr &one, const clang::Expr &other,
               const clang::Stmt &at, const clang::FunctionDecl &function,
               const clang::ParentMap &parents, const clang::ASTContext &ast,
               llvm::function_ref<bool(const clang::Stmt *)> leaves) {
  return Tests(function, parents, ast, leaves).apart(one, other, at);
}

} // namespace weavec::frontend
