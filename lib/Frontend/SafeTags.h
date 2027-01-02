//===- SafeTags.h - What a tested tag says a union holds --------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0043 amendment 106. Not installed.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFETAGS_H
#define WEAVEC_LIB_FRONTEND_SAFETAGS_H

#include "SafeTypes.h"

#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <cstdint>
#include <optional>

namespace clang {
class CallExpr;
class ParentMap;
class Stmt;
} // namespace clang

namespace weavec::frontend {

/// Whether the tests just before `whole`, an lvalue that names a struct with
/// the union `tagged`, say on every way there that its tag has no value that
/// `member` is for. `leaves`: whether a statement never goes on to the next.
[[nodiscard]] bool
excludedByTag(const clang::Expr &whole, const TaggedUnion &tagged,
              const clang::FieldDecl &member, const clang::ParentMap &parents,
              const clang::ASTContext &ast,
              llvm::function_ref<bool(const clang::Stmt *)> leaves);

/// RFC 0054 amendment 27: a condition that compares a member with a constant:
/// `(v->type & bits) == value`, or not (`equal`); with `less`, `<` in place of
/// `==` (amendment 61).
struct TagTest {
  const clang::MemberExpr *member = nullptr;
  /// Amendment 302: the calls of accessors of the file through which it is
  /// read, `kind_of(v) == TEXT`, the outermost first: `member` is in the body
  /// of the last one's function.
  llvm::SmallVector<const clang::CallExpr *, 2> through;
  std::uint64_t bits = 0;
  std::uint64_t value = 0;
  bool equal = true;
  bool less = false;
  /// The bit that a negative value has; none of an unsigned member.
  std::uint64_t sign = 0;

  /// Whether the member, of which `mask` gives `masked`, may be such that the
  /// condition is `truth`.
  [[nodiscard]] bool allows(std::uint64_t masked, std::uint64_t mask,
                            bool truth) const;
};
[[nodiscard]] std::optional<TagTest> tagTest(const clang::Expr &condition,
                                             const clang::ASTContext &ast);

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFETAGS_H
