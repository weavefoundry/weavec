//===- SafeHandlers.cpp - What a signal handler may do --------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0051 §4.3, amendments 24 and 26. A handler runs between any two
// instructions of the program, so it may use what is whole then: its own
// locals, `volatile sig_atomic_t` and lock-free atomics, `errno`, and the
// functions of the library that POSIX lets a handler call (`signal-safe` in
// the library table). A safe function registers one whose body, in this file,
// uses nothing else.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"
#include "weavec/Core/LibrarySpec.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/StmtCXX.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Lex/Lexer.h"

#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/Twine.h"

#include <csignal>
#include <optional>
#include <string>

namespace weavec::frontend {

bool volatileFlag(clang::QualType type) {
  if (!type.isVolatileQualified())
    return false;
  while (const auto *name = type->getAs<clang::TypedefType>()) {
    if (name->getDecl()->getName() == "sig_atomic_t" ||
        name->getDecl()->getName() == "__sig_atomic_t")
      return true;
    type = name->desugar();
  }
  return false;
}

/// `volatile sig_atomic_t`, or an atomic of an integer or a `bool` no wider
/// than a pointer: what a signal handler may set (RFC 0051 amendment 24).
static bool signalFlag(clang::QualType type, const clang::ASTContext &ast) {
  if (volatileFlag(type))
    return true;
  // `std::atomic`, by the member that says it takes no lock (which libc++
  // declares in a base of it).
  const auto lockFree = [](const clang::CXXRecordDecl *from,
                           const auto &self) -> bool {
    from = from != nullptr ? from->getDefinition() : nullptr;
    return from != nullptr &&
           (llvm::any_of(from->decls(),
                         [](const clang::Decl *member) {
                           const auto *named =
                               llvm::dyn_cast<clang::VarDecl>(member);
                           return named != nullptr &&
                                  named->getName() == "is_always_lock_free";
                         }) ||
            llvm::any_of(
                from->bases(), [&](const clang::CXXBaseSpecifier &base) {
                  return self(base.getType()->getAsCXXRecordDecl(), self);
                }));
  };
  clang::QualType held;
  if (const auto *atomic = type->getAs<clang::AtomicType>())
    held = atomic->getValueType();
  else if (const auto *record =
               llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
                   type->getAsCXXRecordDecl());
           record != nullptr && record->isInStdNamespace() &&
           lockFree(record, lockFree) &&
           record->getTemplateArgs().size() == 1 &&
           record->getTemplateArgs()[0].getKind() ==
               clang::TemplateArgument::Type)
    held = record->getTemplateArgs()[0].getAsType();
  return !held.isNull() && held->isIntegralOrEnumerationType() &&
         ast.getTypeSize(held) <= ast.getTypeSize(ast.VoidPtrTy);
}

namespace {

/// Finds what the body of a handler uses that may be half changed when the
/// signal comes: each function returns the first such part, or null.
class HandlerBody {
public:
  explicit HandlerBody(const clang::ASTContext &ast) : ast(ast) {}

  const clang::Stmt *function(const clang::FunctionDecl &definition) {
    if (!seen.insert(definition.getCanonicalDecl()).second)
      return nullptr;
    return statement(definition.getBody());
  }

private:
  const clang::ASTContext &ast;
  llvm::SmallPtrSet<const clang::FunctionDecl *, 4> seen;

