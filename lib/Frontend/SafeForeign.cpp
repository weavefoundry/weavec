//===- SafeForeign.cpp - Foreign code by contract
//--------------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0057. Code WeaveC did not compile is foreign: the C library, a unit
// compiled with `-fno-weavec`, another language's archive. A safe function
// reaches it only through a contract: a row of the library table, or the
// function's prototype redeclared `WEAVEC_FOREIGN` with the annotations a
// function of the program has (§3). This file
//
//  - reads the unit's contracts and lowers each function's to a row of the
//    table's language (§4.1), so that the passes that read the table guard
//    a guarded caller's arguments and compare a safe caller's bounds with
//    no code of their own (`SafeUnit::contractRows`);
//  - lists what the unit's functions call, take the address of or name that
//    the unit does not define (§7.1, §9): with a row or a contract
//    (`foreign`), with neither where a pointer crosses (`expects` from safe
//    code: the link decides whether code WeaveC compiled defines it;
//    `unchecked` from code that is not safe) and where nothing crosses
//    (`uncrossed`);
//  - reports what a contract cannot say (`bad-annotation`), a pointer
//    passed through `...` where no format describes it (`foreign-call`,
//    §3.6), and a callback that does not declare the bound its contract's
//    function-pointer type declares (`call-args`, §3.5);
//  - proposes a contract from a prototype (§10, evidence E10).
//
// What is foreign is the link's to decide (Definitions.cpp reads the
// entries this file lists); nothing here depends on where a declaration is
// written.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"
#include "weavec/Core/LibrarySpec.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/Mangle.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/TypeLoc.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Basic/TargetInfo.h"

#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringExtras.h"

#include <map>
#include <string>
#include <vector>

namespace weavec::frontend {

namespace {
namespace rule {
constexpr llvm::StringLiteral ForeignCall = "foreign-call";
constexpr llvm::StringLiteral Escape = "escape";
constexpr llvm::StringLiteral BadAnnotation = "bad-annotation";
constexpr llvm::StringLiteral CallArgs = "call-args";
constexpr llvm::StringLiteral Variadic = "variadic";
} // namespace rule
} // namespace

static bool marked(const clang::Decl &declaration, llvm::StringRef name) {
  return llvm::any_of(declaration.specific_attrs<clang::AnnotateAttr>(),
                      [&](const clang::AnnotateAttr *attribute) {
                        return attribute->getAnnotation() == name;
                      });
}

/// Whether this declaration itself carries the mark (a later declaration
/// inherits its attributes from the earlier ones).
static bool markedHere(const clang::Decl &declaration, llvm::StringRef name) {
  return llvm::any_of(declaration.specific_attrs<clang::AnnotateAttr>(),
                      [&](const clang::AnnotateAttr *attribute) {
                        return attribute->getAnnotation() == name &&
                               !attribute->isInherited();
                      });
}

const clang::FunctionDecl *
contractDeclaration(const clang::FunctionDecl &function) {
  // (A later declaration inherits the mark; an earlier one has none.)
  if (!function.getMostRecentDecl()->hasAttr<clang::AnnotateAttr>() ||
      function.isDefined())
    return nullptr;
  const clang::SourceManager &sources =
      function.getASTContext().getSourceManager();
  const clang::FunctionDecl *contract = nullptr;
  for (const clang::FunctionDecl *each : function.redecls())
    if (markedHere(*each, ForeignAnnotation) &&
        (contract == nullptr ||
         sources.isBeforeInTranslationUnit(each->getLocation(),
                                           contract->getLocation())))
      contract = each;
  return contract;
}

void adoptContract(const clang::FunctionDecl &function) {
  const clang::FunctionDecl *contract = contractDeclaration(function);
  if (contract == nullptr)
    return;
  // What the declaration wrote: in C its type may already be an earlier
  // declaration's.
  const clang::QualType written = contract->getTypeSourceInfo() != nullptr
                                      ? contract->getTypeSourceInfo()->getType()
                                      : contract->getType();
  for (clang::FunctionDecl *each : function.redecls()) {
    if (!clang::ASTContext::hasSameType(each->getType(), written))
      continue;
    each->setType(written);
    if (each == contract || each->getNumParams() != contract->getNumParams())
      continue;
    for (unsigned i = 0; i < each->getNumParams(); ++i) {
      clang::ParmVarDecl *parameter = each->getParamDecl(i);
      const clang::ParmVarDecl *stated = contract->getParamDecl(i);
      if (clang::ASTContext::hasSameType(parameter->getType(),
                                         stated->getType()))
        parameter->setType(stated->getType());
      if (const auto *bound = stated->getAttr<clang::LifetimeBoundAttr>();
          bound != nullptr && !parameter->hasAttr<clang::LifetimeBoundAttr>())
        parameter->addAttr(bound->clone(function.getASTContext()));
    }
  }
}

//===----------------------------------------------------------------------===//
// What crosses (§2)
//===----------------------------------------------------------------------===//

static bool crosses(clang::QualType type, const clang::ASTContext &ast,
                    llvm::SmallPtrSetImpl<const clang::Type *> &seen) {
  const clang::QualType canonical = type.getCanonicalType();
  const clang::Type *of = canonical.getTypePtr();
  if (of->isReferenceType()) {
    // C++: a reference to a complete object type says its bound.
    const clang::QualType pointee = of->getPointeeType();
    return pointee->isIncompleteType() || pointee->isFunctionType();
  }
  if (of->isAnyPointerType() || of->isBlockPointerType() ||
      of->isMemberPointerType() || of->isFunctionType())
    return true;
  if (const auto *array = llvm::dyn_cast<clang::ArrayType>(of))
    return crosses(array->getElementType(), ast, seen);
  if (const auto *atomic = llvm::dyn_cast<clang::AtomicType>(of))
    return crosses(atomic->getValueType(), ast, seen);
  const clang::RecordDecl *record = of->getAsRecordDecl();
  if (record == nullptr || !seen.insert(of).second)
    return false;
  record = record->getDefinition();
  if (record == nullptr)
    return false;
  // C++: a class whose kind RFC 0044 derives (an owner, a view, a value)
  // says what it reaches; a C struct's pointer members are raw pointers.
  if (const auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(record);
      cxx != nullptr && !cxx->isCLike())
    return false;
  return llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
    const clang::QualType member = field->getType();
    // (An array member is held by value: its elements decide.)
    if (const auto *array = ast.getAsArrayType(member))
      return crosses(ast.getBaseElementType(array), ast, seen);
    return crosses(member, ast, seen);
  });
}

bool pointerCrosses(clang::QualType type, const clang::ASTContext &ast) {
  if (type.isNull() || type->isDependentType())
    return false;
  llvm::SmallPtrSet<const clang::Type *, 8> seen;
  return crosses(type, ast, seen);
}

/// Whether a pointer crosses a call of `function` by its declared result
/// or parameters (its variadic arguments are each call's: §3.6).
static bool crossesFunction(const clang::FunctionDecl &function,
                            const clang::ASTContext &ast) {
  if (pointerCrosses(function.getReturnType(), ast))
    return true;
  return llvm::any_of(function.parameters(),
                      [&](const clang::ParmVarDecl *parameter) {
                        return pointerCrosses(parameter->getType(), ast);
                      });
}

