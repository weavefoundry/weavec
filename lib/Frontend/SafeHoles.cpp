//===- SafeHoles.cpp - A link that every path assigns again -----*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// A list that is made of the nodes of others, as every merge does it:
//
//   while (a && b) {
//     if (a->key <= b->key) { *tail = a; a = a->next; }
//     else { *tail = b; b = b->next; }
//     tail = &(*tail)->next;
//   }
//   *tail = a ? a : b;
//
// `a = a->next;` leaves the link of the node that `*tail` owns now pointing to
// the block that `a` owns. Nothing reads it: the next turn, or what follows
// the loop, assigns it (RFC 0043, amendment 225). The paths from there are
// followed with the names that the function has for the link, or for its node;
// each has to reach an assignment to one of them before a use that this does
// not know.
//
//===----------------------------------------------------------------------===//

#include "SafeHoles.h"

#include "DeclOrder.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/Stmt.h"
#include "clang/Analysis/CFG.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Casting.h"

#include <array>
#include <cstdint>
#include <iterator>
#include <set>
#include <tuple>
#include <utility>

namespace weavec::frontend {

namespace {

/// How a variable leads to the link, or to the node that it is in.
enum class Way : std::uint8_t {
  /// `v` points to the node.
  Node,
  /// `v` points to a place that points to the node.
  Place,
  /// `v` points to the link.
  Link,
  /// The link of what `v` points to points to the node.
  Behind,
};

/// What is known on one path.
struct State {
  std::set<std::pair<const clang::VarDecl *, Way>> names;
  /// The variables that point to what the link pointed to, or further on.
  DeclSet<const clang::VarDecl *> onward;
  /// Whether something that a function may be able to read leads to the node.
  bool shown = false;

  auto operator<=>(const State &) const = default;
};

enum class Next : std::uint8_t { Goes, Filled, Lost };

class Holes {
public:
  Holes(const clang::FieldDecl &field, const clang::CFG &cfg,
        const clang::ParentMap &map, const clang::ASTContext &context,
        const clang::Stmt &whole, const HoleQuestions &questions)
      : link(field), graph(cfg), parents(map), ast(context), body(whole),
        asks(questions) {}

  [[nodiscard]] bool filled(const clang::VarDecl &node, const clang::Stmt &by,
                            const clang::VarDecl *taken) {
    const auto [block, index] = placeOf(by);
    if (block == nullptr)
      return false;
    allocated = asks.owns(&node);
    if (taken != nullptr) {
      if (!taken->hasLocalStorage() || asks.addressed(taken))
        return false;
      States states = before(node, by);
      return llvm::all_of(states, [&](State &state) {
        forget(state, taken);
        state.onward.insert(taken);
        return step(state, by) == Next::Goes && !state.names.empty() &&
               follow(*block, index + 1, std::move(state));
      });
    }

    // (`a = a->next;`: from here on `a` points to what the link pointed to.)
    const auto *assigned = llvm::dyn_cast<clang::BinaryOperator>(&by);
    const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&by);
    if ((assigned == nullptr || assigned->getOpcode() != clang::BO_Assign) &&
        (declared == nullptr || !declared->isSingleDecl()))
      return false;
    const auto *taker =
        assigned != nullptr
            ? named(assigned->getLHS())
            : llvm::dyn_cast<clang::VarDecl>(declared->getSingleDecl());
    States states = before(node, by);
    return llvm::all_of(states, [&](State &state) {
      if (taker != nullptr) {
        forget(state, taker);
        if (taker->hasLocalStorage() && !asks.addressed(taker))
          state.onward.insert(taker);
      }
      return !state.names.empty() &&
             follow(*block, index + 1, std::move(state));
    });
  }

private:
  //===--------------------------------------------------------------------===//
  // Expressions
  //===--------------------------------------------------------------------===//

