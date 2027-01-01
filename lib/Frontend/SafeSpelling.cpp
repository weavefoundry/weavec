//===- SafeSpelling.cpp - Parentheses that say nothing --------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0043 amendment 156: a macro writes parentheses around each of its
// arguments, and `&(*p)` for `p`. They are taken out of the body of a C
// function once Clang has built it, so that the rules see one tree for one
// meaning. What the source says at an expression then may have half a pair,
// which the functions here give back.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Lex/Lexer.h"

#include "llvm/ADT/StringExtras.h"
#include "llvm/Support/Path.h"

namespace weavec::frontend {

/// What `statement` is with no parentheses around it, and with no `&*` or `*&`
/// before it; null when there are none.
static clang::Stmt *withoutEffect(clang::Stmt *statement) {
  if (auto *paren = llvm::dyn_cast_or_null<clang::ParenExpr>(statement))
    return paren->getSubExpr();
  const auto *outer = llvm::dyn_cast_or_null<clang::UnaryOperator>(statement);
  if (outer == nullptr || (outer->getOpcode() != clang::UO_AddrOf &&
                           outer->getOpcode() != clang::UO_Deref))
    return nullptr;
  const auto *inner =
      llvm::dyn_cast<clang::UnaryOperator>(outer->getSubExpr()->IgnoreParens());
  if (inner == nullptr || inner->getOpcode() == outer->getOpcode() ||
      (inner->getOpcode() != clang::UO_AddrOf &&
       inner->getOpcode() != clang::UO_Deref))
    return nullptr;
  clang::Expr *same = inner->getSubExpr()->IgnoreParens();
  if (same->getType() != outer->getType() ||
      same->getValueKind() != outer->getValueKind())
    return nullptr;
  return same;
}

/// The operators of a condition with a temporary, `n && (v = next()).kind`, so
/// that Clang's CFG has a way for each. (The statement is a scope that ends the
/// temporary; not a `do`, whose condition is in none.)
static void dropCleanups(clang::Stmt *statement) {
  clang::Expr *condition = nullptr;
  if (auto *branch = llvm::dyn_cast<clang::IfStmt>(statement))
    condition = branch->getCond();
  else if (auto *loop = llvm::dyn_cast<clang::WhileStmt>(statement))
    condition = loop->getCond();
  else if (auto *counted = llvm::dyn_cast<clang::ForStmt>(statement))
    condition = counted->getCond();
  auto *full = llvm::dyn_cast_or_null<clang::ExprWithCleanups>(condition);
  if (full == nullptr || full->getNumObjects() != 0)
    return;
  const auto *binary =
      llvm::dyn_cast<clang::BinaryOperator>(full->getSubExpr()->IgnoreParens());
  if (binary == nullptr || !binary->isLogicalOp())
    return;
  for (clang::Stmt *&child : statement->children())
    if (child == condition)
      child = full->getSubExpr();
}

/// Takes the parentheses out below `statement`, `(a)->n` as `a->n`: two names
/// of one place are then one, whichever macro wrote them.
static void dropParentheses(clang::Stmt *statement) {
  if (statement == nullptr)
    return;
  if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(statement);
      list != nullptr && list->isSemanticForm() &&
      list->getSyntacticForm() != nullptr)
    dropParentheses(list->getSyntacticForm());
  // (`a ?: b` names its first operand twice.)
  const bool keeps =
      llvm::isa<clang::BinaryConditionalOperator, clang::PseudoObjectExpr>(
          statement);
  dropCleanups(statement);
  if (auto *declared = llvm::dyn_cast<clang::DeclStmt>(statement))
    for (clang::Decl *each : declared->decls())
      if (auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
          variable != nullptr && variable->hasInit())
        while (const auto *paren = llvm::dyn_cast<clang::ParenExpr>(
                   *variable->getInitAddress()))
          *variable->getInitAddress() =
              // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
              const_cast<clang::Expr *>(paren->getSubExpr());
  for (clang::Stmt *&child : statement->children()) {
    if (!keeps)
      while (clang::Stmt *within = withoutEffect(child))
        child = within;
    dropParentheses(child);
  }
}