//===----------------------------------------------------------------------===//
// Proposals (§10, E10)
//===----------------------------------------------------------------------===//

/// Whether `name` is a count's name beside the pointer `pointer`: `len`,
/// `n`, `size`, `count`, `length`, or the pointer's name with such a suffix
/// (`buf` and `buflen`, `dest` and `destLen`).
static bool countName(llvm::StringRef name, llvm::StringRef pointer) {
  const std::string lower = name.lower();
  llvm::StringRef text = lower;
  for (const llvm::StringRef word :
       {"len", "n", "size", "count", "length", "nbytes", "num", "cnt", "sz",
        "cap", "capacity", "nmemb", "nitems", "nelem", "bytes"})
    if (text == word)
      return true;
  const std::string lowerPointer = pointer.lower();
  if (!lowerPointer.empty() && text.consume_front(lowerPointer))
    text = text.ltrim('_');
  else
    return llvm::StringRef(lower).ends_with("len") ||
           llvm::StringRef(lower).ends_with("size") ||
           llvm::StringRef(lower).ends_with("count") ||
           llvm::StringRef(lower).ends_with("length");
  return text == "len" || text == "size" || text == "count" ||
         text == "length" || text == "n" || text == "sz" || text == "cap";
}

/// `declarator`, declared to be of `type` as a header writes it: the
/// annotations of each pointer as their macros, which Clang prints as
/// attributes with no arguments. `more` is one that the pointer has not.
static std::string declared(clang::QualType type, std::string declarator,
                            const clang::PrintingPolicy &policy,
                            const clang::ASTContext &ast,
                            const std::string &more = {}) {
  while (true) {
    const std::vector<TypeAnnotation> annotations = annotationsOf(type, ast);
    const auto *pointer = type->getAs<clang::PointerType>();
    if (pointer == nullptr || type->isFunctionPointerType() ||
        (annotations.empty() && more.empty() && !type->isPointerType()))
      break;
    std::string macros;
    for (const TypeAnnotation &each : llvm::reverse(annotations)) {
      llvm::StringRef name = each.name;
      if (!name.consume_front("weavec."))
        continue;
      macros += (llvm::Twine("WEAVEC_") + name.upper() +
                 (each.argument.empty() ? "" : "(" + each.argument + ")") + " ")
                    .str();
    }
    if (!more.empty() && declarator.front() != '*')
      macros += more + " ";
    declarator = (llvm::Twine("*") + (type.isConstQualified() ? "const " : "") +
                  macros + declarator)
                     .str();
    type = pointer->getPointeeType();
  }
  type.getAsStringInternal(declarator, policy);
  return declarator;
}

std::string proposeContract(const clang::FunctionDecl &function) {
  const clang::ASTContext &ast = function.getASTContext();
  clang::PrintingPolicy policy(ast.getPrintingPolicy());
  policy.SuppressTagKeyword = false;
  policy.Bool = true;
  const unsigned count = function.getNumParams();
  std::vector<std::string> names(count);
  for (unsigned i = 0; i < count; ++i) {
    names[i] = function.getParamDecl(i)->getName().str();
    if (names[i].empty())
      names[i] = "a" + std::to_string(i);
  }
  const auto type = [&](unsigned i) {
    return function.getParamDecl(i)->getType();
  };
  const auto functionPointer = [&](unsigned i) {
    const clang::QualType each = type(i);
    return each->isFunctionPointerType() || each->isBlockPointerType();
  };
  std::string text =
      "WEAVEC_FOREIGN " +
      declared(function.getReturnType(), function.getQualifiedNameAsString(),
               policy, ast) +
      "(";
  for (unsigned i = 0; i < count; ++i) {
    if (i != 0)
      text += ", ";
    const clang::QualType each = type(i);
    std::string annotation;
    // (What the declaration says already is not said again.)
    if (each->isPointerType() && !functionPointer(i) &&
        annotationsOf(each, ast).empty()) {
      const clang::QualType pointee = each->getPointeeType();
      const bool handle = pointee->isIncompleteType() &&
                          !pointee->isVoidType() && !pointee->isArrayType();
      // A count beside the pointer, by value or through a pointer.
      std::string counted;
      for (const int near :
           {static_cast<int>(i) + 1, static_cast<int>(i) - 1}) {
        if (near < 0 || std::cmp_greater_equal(near, count) || !counted.empty())
          continue;
        const auto at = static_cast<unsigned>(near);
        if (!countName(names[at], names[i]))
          continue;
        if (type(at)->isIntegerType())
          counted = names[at];
        else if (type(at)->isPointerType() &&
                 type(at)->getPointeeType()->isIntegerType() &&
                 !type(at)->getPointeeType()->isAnyCharacterType())
          counted = "*" + names[at];
      }
      const bool nextToCallback =
          pointee->isVoidType() && ((i > 0 && functionPointer(i - 1)) ||
                                    (i + 1 < count && functionPointer(i + 1)));
      if (handle) {
        // (What the library made, and names itself.)
      } else if (nextToCallback) {
        annotation = "WEAVEC_ESCAPES";
      } else if (!counted.empty()) {
        annotation = (pointee->isVoidType() ? "WEAVEC_SIZED_BY("
                                            : "WEAVEC_COUNTED_BY(") +
                     counted + ")";
      } else if (pointee->isCharType() && pointee.isConstQualified()) {
        annotation = "WEAVEC_NULL_TERMINATED";
      }
      if (pointee->isFunctionType() || pointee->isArrayType())
        annotation.clear();
    }
    text += declared(each, names[i], policy, ast, annotation);
  }
  if (function.isVariadic())
    text += count == 0 ? "..." : ", ...";
  else if (count == 0 && !ast.getLangOpts().CPlusPlus)
    text += "void";
  return text + ");";
}

//===----------------------------------------------------------------------===//
// The unit's contracts and uses
//===----------------------------------------------------------------------===//

namespace {

class Foreign {
public:
  Foreign(clang::ASTContext &ast, SafeUnit &unit, const ForeignRules &rules)
      : ast(ast), sources(ast.getSourceManager()), unit(unit), rules(rules),
        names(ast), cxx(ast.getLangOpts().CPlusPlus) {}

  void run() {
    contractsIn(ast.getTranslationUnitDecl());
    lowerContracts();
    usesIn(ast.getTranslationUnitDecl());
    finish();
  }

private:
  clang::ASTContext &ast;
  const clang::SourceManager &sources;
  SafeUnit &unit;
  const ForeignRules &rules;
  clang::ASTNameGenerator names;
  bool cxx;

  /// A function's contract: the declaration that carries the mark.
  struct FunctionContract {
    const clang::FunctionDecl *declaration = nullptr;
    std::string key;
    bool format = false;
  };
  llvm::DenseMap<const clang::FunctionDecl *, FunctionContract> contracts;
  llvm::DenseMap<const clang::VarDecl *, const clang::VarDecl *> globals;
  std::string rowsText;

  /// The lists, by symbol, in the order met.
  std::map<std::string, std::size_t> foreignAt;
  std::map<std::string, std::size_t> expectsAt;
  std::map<std::string, std::size_t> uncrossedAt;
  std::map<std::string, std::size_t> uncheckedAt;

