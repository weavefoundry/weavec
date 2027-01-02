//===- SafeBuiltins.cpp - The library's functions, by name ----------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
///
/// \file
/// RFC 0041 amendment 48: Clang knows the C library's functions as builtins,
/// and `-fno-builtin`, `-fno-builtin-NAME` and `-ffreestanding` take that away,
/// so that the code it makes calls them. What they do is the same: the rules
/// know them by their names and types.
///
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/StringMap.h"

namespace weavec::frontend {

/// The library's functions that Clang has a builtin for (those of namespace
/// `std` apart), by name.
static const llvm::StringMap<unsigned> &
libraryBuiltins(const clang::ASTContext &ast, bool standard) {
  const auto named = [&](bool ofStd) {
    llvm::StringMap<unsigned> all;
    for (unsigned id = 1; id < clang::Builtin::FirstTSBuiltin; ++id)
      if (ast.BuiltinInfo.isPredefinedLibFunction(id) &&
          ast.BuiltinInfo.isInStdNamespace(id) == ofStd)
        all.try_emplace(ast.BuiltinInfo.getName(id), id);
    return all;
  };
  static const llvm::StringMap<unsigned> Plain = named(false);
  static const llvm::StringMap<unsigned> Standard = named(true);
  return standard ? Standard : Plain;
}

/// Whether the command line takes some builtins away.
static bool lacksBuiltins(const clang::LangOptions &options) {
  return options.NoBuiltin || !options.NoBuiltinFuncs.empty();
}

/// Whether `function` is declared as the library's `id` is.
static bool hasTypeOf(const clang::FunctionDecl &function, unsigned id) {
  const clang::ASTContext &ast = function.getASTContext();
  const clang::SourceManager &sources = ast.getSourceManager();
  if (sources.isInSystemHeader(sources.getExpansionLoc(function.getLocation())))
    return true;
  clang::ASTContext::GetBuiltinTypeError error = clang::ASTContext::GE_None;
  const clang::QualType type = ast.GetBuiltinType(id, error);
  return error == clang::ASTContext::GE_None && !type.isNull() &&
         ast.hasSameFunctionTypeIgnoringExceptionSpec(
             type, function.getType().getCanonicalType());
}

unsigned builtinOf(const clang::FunctionDecl &function) {
  const clang::ASTContext &ast = function.getASTContext();
  if (const unsigned id = function.getBuiltinID();
      id != 0 || !lacksBuiltins(ast.getLangOpts()) ||
      function.getIdentifier() == nullptr)
    return id;
  const bool standard = function.isInStdNamespace();
  const auto &all = libraryBuiltins(ast, standard);
  const auto found = all.find(function.getName());
  if (found == all.end())
    return 0;
  // (`std::move` of a range is not the one of a value.)
  if (standard)
    return function.getNumParams() == 1 ? found->second : 0;
  return function.getDeclContext()->getRedeclContext()->isFileContext() &&
                 function.isExternC() &&
                 function.getStorageClass() != clang::SC_Static &&
                 hasTypeOf(function, found->second)
             ? found->second
             : 0;
}

unsigned builtinCalled(const clang::CallExpr &call) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  return callee == nullptr ? 0 : builtinOf(*callee);
}

bool isMove(const clang::CallExpr &call) {
  return call.getNumArgs() == 1 &&
         builtinCalled(call) == clang::Builtin::BImove;
}

void describeBuiltin(clang::FunctionDecl &function) {
  clang::ASTContext &ast = function.getASTContext();
  if (!lacksBuiltins(ast.getLangOpts()) || function.getBuiltinID() != 0)
    return;
  const unsigned id = builtinOf(function);
  if (id == 0)
    return;
  unsigned format = 0;
  bool list = false;
  const bool prints = ast.BuiltinInfo.isPrintfLike(id, format, list);
  if ((prints || ast.BuiltinInfo.isScanfLike(id, format, list)) &&
      !function.hasAttr<clang::FormatAttr>())
    function.addAttr(clang::FormatAttr::CreateImplicit(
        ast, &ast.Idents.get(prints ? "printf" : "scanf"),
        static_cast<int>(format) + 1, list ? 0 : static_cast<int>(format) + 2));
  if (ast.BuiltinInfo.isReturnsTwice(id) &&
      !function.hasAttr<clang::ReturnsTwiceAttr>())
    function.addAttr(clang::ReturnsTwiceAttr::CreateImplicit(ast));
  if (function.hasAttr<clang::AllocSizeAttr>())
    return;
  const auto sized = [&](unsigned size, unsigned count) {
    function.addAttr(clang::AllocSizeAttr::CreateImplicit(
        ast, clang::ParamIdx(size, &function),
        count == 0 ? clang::ParamIdx() : clang::ParamIdx(count, &function)));
  };
  if (id == clang::Builtin::BImalloc)
    sized(1, 0);
  else if (id == clang::Builtin::BIcalloc)
    sized(1, 2);
  else if (id == clang::Builtin::BIrealloc ||
           id == clang::Builtin::BImemalign ||
           id == clang::Builtin::BIaligned_alloc)
    sized(2, 0);
}

} // namespace weavec::frontend