  const clang::Stmt *statement(const clang::Stmt *s) {
    if (s == nullptr ||
        llvm::isa<clang::NullStmt, clang::BreakStmt, clang::ContinueStmt>(s))
      return nullptr;
    if (const auto *expression = llvm::dyn_cast<clang::Expr>(s))
      return value(expression);
    if (const auto *declared = llvm::dyn_cast<clang::DeclStmt>(s)) {
      for (const clang::Decl *each : declared->decls()) {
        const auto *local = llvm::dyn_cast<clang::VarDecl>(each);
        if (local == nullptr)
          continue;
        if (!local->hasLocalStorage() || !plain(local->getType()))
          return s;
        if (local->hasInit())
          if (const clang::Stmt *found = value(local->getInit()))
            return found;
      }
      return nullptr;
    }
    // (A loop, a test, a `switch`, a `return`: what they are made of.)
    if (llvm::isa<clang::CompoundStmt, clang::IfStmt, clang::WhileStmt,
                  clang::DoStmt, clang::ForStmt, clang::SwitchStmt,
                  clang::CaseStmt, clang::DefaultStmt, clang::ReturnStmt,
                  clang::AttributedStmt>(s)) {
      for (const clang::Stmt *child : s->children())
        if (const clang::Stmt *found = statement(child))
          return found;
      return nullptr;
    }
    return s;
  }

  /// A type with no code of its own.
  bool plain(clang::QualType type) const {
    return !type->isDependentType() && !type->isReferenceType() &&
           type.isPODType(ast);
  }

  /// What `*(int *)&(status)`, the way macOS's `WIFEXITED` reads its argument,
  /// is a view of; `place` itself for anything else.
  static const clang::Expr *viewed(const clang::Expr *place) {
    place = unmarked(place);
    const auto *read = llvm::dyn_cast<clang::UnaryOperator>(place);
    if (read == nullptr || read->getOpcode() != clang::UO_Deref)
      return place;
    const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
        read->getSubExpr()->IgnoreParenCasts());
    return address != nullptr && address->getOpcode() == clang::UO_AddrOf
               ? unmarked(address->getSubExpr())
               : place;
  }

  /// Whether `place` is a local, a parameter, or a part of one.
  static bool ownPlace(const clang::Expr *place) {
    while (true) {
      place = viewed(place);
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(place);
          member != nullptr && !member->isArrow()) {
        place = member->getBase();
        continue;
      }
      if (const auto *element =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(place)) {
        place = element->getBase();
        if (!unmarked(place)->getType()->isArrayType())
          return false;
        continue;
      }
      break;
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(place);
    const auto *variable =
        named != nullptr ? llvm::dyn_cast<clang::VarDecl>(named->getDecl())
                         : nullptr;
    return variable != nullptr && variable->hasLocalStorage() &&
           !variable->getType()->isReferenceType();
  }

  bool flag(const clang::Expr *place) const {
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(unmarked(place));
    const auto *variable =
        named != nullptr ? llvm::dyn_cast<clang::VarDecl>(named->getDecl())
                         : nullptr;
    return variable != nullptr && variable->hasGlobalStorage() &&
           variable->getTLSKind() == clang::VarDecl::TLS_None &&
           signalFlag(variable->getType(), ast);
  }

  /// `errno`: the object that a `signal-safe` function with no argument
  /// returns the address of.
  bool errorNumber(const clang::Expr *place) const {
    const auto *pointee = llvm::dyn_cast<clang::UnaryOperator>(unmarked(place));
    const auto *call =
        pointee != nullptr && pointee->getOpcode() == clang::UO_Deref
            ? llvm::dyn_cast<clang::CallExpr>(unmarked(pointee->getSubExpr()))
            : nullptr;
    return call != nullptr && call->getNumArgs() == 0 && librarySafe(*call);
  }

  /// What `siginfo_t *info`, which the system made for the handler, points to.
  static bool given(const clang::Expr *place) {
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(place);
    while (member != nullptr && !member->isArrow())
      member = llvm::dyn_cast<clang::MemberExpr>(unmarked(member->getBase()));
    if (member == nullptr)
      return false;
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(unmarked(member->getBase()));
    return named != nullptr &&
           llvm::isa<clang::ParmVarDecl>(named->getDecl()) &&
           named->getType()->isPointerType() &&
           named->getType()->getPointeeType()->isRecordType();
  }

