//===- SafeUndefined.cpp - What a safe function may not assert ------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0051 §4. The rules of a safe function, in C and C++, that keep it from
// reaching what the language leaves undefined and no other rule is about:
//
//   assumed         an attribute, a builtin, a qualifier or a pragma that
//                   tells the optimizer what nothing checks ([[assume]],
//                   __builtin_assume and its kin, restrict, pure, const,
//                   malloc, alloc_size, alloc_align, assume_aligned,
//                   returns_nonnull, nonnull, `vectorize(assume_safety)`);
//                   its fix, certain, deletes it
//   pointer-bytes   bytes written into an object that holds a `bool`, or
//                   in C++ a pointer (a library call's written argument, a
//                   bit cast to it), but a whole object zeroed or copied
//                   from its own type
//   union-pointer   a `bool` member read from a union whose other members
//                   share its bytes
//   signal-handler  a call that registers code the system runs between any
//                   two instructions (the table's `handler` rows), if that
//                   does more than a handler may (SafeHandlers.cpp)
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"
#include "SafeTypes.h"
#include "weavec/Core/LibrarySpec.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/Expr.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/Diagnostic.h"
#include "clang/Basic/DiagnosticSema.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Lex/Lexer.h"

#include "llvm/ADT/StringRef.h"

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <set>
#include <string>

namespace weavec::frontend {

namespace {

namespace rule {
constexpr llvm::StringLiteral Assumed = "assumed";
constexpr llvm::StringLiteral PointerBytes = "pointer-bytes";
constexpr llvm::StringLiteral UnionPointer = "union-pointer";
constexpr llvm::StringLiteral SignalHandler = "signal-handler";
constexpr llvm::StringLiteral PointerCast = "pointer-cast";
} // namespace rule

} // namespace

bool holdsBool(clang::QualType type, unsigned depth) {
  if (type.isNull() || depth > 8)
    return false;
  type = type.getCanonicalType();
  if (type->isBooleanType())
    return true;
  if (const auto *array = llvm::dyn_cast<clang::ArrayType>(type.getTypePtr()))
    return holdsBool(array->getElementType(), depth + 1);
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr || record->getDefinition() == nullptr)
    return false;
  record = record->getDefinition();
  if (const auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(record))
    for (const clang::CXXBaseSpecifier &base : cxx->bases())
      if (holdsBool(base.getType(), depth + 1))
        return true;
  return llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
    return holdsBool(field->getType(), depth + 1);
  });
}

/// The member of `type` (a record) that is or holds the `bool`, for the
/// message.
static std::string boolMember(clang::QualType type,
                              const clang::ASTContext &ast) {
  type = type.getCanonicalType();
  if (const auto *array = llvm::dyn_cast<clang::ArrayType>(type.getTypePtr()))
    return boolMember(array->getElementType(), ast);
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr || record->getDefinition() == nullptr)
    return "";
  for (const clang::FieldDecl *field : record->getDefinition()->fields())
    if (holdsBool(field->getType()))
      return field->getName().str();
  return "";
}

/// Whether `type` is or holds a pointer (a member pointer, a function
/// pointer): bytes written into it would forge one. (Not in a
/// system header's union, whose pointers no safe function reads: RFC 0054,
/// amendment 38.)
static bool holdsPointer(clang::QualType type, unsigned depth = 0) {
  if (type.isNull() || depth > 8)
    return false;
  type = type.getCanonicalType();
  if (type->isAnyPointerType() || type->isMemberPointerType() ||
      type->isReferenceType())
    return true;
  if (const auto *array = llvm::dyn_cast<clang::ArrayType>(type.getTypePtr()))
    return holdsPointer(array->getElementType(), depth + 1);
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr || record->getDefinition() == nullptr)
    return false;
  record = record->getDefinition();
  if (systemUnion(*record))
    return false;
  if (const auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(record)) {
    if (cxx->isDynamicClass())
      return true;
    for (const clang::CXXBaseSpecifier &base : cxx->bases())
      if (holdsPointer(base.getType(), depth + 1))
        return true;
  }
  return llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
    return holdsPointer(field->getType(), depth + 1);
  });
}

