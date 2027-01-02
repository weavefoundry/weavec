//===- SafeComplete.cpp - The types that the rules read -------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0053, amendment 113: C++ makes a class from a template where the class is
// needed whole, and not where it is only named. `std::vector<Holder<
// std::string_view>>` names `Holder<std::string_view>`: a file that never
// touches an element has no definition of it, and would read an object with
// such a member as one that holds no view. So the rules have the compiler make
// each class that a declaration of the program names, before they run.
//
//===----------------------------------------------------------------------===//

#include "CodeVisitor.h"
#include "SafeCheckImpl.h"
#include "SafeCxxKinds.h"

#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/Basic/Diagnostic.h"
#include "clang/Sema/Sema.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"

using namespace weavec;
using namespace weavec::frontend;

namespace {

class Completer final : public CodeVisitor<Completer> {
public:
  Completer(clang::ASTContext &ast, clang::Sema &sema) : ast(ast), sema(sema) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  [[nodiscard]] static bool shouldVisitTemplateInstantiations() { return true; }

  bool VisitValueDecl(clang::ValueDecl *declared) {
    if (isLibrary(*declared))
      return true;
    if (const auto *function = llvm::dyn_cast<clang::FunctionDecl>(declared))
      found(function->getReturnType(), declared->getLocation());
    else if (llvm::isa<clang::VarDecl, clang::FieldDecl>(declared))
      found(declared->getType(), declared->getLocation());
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)

  void run() {
    TraverseDecl(ast.getTranslationUnitDecl());
    // (What does not compile is not the program's error: it named the class and
    // did not use it.)
    clang::DiagnosticsEngine &diagnostics = sema.getDiagnostics();
    const bool before = diagnostics.getSuppressAllDiagnostics();
    diagnostics.setSuppressAllDiagnostics(true);
    for (std::size_t i = 0; i < named.size() && i < Most; ++i)
      complete(named[i]);
    diagnostics.setSuppressAllDiagnostics(before);
  }

private:
  /// A class made from a template may name another, without end.
  static constexpr std::size_t Most = 20000;
  static constexpr unsigned Deepest = 8;

  struct Named {
    clang::CXXRecordDecl *record;
    clang::SourceLocation at;
    unsigned depth;
  };

  clang::ASTContext &ast;
  clang::Sema &sema;
  llvm::DenseSet<const clang::CXXRecordDecl *> seen;
  std::vector<Named> named;

  void found(clang::QualType type, clang::SourceLocation at,
             unsigned depth = 0) {
    if (type.isNull() || type->isDependentType())
      return;
    while (true) {
      if (type->isPointerOrReferenceType())
        type = type->getPointeeType();
      else if (const clang::ArrayType *array = ast.getAsArrayType(type))
        type = array->getElementType();
      else
        break;
    }
    clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
    if (record != nullptr && depth <= Deepest &&
        llvm::isa<clang::ClassTemplateSpecializationDecl>(record) &&
        seen.insert(record->getCanonicalDecl()).second)
      named.push_back({.record = record, .at = at, .depth = depth});
  }

  void complete(const Named each) {
    // (The program's own were walked, if they had a definition.)
    const bool made = each.record->getDefinition() == nullptr;
    if (made)
      (void)sema.isCompleteType(each.at, ast.getCanonicalTagType(each.record));
    const auto *specialization =
        llvm::cast<clang::ClassTemplateSpecializationDecl>(each.record);
    for (const clang::QualType argument :
         CxxKinds::typeArguments(*specialization))
      found(argument, each.at, each.depth + 1);
    const clang::CXXRecordDecl *definition = each.record->getDefinition();
    if (!made || definition == nullptr || isLibrary(*definition))
      return;
    for (const clang::CXXBaseSpecifier &base : definition->bases())
      found(base.getType(), each.at, each.depth + 1);
    for (const clang::FieldDecl *field : definition->fields())
      found(field->getType(), each.at, each.depth + 1);
  }
};

} // namespace

void weavec::frontend::completeTypes(clang::ASTContext &ast,
                                     clang::Sema &sema) {
  Completer(ast, sema).run();
}