  /// A place that the handler may read or write.
  const clang::Stmt *place(const clang::Expr *e) {
    e = unmarked(e);
    if (flag(e) || errorNumber(e))
      return nullptr;
    if (!ownPlace(e))
      return e;
    // (The indexes in it.)
    while (true) {
      e = viewed(e);
      if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
        if (const clang::Stmt *found = value(element->getIdx()))
          return found;
        e = element->getBase();
      } else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
        e = member->getBase();
      } else {
        return nullptr;
      }
    }
  }

  bool librarySafe(const clang::CallExpr &call) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    return callee != nullptr && callee->getIdentifier() != nullptr &&
           !callee->isDefined() &&
           (callee->getBuiltinID() != 0 ||
            ast.getSourceManager().isInSystemHeader(callee->getLocation())) &&
           core::LibrarySpec::shipped().functionIs(callee->getName().str(),
                                                   "signal-safe");
  }

  const clang::Stmt *
  values(llvm::iterator_range<clang::CallExpr::const_arg_iterator> arguments) {
    for (const clang::Expr *each : arguments)
      if (const clang::Stmt *found = value(each))
        return found;
    return nullptr;
  }

  const clang::Stmt *call(const clang::CallExpr &call) {
    if (const auto *operation =
            llvm::dyn_cast<clang::CXXOperatorCallExpr>(&call)) {
      if (operation->getNumArgs() == 0 || !flag(operation->getArg(0)))
        return &call;
      return values(llvm::drop_begin(operation->arguments()));
    }
    if (const auto *member = llvm::dyn_cast<clang::CXXMemberCallExpr>(&call)) {
      // (Every member of an atomic is one operation on it: `store`,
      // `fetch_add`, its conversion; the waits and the notifications block or
      // take a lock.)
      const clang::CXXMethodDecl *method = member->getMethodDecl();
      if (method == nullptr || !flag(member->getImplicitObjectArgument()) ||
          (method->getIdentifier() != nullptr &&
           (method->getName().contains("wait") ||
            method->getName().contains("notify"))))
        return &call;
      return values(member->arguments());
    }
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr)
      return &call;
    const clang::FunctionDecl *definition = nullptr;
    if (librarySafe(call) || (callee->getBuiltinID() != 0 &&
                              ast.BuiltinInfo.isConst(callee->getBuiltinID())))
      return values(call.arguments());
    if (!callee->isDefined(definition) || definition->isInvalidDecl() ||
        definition->isVariadic() ||
        ast.getSourceManager().isInSystemHeader(definition->getLocation()) ||
        llvm::isa<clang::CXXMethodDecl>(definition))
      return &call;
    if (const clang::Stmt *found = values(call.arguments()))
      return found;
    return function(*definition);
  }

  const clang::Stmt *value(const clang::Expr *e) {
    e = unmarked(e);
    if (const auto *cast = llvm::dyn_cast<clang::ExplicitCastExpr>(e))
      return cast->getType()->isVoidType() || plain(cast->getType())
                 ? value(cast->getSubExpr())
                 : e;
    if (llvm::isa<clang::IntegerLiteral, clang::CXXBoolLiteralExpr,
                  clang::CharacterLiteral, clang::StringLiteral,
                  clang::CXXNullPtrLiteralExpr, clang::GNUNullExpr,
                  clang::FloatingLiteral, clang::UnaryExprOrTypeTraitExpr,
                  clang::ImplicitValueInitExpr, clang::CXXDefaultArgExpr,
                  clang::CXXScalarValueInitExpr>(e))
      return nullptr;
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e)) {
      for (const clang::Expr *each : list->inits())
        if (const clang::Stmt *found = value(each))
          return found;
      return nullptr;
    }
    if (const auto *made = llvm::dyn_cast<clang::CXXConstructExpr>(e))
      return plain(made->getType()) && made->getNumArgs() == 0 ? nullptr : e;
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      if (llvm::isa<clang::EnumConstantDecl, clang::FunctionDecl>(
              named->getDecl()))
        return nullptr;
      if (const auto *variable =
              llvm::dyn_cast<clang::VarDecl>(named->getDecl());
          variable != nullptr && variable->isConstexpr())
        return nullptr;
      // (A `const int` with its value: nothing changes it.)
      if (named->getType().isConstQualified() &&
          !named->getType().isVolatileQualified() &&
          named->getType()->isIntegralOrEnumerationType() &&
          named->isEvaluatable(ast))
        return nullptr;
      return place(e);
    }
    if (llvm::isa<clang::MemberExpr>(e) && given(e))
      return nullptr;
    if (llvm::isa<clang::MemberExpr, clang::ArraySubscriptExpr>(e))
      return place(e);
    if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (unary->isIncrementDecrementOp())
        return place(unary->getSubExpr());
      if (unary->getOpcode() == clang::UO_AddrOf)
        return ownPlace(unary->getSubExpr()) ? nullptr : e;
      if (unary->getOpcode() == clang::UO_Deref)
        return place(e);
      return value(unary->getSubExpr());
    }
    if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (const clang::Stmt *found = binary->isAssignmentOp()
                                         ? place(binary->getLHS())
                                         : value(binary->getLHS()))
        return found;
      return value(binary->getRHS());
    }
    if (const auto *either = llvm::dyn_cast<clang::ConditionalOperator>(e)) {
      for (const clang::Expr *each :
           {either->getCond(), either->getTrueExpr(), either->getFalseExpr()})
        if (const clang::Stmt *found = value(each))
          return found;
      return nullptr;
    }
    // C11's `atomic_store(&flag, 1)`.
    if (const auto *atomic = llvm::dyn_cast<clang::AtomicExpr>(e)) {
      const auto *address =
          llvm::dyn_cast<clang::UnaryOperator>(unmarked(atomic->getPtr()));
      if (address == nullptr || address->getOpcode() != clang::UO_AddrOf ||
          !flag(address->getSubExpr()))
        return e;
      for (const clang::Stmt *operand : llvm::drop_begin(atomic->children()))
        if (const auto *each = llvm::dyn_cast_or_null<clang::Expr>(operand))
          if (const clang::Stmt *found = value(each))
            return found;
      return nullptr;
    }
    if (const auto *called = llvm::dyn_cast<clang::CallExpr>(e))
      return call(*called);
    return e;
  }
};

} // namespace