/// The member of `type` (a record) that is or holds the pointer, for the
/// message.
static std::string pointerMember(clang::QualType type) {
  type = type.getCanonicalType();
  if (const auto *array = llvm::dyn_cast<clang::ArrayType>(type.getTypePtr()))
    return pointerMember(array->getElementType());
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr || record->getDefinition() == nullptr)
    return "";
  for (const clang::FieldDecl *field : record->getDefinition()->fields())
    if (holdsPointer(field->getType()))
      return field->getName().str();
  return "";
}

/// The type of what a library call's pointer argument points to, before
/// it converts to the parameter's type: through the implicit conversions,
/// to an array's element (an array passed by name decays to a pointer to
/// it), and through an explicit cast to `void *`, which writes no bytes
/// itself (`static_cast<void *>(&r)`); null when it is no pointer.
static clang::QualType writtenPointee(const clang::Expr *argument) {
  const clang::Expr *at = argument->IgnoreParens();
  for (;;) {
    if (const auto *implicit = llvm::dyn_cast<clang::ImplicitCastExpr>(at)) {
      at = implicit->getSubExpr()->IgnoreParens();
      continue;
    }
    if (const auto *cast = llvm::dyn_cast<clang::ExplicitCastExpr>(at);
        cast != nullptr && cast->getType()->isVoidPointerType()) {
      const clang::QualType from = cast->getSubExpr()->getType();
      if (from->isPointerType() || from->isArrayType()) {
        at = cast->getSubExpr()->IgnoreParens();
        continue;
      }
    }
    break;
  }
  const clang::QualType type = at->getType();
  if (const clang::ArrayType *array = type->getAsArrayTypeUnsafe())
    return array->getElementType();
  if (type->isPointerType())
    return type->getPointeeType();
  return {};
}

namespace {

class Undefined final : public clang::RecursiveASTVisitor<Undefined> {
public:
  using Report = std::function<void(clang::SourceLocation, llvm::StringRef,
                                    llvm::StringRef, llvm::StringRef)>;

  Undefined(clang::ASTContext &ast, const Report &report, FixPlanner *fixes)
      : ast(ast), sources(ast.getSourceManager()), report(report),
        fixes(fixes) {}

  /// The function's own declarations: its attributes, and its parameters'
  /// and its locals' `restrict`.
  void declaration(const clang::FunctionDecl &function) {
    attributes(function, true);
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      attributes(*parameter, true);
      restricted(*parameter);
      // C's `a[static n]`: the argument is said to have n elements, which
      // Clang passes on as `dereferenceable`.
      if (const auto *array = llvm::dyn_cast<clang::ArrayType>(
              parameter->getOriginalType().getCanonicalType().getTypePtr());
          array != nullptr &&
          array->getSizeModifier() == clang::ArraySizeModifier::Static)
        report(parameter->getLocation(), rule::Assumed,
               "'static' in an array parameter tells the optimizer what "
               "nothing checks",
               "delete it, and give the parameter its bound: '" +
                   std::string("T *WEAVEC_COUNTED_BY(n) ") +
                   parameter->getName().str() + "'");
    }
  }

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitAttributedStmt(clang::AttributedStmt *statement) {
    for (const clang::Attr *attribute : statement->getAttrs()) {
      if (llvm::isa<clang::CXXAssumeAttr>(attribute)) {
        const bool alone = statement->getAttrs().size() == 1 &&
                           llvm::isa<clang::NullStmt>(statement->getSubStmt());
        remove(attribute->getLocation(),
               enclosing(
                   clang::CharSourceRange::getTokenRange(attribute->getRange()),
                   alone),
               "", "assume");
      } else if (const auto *hint =
                     llvm::dyn_cast<clang::LoopHintAttr>(attribute);
                 hint != nullptr &&
                 hint->getState() == clang::LoopHintAttr::AssumeSafety) {
        assumeSafety(*hint);
      }
    }
    return true;
  }