  [[nodiscard]] static const clang::Expr *strip(const clang::Expr *e) {
    return e->IgnoreParenCasts();
  }
  [[nodiscard]] static const clang::VarDecl *named(const clang::Expr *e) {
    const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(strip(e));
    return reference == nullptr
               ? nullptr
               : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
  }
  /// `v`, where `e` is `*v`.
  [[nodiscard]] static const clang::VarDecl *pointed(const clang::Expr *e) {
    const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(strip(e));
    return unary != nullptr && unary->getOpcode() == clang::UO_Deref
               ? named(unary->getSubExpr())
               : nullptr;
  }
  /// `x`, where `e` is `x->link`.
  [[nodiscard]] const clang::Expr *linked(const clang::Expr *e) const {
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(strip(e));
    return member != nullptr && member->isArrow() &&
                   member->getMemberDecl() == &link
               ? strip(member->getBase())
               : nullptr;
  }
  [[nodiscard]] static bool is(const State &state, const clang::VarDecl *v,
                               Way way) {
    return v != nullptr && state.names.contains({v, way});
  }
  /// Whether `e` is a pointer to the node.
  [[nodiscard]] bool isNode(const State &state, const clang::Expr *e) const {
    const clang::Expr *base = linked(e);
    return is(state, named(e), Way::Node) ||
           is(state, pointed(e), Way::Place) ||
           (base != nullptr && is(state, named(base), Way::Behind));
  }
  /// Whether the lvalue `e` is the link.
  [[nodiscard]] bool isLink(const State &state, const clang::Expr *e) const {
    const clang::Expr *base = linked(e);
    return is(state, pointed(e), Way::Link) ||
           (base != nullptr && isNode(state, base));
  }

  /// Whether a value of `type` may be the link's, or lead to it: a pointer to
  /// a node, a pointer to one, or an object that has some.
  [[nodiscard]] static bool leads(clang::QualType type) {
    while (type->isPointerType() || type->isArrayType())
      type = type->isPointerType()
                 ? type->getPointeeType()
                 : type->getAsArrayTypeUnsafe()->getElementType();
    return type->isRecordType();
  }
  /// The same, of a load: one of a struct reads its members.
  [[nodiscard]] bool loads(clang::QualType type) const {
    return leads(type) &&
           (type->isRecordType() || type->isArrayType() || toNode(type));
  }
  [[nodiscard]] bool toNode(clang::QualType type) const {
    while (type->isPointerType())
      type = type->getPointeeType();
    const auto *record = type->getAsRecordDecl();
    return record != nullptr &&
           record->getDefinition() == link.getParent()->getDefinition();
  }

  /// Whether `variable` never points to a node of the list that is made: an
  /// owner that is given another value only by `v = v->link;`.
  [[nodiscard]] bool apart(const clang::VarDecl &variable) {
    if (!variable.hasLocalStorage() || asks.addressed(&variable) ||
        !asks.owns(&variable))
      return false;
    const auto steps = [&](const clang::Expr *value) {
      const clang::Expr *base = linked(value);
      return isNull(value) || (base != nullptr && named(base) == &variable);
    };
    if (!llvm::isa<clang::ParmVarDecl>(variable) &&
        (variable.getInit() == nullptr || !steps(variable.getInit())))
      return false;
    bool only = true;
    each(body, [&](const clang::Stmt *inner) {
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(inner);
      if (assign != nullptr && assign->isAssignmentOp() &&
          named(assign->getLHS()) == &variable)
        only = only && steps(assign->getRHS());
    });
    return only;
  }

  [[nodiscard]] bool isNull(const clang::Expr *value) const {
    return value->isNullPointerConstant(
               // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
               const_cast<clang::ASTContext &>(ast),
               clang::Expr::NPC_ValueDependentIsNotNull) !=
           clang::Expr::NPCK_NotNull;
  }

  template <typename Visit>
  static void each(const clang::Stmt &statement, const Visit &visit) {
    llvm::SmallVector<const clang::Stmt *, 16> work = {&statement};
    while (!work.empty()) {
      const clang::Stmt *next = work.pop_back_val();
      visit(next);
      for (const clang::Stmt *child : next->children())
        if (child != nullptr)
          work.push_back(child);
    }
  }

