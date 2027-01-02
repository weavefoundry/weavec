//===- SafeValues.h - What a local may have where it is used ----*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// `struct node *y = z; … y = least(z->right); … y->right->up = y;` (RFC 0043,
// amendment 281).
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFEVALUES_H
#define WEAVEC_LIB_FRONTEND_SAFEVALUES_H

#include "llvm/ADT/SetVector.h"

#include <optional>

namespace clang {
class DeclRefExpr;
class Expr;
class Stmt;
class VarDecl;
} // namespace clang

namespace weavec::frontend {

using ValueSet = llvm::SmallSetVector<const clang::Expr *, 4>;

/// The values that `local`, whose address the function does not take, may have
/// been given last where `use` in `body` reads it: its initializer, or the
/// right sides of assignments. Or more of them. None if that is not known, for
/// one in a function with labels. (`p++` and `p += n` give it no other object,
/// and count as nothing.)
[[nodiscard]] std::optional<ValueSet> valuesAt(const clang::VarDecl &local,
                                               const clang::DeclRefExpr &use,
                                               const clang::Stmt &body);

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFEVALUES_H