  //===--------------------------------------------------------------------===//
  // Names
  //===--------------------------------------------------------------------===//

  /// The linker's symbol, without the target's label prefix (Mach-O's `_`).
  std::string symbolOf(const clang::NamedDecl &declaration) {
    if (llvm::isa<clang::CXXConstructorDecl, clang::CXXDestructorDecl>(
            declaration)) {
      const std::vector<std::string> all = names.getAllManglings(&declaration);
      if (all.empty())
        return {};
      llvm::StringRef name = all.front();
      name.consume_front(ast.getTargetInfo().getUserLabelPrefix());
      return name.str();
    }
    const std::string symbol = names.getName(&declaration);
    llvm::StringRef name = symbol;
    // (An `asm` label is the linker's name whole, after Clang's mark.)
    name.consume_front("\1");
    name.consume_front(ast.getTargetInfo().getUserLabelPrefix());
    return name.str();
  }

  /// The name a row for `function` has: the C name, or for a function with
  /// C++ linkage its symbol, as the passes read a callee's (`libraryName`).
  std::string rowName(const clang::FunctionDecl &function) {
    if (function.getIdentifier() != nullptr &&
        (!cxx || function.isExternC() || function.getBuiltinID() != 0))
      return function.getName().str();
    return llvm::StringRef(symbolOf(function)).split('$').first.str();
  }

  /// Whether `function`'s code is safe (RFC 0051 §2's list of the unit's
  /// safe functions, by symbol).
  bool isSafe(const clang::FunctionDecl &function) {
    if (!cxx)
      return unit.definedSafe.contains(function.getName());
    const llvm::StringRef prefix = ast.getTargetInfo().getUserLabelPrefix();
    if (llvm::isa<clang::CXXConstructorDecl, clang::CXXDestructorDecl>(
            function)) {
      for (const std::string &each : names.getAllManglings(&function)) {
        llvm::StringRef name = each;
        name.consume_front(prefix);
        if (unit.definedSafe.contains(name))
          return true;
      }
      return false;
    }
    return unit.definedSafe.contains(symbolOf(function));
  }

  /// Whether `declaration` is the C++ library's, which is not foreign
  /// (§11): what is trusted of it is RFC 0044's and RFC 0050's.
  static bool inCxxLibrary(const clang::Decl &declaration) {
    for (const clang::DeclContext *context = declaration.getDeclContext();
         context != nullptr; context = context->getParent())
      if (const auto *space = llvm::dyn_cast<clang::NamespaceDecl>(context)) {
        if (space->isStdNamespace())
          return true;
        if (const clang::IdentifierInfo *name = space->getIdentifier();
            name != nullptr &&
            (name->isStr("__gnu_cxx") || name->isStr("__cxxabiv1") ||
             name->isStr("__gnu_debug") || name->isStr("__detail")))
          return true;
      }
    return false;
  }

  struct Place {
    std::string file;
    unsigned line = 0;
    unsigned column = 0;
  };
  Place placeOf(clang::SourceLocation at) const {
    const clang::PresumedLoc presumed =
        sources.getPresumedLoc(sources.getFileLoc(at));
    if (presumed.isInvalid())
      return {};
    return {.file = presumed.getFilename(),
            .line = presumed.getLine(),
            .column = presumed.getColumn()};
  }

  //===--------------------------------------------------------------------===//
  // Contracts (§3)
  //===--------------------------------------------------------------------===//

  void contractsIn(const clang::DeclContext *context) {
    for (const clang::Decl *declaration : context->decls()) {
      // A class is entered for the mark on a member, which is an error.
      if (llvm::isa<clang::NamespaceDecl, clang::LinkageSpecDecl,
                    clang::ExportDecl, clang::CXXRecordDecl>(declaration)) {
        contractsIn(llvm::cast<clang::DeclContext>(declaration));
        continue;
      }
      if (const auto *function =
              llvm::dyn_cast<clang::FunctionDecl>(declaration)) {
        if (markedHere(*function, ForeignAnnotation))
          functionContract(*function);
        continue;
      }
      if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(declaration);
          variable != nullptr && markedHere(*variable, ForeignAnnotation))
        globalContract(*variable);
    }
  }

  void bad(clang::SourceLocation at, const std::string &message,
           const std::string &note) {
    rules.owner(nullptr, false);
    rules.report(at, rule::BadAnnotation, message, note);
  }

  void functionContract(const clang::FunctionDecl &function) {
    const std::string name = function.getNameAsString();
    if (function.doesThisDeclarationHaveABody()) {
      bad(function.getLocation(),
          "WEAVEC_FOREIGN is on the definition of '" + name +
              "': a contract is the declaration of a function that code "
              "WeaveC did not compile defines",
          "remove it: the rules check this function's code");
      return;
    }
    // In a unit that defines the function the mark is ignored: a contract
    // header may be included by the library's own units.
    if (function.isDefined())
      return;
    const clang::FunctionDecl *canonical = function.getCanonicalDecl();
    if (contracts.contains(canonical))
      return;
    if (llvm::isa<clang::CXXMethodDecl>(function)) {
      bad(function.getLocation(),
          "WEAVEC_FOREIGN is on the member function '" + name +
              "': a contract is a function's own declaration, and a member "
              "is declared in its class",
          "call a foreign class's member that passes a raw pointer from a "
          "function that is not safe");
      return;
    }
    const std::string key = rowName(function);
    if (function.getBuiltinID() != 0 ||
        core::LibrarySpec::shipped().lookup(key).has_value()) {
      bad(function.getLocation(),
          "'" + name +
              "' has a row of the library table, which is its contract",
          "remove the declaration; if the row is wrong for this function, "
          "that is a bug in the table to report");
      return;
    }
    contracts[canonical] = {.declaration = &function,
                            .key = key,
                            .format = function.hasAttr<clang::FormatAttr>()};
  }

  void globalContract(const clang::VarDecl &variable) {
    if (variable.isThisDeclarationADefinition() !=
            clang::VarDecl::DeclarationOnly ||
        !variable.hasGlobalStorage()) {
      bad(variable.getLocation(),
          "WEAVEC_FOREIGN is on the definition of '" +
              variable.getNameAsString() +
              "': a contract is the 'extern' declaration of a global that "
              "code WeaveC did not compile defines",
          "remove it, or declare the global 'extern' with no initializer");
      return;
    }
    if (variable.hasDefinition() != clang::VarDecl::DeclarationOnly)
      return;
    if (core::LibrarySpec::shipped().global(variable.getName())) {
      bad(variable.getLocation(),
          "'" + variable.getNameAsString() +
              "' has a row of the library table, which is its contract",
          "remove the declaration");
      return;
    }
    globals.try_emplace(variable.getCanonicalDecl(), &variable);
  }

  /// A term's text for a bound: the count and the element's bytes.
  static std::string product(const std::string &count, std::uint64_t element) {
    return element == 1 ? count : count + "*" + std::to_string(element);
  }

