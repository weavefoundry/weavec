//===- SafeLateValues.cpp - Locals declared before their value ------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
///
/// \file
/// RFC 0041 amendment 50: a function that declares its locals at the top, as
/// C89 asks, says what one says that declares each where it gets its value.
///
///     struct node *next;              while (l->head) {
///     while (l->head) {                 struct node *next = l->head->next;
///       next = l->head->next;           …
///       …                             }
///     }
///
/// The rules read the second form for the first: for a local that is not read
/// before one assignment, and only after it in that block. The code is made of
/// what the program says.
///
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Lex/Lexer.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SmallPtrSet.h"

#include <optional>
#include <vector>

namespace weavec::frontend {

namespace {

class LateFinder {
public:
  LateFinder(clang::ASTContext &ast, std::vector<BranchHints::Late> &late,
             std::vector<BranchHints::Block> &blocks)
      : ast(ast), late(late), blocks(blocks) {}

  void run(clang::Stmt *&body) {
    read(body, {});
    for (auto &[local, found] : locals)
      if (found.assign != nullptr && !found.fails && !jumpsPast(found))
        use(*local, found);
    if (!gone.empty())
      rewrite(body);
  }

private:
  /// What is known of a local that is declared before its value.
  struct Found {
    const clang::CompoundStmt *declaredIn = nullptr;
    const clang::DeclStmt *declaration = nullptr;
    /// The assignment: a statement of `block`.
    clang::BinaryOperator *assign = nullptr;
    const clang::CompoundStmt *block = nullptr;
    bool fails = false;
  };
  /// Where the walk is.
  struct Around {
    /// The innermost block, and the statement right below it.
    const clang::CompoundStmt *block = nullptr;
    const clang::Stmt *statement = nullptr;
    const clang::Stmt *parent = nullptr;
    const clang::Stmt *grandparent = nullptr;
    const clang::Stmt *jumps = nullptr;
    bool unevaluated = false;
  };

  clang::ASTContext &ast;
  std::vector<BranchHints::Late> &late;
  std::vector<BranchHints::Block> &blocks;
  llvm::MapVector<clang::VarDecl *, Found> locals;
  /// Where each statement begins and ends, by the count of those before.
  llvm::DenseMap<const clang::Stmt *, std::pair<unsigned, unsigned>> spans;
  unsigned count = 0;
  /// Each jump, by where it is and where it goes.
  std::vector<std::pair<const clang::Stmt *, const clang::Stmt *>> jumps;
  bool anywhere = false;
  /// The locals that each declaration no longer has, and what stands for an
  /// assignment.
  llvm::DenseMap<const clang::DeclStmt *,
                 llvm::SmallPtrSet<const clang::Decl *, 4>>
      gone;
  llvm::DenseMap<const clang::Stmt *, clang::DeclStmt *> made;

