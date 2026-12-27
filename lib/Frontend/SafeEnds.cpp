//===- SafeEnds.cpp - Functions that never return -------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0043, amendment 184: a program's `die`, which prints a message and calls
// `exit`, seldom says `_Noreturn`. The code after a call of it does not run,
// and the rules followed it: `if (p == NULL) die("out of memory");` left a
// path on which `p` is null and the block that `realloc` was given is lost. So
// a function whose body never reaches its end is taken to say it, before the
// rules read any call of it.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/Attr.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "clang/AST/Stmt.h"
#include "clang/Analysis/CFG.h"

#include "llvm/ADT/SmallVector.h"

#include <memory>

using namespace weavec;
using namespace weavec::frontend;

/// Whether `body` has a `return`, or a jump that the graph does not follow.
static bool leaves(const clang::Stmt &body) {
  if (llvm::isa<clang::ReturnStmt, clang::GCCAsmStmt>(body))
    return true;
  if (llvm::isa<clang::LambdaExpr>(body))
    return false;
  return llvm::any_of(body.children(), [](const clang::Stmt *child) {
    return child != nullptr && leaves(*child);
  });
}

/// The statement that `body` ends with.
static const clang::Stmt *lastOf(const clang::Stmt *body) {
  for (;;) {
    if (const auto *block = llvm::dyn_cast_or_null<clang::CompoundStmt>(body)) {
      if (block->body_empty())
        return nullptr;
      body = block->body_back();
    } else if (const auto *label =
                   llvm::dyn_cast_or_null<clang::LabelStmt>(body)) {
      body = label->getSubStmt();
    } else {
      return body;
    }
  }
}

bool frontend::neverReturns(const clang::FunctionDecl &function) {
  return function.isNoReturn();
}

bool frontend::saysNoReturn(const clang::FunctionDecl &function) {
  // (inferNoReturn leaves both.)
  return function.isNoReturn() &&
         !function.hasAttr<clang::InferredNoReturnAttr>();
}

bool frontend::inferNoReturn(clang::FunctionDecl &function) {
  if (!function.doesThisDeclarationHaveABody() ||
      function.isDependentContext() || neverReturns(function) ||
      function.isWeak() || function.isMain())
    return false;
  // (Another class may override it.)
  if (const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
      method != nullptr && method->isVirtual())
    return false;
  clang::Stmt *body = function.getBody();
  const clang::Stmt *last = lastOf(body);
  // Most functions end some other way, and need no graph.
  if (const auto *value = llvm::dyn_cast_or_null<clang::Expr>(last)) {
    const auto *call = llvm::dyn_cast<clang::CallExpr>(value->IgnoreParens());
    const clang::FunctionDecl *callee =
        call == nullptr ? nullptr : call->getDirectCallee();
    if (callee == nullptr || !neverReturns(*callee))
      return false;
  } else if (last == nullptr ||
             !llvm::isa<clang::IfStmt, clang::ForStmt, clang::WhileStmt,
                        clang::DoStmt, clang::SwitchStmt>(last)) {
    return false;
  }
  if (leaves(*body))
    return false;
  const std::unique_ptr<clang::CFG> graph =
      clang::CFG::buildCFG(&function, body, &function.getASTContext(), {});
  if (graph == nullptr)
    return false;
  llvm::SmallPtrSet<const clang::CFGBlock *, 16> seen;
  llvm::SmallVector<const clang::CFGBlock *, 16> work{&graph->getEntry()};
  while (!work.empty()) {
    const clang::CFGBlock *block = work.pop_back_val();
    if (!seen.insert(block).second || block->hasNoReturnElement())
      continue;
    if (block == &graph->getExit())
      return false;
    for (const clang::CFGBlock::AdjacentBlock &next : block->succs())
      if (next.getReachableBlock() != nullptr)
        work.push_back(next.getReachableBlock());
  }
  clang::ASTContext &ast = function.getASTContext();
  for (clang::FunctionDecl *each : function.redecls()) {
    // What Clang's graphs and its code read, and that it is not the program's.
    each->addAttr(clang::C11NoReturnAttr::CreateImplicit(ast));
    each->addAttr(clang::InferredNoReturnAttr::CreateImplicit(ast));
  }
  return true;
}
