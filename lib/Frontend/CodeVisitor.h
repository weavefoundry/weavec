//===- CodeVisitor.h - A walk over the code that runs ----------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_CODEVISITOR_H
#define WEAVEC_LIB_FRONTEND_CODEVISITOR_H

#include "clang/AST/ExprCXX.h"
#include "clang/AST/RecursiveASTVisitor.h"

namespace weavec::frontend {

/// A `RecursiveASTVisitor` that visits what C++20 makes of a comparison: for
/// `a != b` and `1 == a` the call of `a == b` and of `a == 1` that runs.
/// Clang's own visits the operands alone, unless it visits all implicit code.
// (A visitor may have a base between it and this.)
// NOLINTNEXTLINE(bugprone-crtp-constructor-accessibility)
template <typename Derived>
class CodeVisitor : public clang::RecursiveASTVisitor<Derived> {
public:
  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool TraverseCXXRewrittenBinaryOperator(
      clang::CXXRewrittenBinaryOperator *rewritten) {
    return this->getDerived().TraverseStmt(rewritten->getSemanticForm());
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
};

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_CODEVISITOR_H