  /// A local that may be declared further down.
  [[nodiscard]] bool mayMove(const clang::VarDecl &local) const {
    const clang::QualType type = local.getType();
    if (!local.hasLocalStorage() || local.hasAttrs() ||
        llvm::isa<clang::ParmVarDecl>(local) || type.isVolatileQualified() ||
        type.isConstQualified() || type->isAtomicType() ||
        type->isVariablyModifiedType() ||
        !(type->isScalarType() || type->isRecordType()) ||
        local.getLocation().isMacroID() || local.getEvaluatedStmt() != nullptr)
      return false;
    if (!local.hasInit())
      return true;
    // (`T *p = NULL;`, which nothing reads.)
    const clang::Expr *init = local.getInit();
    clang::Expr::EvalResult result;
    return type->isScalarType() && !init->containsErrors() &&
           !init->isValueDependent() &&
           (init->isNullPointerConstant(
                ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
                clang::Expr::NPCK_NotNull ||
            init->EvaluateAsInt(result, ast));
  }

  // NOLINTNEXTLINE(misc-no-recursion): as deep as the program nests.
  void read(clang::Stmt *statement, Around around) {
    if (statement == nullptr)
      return;
    const unsigned begins = count++;
    if (const auto *declares = llvm::dyn_cast<clang::DeclStmt>(statement)) {
      if (around.parent != nullptr && around.parent == around.block)
        for (clang::Decl *each : declares->decls())
          if (auto *local = llvm::dyn_cast<clang::VarDecl>(each);
              local != nullptr && mayMove(*local))
            locals[local] = {.declaredIn = around.block,
                             .declaration = declares};
    } else if (const auto *name =
                   llvm::dyn_cast<clang::DeclRefExpr>(statement)) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      mention(const_cast<clang::DeclRefExpr &>(*name), around);
    } else if (const auto *jump = llvm::dyn_cast<clang::GotoStmt>(statement)) {
      jumps.emplace_back(jump, jump->getLabel()->getStmt());
    } else if (const auto *label = llvm::dyn_cast<clang::SwitchCase>(statement);
               label != nullptr && around.jumps != nullptr) {
      jumps.emplace_back(around.jumps, label);
    } else if (llvm::isa<clang::IndirectGotoStmt, clang::AsmStmt>(statement)) {
      anywhere = true;
    }
    Around below = around;
    if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(statement))
      below.block = block;
    if (llvm::isa<clang::SwitchStmt>(statement))
      below.jumps = statement;
    below.grandparent = around.parent;
    below.parent = statement;
    below.unevaluated = around.unevaluated ||
                        llvm::isa<clang::UnaryExprOrTypeTraitExpr>(statement);
    for (clang::Stmt *child : statement->children()) {
      if (below.block == statement)
        below.statement = child;
      read(child, below);
    }
    spans[statement] = {begins, count};
  }

  void mention(clang::DeclRefExpr &name, const Around &around) {
    auto *local = llvm::dyn_cast<clang::VarDecl>(name.getDecl());
    auto *const known = local == nullptr ? locals.end() : locals.find(local);
    if (known == locals.end() || known->second.fails)
      return;
    Found &found = known->second;
    if (found.assign == nullptr) {
      // The first: `local = e;`, a statement of a block.
      auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          const_cast<clang::Stmt *>(around.parent));
      found.fails =
          assign == nullptr || assign->getOpcode() != clang::BO_Assign ||
          assign->getLHS() != &name || around.block == nullptr ||
          around.grandparent != around.block || around.unevaluated ||
          assign->getBeginLoc().isMacroID() || assign->getEndLoc().isMacroID();
      if (found.fails)
        return;
      found.assign = assign;
      found.block = around.block;
      return;
    }
    // `p = malloc(sizeof *p);`
    if (around.statement == found.assign) {
      found.fails = !around.unevaluated;
      return;
    }
    // (The block is not read to its end yet where this is in it.)
    found.fails = spans.contains(found.block) ||
                  (found.block != found.declaredIn && !onlyValue(name, around));
  }

  /// Whether what `name` is used for is done with where the statement is: its
  /// address goes nowhere.
  [[nodiscard]] static bool onlyValue(const clang::DeclRefExpr &name,
                                      const Around &around) {
    if (around.unevaluated || name.getType()->isArrayType())
      return around.unevaluated;
    if (const auto *cast =
            llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(around.parent))
      return cast->getCastKind() == clang::CK_LValueToRValue;
    if (const auto *binary =
            llvm::dyn_cast_or_null<clang::BinaryOperator>(around.parent))
      return binary->isAssignmentOp() && binary->getLHS() == &name;
    if (const auto *unary =
            llvm::dyn_cast_or_null<clang::UnaryOperator>(around.parent))
      return unary->isIncrementDecrementOp();
    if (const auto *cast =
            llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(around.grandparent);
        cast != nullptr &&
        llvm::isa_and_nonnull<clang::MemberExpr>(around.parent))
      return cast->getCastKind() == clang::CK_LValueToRValue;
    return false;
  }

