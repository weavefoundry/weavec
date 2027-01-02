//===- SafeInherit.cpp - Annotations a definition leaves out --------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0042 amendment 32: `void take(char *WEAVEC_OWNED p);` in the header and
// `void take(char *p) { free(p); }` in the file. A pointer that a later
// declaration says nothing of is what the first one says it is: the type, with
// its annotations, becomes that of the parameter (or of the result), and of
// what the body reads it by. A count is written with the names of the first
// declaration's parameters, and is given the later one's.
//
//===----------------------------------------------------------------------===//

#include "CodeVisitor.h"
#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/Expr.h"
#include "clang/AST/RecursiveASTVisitor.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"

#include <optional>
#include <string>

namespace weavec::frontend {

/// Whether a pointer in `type`, to any depth, says something: also one that a
/// function is given or returns to which `type` leads.
// NOLINTNEXTLINE(misc-no-recursion): over a type
static bool saysAny(clang::QualType type, const clang::ASTContext &ast) {
  for (unsigned depth = 0; depth < 8; ++depth) {
    if (!annotationsOf(type, ast).empty())
      return true;
    if (const auto *called = type->getAs<clang::FunctionProtoType>())
      return saysAny(called->getReturnType(), ast) ||
             llvm::any_of(called->param_types(), [&](clang::QualType given) {
               return saysAny(given, ast);
             });
    if (!type->isPointerType() && !type->isReferenceType())
      return false;
    type = type->getPointeeType();
  }
  return false;
}

std::optional<std::string> renamed(llvm::StringRef text,
                                   const llvm::StringMap<std::string> &names) {
  std::string out;
  while (!text.empty()) {
    const std::size_t length =
        text.take_while([](char c) { return llvm::isAlnum(c) || c == '_'; })
            .size();
    if (length == 0) {
      out += text.front();
      text = text.drop_front();
      continue;
    }
    const llvm::StringRef word = text.take_front(length);
    text = text.drop_front(length);
    // (`m->n` is a member.)
    const auto found = names.find(word);
    if (found == names.end() || llvm::StringRef(out).ends_with(".") ||
        llvm::StringRef(out).ends_with("->")) {
      out += word;
      continue;
    }
    if (found->second.empty())
      return std::nullopt;
    out += found->second;
  }
  return out;
}

/// `type` with its annotations in the names that `names` gives. Null if that
/// cannot be done.
static clang::QualType inNames(clang::QualType type,
                               const llvm::StringMap<std::string> &names,
                               clang::ASTContext &ast) {
  if (const auto *attributed =
          llvm::dyn_cast<clang::AttributedType>(type.getTypePtr())) {
    const clang::QualType within =
        inNames(attributed->getModifiedType(), names, ast);
    const auto *annotate =
        llvm::dyn_cast_or_null<clang::AnnotateTypeAttr>(attributed->getAttr());
    if (within.isNull() || annotate == nullptr)
      return within.isNull() ? within : type;
    const clang::StringLiteral *text =
        annotate->args_size() == 0
            ? nullptr
            : llvm::dyn_cast<clang::StringLiteral>(
                  (*annotate->args_begin())->IgnoreParenCasts());
    const std::optional<std::string> now =
        text == nullptr ? std::string() : renamed(text->getString(), names);
    if (!now)
      return {};
    const clang::AnnotateTypeAttr *made = nullptr;
    if (text != nullptr) {
      const clang::QualType array = ast.getStringLiteralArrayType(
          ast.CharTy, static_cast<unsigned>(now->size()));
      clang::Expr *argument = clang::StringLiteral::Create(
          ast, *now, clang::StringLiteralKind::Ordinary, false, array,
          text->getBeginLoc());
      made = clang::AnnotateTypeAttr::Create(
          ast, annotate->getAnnotation(), &argument, 1, annotate->getRange());
    } else {
      made = clang::AnnotateTypeAttr::Create(ast, annotate->getAnnotation(),
                                             nullptr, 0, annotate->getRange());
    }
    return ast.getQualifiedType(
        ast.getAttributedType(clang::attr::AnnotateType, within, within, made),
        type.getLocalQualifiers());
  }
  if (const auto *macro =
          llvm::dyn_cast<clang::MacroQualifiedType>(type.getTypePtr()))
    return inNames(macro->getUnderlyingType(), names, ast);
  if (const auto *paren = llvm::dyn_cast<clang::ParenType>(type.getTypePtr()))
    return inNames(paren->getInnerType(), names, ast);
  if (const auto *pointer =
          llvm::dyn_cast<clang::PointerType>(type.getTypePtr())) {
    const clang::QualType to = inNames(pointer->getPointeeType(), names, ast);
    return to.isNull() ? to
                       : ast.getQualifiedType(ast.getPointerType(to),
                                              type.getLocalQualifiers());
  }
  return type;
}

namespace {
/// Gives what reads a parameter the type it now has.
struct Reads : CodeVisitor<Reads> {
  llvm::DenseSet<const clang::ParmVarDecl *> changed;

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  [[nodiscard]] static bool shouldTraversePostOrder() { return true; }
  bool VisitDeclRefExpr(clang::DeclRefExpr *read) {
    if (const auto *parameter =
            llvm::dyn_cast<clang::ParmVarDecl>(read->getDecl());
        changed.contains(parameter)) {
      const clang::Qualifiers quals = read->getType().getLocalQualifiers();
      read->setType(clang::QualType(
          parameter->getType().getNonReferenceType().getTypePtr(),
          quals.getFastQualifiers()));
    }
    return true;
  }
  bool VisitParenExpr(clang::ParenExpr *paren) {
    if (reads(paren->getSubExpr()))
      paren->setType(paren->getSubExpr()->getType());
    return true;
  }
  bool VisitImplicitCastExpr(clang::ImplicitCastExpr *cast) {
    if (cast->getCastKind() == clang::CK_LValueToRValue &&
        reads(cast->getSubExpr()))
      cast->setType(cast->getSubExpr()->getType().getUnqualifiedType());
    return true;
  }
  bool VisitUnaryOperator(clang::UnaryOperator *through) {
    // (`(*release)(item)`)
    if (const auto *read = llvm::dyn_cast<clang::ImplicitCastExpr>(
            through->getSubExpr()->IgnoreParens());
        through->getOpcode() == clang::UO_Deref && read != nullptr &&
        read->getCastKind() == clang::CK_LValueToRValue &&
        reads(read->getSubExpr()))
      through->setType(read->getType()->getPointeeType());
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)