  /// §4.1: the row a contract's annotations state.
  std::string lower(const FunctionContract &contract) {
    const clang::FunctionDecl &function = *contract.declaration;
    const FunctionBounds bounds = rules.tableOf(function);
    std::string row = contract.key + " (";
    for (unsigned i = 0; i < function.getNumParams(); ++i) {
      if (i != 0)
        row += ", ";
      const clang::QualType type =
          function.getParamDecl(i)->getType().getCanonicalType();
      const PointerBounds &bound = bounds.parameters[i];
      if (type->isFunctionPointerType() || type->isBlockPointerType() ||
          type->isMemberPointerType() || type->isFunctionReferenceType()) {
        row += "fn";
        continue;
      }
      if (type->isReferenceType()) {
        const clang::QualType pointee = type->getPointeeType();
        if (pointee->isIncompleteType()) {
          row += "handle";
        } else {
          row += (pointee.isConstQualified() ? "r:bytes(" : "rw:bytes(") +
                 std::to_string(ast.getTypeSizeInChars(pointee).getQuantity()) +
                 ")";
        }
        if (bound.escapes)
          row += ":kept";
        continue;
      }
      if (!type->isPointerType()) {
        row += type->isIntegralOrEnumerationType() ? "int" : "other";
        continue;
      }
      const std::string access =
          type->getPointeeType().isConstQualified() ? "r" : "rw";
      std::string text;
      switch (bound.kind) {
      case PointerBounds::Kind::Counted: {
        std::string count;
        if (bound.countPointee >= 0)
          count = "*a" + std::to_string(bound.countPointee);
        else if (bound.count >= 0)
          count = "a" + std::to_string(bound.count);
        if (count.empty()) {
          // A constant count: the bytes, or (a member's count, which a
          // contract's parameter cannot have) the first byte.
          text = bound.memberOffset >= 0
                     ? access
                     : access + ":bytes(" +
                           std::to_string(bound.constant * bound.elementSize) +
                           ")" + (bound.orNull ? ":null-ok" : "");
          break;
        }
        const std::string term = product(count, bound.elementSize);
        text = access;
        text += ":bytes(";
        text += term;
        text += bound.orNull ? "):null-ok" : "):null-if-zero(" + term + ")";
        break;
      }
      case PointerBounds::Kind::NullTerminated:
        text = access + ":str" + (bound.orNull ? ":null-ok" : "");
        break;
      case PointerBounds::Kind::Ended: {
        // The bytes from the pointer to its end (amendment 4).
        const std::string term =
            "a" + std::to_string(bound.end) + "-a" + std::to_string(i);
        text = access;
        text += ":bytes(";
        text += term;
        text += bound.orNull ? "):null-ok" : "):null-if-zero(" + term + ")";
        break;
      }
      case PointerBounds::Kind::Single:
        text = bound.pointeeSize == 0
                   ? "handle"
                   : access + ":bytes(" + std::to_string(bound.pointeeSize) +
                         "):null-ok";
        break;
      case PointerBounds::Kind::None:
        text = "handle";
        break;
      }
      if (bound.escapes && !bound.owned)
        text += ":kept";
      row += text;
    }
    if (function.isVariadic())
      row += function.getNumParams() == 0 ? "..." : ", ...";
    row += ") -> ";
    const clang::QualType result = function.getReturnType().getCanonicalType();
    if (result->isVoidType()) {
      row += "void";
    } else if (result->isPointerType() || result->isReferenceType()) {
      row += "ptr";
      if (bounds.result.owned)
        row += ":owned";
      if (bounds.result.kind == PointerBounds::Kind::NullTerminated)
        row += ":str";
      else if (bounds.result.kind == PointerBounds::Kind::Counted &&
               bounds.result.memberOffset < 0)
        row += ":bytes(" +
               (bounds.result.count >= 0
                    ? product("a" + std::to_string(bounds.result.count),
                              bounds.result.elementSize)
                    : std::to_string(bounds.result.constant *
                                     bounds.result.elementSize)) +
               ")";
      if (!bounds.result.owned)
        for (unsigned i = 0; i < bounds.parameters.size(); ++i)
          if (bounds.parameters[i].lifetimeBound &&
              (function.getParamDecl(i)->getType()->isPointerType() ||
               function.getParamDecl(i)->getType()->isReferenceType())) {
            row += ":of(a" + std::to_string(i) + ")";
            break;
          }
    } else {
      row += "int";
    }
    if (const auto *format = function.getAttr<clang::FormatAttr>()) {
      const llvm::StringRef kind =
          format->getType() != nullptr ? format->getType()->getName() : "";
      // printf's archetypes, the logs' included (os_log, syslog).
      const bool printf = kind.contains("printf") || kind.ends_with("log");
      const int formatIndex = format->getFormatIdx() - 1;
      // The first variadic argument, or a `v` function's `va_list`.
      const int first = format->getFirstArg() != 0 ? format->getFirstArg() - 1
                                                   : formatIndex + 1;
      if ((printf || kind.contains("scanf")) && formatIndex >= 0 &&
          std::cmp_less(formatIndex, function.getNumParams()) &&
          (function.isVariadic() ||
           std::cmp_less(first, function.getNumParams())))
        row += (printf ? " printf(" : " scanf(") + std::to_string(formatIndex) +
               ", " + std::to_string(first) + ")";
    }
    if (function.isNoReturn())
      row += " exits";
    return row + ";";
  }

  /// A member bounded by its end in what a value of `type` gives foreign
  /// code. Typed memory keeps a count beside its pointer and no end (RFC
  /// 0042 amendment 2: an end's loads keep their guards), so nothing holds
  /// the bound foreign code would believe of such a member.
  const clang::FieldDecl *
  endedMember(clang::QualType type,
              llvm::SmallPtrSetImpl<const clang::Type *> &seen) const {
    const clang::Type *of = type.getCanonicalType().getTypePtr();
    if (of->isAnyPointerType() || of->isReferenceType())
      return endedMember(of->getPointeeType(), seen);
    if (const auto *array = llvm::dyn_cast<clang::ArrayType>(of))
      return endedMember(array->getElementType(), seen);
    const clang::RecordDecl *record = of->getAsRecordDecl();
    if (record == nullptr || !seen.insert(of).second)
      return nullptr;
    record = record->getDefinition();
    if (record == nullptr)
      return nullptr;
    if (const auto *cxxRecord = llvm::dyn_cast<clang::CXXRecordDecl>(record);
        cxxRecord != nullptr && !cxxRecord->isCLike())
      return nullptr;
    for (const clang::FieldDecl *field : record->fields()) {
      if (llvm::any_of(annotationsOf(field->getType(), ast),
                       [](const TypeAnnotation &annotation) {
                         return annotation.name == EndedByAnnotation;
                       }))
        return field;
      if (const clang::FieldDecl *inner = endedMember(field->getType(), seen))
        return inner;
    }
    return nullptr;
  }