/// What the program should have in place of a plain global.
static const char *flagType(const clang::ASTContext &ast) {
  return ast.getLangOpts().CPlusPlus ? "std::atomic<int>"
                                     : "volatile sig_atomic_t";
}

/// What is wrong with `found`, which a handler's body uses.
static std::string reasonFor(const clang::Stmt &found,
                             const clang::ASTContext &ast) {
  const clang::SourceManager &sources = ast.getSourceManager();
  std::string said =
      sourceText(clang::CharSourceRange::getTokenRange(found.getSourceRange()),
                 sources, ast.getLangOpts())
          .str();
  if (const std::size_t line = said.find('\n'); line != std::string::npos)
    said = said.substr(0, line) + " …";
  const std::string where =
      (llvm::Twine("'") + said + "' (line " +
       llvm::Twine(sources.getPresumedLineNumber(
           sources.getExpansionLoc(found.getBeginLoc()))) +
       ")")
          .str();
  if (const auto *e = llvm::dyn_cast<clang::Expr>(&found)) {
    if (llvm::isa<clang::DeclRefExpr, clang::MemberExpr,
                  clang::ArraySubscriptExpr>(e)) {
      std::string half = where + " may be half changed in a handler";
      if (e->getType()->isIntegralOrEnumerationType())
        half += (llvm::isa<clang::DeclRefExpr>(e) ? ": declare it '"
                                                  : ": keep it in a '") +
                std::string(flagType(ast)) + "'";
      return half;
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e))
      if (const clang::FunctionDecl *callee = call->getDirectCallee();
          callee != nullptr && callee->getIdentifier() != nullptr)
        return where + ": '" + callee->getName().str() +
               "' is no function that a handler may call ('write' and '_exit' "
               "are)";
  }
  return where + " is more than a handler may do";
}