  [[nodiscard]] bool reads(const clang::Expr *expression) const {
    const auto *read =
        llvm::dyn_cast<clang::DeclRefExpr>(expression->IgnoreParens());
    return read != nullptr &&
           changed.contains(
               llvm::dyn_cast<clang::ParmVarDecl>(read->getDecl()));
  }
};
} // namespace

void inheritAnnotations(clang::FunctionDecl &function) {
  clang::ASTContext &ast = function.getASTContext();
  Reads reads;
  for (const clang::FunctionDecl *earlier = function.getPreviousDecl();
       earlier != nullptr; earlier = earlier->getPreviousDecl()) {
    if (earlier->getNumParams() != function.getNumParams())
      continue;
    llvm::StringMap<std::string> names;
    for (unsigned i = 0; i < function.getNumParams(); ++i)
      if (const llvm::StringRef name = earlier->getParamDecl(i)->getName();
          !name.empty())
        names[name] = function.getParamDecl(i)->getName().str();
    // What `mine` is with what `theirs` says, if `mine` says nothing.
    const auto inherited = [&](clang::QualType mine,
                               clang::QualType theirs) -> clang::QualType {
      if (saysAny(mine, ast) || !saysAny(theirs, ast) ||
          !clang::ASTContext::hasSameUnqualifiedType(mine, theirs))
        return {};
      const clang::QualType named = inNames(theirs, names, ast);
      return named.isNull() ? named
                            : ast.getQualifiedType(named.getUnqualifiedType(),
                                                   mine.getLocalQualifiers());
    };
    for (unsigned i = 0; i < function.getNumParams(); ++i) {
      clang::ParmVarDecl *parameter = function.getParamDecl(i);
      if (const clang::QualType type = inherited(
              parameter->getType(), earlier->getParamDecl(i)->getType());
          !type.isNull()) {
        parameter->setType(type);
        reads.changed.insert(parameter);
      }
      // (`WEAVEC_LIFETIMEBOUND` is said after the name.)
      if (earlier->getParamDecl(i)->hasAttr<clang::LifetimeBoundAttr>() &&
          !parameter->hasAttr<clang::LifetimeBoundAttr>())
        parameter->addAttr(clang::LifetimeBoundAttr::CreateImplicit(ast));
    }
    const auto *prototype =
        function.getType()->getAs<clang::FunctionProtoType>();
    if (const clang::QualType result =
            inherited(function.getReturnType(), earlier->getReturnType());
        !result.isNull() && prototype != nullptr)
      function.setType(ast.getFunctionType(result, prototype->getParamTypes(),
                                           prototype->getExtProtoInfo()));
  }
  if (!reads.changed.empty() && function.doesThisDeclarationHaveABody())
    reads.TraverseStmt(function.getBody());
}

} // namespace weavec::frontend