  /// Whether a contract's types give foreign code such a member
  /// (`bad-annotation`).
  bool givesEnded(const clang::DeclaratorDecl &contract,
                  llvm::ArrayRef<clang::QualType> types) {
    for (const clang::QualType type : types) {
      llvm::SmallPtrSet<const clang::Type *, 8> seen;
      const clang::FieldDecl *field = endedMember(type, seen);
      if (field == nullptr)
        continue;
      bad(contract.getLocation(),
          "the contract of '" + contract.getNameAsString() +
              "' gives foreign code '" + field->getNameAsString() + "' of '" +
              clang::QualType(ast.getCanonicalTagType(field->getParent()))
                  .getAsString(ast.getPrintingPolicy()) +
              "', which WEAVEC_ENDED_BY bounds: typed memory keeps a count "
              "beside its pointer, and no end",
          "state the member's bound as a count (WEAVEC_COUNTED_BY or "
          "WEAVEC_SIZED_BY), or make the call from a function that is not "
          "safe");
      return true;
    }
    return false;
  }

  void lowerContracts() {
    // (Once every WEAVEC_FOREIGN_FIELD of the unit is read.)
    for (const auto &[canonical, variable] : globals)
      givesEnded(*variable, {variable->getType()});
    // In the unit's order, so that the rows' text is the same each compile.
    std::vector<const FunctionContract *> ordered;
    for (const auto &[function, contract] : contracts)
      ordered.push_back(&contract);
    llvm::sort(ordered, [&](const FunctionContract *a,
                            const FunctionContract *b) {
      return sources.isBeforeInTranslationUnit(a->declaration->getLocation(),
                                               b->declaration->getLocation());
    });
    std::vector<const clang::FunctionDecl *> failed;
    for (const FunctionContract *contract : ordered) {
      const clang::FunctionDecl &function = *contract->declaration;
      const clang::SourceLocation at = function.getLocation();
      std::vector<clang::QualType> types = {function.getReturnType()};
      for (const clang::ParmVarDecl *parameter : function.parameters())
        types.push_back(parameter->getType());
      if (givesEnded(function, types)) {
        failed.push_back(function.getCanonicalDecl());
        continue;
      }
      // A result counted through a pointer would be read before the call
      // stores it.
      const std::string row = lower(*contract);
      std::string error;
      if (!core::LibrarySpec::parse(row, error)) {
        bad(at,
            "the contract of '" + function.getNameAsString() +
                "' says what no row can: " +
                llvm::StringRef(error).rsplit(": ").second.str(),
            "state each pointer's bound with a parameter of the declaration, "
            "a constant, or '*p' for a parameter that points to an integer");
        failed.push_back(function.getCanonicalDecl());
        continue;
      }
      const Place place = placeOf(at);
      unit.contracts[contract->key] = {.file = place.file,
                                       .line = place.line,
                                       .column = place.column,
                                       .row = row};
      rowsText += row + "\n";
    }
    for (const clang::FunctionDecl *function : failed)
      contracts.erase(function);
    if (rowsText.empty())
      return;
    std::string error;
    if (auto rows = core::LibrarySpec::parse(rowsText, error))
      unit.contractRows =
          std::make_shared<const core::LibrarySpec>(std::move(*rows));
  }

  //===--------------------------------------------------------------------===//
  // Uses (§7.1, §9)
  //===--------------------------------------------------------------------===//

  enum class Use : std::uint8_t { Call, Address, Global };

  struct Within {
    const clang::FunctionDecl *function = nullptr;
    bool safe = false;
    bool surveyed = false;
  };

  /// The functions of the unit whose code is the program's.
  void usesIn(const clang::DeclContext *context) {
    struct Functions final : clang::RecursiveASTVisitor<Functions> {
      std::vector<const clang::FunctionDecl *> found;
      std::vector<const clang::VarDecl *> globals;
      // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
      [[nodiscard]] static bool shouldVisitTemplateInstantiations() {
        return true;
      }
      bool VisitFunctionDecl(clang::FunctionDecl *function) {
        if (function->doesThisDeclarationHaveABody() &&
            !function->isDependentContext())
          found.push_back(function);
        return true;
      }
      bool VisitVarDecl(clang::VarDecl *variable) {
        if (variable->hasGlobalStorage() && variable->isExternallyVisible() &&
            !variable->isStaticLocal() &&
            variable->isThisDeclarationADefinition() !=
                clang::VarDecl::DeclarationOnly &&
            !variable->getDeclContext()->isDependentContext())
          globals.push_back(variable);
        return true;
      }
      // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
    } functions;
    // NOLINTBEGIN(cppcoreguidelines-pro-type-const-cast)
    functions.TraverseDecl(
        const_cast<clang::Decl *>(llvm::cast<clang::Decl>(context)));
    // NOLINTEND(cppcoreguidelines-pro-type-const-cast)
    // What another unit's safe code may name: the audit resolves its
    // `expects` against these, as the link does against the objects.
    std::set<std::string> defined;
    for (const clang::VarDecl *variable : functions.globals)
      if (!sources.isInSystemHeader(variable->getLocation()))
        if (std::string symbol = symbolOf(*variable); !symbol.empty())
          defined.insert(std::move(symbol));
    unit.definedGlobals.assign(defined.begin(), defined.end());
    llvm::SmallPtrSet<const clang::FunctionDecl *, 32> seen;
    for (const clang::FunctionDecl *function : functions.found) {
      if (!seen.insert(function).second ||
          sources.isInSystemHeader(function->getLocation()) ||
          function->getBody() == nullptr)
        continue;
      Within within;
      within.function = function;
      within.safe = isSafe(*function);
      within.surveyed =
          !within.safe && unit.survey && !marked(*function, "weavec.unsafe");
      usesOf(within);
    }
  }

  void usesOf(const Within &within) {
    struct Body final : clang::RecursiveASTVisitor<Body> {
      Foreign *self = nullptr;
      const Within *within = nullptr;
      llvm::SmallPtrSet<const clang::Expr *, 16> callees;
      // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
      bool TraverseDecl(clang::Decl *declaration) {
        // A local class's functions are functions of their own.
        if (declaration != nullptr &&
            llvm::isa<clang::FunctionDecl>(declaration))
          return true;
        return clang::RecursiveASTVisitor<Body>::TraverseDecl(declaration);
      }
      bool VisitCallExpr(clang::CallExpr *call) {
        const clang::Expr *called = unmarked(call->getCallee());
        callees.insert(called);
        const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(called);
        if (const auto *callee =
                named == nullptr
                    ? nullptr
                    : llvm::dyn_cast<clang::FunctionDecl>(named->getDecl()))
          self->use(*within, *callee, call->getExprLoc(), Use::Call, call);
        return true;
      }
      bool VisitCXXConstructExpr(clang::CXXConstructExpr *construct) {
        if (const clang::CXXConstructorDecl *callee =
                construct->getConstructor())
          self->use(*within, *callee, construct->getExprLoc(), Use::Call,
                    nullptr);
        return true;
      }
      bool VisitDeclRefExpr(clang::DeclRefExpr *reference) {
        if (const auto *function =
                llvm::dyn_cast<clang::FunctionDecl>(reference->getDecl())) {
          if (!callees.contains(reference))
            self->use(*within, *function, reference->getExprLoc(), Use::Address,
                      nullptr);
        } else if (const auto *variable =
                       llvm::dyn_cast<clang::VarDecl>(reference->getDecl())) {
          self->global(*within, *variable, reference->getExprLoc());
        }
        return true;
      }
      // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
    } body;
    body.self = this;
    body.within = &within;
    body.TraverseStmt(within.function->getBody());
  }