void dropParentheses(const clang::FunctionDecl &function) {
  const clang::ASTContext &ast = function.getASTContext();
  if (!ast.getLangOpts().CPlusPlus && function.doesThisDeclarationHaveABody() &&
      !ast.getSourceManager().isInSystemHeader(function.getLocation()))
    dropParentheses(function.getBody());
}

/// The file `at` is in, and how far into it.
static std::pair<llvm::StringRef, unsigned>
bufferAt(clang::SourceLocation at, const clang::SourceManager &sources) {
  const auto [file, offset] = sources.getDecomposedLoc(at);
  return {sources.getBufferData(file), offset};
}

clang::CharSourceRange balanced(clang::CharSourceRange range,
                                const clang::SourceManager &sources,
                                const clang::LangOptions &options) {
  const clang::CharSourceRange whole =
      clang::Lexer::makeFileCharRange(range, sources, options);
  if (whole.isInvalid())
    return range;
  const auto [buffer, from] = bufferAt(whole.getBegin(), sources);
  const unsigned to = sources.getFileOffset(whole.getEnd());
  unsigned open = 0;
  unsigned closed = 0;
  for (unsigned i = from; i < to; ++i) {
    const char c = buffer[i];
    if (c == '"' || c == '\'') {
      for (++i; i < to && buffer[i] != c; ++i)
        if (buffer[i] == '\\')
          ++i;
    } else if (c == '(') {
      ++open;
    } else if (c == ')') {
      if (open > 0)
        --open;
      else
        ++closed;
    }
  }
  if (open == 0 && closed == 0)
    return range;
  unsigned begin = from;
  for (; closed > 0; --closed) {
    const llvm::StringRef before = buffer.take_front(begin).rtrim();
    if (!before.ends_with("("))
      return range;
    begin = static_cast<unsigned>(before.size()) - 1;
  }
  unsigned end = to;
  for (; open > 0; --open) {
    const llvm::StringRef after = buffer.drop_front(end).ltrim();
    if (!after.starts_with(")"))
      return range;
    end = static_cast<unsigned>(buffer.size() - after.size()) + 1;
  }
  const clang::FileID file = sources.getFileID(whole.getBegin());
  return clang::CharSourceRange::getCharRange(
      sources.getComposedLoc(file, begin), sources.getComposedLoc(file, end));
}

clang::SourceLocation beforeParentheses(clang::SourceLocation at,
                                        const clang::SourceManager &sources) {
  if (at.isInvalid() || at.isMacroID())
    return at;
  const auto [buffer, offset] = bufferAt(at, sources);
  unsigned begin = offset;
  for (;;) {
    const llvm::StringRef before = buffer.take_front(begin).rtrim();
    if (!before.ends_with("("))
      break;
    // (`if (`, `f(`.)
    const llvm::StringRef left = before.drop_back().rtrim();
    if (!left.empty() && (llvm::isAlnum(left.back()) || left.back() == '_'))
      break;
    begin = static_cast<unsigned>(before.size()) - 1;
  }
  return sources.getComposedLoc(sources.getFileID(at), begin);
}

llvm::StringRef sourceText(clang::CharSourceRange range,
                           const clang::SourceManager &sources,
                           const clang::LangOptions &options, bool *invalid) {
  return clang::Lexer::getSourceText(balanced(range, sources, options), sources,
                                     options, invalid);
}

const clang::Expr *unmarked(const clang::Expr *expression) {
  while (true) {
    expression = expression->IgnoreParenImpCasts();
    const auto *mark = llvm::dyn_cast<clang::CallExpr>(expression);
    const clang::FunctionDecl *marker =
        mark != nullptr ? mark->getDirectCallee() : nullptr;
    const auto *label =
        marker != nullptr ? marker->getAttr<clang::AsmLabelAttr>() : nullptr;
    if (label == nullptr || !label->getLabel().starts_with("__weavec.") ||
        mark->getNumArgs() == 0)
      return expression;
    expression = mark->getArg(0);
  }
}

} // namespace weavec::frontend

bool weavec::frontend::inSourceFile(const clang::SourceManager &sources,
                                    clang::SourceLocation at) {
  at = sources.getExpansionLoc(at);
  if (sources.isInMainFile(at))
    return true;
  const llvm::StringRef type =
      llvm::sys::path::extension(sources.getFilename(at));
  return type == ".c" || type == ".cc" || type == ".cpp" || type == ".cxx";
}