/// Whether `handler` is SIG_IGN or SIG_DFL, which registers no code, or a
/// function this unit defines that only does what a handler may; if not, `why`
/// says what it does.
static bool plainHandler(const clang::Expr *handler,
                         const clang::ASTContext &ast, std::string &why) {
  handler = unmarked(handler)->IgnoreParenCasts();
  if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(handler);
      address != nullptr && address->getOpcode() == clang::UO_AddrOf)
    handler = address->getSubExpr()->IgnoreParenCasts();
  if (llvm::isa<clang::IntegerLiteral, clang::CXXNullPtrLiteralExpr,
                clang::GNUNullExpr>(handler))
    return true;
  const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(handler);
  const auto *function =
      named != nullptr ? llvm::dyn_cast<clang::FunctionDecl>(named->getDecl())
                       : nullptr;
  const clang::FunctionDecl *definition = nullptr;
  if (function == nullptr) {
    why = "name the handler here";
    return false;
  }
  if (!function->isDefined(definition) || definition->isInvalidDecl()) {
    why = "define '" + function->getName().str() + "' in this file";
    return false;
  }
  const clang::Stmt *found = HandlerBody(ast).function(*definition);
  if (found != nullptr)
    why = reasonFor(*found, ast);
  return found == nullptr;
}

/// Whether every handler the local `action` (a `struct sigaction`) is given
/// is a plain one, and nothing else may give it one.
static bool plainAction(const clang::VarDecl &action,
                        const clang::ASTContext &ast, std::string &why) {
  const auto *function =
      llvm::dyn_cast<clang::FunctionDecl>(action.getDeclContext());
  if (function == nullptr || !action.hasLocalStorage() ||
      !function->hasBody() || action.getType()->isPointerType() ||
      action.getType()->isReferenceType())
    return false;
  const auto isAction = [&](const clang::Expr *e) {
    e = e->IgnoreParenImpCasts();
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      if (member->isArrow())
        return false;
      e = member->getBase()->IgnoreParenImpCasts();
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
    return named != nullptr && named->getDecl() == &action;
  };
  // What a list initializes a function pointer with.
  const auto listed = [&](const clang::Expr *value, const auto &self) -> bool {
    if (value == nullptr || llvm::isa<clang::ImplicitValueInitExpr>(value))
      return true;
    value = value->IgnoreImplicit()->IgnoreParens();
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(value))
      return llvm::all_of(list->inits(), [&](const clang::Expr *each) {
        return self(each, self);
      });
    if (value->getType()->isFunctionType() ||
        value->getType()->isFunctionPointerType())
      return plainHandler(value, ast, why);
    if (const auto *made = llvm::dyn_cast<clang::CXXConstructExpr>(value))
      return made->getNumArgs() == 0;
    return !value->getType()->isRecordType();
  };
  if (action.hasInit() && !listed(action.getInit(), listed))
    return false;
  // Each use of it: a member assigned or read, or its address (or a
  // member's) given to a library function.
  const auto walk = [&](const clang::Stmt *statement,
                        const auto &self) -> bool {
    if (statement == nullptr ||
        llvm::isa<clang::UnaryExprOrTypeTraitExpr>(statement))
      return true;
    if (const auto *assigned = llvm::dyn_cast<clang::BinaryOperator>(statement);
        assigned != nullptr && assigned->isAssignmentOp()) {
      const clang::Expr *target = assigned->getLHS()->IgnoreParenImpCasts();
      // (`*(&action.sa_mask) = 0`: Darwin's `sigemptyset`.)
      if (const auto *pointee = llvm::dyn_cast<clang::UnaryOperator>(target);
          pointee != nullptr && pointee->getOpcode() == clang::UO_Deref)
        if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
                pointee->getSubExpr()->IgnoreParenImpCasts());
            address != nullptr && address->getOpcode() == clang::UO_AddrOf)
          target = address->getSubExpr();
      if (!isAction(target))
        return self(assigned->getLHS(), self) && self(assigned->getRHS(), self);
      const clang::QualType type = assigned->getLHS()->getType();
      if (type->isRecordType() || (type->isFunctionPointerType() &&
                                   !plainHandler(assigned->getRHS(), ast, why)))
        return false;
      return self(assigned->getRHS(), self);
    }
    const auto *called = llvm::dyn_cast<clang::CallExpr>(statement);
    // (`memset(&action, …)` is made with one where it is fortified; it
    // evaluates nothing.)
    if (called != nullptr && asksObjectSize(*called))
      return true;
    if (const auto *call = called;
        call != nullptr && call->getDirectCallee() != nullptr &&
        libraryRowOf(*call->getDirectCallee(), call->getNumArgs()))
      return llvm::all_of(call->arguments(), [&](const clang::Expr *argument) {
        const auto *address =
            llvm::dyn_cast<clang::UnaryOperator>(argument->IgnoreParenCasts());
        return (address != nullptr &&
                address->getOpcode() == clang::UO_AddrOf &&
                isAction(address->getSubExpr())) ||
               self(argument, self);
      });
    if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(statement);
        cast != nullptr && cast->getCastKind() == clang::CK_LValueToRValue &&
        isAction(cast->getSubExpr()))
      return true;
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
        named != nullptr && named->getDecl() == &action)
      return false;
    return llvm::all_of(statement->children(), [&](const clang::Stmt *child) {
      return self(child, self);
    });
  };
  return walk(function->getBody(), walk);
}

