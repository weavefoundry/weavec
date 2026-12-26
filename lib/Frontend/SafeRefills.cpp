//===- SafeRefills.cpp - An owner stored over at once -----------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0043 amendment 137: `it->title = strdup(a); it->title = strdup(b);`,
// where `it` is a reference or an element: the dataflow over owners does not
// follow what `it->title` holds, since something else may change it. Nothing
// did here: the first block is lost.
//
// A slot that a statement filled stays so along a way with no choice in it but
// tests of the slot itself, until something reads the pointer other than to
// test it or look at the block, or may have changed the slot or what names it.
//
//===----------------------------------------------------------------------===//

#include "SafeRefills.h"

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMap.h"
#include "clang/Analysis/CFG.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <vector>

namespace weavec::frontend {

namespace {

/// A slot that was filled: the assignment, and the variables and members that
/// name the slot.
struct Filled {
  const clang::BinaryOperator *by = nullptr;
  llvm::DenseSet<const clang::ValueDecl *> names;
};

class Refills {
public:
  Refills(const clang::ParentMap &parents, const clang::ASTContext &ast,
          const RefillQueries &queries,
          llvm::function_ref<void(const clang::BinaryOperator &,
                                  const clang::BinaryOperator &)>
              lost)
      : parents(parents), ast(ast), queries(queries), lost(lost) {}

  void run(const clang::CFG &graph) {
    for (const clang::CFGBlock *block : graph)
      walk(*block);
  }

private:
  const clang::ParentMap &parents;
  const clang::ASTContext &ast;
  const RefillQueries &queries;
  llvm::function_ref<void(const clang::BinaryOperator &,
                          const clang::BinaryOperator &)>
      lost;

  /// The names in `lvalue`, or none if it does more than name a slot.
  static bool namesIn(const clang::Expr *lvalue,
                      llvm::DenseSet<const clang::ValueDecl *> &names) {
    lvalue = lvalue->IgnoreParenImpCasts();
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(lvalue)) {
      names.insert(reference->getDecl());
      return true;
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(lvalue)) {
      const auto *field =
          llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      // (Another member of a union may stand for it.)
      if (field == nullptr || field->getParent()->isUnion())
        return false;
      names.insert(field);
      return namesIn(member->getBase(), names);
    }
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(lvalue))
      return namesIn(element->getBase(), names) &&
             namesIn(element->getIdx(), names);
    if (const auto *deref = llvm::dyn_cast<clang::UnaryOperator>(lvalue))
      return deref->getOpcode() == clang::UO_Deref &&
             namesIn(deref->getSubExpr(), names);
    if (const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(lvalue))
      return sum->isAdditiveOp() && namesIn(sum->getLHS(), names) &&
             namesIn(sum->getRHS(), names);
    return llvm::isa<clang::IntegerLiteral>(lvalue);
  }

  /// `expr` without the parentheses and conversions around it.
  [[nodiscard]] const clang::Expr *around(const clang::Expr *expr) const {
    const auto *parent =
        llvm::dyn_cast_or_null<clang::Expr>(parents.getParent(expr));
    while (parent != nullptr &&
           llvm::isa<clang::ParenExpr, clang::CastExpr>(parent)) {
      expr = parent;
      parent = llvm::dyn_cast_or_null<clang::Expr>(parents.getParent(expr));
    }
    return expr;
  }

  /// The parameter that the library's row has for `argument` of `call`.
  static const core::LibraryParam *parameterOf(const clang::CallExpr &call,
                                               unsigned argument) {
    const core::LibraryMatch row = rowOf(call);
    const int at = row.entry == nullptr ? -1 : row.rowArgument(argument);
    return at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
  }

