//===- SafePaths.h - Paths that a repeated test keeps apart -----*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0043 amendment 123. See SafePaths.cpp.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFEPATHS_H
#define WEAVEC_LIB_FRONTEND_SAFEPATHS_H

#include "DeclOrder.h"

#include "clang/Analysis/CFG.h"

#include "llvm/ADT/FoldingSet.h"
#include "llvm/ADT/SmallPtrSet.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace clang {
class ASTContext;
class BinaryOperator;
class Expr;
class FieldDecl;
class Stmt;
class VarDecl;
} // namespace clang

namespace weavec::frontend {

/// What the tests and the assignments on a path say: the answers of the tests
/// that the function makes again, the numbers that its flags hold, and those
/// that a `?:`, a `&&` or a `||` which is tested has.
struct PathFacts {
  std::map<unsigned, bool> tests;
  DeclMap<const clang::VarDecl *, std::int64_t> flags;
  std::map<const clang::Expr *, std::int64_t> choices;
  /// RFC 0043 amendment 279: what a local of `PathTests::keepOrigins` was given
  /// last, and the arm that ran of a `?:` which one is given next.
  DeclMap<const clang::VarDecl *, const clang::Expr *> origins;
  std::map<const clang::Expr *, const clang::Expr *> picked;
  bool operator==(const PathFacts &) const = default;
};

/// The tests of a function that tell its paths apart.
class PathTests {
public:
  /// `addressed`: whether something else may assign a variable, but for a call
  /// that is given its address.
  /// `leavesMemory`: whether a call changes no memory that a test may read.
  PathTests(const clang::ASTContext &ast,
            std::function<bool(const clang::VarDecl *)> addressed,
            std::function<bool(const clang::Expr &)> leavesMemory)
      : ast(ast), addressed(std::move(addressed)),
        leavesMemory(std::move(leavesMemory)) {}

  /// Amendment 279: paths that give one of `locals` different values (`c =
  /// z->left ? z->left : z->right;`) stay apart while it is used. Before
  /// `find`.
  void keepOrigins(llvm::ArrayRef<const clang::VarDecl *> locals) {
    split.insert(locals.begin(), locals.end());
  }

  /// Amendment 281: and a path on which `condition`, which tells what `local`
  /// points to, is `truth` stays apart from the others so.
  void keepTold(const clang::Expr &condition, bool truth,
                const clang::VarDecl *local) {
    split.insert(local);
    told.try_emplace(&condition, truth, local);
  }

  /// Reads the branches of `graph`; whether two of them may depend on each
  /// other.
  bool find(const clang::CFG &graph);

  /// Keeps no answers of tests, for a function that asks too much; whether
  /// something is left that tells paths apart.
  bool onlyFlags() {
    answers = false;
    return !flags.empty() || !arms.empty();
  }

  /// Forgets what nothing asks for from the start of `block` on: paths that
  /// differ in nothing else are one.
  void prune(PathFacts &facts, const clang::CFGBlock &block) const;

  /// The branch on `condition` went the way `truth`: false if the path cannot.
  bool decide(PathFacts &facts, const clang::Expr &condition, bool truth) const;

  /// `statement`, one of the graph's, ran.
  void change(PathFacts &facts, const clang::Stmt &statement) const;

  /// The call that `argument` is given to may assign what it has the address
  /// of.
  void forgetGiven(PathFacts &facts, const clang::Stmt &argument) const;

  /// `variable` ended, or was given another value.
  void forget(PathFacts &facts, const clang::VarDecl *variable) const;

  /// The number that `value` is on the path, if that is known.
  [[nodiscard]] std::optional<std::int64_t>
  valueOf(const PathFacts &facts, const clang::Expr *value) const;

  /// Calls `then` for what the tests on the path say of `value`, which a
  /// `return` gives: `value <op> number`, or not.
  void
  eachAnswer(const PathFacts &facts, const clang::Expr &value,
             const std::function<void(int, std::int64_t, bool)> &then) const;

