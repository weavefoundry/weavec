//===- SafePredicates.h - What a function's result says ---------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFEPREDICATES_H
#define WEAVEC_LIB_FRONTEND_SAFEPREDICATES_H

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"

#include "llvm/ADT/STLFunctionalExtras.h"

#include <optional>
#include <vector>

namespace weavec::frontend {

/// RFC 0043 amendment 354: what a test in a function's body says of a
/// parameter, or of what is below it: that the pointer there is null or is not
/// (`against` is null), or that the number there is `against` or is not.
struct Told {
  unsigned parameter = 0;
  std::vector<const clang::FieldDecl *> path;
  const clang::Expr *against = nullptr;
  bool holds = false;

  friend bool operator==(const Told &a, const Told &b) = default;
};

/// What several say, in the order in which they are written.
using ToldFacts = std::vector<Told>;

/// What holds of the arguments of a call of `function` whose result is not 0
/// (`truth`), or is: `static bool is_empty(const struct node *n) { return
/// !n->left && !n->right; }`. Null if it never returns so. `callee` gives the
/// definition of a function that the body calls, or null; `harmless` says of a
/// call that it changes nothing that these tests read.
std::optional<ToldFacts>
toldBy(const clang::FunctionDecl &function, bool truth,
       const clang::ASTContext &ast,
       llvm::function_ref<const clang::FunctionDecl *(const clang::CallExpr &)>
           callee,
       llvm::function_ref<bool(const clang::CallExpr &)> harmless,
       unsigned depth = 0);

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFEPREDICATES_H