  /// One more place of a list's entry.
  void list(std::vector<ForeignUse> &into,
            std::map<std::string, std::size_t> &at, const Within &within,
            const std::string &name, const std::string &symbol,
            llvm::StringRef use, clang::SourceLocation where,
            const std::string &proposal) {
    const std::string key =
        symbol + (within.surveyed ? "\nsurveyed" : "") + "\n" + use.str();
    const auto [found, added] = at.try_emplace(key, into.size());
    if (added) {
      const Place place = placeOf(where);
      into.push_back({.function = name,
                      .symbol = symbol,
                      .use = use.str(),
                      .file = place.file,
                      .line = place.line,
                      .column = place.column,
                      .caller = within.function->getNameAsString(),
                      .places = 0,
                      .proposal = proposal,
                      .surveyed = within.surveyed});
    }
    ++into[found->second].places;
  }

  /// One more call of a function with a row or a contract.
  void covered(const Within &within, const std::string &name,
               llvm::StringRef kind, const Place &place, const std::string &row,
               bool isGlobal) {
    const auto [found, added] =
        foreignAt.try_emplace(name, unit.foreign.size());
    if (added)
      unit.foreign.push_back({.function = name,
                              .contract = kind.str(),
                              .file = place.file,
                              .line = place.line,
                              .column = place.column,
                              .row = row,
                              .safeCalls = 0,
                              .guardedCalls = 0,
                              .global = isGlobal});
    ++(within.safe ? unit.foreign[found->second].safeCalls
                   : unit.foreign[found->second].guardedCalls);
  }

