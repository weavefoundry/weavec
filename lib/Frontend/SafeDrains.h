//===- SafeDrains.h - Loops that empty an object ----------------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// `while ((j = queue_pop(q))) job_free(j);` (RFC 0043, amendment 372).
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFEDRAINS_H
#define WEAVEC_LIB_FRONTEND_SAFEDRAINS_H

#include <vector>

namespace clang {
class ASTContext;
class Expr;
class FieldDecl;
class ParentMap;
class Stmt;
} // namespace clang

namespace weavec::frontend {

/// A loop that ends because there is nothing left in an object.
struct Drain {
  const clang::Stmt *loop = nullptr;
  /// The loop, or the `if (!j) break;` in it, whose condition ends it.
  const clang::Stmt *holder = nullptr;
  const clang::Expr *condition = nullptr;
  /// The value of `condition` that ends the loop.
  bool ends = false;
  /// The object: a pointer to it, or the object itself.
  const clang::Expr *object = nullptr;
  /// The owner in it that the loop leaves null.
  const clang::FieldDecl *field = nullptr;
};

/// The loops of `body` (C only) that say that they empty an object.
[[nodiscard]] std::vector<Drain> drainsIn(const clang::Stmt &body,
                                          const clang::ASTContext &ast);

/// Whether the function reaches `use` whenever `loop` has ended by itself:
/// what is compared there is compared where it is needed. `use` is null for
/// the end of the function, and every `return` is one if `returns`.
[[nodiscard]] bool alwaysReaches(const clang::Stmt &loop,
                                 const clang::Stmt *use, bool returns,
                                 const clang::ParentMap &parents);

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFEDRAINS_H
