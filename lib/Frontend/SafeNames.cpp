//===- SafeNames.cpp - The symbols that the rules know functions by -------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// What the rules find of a function goes to the guard passes under the
// function's symbol. Clang gives a lambda of a function that is not inline no
// number: its symbol has one of the order in which the mangler that is asked
// first met it, and the code generator's is not the rules' (RFC 0047,
// amendment 25). So each such lambda is numbered here, before the code of the
// function that writes it is made, and both read the number.
//
//===----------------------------------------------------------------------===//

#include "CodeVisitor.h"
#include "SafeCheckImpl.h"
#include "SafeCxxKinds.h"

#include "clang/AST/DeclCXX.h"
#include "clang/AST/DeclTemplate.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/Mangle.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/Basic/TargetInfo.h"

#include "llvm/ADT/SmallPtrSet.h"

using namespace weavec;
using namespace weavec::frontend;

namespace {

class Lambdas final : public CodeVisitor<Lambdas> {
public:
  explicit Lambdas(unsigned &next) : next(next) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  [[nodiscard]] static bool shouldVisitTemplateInstantiations() { return true; }
  [[nodiscard]] static bool shouldVisitImplicitCode() { return true; }

  bool VisitLambdaExpr(clang::LambdaExpr *lambda) {
    number(*lambda->getLambdaClass());
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

  /// Those that the name of `function` has: a `constexpr` function is made from
  /// its template (`std::sort`) before the function that writes the lambda
  /// ends.
  void named(clang::FunctionDecl &function) {
    if (const clang::TemplateArgumentList *given =
            function.getTemplateSpecializationArgs())
      named(given->asArray());
    for (clang::DeclContext *at = function.getParent(); at != nullptr;
         at = at->getParent()) {
      if (auto *record = llvm::dyn_cast<clang::CXXRecordDecl>(at)) {
        named(*record);
      } else if (auto *outer = llvm::dyn_cast<clang::FunctionDecl>(at)) {
        named(*outer);
        return;
      }
    }
  }

private:
  llvm::SmallPtrSet<const clang::CXXRecordDecl *, 8> seen;

  void named(llvm::ArrayRef<clang::TemplateArgument> given) {
    for (const clang::TemplateArgument &each : given)
      if (each.getKind() == clang::TemplateArgument::Type)
        named(each.getAsType());
      else if (each.getKind() == clang::TemplateArgument::Pack)
        named(each.getPackAsArray());
  }
  void named(clang::QualType type) {
    type = type.getNonReferenceType();
    while (type->isPointerType() || type->isArrayType())
      type = clang::QualType(type->getPointeeOrArrayElementType(), 0);
    if (const auto *function = type->getAs<clang::FunctionProtoType>()) {
      named(function->getReturnType());
      for (const clang::QualType each : function->param_types())
        named(each);
    } else if (clang::CXXRecordDecl *record = type->getAsCXXRecordDecl()) {
      named(*record);
    }
  }
  void named(clang::CXXRecordDecl &record) {
    if (!seen.insert(&record).second)
      return;
    if (record.isLambda())
      number(record);
    if (const auto *made =
            llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(&record))
      named(made->getTemplateArgs().asArray());
  }

  void number(clang::CXXRecordDecl &closure) {
    if (closure.isDependentContext() || closure.getLambdaManglingNumber() != 0)
      return;
    clang::CXXRecordDecl::LambdaNumbering numbers =
        closure.getLambdaNumbering();
    numbers.ManglingNumber = ++next;
    numbers.HasKnownInternalLinkage = true;
    closure.setLambdaNumbering(numbers);
  }

  unsigned &next;
};

} // namespace

void weavec::frontend::numberLambdas(clang::Decl &declaration, unsigned &next) {
  Lambdas lambdas(next);
  if (auto *function = llvm::dyn_cast<clang::FunctionDecl>(&declaration))
    lambdas.named(*function);
  if (!isLibrary(declaration))
    lambdas.TraverseDecl(&declaration);
}

void weavec::frontend::symbolsOf(const clang::FunctionDecl &function,
                                 clang::ASTNameGenerator &names,
                                 llvm::StringSet<> &into,
                                 const llvm::Twine &before,
                                 const llvm::Twine &after) {
  const llvm::StringRef prefix =
      function.getASTContext().getTargetInfo().getUserLabelPrefix();
  const auto add = [&](llvm::StringRef name) {
    name.consume_front(prefix);
    into.insert((before + name + after).str());
  };
  if (llvm::isa<clang::CXXConstructorDecl, clang::CXXDestructorDecl>(
          function)) {
    for (const std::string &name : names.getAllManglings(&function))
      add(name);
  } else {
    add(names.getName(&function));
  }
}

void weavec::frontend::nameInternalLibrary(
    clang::ASTContext &ast,
    llvm::ArrayRef<const clang::FunctionDecl *> instances, SafeUnit &unit) {
  clang::ASTNameGenerator names(ast);
  llvm::DenseSet<const clang::CXXRecordDecl *> classes;
  for (const clang::FunctionDecl *each : instances) {
    symbolsOf(*each, names, unit.cxxInternal);
    // (What the compiler writes of its class is not made as an instance.)
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(each);
    if (method == nullptr || !classes.insert(method->getParent()).second)
      continue;
    for (const clang::CXXMethodDecl *other : method->getParent()->methods())
      if (other->isImplicit() || other->isDefaulted())
        symbolsOf(*other, names, unit.cxxInternal);
  }
}
