//===- SafeRefills.h - An owner stored over at once -------------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0043 amendment 137. Not installed.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFEREFILLS_H
#define WEAVEC_LIB_FRONTEND_SAFEREFILLS_H

#include "llvm/ADT/STLFunctionalExtras.h"

namespace clang {
class ASTContext;
class BinaryOperator;
class CallExpr;
class CFG;
class Expr;
class ParentMap;
} // namespace clang

namespace weavec::frontend {

/// What the search asks of the ownership rules.
struct RefillQueries {
  /// Whether `assign` stores a block, that something of the program owns, in
  /// an owner that the function's own dataflow does not follow.
  llvm::function_ref<bool(const clang::BinaryOperator &assign)> fills;
  /// Whether the call changes no owner but those it is given.
  llvm::function_ref<bool(const clang::CallExpr &call)> leavesOwners;
  /// Whether two lvalues are the same expression.
  llvm::function_ref<bool(const clang::Expr *a, const clang::Expr *b)> same;
};

/// Calls `lost` for each assignment to an owner that an assignment before it
/// filled, on one way through the function on which nothing between the two
/// reads the pointer, but to test it or to look at its block, or may have
/// changed it or what names it.
void findRefills(const clang::CFG &graph, const clang::ParentMap &parents,
                 const clang::ASTContext &ast, const RefillQueries &queries,
                 llvm::function_ref<void(const clang::BinaryOperator &filled,
                                         const clang::BinaryOperator &again)>
                     lost);

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFEREFILLS_H
