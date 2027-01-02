//===- SafeLateClears.cpp - Links cleared after their blocks moved --------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
///
/// \file
/// RFC 0041 amendment 52. One of a node's two children takes the node's place,
/// and the node gives it up:
///
///   T *keep = p->left == n ? p->right : p->left;
///   if (!up) t->root = keep; else if (up->left == p) … else up->right = keep;
///   if (p->left == keep) p->left = NULL; else p->right = NULL;
///   node_free(p);
///
/// Which link is cleared is said by a comparison, and nothing between the two
/// reads either. The rules read the comparison where it has to be known: before
/// what gives the child away. The code that is made keeps the program's order.
///
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/Stmt.h"

#include <algorithm>
#include <numeric>
#include <optional>

namespace weavec::frontend {

namespace {

/// `if (p->left == keep) p->left = NULL; else p->right = NULL;`.
struct Clears {
  const clang::VarDecl *node = nullptr;
  const clang::VarDecl *with = nullptr;
  const clang::ValueDecl *one = nullptr;
  const clang::ValueDecl *other = nullptr;

  [[nodiscard]] bool links(const clang::ValueDecl *field) const {
    return field == one || field == other;
  }
};

} // namespace

/// The local of the function that `e` names.
static const clang::VarDecl *localNamed(const clang::Expr &e) {
  const auto *name =
      llvm::dyn_cast<clang::DeclRefExpr>(e.IgnoreParenImpCasts());
  const auto *local = name == nullptr
                          ? nullptr
                          : llvm::dyn_cast<clang::VarDecl>(name->getDecl());
  return local != nullptr && local->hasLocalStorage() ? local : nullptr;
}

/// `p->left` of a local `p`.
static const clang::MemberExpr *linkNamed(const clang::Expr &e) {
  const auto *member =
      llvm::dyn_cast<clang::MemberExpr>(e.IgnoreParenImpCasts());
  return member != nullptr && member->isArrow() &&
                 member->getType()->isPointerType() &&
                 !member->getType().isVolatileQualified() &&
                 localNamed(*member->getBase()) != nullptr
             ? member
             : nullptr;
}

/// The link that `arm`, and nothing else, sets to null.
static const clang::MemberExpr *clearedBy(const clang::Stmt *arm,
                                          clang::ASTContext &ast) {
  if (const auto *block = llvm::dyn_cast_or_null<clang::CompoundStmt>(arm))
    arm = block->size() == 1 ? block->body_front() : nullptr;
  const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(arm);
  return assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
                 assign->getRHS()->isNullPointerConstant(
                     ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
                     clang::Expr::NPCK_NotNull
             ? linkNamed(*assign->getLHS())
             : nullptr;
}

static std::optional<Clears> clearsOf(const clang::Stmt &statement,
                                      clang::ASTContext &ast) {
  const auto *test = llvm::dyn_cast<clang::IfStmt>(&statement);
  if (test == nullptr || test->hasInitStorage() || test->hasVarStorage())
    return std::nullopt;
  const clang::MemberExpr *one = clearedBy(test->getThen(), ast);
  const clang::MemberExpr *other = clearedBy(test->getElse(), ast);
  const auto *equality = llvm::dyn_cast<clang::BinaryOperator>(
      test->getCond()->IgnoreParenImpCasts());
  if (one == nullptr || other == nullptr || equality == nullptr ||
      !equality->isEqualityOp())
    return std::nullopt;
  Clears found{.node = localNamed(*one->getBase()),
               .with = nullptr,
               .one = one->getMemberDecl(),
               .other = other->getMemberDecl()};
  if (localNamed(*other->getBase()) != found.node || found.one == found.other)
    return std::nullopt;
  const clang::MemberExpr *compared = linkNamed(*equality->getLHS());
  found.with = localNamed(compared == nullptr ? *equality->getLHS()
                                              : *equality->getRHS());
  if (compared == nullptr)
    compared = linkNamed(*equality->getRHS());
  return compared != nullptr && found.with != nullptr &&
                 found.with != found.node &&
                 found.links(compared->getMemberDecl()) &&
                 localNamed(*compared->getBase()) == found.node
             ? std::optional(found)
             : std::nullopt;
}

/// Whether `statement` only tests and assigns, and neither reads a link that
/// `clears` is about nor changes what it reads. `gives`: whether it stores the
/// node that it asks about, or another, somewhere.
static bool standsApart(const clang::Stmt &statement, const Clears &clears,
                        bool &gives) {
  bool apart = true;
  forEachStatement(&statement, [&](const clang::Stmt *each) {
    if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(each)) {
      for (const clang::Decl *declared : declaration->decls()) {
        const auto *local = llvm::dyn_cast<clang::VarDecl>(declared);
        apart = apart && local != nullptr && local->hasLocalStorage() &&
                local != clears.node && local != clears.with;
      }
    } else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(each)) {
      // (One of another node is another link: an owner is in one place.)
      apart = apart && (!clears.links(member->getMemberDecl()) ||
                        localNamed(*member->getBase()) != clears.node);
    } else if (const auto *assign =
                   llvm::dyn_cast<clang::BinaryOperator>(each)) {
      if (!assign->isAssignmentOp())
        return;
      const clang::Expr *target = assign->getLHS()->IgnoreParens();
      const clang::VarDecl *local = localNamed(*target);
      apart = apart && target->getType()->isScalarType() &&
              (local != nullptr ? local != clears.node && local != clears.with
                                : llvm::isa<clang::MemberExpr>(target));
      gives = gives || (local == nullptr && target->getType()->isPointerType());
    } else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each)) {
      apart = apart && unary->getOpcode() != clang::UO_Deref &&
              unary->getOpcode() != clang::UO_AddrOf &&
              !unary->isIncrementDecrementOp();
    } else {
      // (Of the rest, what neither calls, jumps nor loops.)
      apart =
          apart &&
          llvm::isa<clang::IfStmt, clang::CompoundStmt, clang::NullStmt,
                    clang::DeclRefExpr, clang::CastExpr, clang::IntegerLiteral,
                    clang::CharacterLiteral, clang::CXXNullPtrLiteralExpr,
                    clang::ParenExpr, clang::ConditionalOperator>(each);
    }
  });
  return apart;
}

