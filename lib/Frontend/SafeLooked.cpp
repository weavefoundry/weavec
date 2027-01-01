//===- SafeLooked.cpp - Results that callers only look at -----------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0061 amendment 86: the functions of other files whose result some caller
// reads and then forgets: `p = table_look(t, &key); return p ? p->type : 0;`.
// If the result owned a block, that caller would leak it. So one caller that
// releases what it is given by the same function does not show that every
// caller owns it: it may take out what it found.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/Stmt.h"

#include <map>
#include <memory>

namespace weavec::frontend {

namespace {

/// What is done with a value: nothing that says anything (a comparison), it is
/// read through, it is returned, or something else.
enum class Fate : std::uint8_t { Nothing, Read, Returned, Other };

class Looked {
public:
  explicit Looked(llvm::ArrayRef<const clang::FunctionDecl *> functions) {
    for (const clang::FunctionDecl *each : functions) {
      definitions.insert(each->getCanonicalDecl());
      forEachStatement(each->getBody(), [&](const clang::Stmt *at) {
        const auto *call = llvm::dyn_cast<clang::CallExpr>(at);
        const clang::FunctionDecl *callee =
            call == nullptr ? nullptr : call->getDirectCallee();
        if (callee != nullptr && callee->getReturnType()->isPointerType())
          calls[callee->getCanonicalDecl()].push_back(
              {.caller = each, .call = call});
      });
    }
  }

  DeclSet<const clang::FunctionDecl *> find() {
    DeclSet<const clang::FunctionDecl *> out;
    for (const auto &[callee, uses] : calls)
      // (One that is given no pointer makes what it returns: `xmalloc(n)`.)
      if (!definitions.contains(callee) &&
          llvm::any_of(callee->parameters(),
                       [](const clang::ParmVarDecl *parameter) {
                         return parameter->getType()->isPointerType();
                       }) &&
          forgotten(callee, 0))
        out.insert(callee);
    return out;
  }

private:
  struct Use {
    const clang::FunctionDecl *caller;
    const clang::CallExpr *call;
  };
  DeclSet<const clang::FunctionDecl *> definitions;
  DeclMap<const clang::FunctionDecl *, llvm::SmallVector<Use, 4>> calls;
  std::map<const clang::FunctionDecl *, std::unique_ptr<clang::ParentMap>>
      parents;

  /// Whether a caller of `function` reads its result and keeps it nowhere.
  // NOLINTNEXTLINE(misc-no-recursion)
  bool forgotten(const clang::FunctionDecl *function, unsigned depth) {
    const auto found = calls.find(function->getCanonicalDecl());
    return found != calls.end() && depth < 4 &&
           // NOLINTNEXTLINE(misc-no-recursion)
           llvm::any_of(
               found->second,
               [&](const Use &use) {
                 // (What `main` has to the end need not be released.)
                 if (use.caller->isMain() || use.caller->isNoReturn())
                   return false;
                 const Fate fate = fateOf(*use.caller, use.call, true);
                 return fate == Fate::Read ||
                        (fate == Fate::Returned &&
                         use.caller->getStorageClass() == clang::SC_Static &&
                         forgotten(use.caller, depth + 1));
               });
  }

  static Fate both(Fate one, Fate other) { return std::max(one, other); }

  /// What `function` does with the value of `expression`. `follow`: through a
  /// local that it is given to, too.
  // NOLINTNEXTLINE(misc-no-recursion)
  Fate fateOf(const clang::FunctionDecl &function,
              const clang::Expr *expression, bool follow) {
    std::unique_ptr<clang::ParentMap> &map = parents[&function];
    if (!map)
      map = std::make_unique<clang::ParentMap>(
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          const_cast<clang::Stmt *>(function.getBody()));
    const clang::Stmt *up = map->getParent(expression);
    while (up != nullptr && llvm::isa<clang::ParenExpr, clang::CastExpr>(up)) {
      const auto *cast = llvm::dyn_cast<clang::CastExpr>(up);
      if (cast != nullptr && cast->getCastKind() == clang::CK_PointerToBoolean)
        return Fate::Nothing;
      expression = llvm::cast<clang::Expr>(up);
      if (!expression->getType()->isPointerType())
        return Fate::Other;
      up = map->getParent(up);
    }
    if (up == nullptr)
      return Fate::Other;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(up)) {
      // (Only what is read says so: `p->next = NULL;` may start a new one.)
      const clang::Stmt *around = map->getParentIgnoreParens(member);
      const auto *load = llvm::dyn_cast_or_null<clang::CastExpr>(around);
      return load != nullptr && load->getCastKind() == clang::CK_LValueToRValue
                 ? Fate::Read
                 : Fate::Nothing;
    }
    if (const auto *returned = llvm::dyn_cast<clang::ReturnStmt>(up))
      return returned->getRetValue() == nullptr ? Fate::Other : Fate::Returned;
    if (llvm::isa<clang::IfStmt, clang::WhileStmt, clang::ForStmt>(up))
      return Fate::Nothing;
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(up))
      return unary->getOpcode() == clang::UO_LNot ? Fate::Nothing : Fate::Other;
    if (const auto *either = llvm::dyn_cast<clang::ConditionalOperator>(up))
      return either->getCond() == expression ? Fate::Nothing : Fate::Other;
    const clang::VarDecl *local = nullptr;
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(up)) {
      if (binary->isComparisonOp() || binary->isLogicalOp())
        return Fate::Nothing;
      const auto *named =
          llvm::dyn_cast<clang::DeclRefExpr>(binary->getLHS()->IgnoreParens());
      if (named == nullptr || binary->getOpcode() != clang::BO_Assign ||
          binary->getRHS() != expression ||
          !llvm::isa<clang::CompoundStmt, clang::IfStmt>(
              map->getParentIgnoreParens(binary)))
        return Fate::Other;
      local = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    }
    if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(up))
      for (const clang::Decl *each : declaration->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
            variable != nullptr && variable->getInit() != nullptr &&
            variable->getInit()->IgnoreParenCasts() ==
                expression->IgnoreParenCasts())
          local = variable;
    return local == nullptr || !follow || !local->hasLocalStorage()
               ? Fate::Other
               : fateOfLocal(function, *local);
  }

  /// The most that `function` does with what is in `local`.
  // NOLINTNEXTLINE(misc-no-recursion)
  Fate fateOfLocal(const clang::FunctionDecl &function,
                   const clang::VarDecl &local) {
    Fate most = Fate::Nothing;
    // NOLINTNEXTLINE(misc-no-recursion)
    forEachStatement(function.getBody(), [&](const clang::Stmt *at) {
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(at);
      if (named == nullptr || named->getDecl() != &local || most == Fate::Other)
        return;
      const clang::Stmt *up = parents[&function]->getParentIgnoreParens(named);
      const auto *load = llvm::dyn_cast_or_null<clang::CastExpr>(up);
      if (load != nullptr && load->getCastKind() == clang::CK_LValueToRValue) {
        most = both(most, fateOf(function, load, /*follow=*/false));
        return;
      }
      const auto *assign = llvm::dyn_cast_or_null<clang::BinaryOperator>(up);
      if (assign == nullptr || assign->getOpcode() != clang::BO_Assign ||
          assign->getLHS()->IgnoreParens() != named)
        most = Fate::Other;
    });
    return most;
  }
};

} // namespace

DeclSet<const clang::FunctionDecl *>
lookedAt(llvm::ArrayRef<const clang::FunctionDecl *> definitions) {
  return Looked(definitions).find();
}

} // namespace weavec::frontend