  bool VisitCallExpr(clang::CallExpr *call) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (callee == nullptr)
      return true;
    if (callee->hasAttr<clang::FormatAttr>())
      silenced(call->getExprLoc(), "-Wformat",
               {clang::diag::warn_format_conversion_argument_type_mismatch,
                clang::diag::warn_format_nonliteral,
                clang::diag::warn_format_nonliteral_noargs});
    switch (callee->getBuiltinID()) {
    case clang::Builtin::BI__builtin_assume:
    case clang::Builtin::BI__builtin_assume_separate_storage:
      remove(call->getExprLoc(),
             clang::CharSourceRange::getTokenRange(call->getSourceRange()), "",
             callee->getName());
      return true;
    case clang::Builtin::BI__builtin_assume_aligned:
      // The pointer, without what it asserts of it.
      remove(call->getExprLoc(),
             clang::CharSourceRange::getTokenRange(call->getSourceRange()),
             text(call->getArg(0)->getSourceRange()), callee->getName());
      return true;
    default:
      break;
    }
    if (!sources.isInSystemHeader(callee->getLocation()))
      attributes(*callee, false);
    library(*call, *callee);
    bitCast(*call, *callee);
    return true;
  }

  /// A member pointer converted to a base class's: applied to a base
  /// object that is not the derived one, it names a member that is not
  /// there.
  bool VisitExplicitCastExpr(clang::ExplicitCastExpr *cast) {
    if (cast->getCastKind() == clang::CK_DerivedToBaseMemberPointer)
      report(cast->getExprLoc(), rule::PointerCast,
             "a member pointer is converted to a base class's without a "
             "check",
             "keep the member pointer of the class that has the member, or "
             "a 'std::function' that reads it");
    return true;
  }

  /// RFC 0051 (C++'s core list, a delete through a base): an owner of a
  /// base made from an owner of a derived object, when the base's
  /// destructor is not virtual, destroys the object as the base.
  bool VisitCXXConstructExpr(clang::CXXConstructExpr *construct) {
    if (construct->getNumArgs() >= 1)
      ownerToBase(construct->getType(), construct->getArg(0)->getType(),
                  construct->getExprLoc());
    return true;
  }
  bool VisitCXXOperatorCallExpr(clang::CXXOperatorCallExpr *call) {
    if (call->getOperator() == clang::OO_Equal && call->getNumArgs() == 2)
      ownerToBase(call->getArg(0)->getType(), call->getArg(1)->getType(),
                  call->getOperatorLoc());
    return true;
  }

  bool VisitBuiltinBitCastExpr(clang::BuiltinBitCastExpr *cast) {
    if ((holdsBool(cast->getType()) || forges(cast->getType())) &&
        !clang::ASTContext::hasSameUnqualifiedType(
            cast->getType(), cast->getSubExpr()->getType()))
      writtenBytes(cast->getExprLoc(), cast->getType());
    return true;
  }

  bool VisitVarDecl(clang::VarDecl *variable) {
    if (!llvm::isa<clang::ParmVarDecl>(variable))
      restricted(*variable);
    return true;
  }

  bool VisitMemberExpr(clang::MemberExpr *member) {
    const auto *field =
        llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    // RFC 0054 §3: a tagged union's `bool` is read under its tag, which no
    // member of another type shares with it.
    if (field == nullptr || !field->getParent()->isUnion() ||
        !holdsBool(field->getType()) || assigned.contains(member) ||
        taggedMember(*member))
      return true;
    for (const clang::FieldDecl *other : field->getParent()->fields())
      if (other != field && !clang::ASTContext::hasSameUnqualifiedType(
                                other->getType(), field->getType())) {
        report(member->getMemberLoc(), rule::UnionPointer,
               "'" + field->getName().str() +
                   "' is a 'bool' that shares its "
                   "bytes with '" +
                   other->getName().str() + "'",
               ast.getLangOpts().CPlusPlus
                   ? "a 'bool' is 0 or 1: 'std::variant' keeps which "
                     "alternative is live; or give the member the type "
                     "'std::uint8_t'"
                   : "a 'bool' is 0 or 1: keep a tag beside the union, or "
                     "give the member the type 'uint8_t'");
        break;
      }
    return true;
  }

  /// A union member being assigned is written, not read.
  bool VisitBinaryOperator(clang::BinaryOperator *op) {
    if (op->isAssignmentOp())
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(
              op->getLHS()->IgnoreParenImpCasts()))
        assigned.insert(member);
    if (op->isAssignmentOp())
      unsequenced(op->getExprLoc());
    return true;
  }
  bool VisitUnaryOperator(clang::UnaryOperator *op) {
    if (op->isIncrementDecrementOp())
      unsequenced(op->getExprLoc());
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  clang::ASTContext &ast;
  const clang::SourceManager &sources;
  const Report &report;
  FixPlanner *fixes;
  std::set<const clang::Decl *> attributed;
  std::set<std::string> said;

  void unsequenced(clang::SourceLocation at) {
    silenced(at, "-Wunsequenced",
             {clang::diag::warn_unsequenced_mod_mod,
              clang::diag::warn_unsequenced_mod_use});
  }

  /// Amendment 25: a pragma keeps one of `diagnostics`, which are errors of a
  /// safe unit, from being one at `at`. Once for each `flag`.
  void silenced(clang::SourceLocation at, const char *flag,
                std::initializer_list<unsigned> diagnostics) {
    const clang::DiagnosticsEngine &engine = ast.getDiagnostics();
    const clang::SourceLocation start =
        sources.getLocForStartOfFile(sources.getMainFileID());
    if (at.isInvalid() || sources.isInSystemMacro(at) ||
        llvm::none_of(diagnostics,
                      [&](unsigned each) {
                        // (Not in a unit that is not compiled as safe.)
                        return engine.getDiagnosticLevel(each, start) >=
                                   clang::DiagnosticsEngine::Error &&
                               engine.getDiagnosticLevel(each, at) <
                                   clang::DiagnosticsEngine::Error;
                      }) ||
        !said.insert(flag).second)
      return;
    report(at, rule::Assumed,
           std::string("a pragma silences '") + flag +
               "' here, whose errors are rules of a safe function",
           "delete the pragma, or put what needs it in a WEAVEC_GUARDED "
           "function");
  }
  llvm::DenseSet<const clang::MemberExpr *> assigned;

  /// The file's text of `range`.
  std::string text(clang::SourceRange range) const {
    return sourceText(clang::CharSourceRange::getTokenRange(range), sources,
                      ast.getLangOpts())
        .str();
  }

  /// An attribute's range widened to its brackets, `[[a]]` or
  /// `__attribute__((a))`, and the space after them, when it is the only
  /// one inside; with `statement`, to the `;` of the empty statement it
  /// stands on.
  clang::CharSourceRange enclosing(clang::CharSourceRange range,
                                   bool statement) const {
    if (range.isInvalid() || range.getBegin().isMacroID() ||
        range.getEnd().isMacroID())
      return range;
    const clang::FileID file = sources.getFileID(range.getBegin());
    bool invalid = false;
    const llvm::StringRef buffer = sources.getBufferData(file, &invalid);
    if (invalid)
      return range;
    const unsigned begin = sources.getFileOffset(range.getBegin());
    const clang::SourceLocation last = clang::Lexer::getLocForEndOfToken(
        range.getEnd(), 0, sources, ast.getLangOpts());
    if (last.isInvalid())
      return range;
    const unsigned end = sources.getFileOffset(last);
    const llvm::StringRef before = buffer.substr(0, begin).rtrim(" \t");
    const llvm::StringRef after = buffer.substr(end).ltrim(" \t");
    std::size_t from = 0;
    std::size_t to = 0;
    if (before.ends_with("[[") && after.starts_with("]]")) {
      from = before.size() - 2;
      to = buffer.size() - after.size() + 2;
    } else if (before.ends_with("__attribute__((") && after.starts_with("))")) {
      from = before.size() - std::strlen("__attribute__((");
      to = buffer.size() - after.size() + 2;
    } else {
      return range;
    }
    llvm::StringRef rest = buffer.substr(to);
    if (statement) {
      rest = rest.ltrim(" \t");
      if (!rest.starts_with(";"))
        return range;
      to = buffer.size() - rest.size() + 1;
    } else if (rest.starts_with(" ")) {
      ++to;
    }
    return clang::CharSourceRange::getCharRange(
        sources.getComposedLoc(file, static_cast<unsigned>(from)),
        sources.getComposedLoc(file, static_cast<unsigned>(to)));
  }

  /// `assumed`, at `at`, with the certain fix that replaces `range` by
  /// `replacement`.
  void remove(clang::SourceLocation at, clang::CharSourceRange range,
              const std::string &replacement, llvm::StringRef what) {
    if (fixes != nullptr) {
      Want wanted;
      wanted.kind = Want::Kind::Remove;
      wanted.removal = range;
      wanted.replacement = replacement;
      fixes->want(at, std::move(wanted));
    }
    report(at, rule::Assumed,
           "'" + what.str() + "' tells the optimizer what nothing checks",
           what == "assume" ? "delete it; 'if (!(e)) " +
                                  std::string(ast.getLangOpts().CPlusPlus
                                                  ? "std::unreachable()"
                                                  : "__builtin_unreachable()") +
                                  ";' states the same, and is checked"
                            : "delete it: nothing checks what it says");
  }

  /// An asserting attribute of `declaration`, once each: of the safe
  /// function's own (`own`), or of a function it calls. An allocation
  /// attribute of a function that is not safe (a project's allocator) says
  /// what it returns, which Safe C types the allocation by, and the runtime
  /// tracks the block whatever the attribute says: it is that code's
  /// promise, as the rest of its code is.
  void attributes(const clang::Decl &declaration, bool own) {
    if (!attributed.insert(&declaration).second)
      return;
    for (const clang::Attr *attribute : declaration.attrs()) {
      if (attribute->isImplicit() || attribute->isInherited() ||
          attribute->getLocation().isInvalid() ||
          sources.isInSystemHeader(attribute->getLocation()))
        continue;
      if (!own && llvm::isa<clang::RestrictAttr, clang::AllocSizeAttr,
                            clang::AllocAlignAttr>(attribute))
        continue;
      if (!llvm::isa<clang::PureAttr, clang::ConstAttr, clang::RestrictAttr,
                     clang::AllocSizeAttr, clang::AllocAlignAttr,
                     clang::AssumeAlignedAttr, clang::ReturnsNonNullAttr,
                     clang::NonNullAttr>(attribute))
        continue;
      const std::string name = attribute->getSpelling();
      remove(attribute->getLocation(),
             enclosing(
                 clang::CharSourceRange::getTokenRange(attribute->getRange()),
                 false),
             "", name);
    }
  }

  /// `restrict` on a declaration's type, at the qualifier's token.
  void restricted(const clang::DeclaratorDecl &declaration) {
    if (!declaration.getType().isRestrictQualified() ||
        sources.isInSystemHeader(declaration.getLocation()))
      return;
    // The qualifier's token, between the declaration's start and its name.
    const clang::SourceLocation begin =
        sources.getExpansionLoc(declaration.getBeginLoc());
    const clang::SourceLocation end =
        sources.getExpansionLoc(declaration.getLocation());
    clang::SourceLocation at = begin;
    clang::Token token{};
    for (unsigned guard = 0; guard < 64 && at.isValid() &&
                             sources.isBeforeInTranslationUnit(at, end);
         ++guard) {
      if (clang::Lexer::getRawToken(at, token, sources, ast.getLangOpts(),
                                    /*IgnoreWhiteSpace=*/true))
        break;
      const std::string spelling = text(token.getLocation());
      if (spelling == "restrict" || spelling == "__restrict" ||
          spelling == "__restrict__") {
        remove(token.getLocation(),
               clang::CharSourceRange::getTokenRange(token.getLocation()), "",
               spelling);
        return;
      }
      at = token.getEndLoc();
    }
    // A qualifier a typedef or a macro spells: no edit the fixer can make.
    report(declaration.getLocation(), rule::Assumed,
           "'restrict' tells the optimizer what nothing checks",
           "delete it: nothing checks what it says");
  }

  /// `vectorize(assume_safety)`, `interleave(assume_safety)`: `enable`
  /// states the same and asserts nothing.
  void assumeSafety(const clang::LoopHintAttr &hint) {
    const clang::SourceLocation from =
        sources.getExpansionLoc(hint.getRange().getBegin());
    bool invalid = false;
    const llvm::StringRef buffer =
        sources.getBufferData(sources.getFileID(from), &invalid);
    if (invalid)
      return;
    const unsigned offset = sources.getFileOffset(from);
    const std::size_t line = buffer.find('\n', offset);
    const std::size_t found =
        buffer.substr(0, line).find("assume_safety", offset);
    if (found == llvm::StringRef::npos) {
      report(from, rule::Assumed,
             "'assume_safety' tells the optimizer what nothing checks",
             "write 'enable', which asserts nothing");
      return;
    }
    const clang::SourceLocation at = sources.getComposedLoc(
        sources.getFileID(from), static_cast<unsigned>(found));
    remove(at,
           clang::CharSourceRange::getCharRange(
               at, at.getLocWithOffset(sizeof("assume_safety") - 1)),
           "enable", "assume_safety");
  }

  void boolBytes(clang::SourceLocation at, clang::QualType type) {
    const std::string member = boolMember(type, ast);
    const std::string name = shownType(type, ast);
    report(at, rule::PointerBytes,
           type->isBooleanType()
               ? "bytes are written into a 'bool'"
               : "bytes are written into a '" + name +
                     "', which holds a 'bool'" +
                     (member.empty() ? std::string() : " ('" + member + "')"),
           ast.getLangOpts().CPlusPlus
               ? "a 'bool' is 0 or 1: give the member the type "
                 "'std::uint8_t', or read the bytes and assign each member"
               : "a 'bool' is 0 or 1: give the member the type 'uint8_t', "
                 "or read the bytes and assign each member");
  }

  /// In C++, a pointer is made only from what it points to: bytes written
  /// into an object that holds one would forge it. (C's rule is at the
  /// conversion to `void *`, SafeCheck.cpp.)
  [[nodiscard]] bool forges(clang::QualType type) const {
    return ast.getLangOpts().CPlusPlus && holdsPointer(type);
  }

  void pointerBytes(clang::SourceLocation at, clang::QualType type) {
    // A library class's member is its own business.
    const clang::RecordDecl *record = type->getAsRecordDecl();
    const std::string member =
        record != nullptr && sources.isInSystemHeader(record->getLocation())
            ? std::string()
            : pointerMember(type);
    const std::string name = shownType(type, ast);
    report(at, rule::PointerBytes,
           type->isAnyPointerType() || type->isMemberPointerType()
               ? "bytes are written into a pointer, which they would forge"
               : "bytes are written into a '" + name +
                     "', which holds a pointer" +
                     (member.empty() ? std::string() : " ('" + member + "')") +
                     " they would forge",
           "copy the object from one of its own type, or zero it whole; "
           "make a pointer from what it points to");
  }

  /// Bytes written into `type`: the rule for what it holds.
  void writtenBytes(clang::SourceLocation at, clang::QualType type) {
    if (holdsBool(type))
      boolBytes(at, type);
    else
      pointerBytes(at, type);
  }

  /// A library call that writes bytes into an object holding a `bool` or
  /// (in C++) a pointer, and one that registers a signal handler.
  void library(const clang::CallExpr &call, const clang::FunctionDecl &callee) {
    if (callee.getIdentifier() == nullptr)
      return;
    const auto match = libraryRowOf(callee, call.getNumArgs());
    if (!match.has_value())
      return;
    if (match->entry->handler)
      if (const std::optional<std::string> refused =
              refusedHandler(call, ast)) {
        report(call.getExprLoc(), rule::SignalHandler,
               "'" + callee.getName().str() +
                   "' registers a handler that runs between any two "
                   "instructions of the program",
               *refused);
        return;
      }
    if (match->entry->handler)
      return;
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      const int row = match->rowArgument(i);
      if (row < 0 ||
          static_cast<std::size_t>(row) >= match->entry->params.size())
        continue;
      const core::LibraryParam &parameter =
          match->entry->params[static_cast<std::size_t>(row)];
      if (parameter.type != core::LibraryParam::Type::Pointer ||
          parameter.effect != core::LibraryParam::Effect::Borrow ||
          (parameter.access != core::LibraryParam::Access::Write &&
           parameter.access != core::LibraryParam::Access::ReadWrite))
        continue;
      const clang::QualType pointee = writtenPointee(call.getArg(i));
      if (pointee.isNull() ||
          (!holdsBool(pointee) && (!forges(pointee) || !counted(parameter))) ||
          harmless(call, i, static_cast<unsigned>(row), pointee, *match))
        continue;
      writtenBytes(call.getArg(i)->getExprLoc(), pointee);
      return;
    }
  }

  /// Whether the call writes as many bytes behind the parameter as its
  /// caller says (`memcpy`'s, `read`'s, `fread`'s count): bytes, which may
  /// forge a pointer. One the library writes as its own object (`strtod`'s
  /// end, `localtime_r`'s `tm`, a `FILE`) has a constant size or none.
  [[nodiscard]] static bool counted(const core::LibraryParam &parameter) {
    return parameter.bytes.has_value() &&
           parameter.bytes->kind != core::LibTerm::Kind::Constant;
  }

  /// Whether the bytes the call writes behind call argument `index` (row
  /// argument `row`) forge nothing: none (a count of zero), the object's
  /// own reordered (`permutes`), a fill with zero (`fills`), or a copy
  /// whose source has the destination's type.
  bool harmless(const clang::CallExpr &call, unsigned index, unsigned row,
                clang::QualType type, const core::LibraryMatch &match) const {
    const core::LibraryEntry &entry = *match.entry;
    const auto integer = [&](unsigned argument) -> std::optional<std::int64_t> {
      const int at = match.callArgument(argument);
      if (at < 0 || static_cast<unsigned>(at) >= call.getNumArgs())
        return std::nullopt;
      const clang::Expr *value = call.getArg(static_cast<unsigned>(at));
      clang::Expr::EvalResult result;
      if (value->isValueDependent() || !value->EvaluateAsInt(result, ast))
        return std::nullopt;
      return result.Val.getInt().tryExtValue();
    };
    const core::LibTerm::Values values{.argument = integer, .stringLength = {}};
    const core::LibraryParam &written = entry.params[row];
    if (written.bytes && written.bytes->evaluate(values) == 0)
      return true;
    if (firstWritten(entry) == row &&
        (permutesWhole(call, match, type, ast) ||
         (entry.fills && entry.fills->evaluate(values) == 0)))
      return true;
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      if (i == index)
        continue;
      const int other = match.rowArgument(i);
      if (other < 0 || static_cast<std::size_t>(other) >= entry.params.size())
        continue;
      const core::LibraryParam &parameter =
          entry.params[static_cast<std::size_t>(other)];
      if (parameter.type != core::LibraryParam::Type::Pointer ||
          parameter.access != core::LibraryParam::Access::Read)
        continue;
      const clang::QualType source = writtenPointee(call.getArg(i));
      if (!source.isNull() &&
          clang::ASTContext::hasSameUnqualifiedType(source, type))
        return true;
    }
    return false;
  }

  /// The row argument a call of `entry` writes first, which `fills` and
  /// `permutes` are of.
  [[nodiscard]] static std::optional<unsigned>
  firstWritten(const core::LibraryEntry &entry) {
    for (unsigned index = 0; index < entry.params.size(); ++index)
      if (entry.params[index].type == core::LibraryParam::Type::Pointer &&
          (entry.params[index].access == core::LibraryParam::Access::Write ||
           entry.params[index].access == core::LibraryParam::Access::ReadWrite))
        return index;
    return std::nullopt;
  }

  /// `to` and `from` are specializations of one class template that owns
  /// (it has a destructor and the table does not call it shared), of a
  /// base and of a class derived from it, and the base's destructor is
  /// not virtual.
  void ownerToBase(clang::QualType to, clang::QualType from,
                   clang::SourceLocation at) {
    const auto *target =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            to.getNonReferenceType()->getAsCXXRecordDecl());
    const auto *source =
        llvm::dyn_cast_or_null<clang::ClassTemplateSpecializationDecl>(
            from.getNonReferenceType()->getAsCXXRecordDecl());
    if (target == nullptr || source == nullptr || target == source ||
        target->getSpecializedTemplate() != source->getSpecializedTemplate() ||
        target->getTemplateArgs().size() == 0 ||
        source->getTemplateArgs().size() == 0 ||
        target->getTemplateArgs()[0].getKind() !=
            clang::TemplateArgument::Type ||
        source->getTemplateArgs()[0].getKind() !=
            clang::TemplateArgument::Type ||
        !target->hasNonTrivialDestructor() ||
        core::LibrarySpec::shipped().classIs(
            target->getSpecializedTemplate()->getQualifiedNameAsString(),
            "shared"))
      return;
    const clang::CXXRecordDecl *base =
        target->getTemplateArgs()[0].getAsType()->getAsCXXRecordDecl();
    const clang::CXXRecordDecl *derived =
        source->getTemplateArgs()[0].getAsType()->getAsCXXRecordDecl();
    if (base == nullptr || derived == nullptr || !base->hasDefinition() ||
        !derived->hasDefinition() || !derived->isDerivedFrom(base))
      return;
    const clang::CXXDestructorDecl *destructor = base->getDestructor();
    if (destructor != nullptr && destructor->isVirtual())
      return;
    report(at, rule::PointerCast,
           "'" + base->getName().str() + "' owns a '" +
               derived->getName().str() +
               "', and its destructor is not virtual: the object would be "
               "destroyed as a '" +
               base->getName().str() + "'",
           "give '" + base->getName().str() +
               "' a virtual destructor, or keep the owner's type '" +
               derived->getName().str() + "'");
  }

  /// `std::bit_cast`: a library function whose body is one bit cast.
  void bitCast(const clang::CallExpr &call, const clang::FunctionDecl &callee) {
    if (!sources.isInSystemHeader(callee.getLocation()) ||
        (!holdsBool(call.getType()) && !forges(call.getType())))
      return;
    const clang::FunctionDecl *definition = callee.getDefinition();
    const auto *body = llvm::dyn_cast_or_null<clang::CompoundStmt>(
        definition == nullptr ? nullptr : definition->getBody());
    if (body == nullptr || body->size() != 1)
      return;
    const auto *returned =
        llvm::dyn_cast<clang::ReturnStmt>(body->body_front());
    if (returned == nullptr || returned->getRetValue() == nullptr ||
        !llvm::isa<clang::BuiltinBitCastExpr>(
            returned->getRetValue()->IgnoreImplicit()))
      return;
    if (call.getNumArgs() == 1 &&
        clang::ASTContext::hasSameUnqualifiedType(call.getArg(0)->getType(),
                                                  call.getType()))
      return;
    writtenBytes(call.getExprLoc(), call.getType());
  }
};

} // namespace

unsigned countHandlers(const clang::FunctionDecl &function) {
  struct Handlers final : clang::RecursiveASTVisitor<Handlers> {
    unsigned count = 0;
    // NOLINTNEXTLINE(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
    bool VisitCallExpr(clang::CallExpr *call) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      if (callee != nullptr && callee->getIdentifier() != nullptr)
        if (const auto match = libraryRowOf(*callee, call->getNumArgs());
            match.has_value() && match->entry->handler)
          ++count;
      return true;
    }
  } handlers;
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
  handlers.TraverseStmt(const_cast<clang::Stmt *>(function.getBody()));
  return handlers.count;
}

void checkUndefined(
    clang::ASTContext &ast, const clang::FunctionDecl &function,
    const std::function<void(clang::SourceLocation, llvm::StringRef,
                             llvm::StringRef, llvm::StringRef)> &report,
    FixPlanner *fixes) {
  Undefined rules(ast, report, fixes);
  rules.declaration(function);
  // The visitor takes what it walks as changeable; it changes nothing.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
  rules.TraverseStmt(const_cast<clang::Stmt *>(function.getBody()));
}

} // namespace weavec::frontend