  /// Whether a jump goes into what follows the assignment, and not by it.
  [[nodiscard]] bool jumpsPast(const Found &found) const {
    if (anywhere)
      return true;
    const unsigned from = spans.lookup(found.assign).first;
    const unsigned to = spans.lookup(found.block).second;
    return llvm::any_of(jumps, [&](const auto &jump) {
      const unsigned target = spans.lookup(jump.second).first;
      const unsigned at = spans.lookup(jump.first).first;
      return target > from && target < to && (at < from || at >= to);
    });
  }

  void use(clang::VarDecl &local, const Found &found) {
    const clang::SourceManager &sources = ast.getSourceManager();
    // (`n = (a + b);`, and one of `t = n, n = n->next;`.)
    std::optional<clang::Token> after = clang::Lexer::findNextToken(
        found.assign->getEndLoc(), sources, ast.getLangOpts());
    while (after && after->is(clang::tok::r_paren))
      after = clang::Lexer::findNextToken(after->getLocation(), sources,
                                          ast.getLangOpts());
    if (!after || !after->isOneOf(clang::tok::semi, clang::tok::comma))
      return;
    BranchHints::Late each{
        .local = &local, .assign = found.assign, .init = local.getInit()};
    late.push_back(each);
    local.setInit(found.assign->getRHS());
    gone[found.declaration].insert(&local);
    made[found.assign] = new (ast)
        clang::DeclStmt(clang::DeclGroupRef(&local),
                        found.assign->getBeginLoc(), after->getLocation());
  }

  /// The blocks below `slot`, with the declarations where the values are.
  // NOLINTNEXTLINE(misc-no-recursion): as deep as the program nests.
  void rewrite(clang::Stmt *&slot) {
    if (slot == nullptr)
      return;
    for (clang::Stmt *&child : slot->children())
      rewrite(child);
    auto *block = llvm::dyn_cast<clang::CompoundStmt>(slot);
    if (block == nullptr)
      return;
    std::vector<clang::Stmt *> rest;
    std::vector<unsigned> kept;
    bool changed = false;
    const auto put = [&](clang::Stmt *statement, unsigned from) {
      rest.push_back(statement);
      kept.push_back(from);
    };
    for (unsigned i = 0; i < block->size(); ++i) {
      clang::Stmt *each = block->body_begin()[i];
      if (clang::DeclStmt *declares = made.lookup(each)) {
        put(declares, BranchHints::Block::Made);
        changed = true;
        continue;
      }
      const auto *declares = llvm::dyn_cast<clang::DeclStmt>(each);
      const auto less = declares == nullptr ? gone.end() : gone.find(declares);
      if (less == gone.end()) {
        put(each, i);
        continue;
      }
      changed = true;
      std::vector<clang::Decl *> others;
      for (clang::Decl *declared : declares->decls())
        if (!less->second.contains(declared))
          others.push_back(declared);
      if (!others.empty())
        put(new (ast) clang::DeclStmt(
                clang::DeclGroupRef::Create(
                    ast, others.data(), static_cast<unsigned>(others.size())),
                declares->getBeginLoc(), declares->getEndLoc()),
            BranchHints::Block::Made);
    }
    if (!changed)
      return;
    clang::CompoundStmt *other = clang::CompoundStmt::Create(
        ast, rest, block->getStoredFPFeaturesOrDefault(), block->getLBracLoc(),
        block->getRBracLoc());
    blocks.push_back({.slot = &slot,
                      .whole = block,
                      .rest = other,
                      .kept = std::move(kept)});
    slot = other;
  }
};

} // namespace

void findLateValues(clang::ASTContext &ast, clang::Stmt *&body,
                    std::vector<BranchHints::Late> &late,
                    std::vector<BranchHints::Block> &blocks) {
  LateFinder(ast, late, blocks).run(body);
}

} // namespace weavec::frontend