std::optional<std::string> refusedHandler(const clang::CallExpr &call,
                                          clang::ASTContext &ast) {
  // (The target's signals are the host's: a unit is compiled for the system
  // the compiler runs on. A signal that is not a constant may be a fault's:
  // the instruction that faulted then runs again, and the program goes no
  // further.)
  bool fault = false;
  if (clang::Expr::EvalResult signal;
      call.getNumArgs() > 0 && !call.getArg(0)->isValueDependent() &&
      call.getArg(0)->EvaluateAsInt(signal, ast))
    switch (signal.Val.getInt().tryExtValue().value_or(0)) {
    case SIGFPE:
    case SIGILL:
    case SIGSEGV:
    case SIGBUS:
    case SIGABRT:
    case SIGTRAP:
      fault = true;
      break;
    default:
      break;
    }
  std::string why;
  const auto registers = [&](const clang::Expr *argument) {
    const clang::QualType type = argument->getType();
    const bool null = unmarked(argument)->isNullPointerConstant(
                          ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
                      clang::Expr::NPCK_NotNull;
    if (type->isFunctionPointerType())
      return !llvm::isa<clang::IntegerLiteral>(
                 unmarked(argument)->IgnoreParenCasts()) &&
             !null && (fault || !plainHandler(argument, ast, why));
    // The old action, written, registers nothing.
    if (!type->isPointerType() || null ||
        (!type->getPointeeType().isConstQualified() &&
         type->getPointeeType()->isRecordType()))
      return false;
    if (fault)
      return true;
    if (const auto *address =
            llvm::dyn_cast<clang::UnaryOperator>(unmarked(argument));
        address != nullptr && address->getOpcode() == clang::UO_AddrOf)
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
              address->getSubExpr()->IgnoreParens()))
        if (const auto *action =
                llvm::dyn_cast<clang::VarDecl>(named->getDecl()))
          return !plainAction(*action, ast, why);
    return true;
  };
  if (llvm::none_of(call.arguments(), registers))
    return std::nullopt;
  if (fault)
    return "this signal says that the program did something wrong, and the "
           "runtime already reports what; to handle it yourself, register the "
           "handler in a WEAVEC_GUARDED function";
  if (why.empty())
    why = "fill in a local 'struct sigaction' here and pass its address";
  return why +
         "; let the handler set a flag that the program reads, or write a "
         "byte to a pipe; or wait for the signal with 'sigwait' on a thread; "
         "or register the handler in a WEAVEC_GUARDED function";
}

} // namespace weavec::frontend