  //===--------------------------------------------------------------------===//
  // What an expression reads
  //===--------------------------------------------------------------------===//

  /// Whether the value of `e` is none that leads to the link, and evaluating
  /// it does not read that. `tested`: only whether it is null is asked.
  [[nodiscard]] bool keepsAway(const State &state, const clang::Expr *e,
                               bool tested = false) {
    e = strip(e);
    if (llvm::isa<clang::UnaryExprOrTypeTraitExpr>(e))
      return true;
    if (const clang::VarDecl *variable = named(e)) {
      if (tested || !loads(e->getType()))
        return true;
      if (llvm::any_of(state.names, [&](const auto &name) {
            return name.first == variable;
          }))
        return false;
      return state.onward.contains(variable) || apart(*variable);
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      if (loads(member->getType())) {
        const clang::Expr *base = linked(member);
        const clang::VarDecl *variable =
            base == nullptr ? nullptr : named(base);
        return variable != nullptr && !isNode(state, base) &&
               keepsAway(state, base);
      }
      return keepsAwayBelow(state, member->getBase());
    }
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
      return !loads(element->getType()) &&
             keepsAwayBelow(state, element->getBase()) &&
             keepsAway(state, element->getIdx());
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (unary->getOpcode() == clang::UO_Deref)
        return !loads(unary->getType()) &&
               keepsAwayBelow(state, unary->getSubExpr());
      if (unary->getOpcode() == clang::UO_AddrOf) {
        // (`&b->link`: the link of another node.)
        const clang::Expr *base = linked(unary->getSubExpr());
        if (base != nullptr)
          return !isNode(state, base) && keepsAway(state, base);
        return !loads(unary->getSubExpr()->getType()) &&
               keepsAway(state, unary->getSubExpr());
      }
      return keepsAway(state, unary->getSubExpr(),
                       unary->getOpcode() == clang::UO_LNot);
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (binary->isAssignmentOp())
        return !loads(binary->getLHS()->getType()) &&
               keepsAway(state, binary->getLHS()) &&
               keepsAway(state, binary->getRHS());
      const bool compares = binary->isEqualityOp() || binary->isLogicalOp();
      return keepsAway(state, binary->getLHS(), compares || tested) &&
             keepsAway(state, binary->getRHS(), compares || tested);
    }
    if (const auto *choice = llvm::dyn_cast<clang::ConditionalOperator>(e))
      return keepsAway(state, choice->getCond(), true) &&
             keepsAway(state, choice->getTrueExpr(), tested) &&
             keepsAway(state, choice->getFalseExpr(), tested);
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e))
      return (!state.shown || asks.library(call)) && !loads(call->getType()) &&
             llvm::all_of(call->arguments(), [&](const clang::Expr *argument) {
               return keepsAway(state, argument);
             });
    if (llvm::isa<clang::StmtExpr, clang::BinaryConditionalOperator,
                  clang::VAArgExpr, clang::AtomicExpr>(e) ||
        loads(e->getType()))
      return isNull(e);
    return llvm::all_of(e->children(), [&](const clang::Stmt *child) {
      const auto *inner = llvm::dyn_cast_or_null<clang::Expr>(child);
      return inner != nullptr && keepsAway(state, inner);
    });
  }

  /// The same, of what a member or an element of `base` is read through: any
  /// variable may be, and `*at` where that is the node.
  [[nodiscard]] bool keepsAwayBelow(const State &state,
                                    const clang::Expr *base) {
    return named(base) != nullptr || isNode(state, base) ||
           keepsAway(state, base);
  }

  //===--------------------------------------------------------------------===//
  // Statements
  //===--------------------------------------------------------------------===//

  static void forget(State &state, const clang::VarDecl *variable) {
    std::erase_if(state.names,
                  [&](const auto &name) { return name.first == variable; });
    state.onward.erase(variable);
  }

  /// Whether `variable`, which points to the node or to a place, was only ever
  /// given what the function has for itself.
  [[nodiscard]] bool own(const clang::VarDecl *variable) {
    if (variable == nullptr || !variable->hasLocalStorage())
      return false;
    if (!owning.insert(variable).second)
      return true;
    if (llvm::isa<clang::ParmVarDecl>(variable))
      return asks.owns(variable);
    const auto given = [&](const clang::Expr *value) {
      const clang::Expr *e = strip(value);
      if (isNull(value) || llvm::isa<clang::CallExpr>(e))
        return true;
      if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
          unary != nullptr && (unary->getOpcode() == clang::UO_AddrOf ||
                               unary->getOpcode() == clang::UO_Deref))
        e = strip(unary->getSubExpr());
      // (`&(*tail)->next`, `&first.next`, `tail->next`.)
      while (true) {
        if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
          e = strip(member->getBase());
        else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
                 unary != nullptr && unary->getOpcode() == clang::UO_Deref)
          e = strip(unary->getSubExpr());
        else
          break;
      }
      const clang::VarDecl *from = named(e);
      return from != nullptr && (from->getType()->isRecordType()
                                     ? from->hasLocalStorage() &&
                                           !llvm::isa<clang::ParmVarDecl>(from)
                                     : own(from));
    };
    if (variable->getInit() != nullptr && !given(variable->getInit()))
      return false;
    bool only = true;
    each(body, [&](const clang::Stmt *inner) {
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(inner);
      if (assign != nullptr && assign->isAssignmentOp() &&
          named(assign->getLHS()) == variable)
        only = only && given(assign->getRHS());
    });
    return only;
  }
  [[nodiscard]] bool stored(const clang::VarDecl *variable) {
    owning.clear();
    return own(variable);
  }

  /// `variable = value;`
  [[nodiscard]] Next assign(State &state, const clang::VarDecl *variable,
                            const clang::Expr *value) {
    // (What the variable was is read before it is another.)
    llvm::SmallVector<Way, 2> gives;
    if (const clang::VarDecl *from = named(value);
        from != nullptr && !isNull(value)) {
      for (const Way way : {Way::Node, Way::Place, Way::Link, Way::Behind})
        if (is(state, from, way))
          gives.push_back(way);
    } else if (isNode(state, value)) {
      gives.push_back(Way::Node);
    } else if (const auto *address =
                   llvm::dyn_cast<clang::UnaryOperator>(strip(value));
               address != nullptr && address->getOpcode() == clang::UO_AddrOf &&
               isLink(state, address->getSubExpr())) {
      gives.push_back(Way::Link);
    }
    const bool tracked =
        variable->hasLocalStorage() && !asks.addressed(variable);
    if (!gives.empty()) {
      forget(state, variable);
      if (!tracked) {
        state.shown = true;
        return Next::Goes;
      }
      for (const Way way : gives)
        state.names.emplace(variable, way);
      return Next::Goes;
    }
    if (!isNull(value) && !keepsAway(state, value) && !placeOfLocal(value))
      return Next::Lost;
    const bool goes =
        loads(variable->getType()) && !isNull(value) && keepsAway(state, value);
    forget(state, variable);
    if (goes && tracked)
      state.onward.insert(variable);
    return Next::Goes;
  }

  /// Whether `value` is the address of a local, or of a member of one, which
  /// is no node of the list.
  [[nodiscard]] static bool placeOfLocal(const clang::Expr *value) {
    const auto *address = llvm::dyn_cast<clang::UnaryOperator>(strip(value));
    if (address == nullptr || address->getOpcode() != clang::UO_AddrOf)
      return false;
    const clang::Expr *e = strip(address->getSubExpr());
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      if (member->isArrow())
        return false;
      e = strip(member->getBase());
    }
    const clang::VarDecl *local = named(e);
    return local != nullptr && local->hasLocalStorage();
  }

  /// Whether `value`, which the link is given, was not read from it: what a
  /// variable has, whatever that is, or one of two.
  [[nodiscard]] bool readsNone(const State &state, const clang::Expr *value) {
    const clang::Expr *e = strip(value);
    if (const auto *choice = llvm::dyn_cast<clang::ConditionalOperator>(e))
      return keepsAway(state, choice->getCond(), true) &&
             llvm::all_of(
                 std::array{choice->getTrueExpr(), choice->getFalseExpr()},
                 [&](const clang::Expr *each) {
                   return named(each) != nullptr || isNull(each) ||
                          keepsAway(state, each);
                 });
    return named(e) != nullptr || isNull(value) || inFrame(e) ||
           keepsAway(state, value);
  }
  /// Whether `e` is a member of a local struct, which is no node that a call
  /// allocated: `low->next = high.next;`.
  [[nodiscard]] bool inFrame(const clang::Expr *e) const {
    if (!allocated || !llvm::isa<clang::MemberExpr>(e))
      return false;
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      if (member->isArrow())
        return false;
      e = strip(member->getBase());
    }
    const clang::VarDecl *local = named(e);
    return local != nullptr && local->hasLocalStorage() &&
           local->getType()->isRecordType();
  }

  /// `target = value;`
  [[nodiscard]] Next store(State &state, const clang::Expr *target,
                           const clang::Expr *value) {
    if (const clang::VarDecl *variable = named(target))
      return assign(state, variable, value);
    if (isLink(state, target))
      return readsNone(state, value) ? Next::Filled : Next::Lost;
    const clang::Expr *base = linked(target);
    const clang::VarDecl *at = pointed(target);
    const clang::VarDecl *behind = base == nullptr ? nullptr : named(base);
    const bool node = isNode(state, value);
    if (!node && !isNull(value) && !keepsAway(state, value)) {
      // (`node->parent = up;`: whatever `up` leads to, its value is stored in
      // no link, and nothing here reads one through it.)
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(strip(target));
      if (named(value) == nullptr || member == nullptr || base != nullptr ||
          named(member->getBase()) == nullptr)
        return Next::Lost;
      state.shown = true;
    }
    if (!loads(target->getType()))
      return keepsAway(state, target) ? Next::Goes : Next::Lost;
    // (Whatever led to the node through a place may lead elsewhere now.)
    std::erase_if(state.names, [&](const auto &name) {
      return name.second == Way::Place || name.second == Way::Behind;
    });
    if (at == nullptr && behind == nullptr) {
      // (`list->tail = node;`, and `node->prev = tail;`, and, after
      // `made->next = node->next;`, `made->next->prev = made;`.)
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(strip(target));
      if (member == nullptr || (named(member->getBase()) == nullptr &&
                                (linked(member->getBase()) == nullptr ||
                                 !keepsAway(state, member->getBase()))))
        return Next::Lost;
      state.shown = state.shown || node;
      return Next::Goes;
    }
    if (!node)
      return Next::Goes;
    const clang::VarDecl *through = at != nullptr ? at : behind;
    if (!through->hasLocalStorage() || asks.addressed(through))
      state.shown = true;
    else
      state.names.emplace(through, at != nullptr ? Way::Place : Way::Behind);
    state.shown = state.shown || !stored(through);
    return Next::Goes;
  }

  /// One statement, or a condition, or an expression whose value is not used.
  [[nodiscard]] Next step(State &state, const clang::Stmt &statement) {
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(&statement)) {
      for (const clang::Decl *decl : declared->decls()) {
        const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl);
        if (variable == nullptr)
          continue;
        if (variable->getInit() == nullptr) {
          forget(state, variable);
          continue;
        }
        if (variable->getType()->isRecordType() ||
            variable->getType()->isArrayType()) {
          if (leads(variable->getType()) &&
              !keepsAway(state, variable->getInit()))
            return Next::Lost;
          continue;
        }
        if (const Next next = assign(state, variable, variable->getInit());
            next != Next::Goes)
          return next;
      }
      return Next::Goes;
    }
    const auto *e = llvm::dyn_cast<clang::Expr>(&statement);
    if (e == nullptr)
      return Next::Lost;
    e = strip(e);
    // (`*odd = *even = NULL;`: the last one first.)
    llvm::SmallVector<const clang::Expr *, 2> targets;
    const clang::Expr *value = e;
    while (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(value)) {
      if (binary->getOpcode() != clang::BO_Assign)
        break;
      targets.push_back(binary->getLHS());
      value = strip(binary->getRHS());
    }
    if (!targets.empty()) {
      for (const clang::Expr *target : llvm::reverse(targets))
        if (const Next next = store(state, target, value); next != Next::Goes)
          return next;
      return Next::Goes;
    }
    return keepsAway(state, e, /*tested=*/true) ? Next::Goes : Next::Lost;
  }

  /// The names for the node of `node` where `by` runs, from the statements
  /// right before it: on each way that an `if` among them goes.
  using States = llvm::SmallVector<State, 4>;
  [[nodiscard]] States before(const clang::VarDecl &node,
                              const clang::Stmt &by) {
    State first;
    first.names.emplace(&node, Way::Node);
    first.shown = !stored(&node);
    States states = {std::move(first)};
    const clang::Stmt *parent = parents.getParent(&by);
    // (`for (; a; a = a->next) { … }`: what the body did.)
    if (const auto *loop = llvm::dyn_cast_or_null<clang::ForStmt>(parent);
        loop != nullptr && loop->getInc() == &by &&
        loop->getBody() != nullptr) {
      bool runs = true;
      each(*loop->getBody(), [&](const clang::Stmt *inner) {
        runs = runs && !llvm::isa<clang::ContinueStmt, clang::GotoStmt,
                                  clang::IndirectGotoStmt, clang::LabelStmt,
                                  clang::SwitchStmt>(inner);
      });
      if (runs)
        run(states, *loop->getBody(), node);
      else
        restart(states, node, /*shown=*/true);
    }
    if (const auto *list = llvm::dyn_cast_or_null<clang::CompoundStmt>(parent))
      for (const clang::Stmt *each : list->body()) {
        if (each == &by)
          break;
        run(states, *each, node);
      }
    return states;
  }

  /// Nothing more is known than that `node` points to the node.
  static void restart(States &states, const clang::VarDecl &node, bool shown) {
    State only;
    only.names.emplace(&node, Way::Node);
    only.shown = shown || llvm::any_of(states, [](const State &state) {
                   return state.shown;
                 });
    states.clear();
    states.push_back(std::move(only));
  }

  void run(States &states, const clang::Stmt &whole,
           const clang::VarDecl &node) {
    struct Work {
      /// Null: the states of `ways` are those of the other way, too.
      const clang::Stmt *statement;
      /// Of an `if`: where its other branch starts, or both end.
      enum class What : std::uint8_t { Run, Other, Join } what;
    };
    llvm::SmallVector<Work, 8> work = {
        {.statement = &whole, .what = Work::What::Run}};
    // What was known at the condition, and where the first branch ended.
    llvm::SmallVector<States, 4> ways;
    while (!work.empty()) {
      const Work next = work.pop_back_val();
      if (next.what == Work::What::Other) {
        std::swap(states, ways.back());
        continue;
      }
      if (next.what == Work::What::Join) {
        states.append(ways.back().begin(), ways.back().end());
        ways.pop_back();
        if (states.size() > MaxStates)
          restart(states, node, /*shown=*/false);
        continue;
      }
      const clang::Stmt &statement = *next.statement;
      if (const auto *list = llvm::dyn_cast<clang::CompoundStmt>(&statement)) {
        for (const clang::Stmt *each : llvm::reverse(list->body()))
          work.push_back({.statement = each, .what = Work::What::Run});
        continue;
      }
      if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(&statement);
          branch != nullptr && branch->getInit() == nullptr &&
          branch->getConditionVariable() == nullptr) {
        runOne(states, *branch->getCond(), node);
        ways.push_back(states);
        work.push_back({.statement = nullptr, .what = Work::What::Join});
        if (branch->getElse() != nullptr)
          work.push_back(
              {.statement = branch->getElse(), .what = Work::What::Run});
        work.push_back({.statement = nullptr, .what = Work::What::Other});
        work.push_back(
            {.statement = branch->getThen(), .what = Work::What::Run});
        continue;
      }
      if (llvm::isa<clang::NullStmt>(statement))
        continue;
      runOne(states, statement, node);
    }
  }

  void runOne(States &states, const clang::Stmt &statement,
              const clang::VarDecl &node) {
    // (A call may not keep what it is given.)
    const auto *value = llvm::dyn_cast<clang::Expr>(&statement);
    // (Nor does a local that is given it, `next = a->next;`, show it.)
    const auto *assigned =
        value == nullptr ? nullptr
                         : llvm::dyn_cast<clang::BinaryOperator>(strip(value));
    const clang::VarDecl *local =
        assigned == nullptr || assigned->getOpcode() != clang::BO_Assign
            ? nullptr
            : named(assigned->getLHS());
    const bool hidden =
        llvm::isa<clang::DeclStmt>(statement) ||
        (local != nullptr && local->hasLocalStorage() &&
         !asks.addressed(local)) ||
        (value != nullptr && llvm::isa<clang::CallExpr>(strip(value)));
    if (!llvm::isa<clang::Expr, clang::DeclStmt>(statement)) {
      restart(states, node, /*shown=*/true);
      return;
    }
    const bool followed = llvm::all_of(states, [&](State &state) {
      return step(state, statement) == Next::Goes &&
             state.names.contains({&node, Way::Node});
    });
    if (!followed)
      restart(states, node, /*shown=*/!hidden);
  }

  //===--------------------------------------------------------------------===//
  // Paths
  //===--------------------------------------------------------------------===//

  [[nodiscard]] std::pair<const clang::CFGBlock *, unsigned>
  placeOf(const clang::Stmt &by) const {
    for (const clang::CFGBlock *block : graph) {
      unsigned index = 0;
      for (const clang::CFGElement &element : *block) {
        if (const auto statement = element.getAs<clang::CFGStmt>();
            statement && statement->getStmt() == &by)
          return {block, index};
        ++index;
      }
    }
    return {nullptr, 0};
  }

  /// Whether `statement`, an element of the graph, is looked at as a part of
  /// another one that follows.
  [[nodiscard]] bool isPart(const clang::Stmt *statement) const {
    if (!llvm::isa<clang::Expr>(statement))
      return false;
    const clang::Stmt *above = parents.getParent(statement);
    while (llvm::isa_and_nonnull<clang::ParenExpr>(above))
      above = parents.getParent(above);
    if (const auto *binary =
            llvm::dyn_cast_or_null<clang::BinaryOperator>(above);
        binary != nullptr && binary->isLogicalOp())
      return false;
    return llvm::isa_and_nonnull<clang::Expr, clang::DeclStmt>(above);
  }

  /// Which way a test of a variable that points to the node goes: 0 where it
  /// is not null, 1 where it is; nothing if it is no such test.
  [[nodiscard]] static int
  onlyWay(const State &state, const clang::Expr *condition, const Holes &self) {
    bool negated = false;
    const clang::Expr *e = strip(condition);
    while (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (unary->getOpcode() != clang::UO_LNot)
        break;
      negated = !negated;
      e = strip(unary->getSubExpr());
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e);
        binary != nullptr && binary->isEqualityOp()) {
      const bool left = self.isNull(binary->getLHS());
      if (!left && !self.isNull(binary->getRHS()))
        return -1;
      e = strip(left ? binary->getRHS() : binary->getLHS());
      negated = negated != (binary->getOpcode() == clang::BO_EQ);
    }
    const clang::VarDecl *variable = named(e);
    if (llvm::none_of(state.names,
                      [&](const auto &name) { return name.first == variable; }))
      return -1;
    return negated ? 1 : 0;
  }

  [[nodiscard]] bool follow(const clang::CFGBlock &from, unsigned index,
                            State first) {
    struct Point {
      const clang::CFGBlock *block;
      unsigned index;
      State state;
    };
    llvm::SmallVector<Point, 8> work;
    work.push_back({.block = &from, .index = index, .state = std::move(first)});
    std::set<std::pair<const clang::CFGBlock *, State>> seen;
    while (!work.empty()) {
      Point point = work.pop_back_val();
      Next next = Next::Goes;
      for (; next == Next::Goes && point.index < point.block->size();
           ++point.index) {
        const clang::CFGElement element = (*point.block)[point.index];
        if (const auto ends = element.getAs<clang::CFGLifetimeEnds>()) {
          forget(point.state, ends->getVarDecl());
        } else if (const auto statement = element.getAs<clang::CFGStmt>()) {
          if (!isPart(statement->getStmt()))
            next = step(point.state, *statement->getStmt());
        }
        if (point.state.names.empty())
          next = next == Next::Filled ? next : Next::Lost;
      }
      // (Nothing goes on from a call that does not return.)
      if (next == Next::Filled ||
          (next == Next::Goes && point.block->hasNoReturnElement()))
        continue;
      if (next == Next::Lost || point.block == &graph.getExit() ||
          point.block->succ_empty())
        return false;
      const auto *condition = llvm::dyn_cast_or_null<clang::Expr>(
          point.block->getTerminatorCondition(/*StripParens=*/true));
      const int only = condition == nullptr || point.block->succ_size() != 2
                           ? -1
                           : onlyWay(point.state, condition, *this);
      int way = 0;
      for (const clang::CFGBlock::AdjacentBlock &adjacent :
           point.block->succs()) {
        const clang::CFGBlock *to = adjacent.getReachableBlock();
        const bool taken = only < 0 || way == only;
        ++way;
        if (to == nullptr || !taken)
          continue;
        if (to == &graph.getExit() || seen.size() == MaxPoints)
          return false;
        if (seen.emplace(to, point.state).second)
          work.push_back({.block = to, .index = 0, .state = point.state});
      }
    }
    return true;
  }

  static constexpr std::size_t MaxPoints = 256;
  static constexpr std::size_t MaxStates = 8;

  const clang::FieldDecl &link;
  const clang::CFG &graph;
  const clang::ParentMap &parents;
  const clang::ASTContext &ast;
  const clang::Stmt &body;
  const HoleQuestions &asks;
  /// Whether the node is a block that an owner has.
  bool allocated = false;
  /// The variables that `own` looks at.
  llvm::SmallPtrSet<const clang::VarDecl *, 8> owning;
};

} // namespace

bool filledOnEveryPath(const clang::MemberExpr &slot, const clang::Stmt &by,
                       const clang::CFG &graph, const clang::ParentMap &parents,
                       const clang::ASTContext &ast, const clang::Stmt &body,
                       const HoleQuestions &asks, const clang::VarDecl *taken) {
  const auto *field = llvm::dyn_cast<clang::FieldDecl>(slot.getMemberDecl());
  const auto *reference =
      llvm::dyn_cast<clang::DeclRefExpr>(slot.getBase()->IgnoreParenCasts());
  const auto *node = reference == nullptr
                         ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
  // (A link: `struct node *next` in `struct node`.)
  const auto *to = field == nullptr || !field->getType()->isPointerType()
                       ? nullptr
                       : field->getType()->getPointeeType()->getAsRecordDecl();
  if (to == nullptr ||
      to->getCanonicalDecl() != field->getParent()->getCanonicalDecl() ||
      node == nullptr || !slot.isArrow() || !node->hasLocalStorage() ||
      asks.addressed(node))
    return false;
  return Holes(*field, graph, parents, ast, body, asks)
      .filled(*node, by, taken);
}

} // namespace weavec::frontend