  /// Whether a pointer passes through the `...` of `call`.
  bool variadicPointer(const clang::FunctionDecl &callee,
                       const clang::CallExpr *call) const {
    if (call == nullptr || !callee.isVariadic())
      return false;
    for (unsigned i = callee.getNumParams(); i < call->getNumArgs(); ++i) {
      const clang::Expr *argument = call->getArg(i);
      // (A null pointer constant is no pointer to anything.)
      if (argument->isNullPointerConstant(
              ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
          clang::Expr::NPCK_NotNull)
        continue;
      if (pointerCrosses(argument->IgnoreParenImpCasts()->getType(), ast) ||
          pointerCrosses(argument->getType(), ast))
        return true;
    }
    return false;
  }

  /// Amendment 26: whether what `call`, to the function of `entry`, passes
  /// through `...` is what its request takes: `ioctl(fd, TIOCGWINSZ, &size)`.
  bool answersRequest(const core::LibraryEntry &entry,
                      const clang::CallExpr &call) const {
    if (call.getNumArgs() != entry.params.size() + 1)
      return false;
    const std::optional<llvm::APSInt> given =
        call.getArg(entry.requestArgument)->getIntegerConstantExpr(ast);
    if (!given)
      return false;
    const std::uint64_t number = given->extOrTrunc(32).getZExtValue();
    const clang::Expr *pointer = unmarked(call.getArg(call.getNumArgs() - 1));
    if (!pointer->getType()->isPointerType())
      return false;
    const clang::QualType pointee = pointer->getType()->getPointeeType();
    const clang::RecordDecl *record = pointee->getAsRecordDecl();
    return llvm::any_of(
        entry.requests, [&](const core::LibraryEntry::Request &each) {
          if (each.number != number ||
              (each.writes && pointee.isConstQualified()))
            return false;
          return record != nullptr
                     ? record->getName() == each.type &&
                           ast.getSourceManager().isInSystemHeader(
                               record->getLocation())
                     : each.type == "int" &&
                           clang::ASTContext::hasSameUnqualifiedType(
                               ast.getCorrespondingSignedType(pointee),
                               ast.IntTy);
        });
  }

  void use(const Within &within, const clang::FunctionDecl &callee,
           clang::SourceLocation at, Use kind, const clang::CallExpr *call) {
    if (callee.isDefined() || callee.isImplicit() || callee.isDeleted() ||
        callee.isDefaulted() || callee.isPureVirtual() ||
        callee.isDependentContext() ||
        llvm::isa<clang::CXXDeductionGuideDecl>(callee))
      return;
    if (cxx && (inCxxLibrary(callee) ||
                callee.isReplaceableGlobalAllocationFunction()))
      return;
    const std::string name = callee.getQualifiedNameAsString();
    const std::string key = rowName(callee);
    const unsigned arguments =
        call != nullptr ? call->getNumArgs() : callee.getNumParams();
    std::optional<core::LibraryMatch> row =
        core::LibrarySpec::shipped().lookup(key, arguments);
    if (row && isProgramsOwn(callee)) {
      unit.ownFunctions.insert(key);
      row = std::nullopt;
    }
    // A builtin with no row is the compiler's own (`__builtin_expect`).
    if (const unsigned builtin = callee.getBuiltinID(); builtin != 0 && !row) {
      const llvm::StringRef spelled =
          callee.getIdentifier() != nullptr ? callee.getName() : "";
      if (spelled.starts_with("__builtin_") || spelled.starts_with("__sync_") ||
          spelled.starts_with("__atomic_") || spelled.starts_with("_mm") ||
          !(ast.BuiltinInfo.isLibFunction(builtin) ||
            ast.BuiltinInfo.isPredefinedLibFunction(builtin)))
        return;
    }
    const auto contract = contracts.find(callee.getCanonicalDecl());
    const bool through = variadicPointer(callee, call);
    // §3.6: no contract can say what the pointer is. The function is
    // foreign as far as the unit can tell when a contract or a system
    // header declares it; one the program's own headers declare may be
    // another unit's, and in C its call is `variadic`'s as it was (RFC
    // 0041): the link still asks for a contract if no unit defines it.
    const bool asked = row && row->entry != nullptr &&
                       !row->entry->requests.empty() && through &&
                       !answersRequest(*row->entry, *call);
    if (through && (!row || asked) &&
        (contract == contracts.end() || !contract->second.format) &&
        !callee.hasAttr<clang::FormatAttr>() &&
        (within.safe || within.surveyed)) {
      const bool foreign =
          cxx || contract != contracts.end() ||
          ast.getSourceManager().isInSystemHeader(callee.getLocation());
      rules.owner(within.function, within.surveyed);
      // RFC 0041 amendment 34: what the call itself shows that it is.
      const std::string format =
          asked || call == nullptr ? "" : formatOfCall(callee, *call);
      const std::string described =
          "declare '" + name + "' with '__attribute__((" + format +
          "))', and the compiler compares each call with its format";
      if (!format.empty() && rules.fixes != nullptr)
        wantFormat(callee, format, at, ast.getSourceManager(), *rules.fixes);
      std::string foreignHint =
          "make the call in a function that is not safe (WEAVEC_GUARDED), "
          "which the audit lists";
      if (asked)
        foreignHint =
            "the requests with a contract take the address of an object of "
            "their type ('int', 'struct winsize', 'struct flock', 'struct "
            "ifreq'); make any other in a function that is not safe "
            "(WEAVEC_GUARDED), which the audit lists";
      else if (!format.empty())
        foreignHint = described;
      if (foreign)
        rules.report(at, rule::ForeignCall,
                     "a pointer is passed to '" + name +
                         "' through '...', where no contract says what is "
                         "done with it",
                     foreignHint);
      else
        rules.report(
            at, rule::Variadic,
            "a pointer is passed to '" + name +
                "' through '...', and nothing says how it is read",
            !format.empty()
                ? described
                : "give the declaration a format attribute if it reads a "
                  "printf or scanf format, call a variant that takes its "
                  "arguments by type, or make the call in a function "
                  "that is not safe (WEAVEC_GUARDED)");
      rules.owner(nullptr, false);
      return;
    }
    if (row && row->entry != nullptr) {
      Place place = placeOf(callee.getLocation());
      place.line = row->entry->line;
      place.column = 0;
      covered(within, row->entry->name, "table", place, "", false);
      if (call != nullptr)
        keptLocals(within, callee, nullptr, row->entry, *call);
      return;
    }
    if (contract != contracts.end()) {
      const auto stated = unit.contracts.find(contract->second.key);
      covered(within, name, "declared",
              placeOf(contract->second.declaration->getLocation()),
              stated != unit.contracts.end() ? stated->second.row : "", false);
      if (within.safe && call != nullptr)
        callbacks(within, *contract->second.declaration, *call);
      if (call != nullptr)
        keptLocals(within, callee, contract->second.declaration, nullptr,
                   *call);
      return;
    }
    const std::string symbol = symbolOf(callee);
    const llvm::StringRef how = kind == Use::Call ? "call" : "address";
    if (!crossesFunction(callee, ast) && !through) {
      if (within.safe)
        list(unit.uncrossed, uncrossedAt, within, name, symbol, how, at, "");
      return;
    }
    if (within.safe || within.surveyed)
      list(unit.expects, expectsAt, within, name, symbol, how, at,
           proposeContract(callee));
    else
      list(unit.unchecked, uncheckedAt, within, name, symbol, how, at,
           proposeContract(callee));
  }

  void global(const Within &within, const clang::VarDecl &variable,
              clang::SourceLocation at) {
    if (!variable.hasGlobalStorage() || !variable.isExternallyVisible() ||
        variable.hasDefinition() != clang::VarDecl::DeclarationOnly ||
        variable.getDeclContext()->isDependentContext() ||
        (cxx && inCxxLibrary(variable)))
      return;
    const std::string name = variable.getQualifiedNameAsString();
    if (variable.getIdentifier() != nullptr &&
        core::LibrarySpec::shipped().global(variable.getName())) {
      covered(within, name, "table", placeOf(variable.getLocation()), "", true);
      return;
    }
    if (const auto contract = globals.find(variable.getCanonicalDecl());
        contract != globals.end()) {
      covered(within, name, "declared",
              placeOf(contract->second->getLocation()), "", true);
      return;
    }
    const std::string symbol = symbolOf(variable);
    if (!pointerCrosses(variable.getType(), ast)) {
      if (within.safe)
        list(unit.uncrossed, uncrossedAt, within, name, symbol, "global", at,
             "");
      return;
    }
    clang::PrintingPolicy policy(ast.getPrintingPolicy());
    std::string declarator = name;
    variable.getType().getAsStringInternal(declarator, policy);
    const std::string proposal = "WEAVEC_FOREIGN extern " + declarator + ";";
    if (within.safe || within.surveyed)
      list(unit.expects, expectsAt, within, name, symbol, "global", at,
           proposal);
    else
      list(unit.unchecked, uncheckedAt, within, name, symbol, "global", at,
           proposal);
  }

  //===--------------------------------------------------------------------===//
  // Callbacks (§3.5)
  //===--------------------------------------------------------------------===//

  /// The prototype a function-pointer parameter's declarator writes, with
  /// its parameters' names.
  static clang::FunctionProtoTypeLoc prototypeOf(clang::TypeLoc at) {
    for (unsigned depth = 0; depth < 8 && !at.isNull(); ++depth) {
      at = at.getUnqualifiedLoc();
      if (const auto found = at.getAs<clang::FunctionProtoTypeLoc>())
        return found;
      if (const auto pointer = at.getAs<clang::PointerTypeLoc>()) {
        at = pointer.getPointeeLoc();
      } else if (const auto paren = at.getAs<clang::ParenTypeLoc>()) {
        at = paren.getInnerLoc();
      } else if (const auto attributed = at.getAs<clang::AttributedTypeLoc>()) {
        at = attributed.getModifiedLoc();
      } else if (const auto named = at.getAs<clang::TypedefTypeLoc>()) {
        const clang::TypeSourceInfo *written =
            named.getDecl()->getTypeSourceInfo();
        if (written == nullptr)
          break;
        at = written->getTypeLoc();
      } else if (const auto elaborated = at.getNextTypeLoc();
                 !elaborated.isNull() && elaborated != at) {
        at = elaborated;
      } else {
        break;
      }
    }
    return {};
  }

  /// A bound annotation of `type` as `name(index of the parameter it
  /// names)`, or with the argument's text when it names none.
  template <typename Names>
  std::string boundOf(clang::QualType type, const Names &indexOf) const {
    for (const TypeAnnotation &annotation : annotationsOf(type, ast)) {
      const llvm::StringRef name = annotation.name;
      if (isParameters(name) || name == BorrowedAnnotation ||
          name == OwnedAnnotation || name == SendsAnnotation)
        continue;
      const int index = indexOf(annotation.argument);
      return (name + "(" +
              (index >= 0 ? "#" + std::to_string(index) : annotation.argument) +
              ")")
          .str();
    }
    return {};
  }

  /// The macro an annotation is written with, and its argument.
  static std::string spelled(llvm::StringRef annotation,
                             llvm::StringRef argument) {
    std::string macro = "WEAVEC_" + annotation.drop_front(7).upper();
    if (annotation == NullTerminatedAnnotation ||
        annotation == NullTerminatedOrNullAnnotation)
      return macro;
    return macro + "(" + argument.str() + ")";
  }

  /// The local whose address `argument` is, as the error names it: `&local`,
  /// `&local.member`, `&local.array[i]`, a local array (or an array member
  /// of a local) where it becomes a pointer, or a compound literal written
  /// in a function, which is a local with no name. A static local outlives
  /// the function. Empty for anything else.
  static std::string localAddressed(const clang::Expr *argument) {
    argument = argument->IgnoreParenCasts();
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(argument)) {
      if (address->getOpcode() != clang::UO_AddrOf)
        return {};
      argument = address->getSubExpr()->IgnoreParenCasts();
    } else if (!argument->getType()->isArrayType()) {
      return {};
    }
    for (unsigned depth = 0; depth < 32; ++depth) {
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(argument)) {
        if (member->isArrow())
          return {};
        argument = member->getBase()->IgnoreParenCasts();
      } else if (const auto *element =
                     llvm::dyn_cast<clang::ArraySubscriptExpr>(argument)) {
        const clang::Expr *base = element->getBase()->IgnoreParenImpCasts();
        if (!base->getType()->isArrayType())
          return {};
        argument = base;
      } else {
        break;
      }
    }
    if (const auto *literal =
            llvm::dyn_cast<clang::CompoundLiteralExpr>(argument))
      return literal->isFileScope() ? std::string() : "a compound literal";
    const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(argument);
    const auto *variable =
        reference != nullptr
            ? llvm::dyn_cast<clang::VarDecl>(reference->getDecl())
            : nullptr;
    return variable != nullptr && variable->hasLocalStorage()
               ? "'" + variable->getNameAsString() + "'"
               : std::string();
  }

  /// §5.1, (F3): a foreign function that keeps a pointer (a contract's
  /// `WEAVEC_ESCAPES` parameter, a row's `kept`) is not given the address
  /// of a local. At a call of the program's own function Safe C places
  /// such a local in typed memory for its scope (RFC 0048), and the code
  /// that uses the pointer later is checked; what foreign code does with
  /// it after the scope ends nothing checks, so here it is `escape`. Safe
  /// C++'s flow rules say the same of every kept parameter.
  void keptLocals(const Within &within, const clang::FunctionDecl &callee,
                  const clang::FunctionDecl *contract,
                  const core::LibraryEntry *row, const clang::CallExpr &call) {
    if (cxx || !(within.safe || within.surveyed))
      return;
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      bool keeps = false;
      if (contract != nullptr && i < contract->getNumParams())
        keeps = hasAnnotation(
            annotationsOf(contract->getParamDecl(i)->getType(), ast),
            EscapesAnnotation);
      else if (row != nullptr)
        if (const core::LibraryParam *parameter = row->param(i))
          keeps = parameter->kept;
      if (!keeps)
        continue;
      const std::string local = localAddressed(call.getArg(i));
      if (local.empty())
        continue;
      rules.owner(within.function, within.surveyed);
      rules.report(call.getArg(i)->getExprLoc(), rule::Escape,
                   "the address of " + local + " is given to '" +
                       callee.getNameAsString() + "', which keeps it, and " +
                       (local.front() == '\'' ? local : "the literal") +
                       " ends with its scope",
                   "code WeaveC did not compile is not checked when it uses "
                   "the pointer later: give it an object that outlives the "
                   "call (a global, a static local, a block the program "
                   "allocates and releases after the library lets go)");
      rules.owner(nullptr, false);
    }
  }

  void callbacks(const Within &within, const clang::FunctionDecl &contract,
                 const clang::CallExpr &call) {
    for (unsigned i = 0; i < contract.getNumParams() && i < call.getNumArgs();
         ++i) {
      const clang::ParmVarDecl *parameter = contract.getParamDecl(i);
      if (!parameter->getType()->isFunctionPointerType() ||
          parameter->getTypeSourceInfo() == nullptr)
        continue;
      const clang::FunctionProtoTypeLoc prototype =
          prototypeOf(parameter->getTypeSourceInfo()->getTypeLoc());
      if (prototype.isNull())
        continue;
      const clang::Expr *argument = call.getArg(i)->IgnoreParenImpCasts();
      if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(argument);
          address != nullptr && address->getOpcode() == clang::UO_AddrOf)
        argument = address->getSubExpr()->IgnoreParenImpCasts();
      const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(argument);
      const auto *passed =
          reference != nullptr
              ? llvm::dyn_cast<clang::FunctionDecl>(reference->getDecl())
              : nullptr;
      if (passed == nullptr ||
          passed->getNumParams() != prototype.getNumParams())
        continue;
      const auto statedIndex = [&](llvm::StringRef name) {
        for (unsigned j = 0; j < prototype.getNumParams(); ++j)
          if (prototype.getParam(j) != nullptr &&
              prototype.getParam(j)->getName() == name)
            return static_cast<int>(j);
        return -1;
      };
      // The declaration of the function passed that says most.
      const clang::FunctionDecl *declared = passed;
      const auto passedIndex = [&](llvm::StringRef name) {
        for (unsigned j = 0; j < declared->getNumParams(); ++j)
          if (declared->getParamDecl(j)->getName() == name)
            return static_cast<int>(j);
        return -1;
      };
      for (unsigned j = 0; j < prototype.getNumParams(); ++j) {
        if (prototype.getParam(j) == nullptr)
          continue;
        const clang::QualType statedType = prototype.getParam(j)->getType();
        const std::string stated = boundOf(statedType, statedIndex);
        if (stated.empty())
          continue;
        bool agrees = false;
        for (const clang::FunctionDecl *each : passed->redecls()) {
          declared = each;
          if (boundOf(each->getParamDecl(j)->getType(), passedIndex) == stated)
            agrees = true;
        }
        if (agrees)
          continue;
        declared = passed->getFirstDecl();
        // What to write on the function's parameter: the contract's
        // annotation, naming the function's own parameter.
        std::string written;
        if (const std::vector<TypeAnnotation> annotations =
                annotationsOf(statedType, ast);
            !annotations.empty()) {
          const TypeAnnotation &annotation = annotations.front();
          const int index = statedIndex(annotation.argument);
          std::string named = annotation.argument;
          if (index >= 0 && std::cmp_less(index, declared->getNumParams()) &&
              !declared->getParamDecl(static_cast<unsigned>(index))
                   ->getName()
                   .empty())
            named = declared->getParamDecl(static_cast<unsigned>(index))
                        ->getName()
                        .str();
          written = spelled(annotation.name, named);
        }
        const clang::ParmVarDecl *target = declared->getParamDecl(j);
        if (rules.fixes != nullptr && target->getLocation().isValid() &&
            !target->getName().empty()) {
          Want wanted;
          wanted.kind = Want::Kind::Write;
          wanted.declaration = target;
          wanted.level = "certain";
          wanted.aspect = "bound";
          wanted.fact = written;
          wanted.macros = true;
          wanted.insertions.emplace_back(target->getLocation(), written + " ");
          wanted.description = written + " " + target->getNameAsString();
          rules.fixes->want(call.getArg(i)->getExprLoc(), std::move(wanted));
        }
        rules.owner(within.function, false);
        rules.report(call.getArg(i)->getExprLoc(), rule::CallArgs,
                     "'" + passed->getNameAsString() + "' is passed where '" +
                         contract.getNameAsString() + "' declares '" + written +
                         "' for parameter " + std::to_string(j + 1) +
                         ", and declares none",
                     "declare '" + written + "' on parameter " +
                         std::to_string(j + 1) + " of '" +
                         passed->getNameAsString() +
                         "': foreign code calls it with what the contract "
                         "says");
        rules.owner(nullptr, false);
      }
    }
  }

  void finish() {
    // A contract nothing in the unit calls is listed too: the audit counts
    // the program's contracts, not only those a unit happens to use.
    for (const auto &[key, contract] : unit.contracts)
      if (!foreignAt.contains(key.str()) &&
          llvm::none_of(unit.foreign, [&](const ForeignFunction &each) {
            return each.contract == "declared" && each.file == contract.file &&
                   each.line == contract.line;
          }))
        unit.foreign.push_back({.function = key.str(),
                                .contract = "declared",
                                .file = contract.file,
                                .line = contract.line,
                                .column = contract.column,
                                .row = contract.row,
                                .safeCalls = 0,
                                .guardedCalls = 0,
                                .global = false});
  }
};

} // namespace

void checkForeign(clang::ASTContext &ast, SafeUnit &unit,
                  const ForeignRules &rules) {
  Foreign(ast, unit, rules).run();
}

} // namespace weavec::frontend