  /// Whether the value of `load` is only tested, or what it points to read.
  [[nodiscard]] bool looksOnly(const clang::Expr *load) const {
    const clang::Expr *whole = around(load);
    if (whole->getType()->isBooleanType())
      return true;
    const clang::Stmt *parent = parents.getParent(whole);
    if (parent == nullptr)
      return false;
    if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(parent))
      return element->getBase()->IgnoreParenCasts() == load->IgnoreParenCasts();
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(parent))
      return unary->getOpcode() == clang::UO_Deref ||
             unary->getOpcode() == clang::UO_LNot;
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(parent))
      return binary->isComparisonOp() || binary->isLogicalOp();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(parent))
      return member->isArrow();
    if (llvm::isa<clang::IfStmt, clang::WhileStmt, clang::ForStmt,
                  clang::DoStmt>(parent))
      return true;
    const auto *call = llvm::dyn_cast<clang::CallExpr>(parent);
    if (call == nullptr)
      return false;
    for (unsigned i = 0; i < call->getNumArgs(); ++i)
      if (call->getArg(i) == whole) {
        const core::LibraryParam *parameter = parameterOf(*call, i);
        // (A variadic one, `printf`'s, has no row of its own.)
        return parameter == nullptr
                   ? rowOf(*call).entry != nullptr
                   : parameter->effect == core::LibraryParam::Effect::Borrow &&
                         !parameter->owner && !parameter->kept;
      }
    return false;
  }

  /// Whether a store to `lvalue` may change what `slot` names.
  [[nodiscard]] static bool mayChange(const clang::Expr *lvalue,
                                      const Filled &slot) {
    lvalue = lvalue->IgnoreParenImpCasts();
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(lvalue))
      return slot.names.contains(reference->getDecl());
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(lvalue))
      return slot.names.contains(member->getMemberDecl()) ||
             lvalue->getType()->isRecordType();
    return !lvalue->getType()->isAnyCharacterType() &&
           !lvalue->getType()->isFloatingType();
  }

  /// Whether `call` leaves every slot of the program as it is.
  [[nodiscard]] bool leaves(const clang::CallExpr &call) const {
    if (rowOf(call).entry == nullptr)
      return queries.leavesOwners(call) &&
             llvm::all_of(call.arguments(), [](const clang::Expr *argument) {
               return harmless(argument->getType()) ||
                      harmless(argument->IgnoreParenCasts()->getType());
             });
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      const clang::Expr *argument = call.getArg(i);
      const core::LibraryParam *parameter = parameterOf(call, i);
      if (argument->getType()->isFunctionPointerType() ||
          (parameter != nullptr &&
           (parameter->owner ||
            parameter->effect != core::LibraryParam::Effect::Borrow)))
        return false;
      const bool writes =
          parameter == nullptr ||
          parameter->access == core::LibraryParam::Access::Write ||
          parameter->access == core::LibraryParam::Access::ReadWrite;
      if (writes && !harmless(argument->getType()) &&
          !harmless(argument->IgnoreParenCasts()->getType()))
        return false;
    }
    return true;
  }

  /// A value through which no owner can be changed.
  static bool harmless(clang::QualType type) {
    if (type->isArrayType())
      return type->getArrayElementTypeNoTypeQual()->isAnyCharacterType();
    if (!type->isPointerType())
      return !type->isRecordType();
    const clang::QualType to = type->getPointeeType();
    return to.isConstQualified() || to->isAnyCharacterType();
  }

  /// What `each`, which runs next, does to the slots that are filled.
  void step(const clang::Stmt &each, std::vector<Filled> &filled) {
    if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(&each);
        assign != nullptr && assign->isAssignmentOp()) {
      store(*assign, filled);
      return;
    }
    if (filled.empty())
      return;
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(&each)) {
      if (unary->isIncrementDecrementOp())
        std::erase_if(filled, [&](const Filled &slot) {
          return mayChange(unary->getSubExpr(), slot);
        });
      else if (unary->getOpcode() == clang::UO_AddrOf)
        addressTaken(*unary->getSubExpr(), filled);
      return;
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(&each)) {
      if (!leaves(*call))
        filled.clear();
      return;
    }
    if (const auto *load = llvm::dyn_cast<clang::ImplicitCastExpr>(&each);
        load != nullptr && load->getCastKind() == clang::CK_LValueToRValue) {
      std::erase_if(filled, [&](const Filled &slot) {
        // (A struct's copy takes its owners.)
        return load->getType()->isRecordType() ||
               (queries.same(load->getSubExpr(), slot.by->getLHS()) &&
                !looksOnly(load));
      });
      return;
    }
    if (llvm::isa<clang::AsmStmt, clang::StmtExpr, clang::AtomicExpr>(&each))
      filled.clear();
  }

  static void addressTaken(const clang::Expr &of, std::vector<Filled> &filled) {
    const auto *local =
        llvm::dyn_cast<clang::DeclRefExpr>(of.IgnoreParenImpCasts());
    std::erase_if(filled, [&](const Filled &slot) {
      return local == nullptr || slot.names.contains(local->getDecl());
    });
  }

  void store(const clang::BinaryOperator &assign, std::vector<Filled> &filled) {
    const clang::Expr *target = assign.getLHS();
    std::erase_if(filled, [&](const Filled &slot) {
      if (assign.getOpcode() == clang::BO_Assign &&
          queries.same(target, slot.by->getLHS())) {
        lost(*slot.by, assign);
        return true;
      }
      return mayChange(target, slot);
    });
    const clang::Expr *place = target->IgnoreParenImpCasts();
    if (!fresh || assign.getOpcode() != clang::BO_Assign ||
        llvm::isa<clang::DeclRefExpr>(place) || !queries.fills(assign))
      return;
    // (The value of the assignment is only tested, if it is used.)
    const clang::Expr *whole = around(&assign);
    const auto *above =
        llvm::dyn_cast_or_null<clang::Expr>(parents.getParent(whole));
    if (above != nullptr && !looksOnly(&assign))
      return;
    Filled slot{.by = &assign, .names = {}};
    if (namesIn(place, slot.names))
      filled.push_back(std::move(slot));
  }

  /// The slots of `filled` that `condition`, which ends a block, may find null
  /// on the way to its successor `successor`.
  void refine(const clang::Expr &condition, unsigned successor,
              std::vector<Filled> &filled) const {
    const clang::Expr *tested = &condition;
    bool null = successor == 1;
    while (true) {
      tested = tested->IgnoreParenCasts();
      if (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(tested);
          negated != nullptr && negated->getOpcode() == clang::UO_LNot) {
        null = !null;
        tested = negated->getSubExpr();
        continue;
      }
      const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(tested);
      if (binary != nullptr && binary->getOpcode() == clang::BO_Assign) {
        tested = binary->getLHS();
        continue;
      }
      if (binary == nullptr || !binary->isEqualityOp())
        break;
      const bool left = isNull(binary->getLHS());
      if (!left && !isNull(binary->getRHS())) {
        filled.clear();
        return;
      }
      null = binary->getOpcode() == clang::BO_EQ ? !null : null;
      tested = left ? binary->getRHS() : binary->getLHS();
    }
    if (llvm::none_of(filled, [&](const Filled &slot) {
          return queries.same(tested, slot.by->getLHS());
        }))
      filled.clear();
    if (null)
      std::erase_if(filled, [&](const Filled &slot) {
        return queries.same(tested, slot.by->getLHS());
      });
  }

  [[nodiscard]] bool isNull(const clang::Expr *value) const {
    return value->isNullPointerConstant(
               // (Clang's test reads the context, by a reference that is not
               // `const`.)
               // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
               const_cast<clang::ASTContext &>(ast),
               clang::Expr::NPC_ValueDependentIsNotNull) !=
           clang::Expr::NPCK_NotNull;
  }

  /// The slots filled in `block`, and on from it while no other way leads in.
  void walk(const clang::CFGBlock &first) {
    struct Way {
      const clang::CFGBlock *block;
      std::vector<Filled> filled;
    };
    std::vector<Way> ways = {{.block = &first, .filled = {}}};
    // (A block that one other leads to alone is walked again from there, with
    // what was filled before it, and not for what it fills itself.)
    bool own = true;
    while (!ways.empty()) {
      Way way = std::move(ways.back());
      ways.pop_back();
      fresh = own;
      own = false;
      for (const clang::CFGElement &element : *way.block)
        if (const auto statement = element.getAs<clang::CFGStmt>())
          step(*statement->getStmt(), way.filled);
      if (way.filled.empty())
        continue;
      const auto *condition = llvm::dyn_cast_or_null<clang::Expr>(
          way.block->succ_size() == 2 ? way.block->getLastCondition()
                                      : nullptr);
      if (way.block->succ_size() > 1 && condition == nullptr)
        continue;
      unsigned successor = 0;
      for (const clang::CFGBlock::AdjacentBlock &next : way.block->succs()) {
        const unsigned index = successor++;
        const clang::CFGBlock *to = next.getReachableBlock();
        if (to == nullptr || to->pred_size() != 1 || to == &first)
          continue;
        std::vector<Filled> filled = way.filled;
        if (condition != nullptr)
          refine(*condition, index, filled);
        if (!filled.empty())
          ways.push_back({.block = to, .filled = std::move(filled)});
      }
    }
  }

  /// Whether `walk` is in its first block.
  bool fresh = true;
};

} // namespace

void findRefills(const clang::CFG &graph, const clang::ParentMap &parents,
                 const clang::ASTContext &ast, const RefillQueries &queries,
                 llvm::function_ref<void(const clang::BinaryOperator &,
                                         const clang::BinaryOperator &)>
                     lost) {
  Refills(parents, ast, queries, lost).run(graph);
}

} // namespace weavec::frontend
