//===- SafeHoles.h - A link that every path assigns again -------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// `*tail = a; a = a->next; tail = &(*tail)->next;` (RFC 0043, amendment 225).
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFEHOLES_H
#define WEAVEC_LIB_FRONTEND_SAFEHOLES_H

#include "llvm/ADT/STLFunctionalExtras.h"

namespace clang {
class ASTContext;
class CFG;
class CallExpr;
class MemberExpr;
class ParentMap;
class Stmt;
class VarDecl;
} // namespace clang

namespace weavec::frontend {

/// What is asked of the function whose links these are.
struct HoleQuestions {
  /// Whether an address of the variable is taken.
  llvm::function_ref<bool(const clang::VarDecl *)> addressed;
  /// Whether the variable owns the block that it points to.
  llvm::function_ref<bool(const clang::VarDecl *)> owns;
  /// Whether the call is one of the library's, and runs none of the program.
  llvm::function_ref<bool(const clang::CallExpr *)> library;
};

/// Whether the member `slot`, `a->next`, whose block `by` takes out (`a =
/// a->next;`), is assigned on every path from there before anything reads it,
/// by whatever name the function has for it then. `taken`: the local that has
/// the block, read from the link before `by`, which gives the node to another
/// owner (`next = a->next; *tail = a; a->next = NULL;`).
[[nodiscard]] bool
filledOnEveryPath(const clang::MemberExpr &slot, const clang::Stmt &by,
                  const clang::CFG &graph, const clang::ParentMap &parents,
                  const clang::ASTContext &ast, const clang::Stmt &body,
                  const HoleQuestions &asks,
                  const clang::VarDecl *taken = nullptr);

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFEHOLES_H