  /// The arm of the `?:` that `value` is, where the path did not take the
  /// other one, a constant; null if that is not known.
  [[nodiscard]] const clang::Expr *armTaken(const PathFacts &facts,
                                            const clang::Expr *value) const;

private:
  /// `left <op> right`, or `left` alone (no `right`) against 0.
  struct Shape {
    const clang::Expr *left = nullptr;
    const clang::Expr *right = nullptr;
    int op = 0;
    bool negated = false;
  };
  struct Test {
    llvm::SmallPtrSet<const clang::VarDecl *, 2> variables;
    llvm::SmallPtrSet<const clang::FieldDecl *, 2> fields;
    /// It reads memory in another way than by a member.
    bool memory = false;
    unsigned uses = 0;
    /// `flag <op> number`, for a test of a local.
    const clang::VarDecl *flag = nullptr;
    /// The variable, for a test of it alone against null.
    const clang::VarDecl *pointer = nullptr;
    int op = 0;
    std::int64_t number = 0;
  };
  /// Fills in `flag <op> number` for a test of such a shape.
  void compares(const Shape &shape, Test &test) const;
  /// The tests that say something of `value`, which a `return` gives.
  [[nodiscard]] std::vector<unsigned> testsOf(const clang::Expr &value) const;

  [[nodiscard]] static Shape shapeOf(const clang::Expr &condition,
                                     const clang::ASTContext &ast);
  [[nodiscard]] llvm::FoldingSetNodeID identityOf(const Shape &shape) const;
  /// What `expression` reads; false if it does more than read.
  bool reads(const clang::Stmt &expression, Test &out) const;
  [[nodiscard]] const clang::VarDecl *flagOf(const clang::Expr &value) const;
  /// `value` is tested, or given to a flag: what tells which arm gave it.
  void noteChoice(const clang::Expr *value);
  /// Whether `value` is a `?:` on a condition of `keepTold`: `up = y->up == z ?
  /// y : y->up;`.
  [[nodiscard]] bool tellsBy(const clang::Expr *value) const;
  /// The same of a `?:` that a local of `keepOrigins` is given, or of one that
  /// `tellsBy` finds.
  void noteArms(const clang::Expr *value);
  /// The local of `keepOrigins` that `value` names.
  [[nodiscard]] const clang::VarDecl *splitBy(const clang::Expr &value) const;
  void noteSides(const clang::Expr *side, const clang::BinaryOperator &of);
  void stored(PathFacts &facts, const clang::Expr &target,
              const clang::Expr *value) const;

  /// RFC 0043 amendment 276: for `c = z->left;`, where the function tests both
  /// `z->left` and `c`: the one test and the other, which has its answer then.
  struct Copied {
    unsigned from = 0;
    unsigned to = 0;
  };
  [[nodiscard]] std::vector<Copied>
  copiesIn(const clang::Stmt &statement) const;
  /// `change`, but for the answers that a copy takes along.
  void changeOnly(PathFacts &facts, const clang::Stmt &statement) const;

  /// What the blocks of `graph` still ask for.
  void findAsked(const clang::CFG &graph);

  const clang::ASTContext &ast;
  std::function<bool(const clang::VarDecl *)> addressed;
  std::function<bool(const clang::Expr &)> leavesMemory;
  std::map<llvm::FoldingSetNodeID, unsigned> indices;
  std::vector<Test> known;
  llvm::SmallPtrSet<const clang::VarDecl *, 4> flags;
  /// The arms of a `?:`, and the right side of a `&&` or `||`, that are
  /// constants, and which it is the value of then.
  std::map<const clang::Expr *, std::pair<const clang::Expr *, std::int64_t>>
      arms;
  /// The tests on the left of a `||` (`&&`) that make it true (false).
  std::map<const clang::Expr *, const clang::BinaryOperator *> sides;
  bool answers = true;
  llvm::SmallPtrSet<const clang::VarDecl *, 4> split;
  std::map<const clang::Expr *, std::pair<bool, const clang::VarDecl *>> told;
  /// The arms of the `?:` that such a local is given, and which it is one of.
  std::map<const clang::Expr *, const clang::Expr *> armOf;
  /// By the block: the tests and the flags that are asked for from there on,
  /// before what they read may have changed.
  struct Asked {
    std::set<unsigned> tests;
    DeclSet<const clang::VarDecl *> flags;
  };
  std::vector<Asked> asked;
};

/// The expression that `block`, which has two ways on, branches on. Clang's own
/// `getLastCondition` finds none where a temporary ends with the condition:
/// `if ((v = next()).kind == END)`.
const clang::Expr *lastCondition(const clang::CFGBlock &block);

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFEPATHS_H
