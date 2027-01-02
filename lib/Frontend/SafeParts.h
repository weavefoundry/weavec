//===- SafeParts.h - Parts of one array --------------------------*- C++-*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0046, amendment 57: which part of an array a view is, by the calls that
// cut it (`v.first(n)`, `v.subspan(n)`, `weavec::split_at`, `weavec::chunk`,
// `weavec::chunks`), so that parts that share no element may go to threads that
// run at the same time.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFEPARTS_H
#define WEAVEC_LIB_FRONTEND_SAFEPARTS_H

#include "clang/AST/ParentMap.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace clang {
class ASTContext;
class Decl;
class Expr;
class FieldDecl;
class ForStmt;
class FunctionDecl;
class Stmt;
class ValueDecl;
class VarDecl;
} // namespace clang

namespace weavec::frontend {

/// The parts of arrays that the views of one function are.
class ArrayParts {
public:
  /// `counts` says whether a variable is the counter of a loop, which nothing
  /// else changes.
  ArrayParts(const clang::ASTContext &ast, const clang::FunctionDecl &function,
             const clang::ParentMap &parents,
             std::function<bool(const clang::ForStmt &, const clang::VarDecl &)>
                 counts)
      : ast(ast), function(function), parents(parents),
        counts(std::move(counts)) {}

  /// The number of the part that `view` is of an array; 0 if it is all of one,
  /// or if nothing says which.
  [[nodiscard]] unsigned partOf(const clang::Expr &view);

  /// A part that a thread was given: its number, and which of its cuts were
  /// made in an earlier turn of their loops (a bit each).
  struct Given {
    unsigned part = 0;
    unsigned earlier = 0;
    bool operator==(const Given &) const = default;
  };

  /// Whether `given` shares no element with what `named`, a variable or
  /// `*this`, is used for.
  [[nodiscard]] bool apart(const Given &given, const clang::Expr &named);
  /// The array that a part is of: a variable, or a member of `*this`.
  [[nodiscard]] bool isOf(unsigned part, const clang::VarDecl *variable,
                          const clang::FieldDecl *member) const;

  /// `named` is used only to make a view, which a local variable then is.
  [[nodiscard]] bool onlyCuts(const clang::Expr &named);

  /// `variable` is declared (again), or is a counter that is stepped: in the
  /// next turn of the loop that made `given`, what it makes is another part.
  void turn(Given &given, const clang::VarDecl &variable, bool stepped) const;

  /// `variable`, a number, has one value for all turns of the loop around `at`.
  [[nodiscard]] bool staysOutside(const clang::VarDecl &variable,
                                  const clang::Expr &at);

private:
  struct Cut {
    enum class Kind : std::uint8_t {
      /// The first `size` elements, or those after them.
      Low,
      High,
      /// The part `index` of those with `size` elements each.
      Chunk
    };
    Kind kind = Kind::Low;
    const clang::Expr *size = nullptr;
    /// Of `first<4>()`, which has no `size`.
    std::uint64_t extent = 0;
    const clang::Expr *index = nullptr;
    /// The variable that this cut was made for (`auto [low, high]`, or one of a
    /// loop over parts), where nothing else says what `size` is: it was read
    /// once for all that the variable names.
    const clang::VarDecl *once = nullptr;
    /// The variable whose every value, in the turns of `loop`, gives another
    /// part: the loop's counter, or the variable of a range-based one.
    const clang::VarDecl *turn = nullptr;
    const clang::Stmt *loop = nullptr;
    /// Where the variables end that it, and those before it, name.
    std::size_t names = 0;
  };
  struct Part {
    const clang::VarDecl *root = nullptr;
    const clang::FieldDecl *member = nullptr;
    llvm::SmallVector<Cut, 2> cuts;
    /// The variables whose values its cuts were made with.
    llvm::SmallVector<const clang::VarDecl *, 4> through;
  };

  [[nodiscard]] std::optional<Part> find(const clang::Expr &view,
                                         unsigned depth);
  [[nodiscard]] std::optional<Part> ofVariable(const clang::VarDecl &variable,
                                               unsigned depth);
  [[nodiscard]] std::optional<Part> cut(const clang::Expr &whole, Cut by,
                                        Part *through, unsigned depth);
  /// `offset` and `count` of `v.subspan(offset, count)`, in a loop's turn `i`:
  /// `i * size`, and `size` or less. The part `i` of those with `size`
  /// elements.
  [[nodiscard]] std::optional<Cut> turnOf(const clang::Expr &offset,
                                          const clang::Expr &count);
  /// What a loop's turn `index` cuts with `v.subspan(offset, …)`.
  struct Turn {
    const clang::Expr &index;
    const clang::Expr &size;
    const clang::Expr &offset;
  };
  [[nodiscard]] bool atMost(const clang::Expr &count, const Turn &turn,
                            unsigned depth);
  [[nodiscard]] bool endsWithin(const clang::Expr &end, const Turn &turn,
                                unsigned depth);
  [[nodiscard]] bool isOffset(const clang::Expr &number, const Turn &turn);
  [[nodiscard]] const clang::VarDecl *counterOf(const clang::Expr &index) const;
  [[nodiscard]] const clang::Expr *beforeLast(const clang::Expr &number,
                                              const clang::Expr &index);
  [[nodiscard]] const clang::Expr *followed(const clang::Expr &number);
  [[nodiscard]] bool stays(const clang::ValueDecl &variable);
  [[nodiscard]] bool number(const clang::Expr &value, Part &part);
  [[nodiscard]] bool sameNumber(const clang::Expr &a, const clang::Expr &b,
                                unsigned depth = 0) const;
  [[nodiscard]] bool sameSize(const Cut &a, const Cut &b) const;
  [[nodiscard]] const clang::Stmt *turnsAround(const clang::VarDecl &counter,
                                               const clang::Expr &at) const;
  [[nodiscard]] bool madeWithin(const Part &part, const clang::Stmt &loop,
                                const clang::VarDecl *but) const;
  [[nodiscard]] bool within(const clang::Stmt &inner,
                            const clang::Stmt &outer) const;
  [[nodiscard]] const clang::Expr &outermost(const clang::Expr &named);

  const clang::ASTContext &ast;
  const clang::FunctionDecl &function;
  const clang::ParentMap &parents;
  std::function<bool(const clang::ForStmt &, const clang::VarDecl &)> counts;
  /// Numbered from 1.
  std::vector<Part> parts;
  llvm::DenseMap<const clang::Expr *, unsigned> numbers;
  llvm::DenseMap<const clang::Decl *, bool> steady;
};

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFEPARTS_H