// NOLINTNEXTLINE(misc-no-recursion): as deep as the program nests.
void findLateClears(
    clang::ASTContext &ast, clang::Stmt *&slot,
    std::vector<BranchHints::Block> &blocks,
    std::vector<std::pair<clang::SourceRange, clang::SourceRange>> &moved) {
  if (slot == nullptr)
    return;
  for (clang::Stmt *&child : slot->children())
    findLateClears(ast, child, blocks, moved);
  auto *block = llvm::dyn_cast<clang::CompoundStmt>(slot);
  if (block == nullptr || block->size() < 3)
    return;
  std::vector<unsigned> order(block->size());
  std::iota(order.begin(), order.end(), 0U);
  clang::Stmt *const *const body = block->body_begin();
  bool changed = false;
  for (unsigned i = 1; i < block->size(); ++i) {
    const std::optional<Clears> clears = clearsOf(*body[i], ast);
    if (!clears)
      continue;
    unsigned first = i;
    bool gives = false;
    while (first > 0 && standsApart(*body[order[first - 1]], *clears, gives))
      --first;
    if (!gives)
      continue;
    std::rotate(order.begin() + first, order.begin() + i,
                order.begin() + i + 1);
    moved.emplace_back(body[i]->getSourceRange(), body[i]->getSourceRange());
    changed = true;
  }
  if (!changed)
    return;
  std::vector<clang::Stmt *> rest;
  rest.reserve(order.size());
  for (const unsigned each : order)
    rest.push_back(body[each]);
  clang::CompoundStmt *ordered = clang::CompoundStmt::Create(
      ast, rest, block->getStoredFPFeaturesOrDefault(), block->getLBracLoc(),
      block->getRBracLoc());
  blocks.push_back({.slot = &slot,
                    .whole = block,
                    .rest = ordered,
                    .kept = std::move(order)});
  slot = ordered;
}

} // namespace weavec::frontend
