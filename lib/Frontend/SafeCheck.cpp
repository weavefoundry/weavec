//===- SafeCheck.cpp - Safe C's rules and its bounds table ----------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0041 §3, §8. Every rule is decided inside one function from the
// declarations it can see. A rule rejects a construct; each error names the
// rule and comes with a note saying what to write instead, so that an agent
// can act on it. What the rules leave to run time (an index against a
// count) the guard passes check (GuardSafe.cpp).
//
//===----------------------------------------------------------------------===//

#include "weavec/Frontend/SafeCheck.h"

#include "CodeVisitor.h"
#include "SafeChanges.h"
#include "SafeCheckImpl.h"
#include "SafeCxxKinds.h"
#include "SafePositions.h"
#include "SafeThreads.h"
#include "SafeTypes.h"
#include "SafeValues.h"
#include "weavec/Core/LibrarySpec.h"
#include "weavec/Frontend/Command.h"
#include "weavec/Frontend/Definitions.h"
#include "weavec/Frontend/UnsafeRegions.h"

#include "clang/AST/ASTConsumer.h"
#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Expr.h"
#include "clang/AST/FormatString.h"
#include "clang/AST/InferAlloc.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/ParentMapContext.h"
#include "clang/AST/RecordLayout.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Stmt.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/DiagnosticSema.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Lex/Lexer.h"
#include "clang/Lex/MacroInfo.h"
#include "clang/Lex/Pragma.h"
#include "clang/Lex/Preprocessor.h"
#include "clang/Sema/Sema.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringExtras.h"

#include <list>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace weavec::frontend {

namespace {

/// The rules' identifiers (§3), printed with every error.
namespace rule {
constexpr llvm::StringLiteral IndexSingle = "index-single";
/// RFC 0056 §8: before a rule's name, a pointer whose bound is found where
/// `-fweavec-safe-bounds=declared` reports the rule: recorded, not printed.
constexpr llvm::StringLiteral Found = "found:";
constexpr llvm::StringLiteral IntToPointer = "int-to-pointer";
constexpr llvm::StringLiteral PointerCast = "pointer-cast";
constexpr llvm::StringLiteral PointerBytes = "pointer-bytes";
constexpr llvm::StringLiteral UnionPointer = "union-pointer";
constexpr llvm::StringLiteral Escape = "escape";
constexpr llvm::StringLiteral CallArgs = "call-args";
constexpr llvm::StringLiteral Variadic = "variadic";
constexpr llvm::StringLiteral NoAsm = "no-asm";
constexpr llvm::StringLiteral UnsafeBlock = "unsafe-block";
constexpr llvm::StringLiteral BadAnnotation = "bad-annotation";
// RFC 0046 §10.
constexpr llvm::StringLiteral NotModeled = "not-modeled";
// RFC 0042 §3.
constexpr llvm::StringLiteral CountedPair = "counted-pair";
constexpr llvm::StringLiteral StringIndex = "string-index";
constexpr llvm::StringLiteral StringWrite = "string-write";
constexpr llvm::StringLiteral FieldAddress = "field-address";
} // namespace rule

/// Origins of a value: the borrowed parameters it may derive from, the
/// `WEAVEC_BORROWED` fields it was loaded from, and the local aggregates
/// holding borrowed pointers it is or points into.
using Origins = llvm::SmallPtrSet<const clang::NamedDecl *, 2>;

} // namespace

unsigned objectArguments(const clang::CallExpr &call) {
  const auto *method =
      llvm::isa<clang::CXXOperatorCallExpr>(call)
          ? llvm::dyn_cast_or_null<clang::CXXMethodDecl>(call.getDirectCallee())
          : nullptr;
  return method != nullptr && !method->isExplicitObjectMemberFunction() ? 1 : 0;
}

/// The one of `origins` that an error names: the first in the text, whatever
/// their order in memory.
static const clang::NamedDecl &firstOf(const Origins &origins) {
  return **llvm::min_element(
      origins, [](const clang::NamedDecl *a, const clang::NamedDecl *b) {
        return a->getLocation().getRawEncoding() <
               b->getLocation().getRawEncoding();
      });
}

bool inSafeFile(const SafeUnit &unit, const clang::SourceManager &sources,
                clang::SourceLocation at) {
  if (unit.safeFiles.empty() || at.isInvalid())
    return false;
  at = sources.getExpansionLoc(at);
  const auto found = unit.safeFiles.find(sources.getFileID(at).getHashValue());
  return found != unit.safeFiles.end() &&
         sources.getFileOffset(at) >= found->second;
}

namespace {

/// RFC 0047 §6: `#pragma weavec safe`.
class SafeFilePragma final : public clang::PragmaHandler {
public:
  explicit SafeFilePragma(std::shared_ptr<SafeUnit> unit)
      : PragmaHandler(SafeFilePragmaNamespace), unit(std::move(unit)) {}

  void HandlePragma(clang::Preprocessor &preprocessor,
                    clang::PragmaIntroducer introducer,
                    clang::Token &first) override {
    clang::Token token;
    preprocessor.Lex(token);
    const clang::IdentifierInfo *word = token.getIdentifierInfo();
    const clang::SourceManager &sources = preprocessor.getSourceManager();
    if (word != nullptr && word->getName() == SafeFilePragmaWord) {
      const clang::SourceLocation at = sources.getExpansionLoc(introducer.Loc);
      unit->safeFiles.try_emplace(sources.getFileID(at).getHashValue(),
                                  sources.getFileOffset(at));
      if (sources.isInMainFile(at))
        unit->safeSource = true;
      // RFC 0066 §5: what follows in a header of WeaveC's own is checked as
      // the program's code is, though the header is a system one.
      if (sources.isInSystemHeader(at))
        preprocessor.getSourceManager().AddLineNote(
            at, sources.getPresumedLineNumber(at) + 1, /*FilenameID=*/-1,
            /*IsFileEntry=*/false, /*IsFileExit=*/false, clang::SrcMgr::C_User);
    } else {
      clang::DiagnosticsEngine &diagnostics = preprocessor.getDiagnostics();
      diagnostics.Report(
          first.getLocation(),
          diagnostics.getCustomDiagID(clang::DiagnosticsEngine::Error,
                                      "'#pragma weavec' takes 'safe' "
                                      "(WEAVEC_SAFE_FILE) [weavec-safe:%0]"))
          << "bad-annotation";
    }
    while (token.isNot(clang::tok::eod))
      preprocessor.Lex(token);
  }

private:
  std::shared_ptr<SafeUnit> unit;
};

} // namespace

void addSafeFilePragma(const clang::CompilerInstance &compiler,
                       std::shared_ptr<SafeUnit> unit) {
  if (compiler.hasPreprocessor())
    compiler.getPreprocessor().AddPragmaHandler(
        new SafeFilePragma(std::move(unit)));
}

bool onlyCompared(const clang::CastExpr &cast, clang::ASTContext &ast) {
  const clang::Expr *at = &cast;
  while (true) {
    const auto parents = ast.getParents(*at);
    if (parents.size() != 1)
      return false;
    if (const auto *op = parents[0].get<clang::BinaryOperator>())
      return op->isEqualityOp();
    at = parents[0].get<clang::Expr>();
    if (at == nullptr ||
        !(llvm::isa<clang::ParenExpr>(at) || llvm::isa<clang::CastExpr>(at)) ||
        !at->getType()->isPointerType())
      return false;
  }
}

std::vector<TypeAnnotation> annotationsOf(clang::QualType type,
                                          const clang::ASTContext &ast) {
  std::vector<TypeAnnotation> found;
  // (The type of a parameter that a call goes beyond: `printf("%s", f())`.)
  if (type.isNull())
    return found;
  clang::QualType current = type;
  for (unsigned depth = 0; depth < 16; ++depth) {
    if (const auto *attributed =
            llvm::dyn_cast<clang::AttributedType>(current.getTypePtr())) {
      if (const auto *annotate =
              llvm::dyn_cast_or_null<clang::AnnotateTypeAttr>(
                  attributed->getAttr());
          annotate != nullptr &&
          annotate->getAnnotation().starts_with("weavec.")) {
        TypeAnnotation annotation{.name = annotate->getAnnotation(),
                                  .argument = {}};
        if (annotate->args_size() != 0)
          if (const auto *text = llvm::dyn_cast<clang::StringLiteral>(
                  (*annotate->args_begin())->IgnoreParenCasts()))
            annotation.argument = text->getString().str();
        found.push_back(std::move(annotation));
      }
    }
    if (const auto *counted =
            llvm::dyn_cast<clang::CountAttributedType>(current.getTypePtr())) {
      std::string field;
      if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(
              counted->getCountExpr()->IgnoreParenImpCasts()))
        field = reference->getDecl()->getName().str();
      llvm::StringRef name = CountedByAnnotation;
      if (counted->isCountInBytes())
        name =
            counted->isOrNull() ? SizedByOrNullAnnotation : SizedByAnnotation;
      else if (counted->isOrNull())
        name = CountedByOrNullAnnotation;
      found.push_back({.name = name, .argument = field});
    }
    const clang::QualType next = current.getSingleStepDesugaredType(ast);
    if (next == current)
      break;
    current = next;
  }
  return found;
}

std::optional<unsigned> resultsIf(llvm::StringRef condition,
                                  const clang::ASTContext &ast) {
  constexpr unsigned Other = ResultNegative | ResultPositive;
  condition = condition.trim();
  const bool negated = condition.consume_front("!");
  condition = condition.ltrim();
  // (`return`, and not `returned`.)
  if (!condition.consume_front("return") ||
      (!condition.empty() &&
       clang::isAsciiIdentifierContinue(
           static_cast<unsigned char>(condition.front()))))
    return std::nullopt;
  condition = condition.trim();
  if (condition.empty())
    return negated ? ResultZero : Other;
  if (negated)
    return std::nullopt;
  unsigned results = 0;
  if (condition.consume_front("=="))
    results = ResultZero;
  else if (condition.consume_front("!="))
    results = Other;
  else if (condition.consume_front("<="))
    results = ResultNegative | ResultZero;
  else if (condition.consume_front(">="))
    results = ResultZero | ResultPositive;
  else if (condition.consume_front("<"))
    results = ResultNegative;
  else if (condition.consume_front(">"))
    results = ResultPositive;
  else
    return std::nullopt;
  condition = condition.trim();
  if (condition == "true")
    return results == ResultZero || results == Other
               ? std::optional(ResultAny & ~results)
               : std::nullopt;
  if (condition == "0" || condition == "NULL" || condition == "nullptr" ||
      condition == "false")
    return results;
  // An enumerator that is zero (`return == LIST_OK`).
  const auto name = ast.Idents.find(condition);
  if (name == ast.Idents.end())
    return std::nullopt;
  for (const clang::NamedDecl *each :
       ast.getTranslationUnitDecl()->lookup(name->second))
    if (const auto *constant = llvm::dyn_cast<clang::EnumConstantDecl>(each))
      return constant->getInitVal().isZero() ? std::optional(results)
                                             : std::nullopt;
  return std::nullopt;
}

std::optional<unsigned> ownedIf(clang::QualType type,
                                const clang::ASTContext &ast) {
  if (!type->isPointerType() && !type->isRecordType())
    return std::nullopt;
  for (const TypeAnnotation &annotation : annotationsOf(type, ast))
    if (annotation.name == OwnedAnnotation && !annotation.argument.empty())
      return resultsIf(annotation.argument, ast);
  return std::nullopt;
}

/// Replaces `<name><char>` by the alias every reader knows.
static void useAlias(std::string &text, llvm::StringRef name,
                     llvm::StringRef alias) {
  const std::string from = (name + "<char>").str();
  for (std::size_t at = 0; (at = text.find(from, at)) != std::string::npos;
       at += alias.size())
    text.replace(at, from.size(), alias);
}

std::string shownType(clang::QualType type, const clang::ASTContext &ast) {
  type = type.getUnqualifiedType();
  std::string text = type.getAsString(ast.getPrintingPolicy());
  // (An annotation of ours says nothing without its argument, which Clang does
  // not print.)
  const llvm::StringRef noted = "[[clang::annotate_type(...)]]";
  for (std::size_t at = text.find(noted); at != std::string::npos;
       at = text.find(noted, at)) {
    const bool spaced = at != 0 && text[at - 1] == ' ';
    text.erase(spaced ? at - 1 : at, noted.size() + (spaced ? 1 : 0));
  }
  // `__remove_reference_t<...>`, `_NonArray<...>`: a name reserved for the
  // library says nothing to the reader.
  const auto reserved = [](llvm::StringRef each) {
    return each.size() > 1 && each[0] == '_' &&
           (each[1] == '_' || llvm::isUpper(each[1]));
  };
  llvm::SmallVector<llvm::StringRef, 8> words;
  llvm::SplitString(text, words, " <>,:*&()[]");
  // (And one the library wrote in its own namespace, `unique_ptr<T>`, is
  // written out.)
  const auto *alias = type->getAs<clang::TypedefType>();
  const clang::NamedDecl *named =
      alias != nullptr ? static_cast<const clang::NamedDecl *>(alias->getDecl())
                       : type->getAsTagDecl();
  const bool unqualified =
      named != nullptr && isStandard(*named) &&
      !llvm::StringRef(text).split('<').first.contains("::");
  if (llvm::any_of(words, reserved) || unqualified ||
      llvm::StringRef(text).starts_with("typename "))
    text = type.getCanonicalType().getUnqualifiedType().getAsString(
        ast.getPrintingPolicy());
  useAlias(text, "std::basic_string", "std::string");
  useAlias(text, "std::basic_string_view", "std::string_view");
  return text;
}

bool hasAnnotation(llvm::ArrayRef<TypeAnnotation> annotations,
                   llvm::StringRef name) {
  return llvm::any_of(annotations, [&](const TypeAnnotation &annotation) {
    return annotation.name == name ||
           (annotation.name == KeptByAnnotation && name == EscapesAnnotation);
  });
}

/// The parameters of the function type that `type` is written as or points to,
/// also where a typedef writes it.
static clang::FunctionProtoTypeLoc writtenParameters(clang::TypeLoc type) {
  while (!type.isNull()) {
    if (auto function = type.getAs<clang::FunctionProtoTypeLoc>())
      return function;
    if (auto named = type.getAs<clang::TypedefTypeLoc>()) {
      const clang::TypeSourceInfo *written =
          named.getDecl()->getTypeSourceInfo();
      type = written == nullptr ? clang::TypeLoc() : written->getTypeLoc();
    } else if (auto pointer = type.getAs<clang::PointerTypeLoc>()) {
      type = pointer.getPointeeLoc();
    } else if (auto array = type.getAs<clang::ArrayTypeLoc>()) {
      type = array.getElementLoc();
    } else {
      type = type.getNextTypeLoc();
    }
  }
  return {};
}

llvm::StringRef parameterName(const clang::FunctionDecl &function,
                              unsigned index) {
  const llvm::StringRef own = index < function.getNumParams()
                                  ? function.getParamDecl(index)->getName()
                                  : llvm::StringRef();
  if (!own.empty() || function.getTypeSourceInfo() == nullptr ||
      !function.getFunctionTypeLoc().isNull())
    return own;
  // (`static Handler start;`: a typedef has them, or the definition.)
  const clang::FunctionProtoTypeLoc written =
      writtenParameters(function.getTypeSourceInfo()->getTypeLoc());
  if (!written.isNull() && index < written.getNumParams() &&
      written.getParam(index) != nullptr &&
      !written.getParam(index)->getName().empty())
    return written.getParam(index)->getName();
  const clang::FunctionDecl *definition = function.getDefinition();
  return definition == nullptr || definition == &function ||
                 index >= definition->getNumParams()
             ? llvm::StringRef()
             : definition->getParamDecl(index)->getName();
}

/// The parameter of `function` that `keeper` names.
static std::optional<unsigned> keeperNamed(const clang::FunctionDecl &function,
                                           llvm::StringRef keeper) {
  if (keeper.empty())
    return std::nullopt;
  for (unsigned i = 0; i < function.getNumParams(); ++i)
    if (parameterName(function, i) == keeper)
      return i;
  // (The rules found it in the definition, whose names may be others.)
  const clang::FunctionDecl *definition = function.getDefinition();
  if (definition != nullptr && definition != &function)
    for (const clang::ParmVarDecl *each : definition->parameters())
      if (each->getName() == keeper &&
          parameterName(function, each->getFunctionScopeIndex()).empty())
        return each->getFunctionScopeIndex();
  return std::nullopt;
}

/// Where the `WEAVEC_KEPT_BY`s of `says` keep a parameter, if there are any;
/// `named` finds the parameters that they name.
static std::optional<Keepers>
keepersIn(llvm::ArrayRef<TypeAnnotation> says,
          llvm::function_ref<std::optional<unsigned>(llvm::StringRef)> named) {
  std::optional<Keepers> keepers;
  for (const TypeAnnotation &each : says) {
    if (each.name != KeptByAnnotation)
      continue;
    if (!keepers)
      keepers.emplace();
    if (const std::optional<unsigned> keeper =
            named(llvm::StringRef(each.argument).trim());
        !keeper)
      keepers->anywhere = true;
    else if (!keepers->says(*keeper))
      keepers->in.push_back(*keeper);
  }
  return keepers;
}

std::optional<Keepers> keeperOf(const clang::FunctionDecl &function,
                                unsigned index, const clang::ASTContext &ast) {
  if (index >= function.getNumParams())
    return std::nullopt;
  return keepersIn(
      annotationsOf(function.getParamDecl(index)->getType(), ast),
      [&](llvm::StringRef name) { return keeperNamed(function, name); });
}

bool escapesAnywhere(clang::QualType type, const clang::ASTContext &ast) {
  return llvm::any_of(annotationsOf(type, ast), [](const TypeAnnotation &each) {
    return each.name == EscapesAnnotation;
  });
}

std::optional<Keepers> keptThrough(clang::QualType type,
                                   const clang::Decl *declared, unsigned index,
                                   const clang::ASTContext &ast) {
  if (type->isPointerType())
    type = type->getPointeeType();
  const auto *prototype = type->getAs<clang::FunctionProtoType>();
  if (prototype == nullptr || index >= prototype->getNumParams())
    return std::nullopt;
  const std::vector<TypeAnnotation> says =
      annotationsOf(prototype->getParamType(index), ast);
  if (!hasAnnotation(says, EscapesAnnotation) ||
      hasAnnotation(says, OwnedAnnotation))
    return std::nullopt;
  const auto *declarator =
      llvm::dyn_cast_or_null<clang::DeclaratorDecl>(declared);
  if (escapesAnywhere(prototype->getParamType(index), ast) ||
      declarator == nullptr || declarator->getTypeSourceInfo() == nullptr)
    return Keepers::unknown();
  const clang::FunctionProtoTypeLoc written =
      writtenParameters(declarator->getTypeSourceInfo()->getTypeLoc());
  if (written.isNull() || written.getNumParams() != prototype->getNumParams())
    return Keepers::unknown();
  return keepersIn(says, [&](llvm::StringRef name) -> std::optional<unsigned> {
    for (unsigned i = 0; i < written.getNumParams(); ++i)
      if (const clang::ParmVarDecl *each = written.getParam(i);
          each != nullptr && !name.empty() && each->getName() == name)
        return i;
    return std::nullopt;
  });
}

/// What declares the function, or the pointer to one, that `function` names.
static const clang::ValueDecl *declaredFunction(const clang::Expr &function) {
  const clang::Expr *place = &function;
  while (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(place))
    place = element->getBase()->IgnoreParenImpCasts();
  if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(place))
    return named->getDecl();
  const auto *member = llvm::dyn_cast<clang::MemberExpr>(place);
  return member == nullptr ? nullptr : member->getMemberDecl();
}

bool boundThrough(const clang::Decl *declared, unsigned index) {
  if (const auto *known = llvm::dyn_cast_or_null<clang::FunctionDecl>(declared))
    return index < known->getNumParams() &&
           known->getParamDecl(index)->hasAttr<clang::LifetimeBoundAttr>();
  const auto *declarator =
      llvm::dyn_cast_or_null<clang::DeclaratorDecl>(declared);
  if (declarator == nullptr || declarator->getTypeSourceInfo() == nullptr)
    return false;
  const clang::FunctionProtoTypeLoc written =
      writtenParameters(declarator->getTypeSourceInfo()->getTypeLoc());
  return !written.isNull() && index < written.getNumParams() &&
         written.getParam(index) != nullptr &&
         written.getParam(index)->hasAttr<clang::LifetimeBoundAttr>();
}

bool boundThrough(const clang::Expr &function, unsigned index) {
  const clang::Expr *e = unmarked(&function)->IgnoreParenImpCasts();
  if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
      op != nullptr && (op->getOpcode() == clang::UO_Deref ||
                        op->getOpcode() == clang::UO_AddrOf))
    return boundThrough(*op->getSubExpr(), index);
  if (const auto *either =
          llvm::dyn_cast<clang::AbstractConditionalOperator>(e))
    return boundThrough(*either->getTrueExpr(), index) ||
           boundThrough(*either->getFalseExpr(), index);
  return boundThrough(declaredFunction(*e), index);
}

std::optional<DeclaredSize> sizeOfResult(const clang::CallExpr &call,
                                         const clang::ASTContext &ast) {
  const clang::QualType result = call.getCallReturnType(ast);
  if (!result->isPointerType() || builtinCalled(call) != 0 ||
      llvm::any_of(call.arguments(), [](const clang::Expr *each) {
        return !each->getType()->isScalarType();
      }))
    return std::nullopt;
  for (const TypeAnnotation &says : annotationsOf(result, ast)) {
    const bool sized =
        says.name == SizedByAnnotation || says.name == SizedByOrNullAnnotation;
    if (!sized && says.name != CountedByAnnotation &&
        says.name != CountedByOrNullAnnotation)
      continue;
    DeclaredSize size;
    if (!sized) {
      if (result->getPointeeType()->isIncompleteType())
        return std::nullopt;
      size.element = static_cast<std::uint64_t>(
          ast.getTypeSizeInChars(result->getPointeeType()).getQuantity());
    }
    const llvm::StringRef name = llvm::StringRef(says.argument).trim();
    if (!name.getAsInteger(0, size.constant))
      return size;
    const auto named = [&](const clang::ParmVarDecl *each) {
      return each != nullptr && each->getName() == name;
    };
    const clang::ValueDecl *declared =
        declaredFunction(*unmarked(call.getCallee())->IgnoreParenImpCasts());
    const auto found = [&](llvm::ArrayRef<clang::ParmVarDecl *> parameters) {
      const auto *at = llvm::find_if(parameters, named);
      if (at == parameters.end() ||
          std::cmp_greater_equal(at - parameters.begin(), call.getNumArgs()))
        return false;
      size.argument = static_cast<int>(at - parameters.begin());
      const clang::QualType counted =
          call.getArg(static_cast<unsigned>(size.argument))->getType();
      size.isSigned = counted->isSignedIntegerOrEnumerationType();
      return counted->isIntegerType();
    };
    if (const auto *known =
            llvm::dyn_cast_or_null<clang::FunctionDecl>(declared)) {
      for (const clang::FunctionDecl *each : known->redecls())
        if (found(each->parameters()))
          return size;
    } else if (const auto *declarator =
                   llvm::dyn_cast_or_null<clang::DeclaratorDecl>(declared);
               declarator != nullptr &&
               declarator->getTypeSourceInfo() != nullptr) {
      if (const clang::FunctionProtoTypeLoc written =
              writtenParameters(declarator->getTypeSourceInfo()->getTypeLoc());
          !written.isNull() && found(written.getParams()))
        return size;
    }
    return std::nullopt;
  }
  return std::nullopt;
}

std::optional<Keepers> keptThrough(const clang::Expr &function, unsigned index,
                                   const clang::ASTContext &ast) {
  const clang::Expr *e = unmarked(&function)->IgnoreParenImpCasts();
  if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
      op != nullptr && (op->getOpcode() == clang::UO_Deref ||
                        op->getOpcode() == clang::UO_AddrOf))
    return keptThrough(*op->getSubExpr(), index, ast);
  // (`(sorted ? insert : append)(list, text)`)
  if (const auto *either =
          llvm::dyn_cast<clang::AbstractConditionalOperator>(e)) {
    std::optional<Keepers> one =
        keptThrough(*either->getTrueExpr(), index, ast);
    const std::optional<Keepers> other =
        keptThrough(*either->getFalseExpr(), index, ast);
    if (!one || !other)
      return one ? one : other;
    one->anywhere = one->anywhere || other->anywhere;
    for (const unsigned keeper : other->in)
      if (!one->says(keeper))
        one->in.push_back(keeper);
    return one;
  }
  const clang::ValueDecl *declared = declaredFunction(*e);
  const auto *known = llvm::dyn_cast_or_null<clang::FunctionDecl>(declared);
  if (known == nullptr)
    return keptThrough(e->getType(), declared, index, ast);
  if (index >= known->getNumParams())
    return std::nullopt;
  const std::vector<TypeAnnotation> says =
      annotationsOf(known->getParamDecl(index)->getType(), ast);
  if (!hasAnnotation(says, EscapesAnnotation) ||
      hasAnnotation(says, OwnedAnnotation))
    return std::nullopt;
  return escapesAnywhere(known->getParamDecl(index)->getType(), ast)
             ? Keepers::unknown()
             : keeperOf(*known, index, ast);
}

std::optional<Keepers> keptAt(const clang::CallExpr &call, unsigned index,
                              const clang::ASTContext &ast) {
  std::optional<Keepers> at = keptThrough(*call.getCallee(), index, ast);
  if (at && llvm::any_of(at->in, [&](unsigned keeper) {
        return keeper >= call.getNumArgs();
      }))
    return Keepers::unknown();
  return at;
}

bool isParameters(llvm::StringRef name) {
  return name == EscapesAnnotation || name == KeptByAnnotation ||
         name == DropsAnnotation || name == PreservesAnnotation ||
         name == SharesAnnotation || name == LockedAnnotation ||
         name == UnsharedAnnotation;
}

/// RFC 0072 §4: a parameter in `SafeUnit::lends`.
static std::string lentKey(const clang::ParmVarDecl &parameter) {
  const auto *function =
      llvm::dyn_cast<clang::FunctionDecl>(parameter.getDeclContext());
  return (function == nullptr ? "" : function->getNameAsString()) + "#" +
         std::to_string(parameter.getFunctionScopeIndex());
}

/// Whether the annotations give the pointer bounds of more than one object.
static bool boundedBy(llvm::ArrayRef<TypeAnnotation> annotations) {
  return llvm::any_of(annotations, [](const TypeAnnotation &annotation) {
    return !isParameters(annotation.name) &&
           annotation.name != BorrowedAnnotation &&
           annotation.name != OwnedAnnotation;
  });
}

bool hasAnnotateAttr(const clang::Decl &declaration, llvm::StringRef name) {
  return llvm::any_of(declaration.specific_attrs<clang::AnnotateAttr>(),
                      [&](const clang::AnnotateAttr *attribute) {
                        return attribute->getAnnotation() == name;
                      });
}

/// Whether memory of `type` holds a pointer (a function pointer too).
static bool holdsPointers(clang::QualType type,
                          llvm::SmallPtrSetImpl<const clang::Type *> &seen) {
  const clang::Type *canonical = type.getCanonicalType().getTypePtr();
  if (!seen.insert(canonical).second)
    return false;
  if (canonical->isAnyPointerType() || canonical->isBlockPointerType() ||
      canonical->isMemberPointerType())
    return true;
  if (const auto *array = llvm::dyn_cast<clang::ArrayType>(canonical))
    return holdsPointers(array->getElementType(), seen);
  if (const auto *atomic = llvm::dyn_cast<clang::AtomicType>(canonical))
    return holdsPointers(atomic->getValueType(), seen);
  if (const auto *record = canonical->getAsRecordDecl()) {
    const clang::RecordDecl *definition = record->getDefinition();
    if (definition == nullptr)
      return false;
    return llvm::any_of(definition->fields(), [&](const clang::FieldDecl *f) {
      return holdsPointers(f->getType(), seen);
    });
  }
  return false;
}

static bool holdsPointers(clang::QualType type) {
  llvm::SmallPtrSet<const clang::Type *, 8> seen;
  return holdsPointers(type, seen);
}

/// Adds to `out` where the pointers of `type`, at byte `offset`, are, up to
/// MaxResultPointers of them.
static void pointersAt(clang::QualType type, std::uint64_t offset,
                       const clang::ASTContext &ast,
                       std::vector<std::uint64_t> &out, unsigned depth = 0) {
  constexpr std::size_t MaxResultPointers = 32;
  type = type.getCanonicalType();
  if (depth > 16 || out.size() >= MaxResultPointers || !holdsPointers(type))
    return;
  if (type->isAnyPointerType()) {
    if (!llvm::is_contained(out, offset))
      out.push_back(offset);
  } else if (const auto *array = ast.getAsConstantArrayType(type)) {
    const std::uint64_t stride = static_cast<std::uint64_t>(
        ast.getTypeSizeInChars(array->getElementType()).getQuantity());
    for (std::uint64_t i = 0;
         i < array->getZExtSize() && out.size() < MaxResultPointers; ++i)
      pointersAt(array->getElementType(), offset + (i * stride), ast, out,
                 depth + 1);
  } else if (const auto *record = type->getAsRecordDecl()) {
    const clang::ASTRecordLayout &layout =
        ast.getASTRecordLayout(record->getDefinition());
    for (const clang::FieldDecl *field : record->getDefinition()->fields())
      pointersAt(field->getType(),
                 offset + (layout.getFieldOffset(field->getFieldIndex()) / 8),
                 ast, out, depth + 1);
  }
}

static bool holdsBorrowed(clang::QualType type, const clang::ASTContext &ast,
                          llvm::SmallPtrSetImpl<const clang::Type *> &seen) {
  const clang::Type *canonical = type.getCanonicalType().getTypePtr();
  if (const auto *array = llvm::dyn_cast<clang::ArrayType>(canonical))
    return holdsBorrowed(array->getElementType(), ast, seen);
  const clang::RecordDecl *record = canonical->getAsRecordDecl();
  if (record == nullptr || record->getDefinition() == nullptr ||
      !seen.insert(canonical).second)
    return false;
  return llvm::any_of(
      record->getDefinition()->fields(), [&](const clang::FieldDecl *field) {
        const clang::QualType own = field->getType();
        const auto annotations = annotationsOf(own, ast);
        return hasAnnotation(annotations, BorrowedAnnotation) ||
               lendsElements(own, ast) || holdsBorrowed(own, ast, seen) ||
               // (What it owns is a part of it.)
               (own->isPointerType() && !ast.getLangOpts().CPlusPlus &&
                hasAnnotation(annotations, OwnedAnnotation) &&
                holdsBorrowed(own->getPointeeType(), ast, seen));
      });
}

/// Whether a field of `type` (or of a struct or array in it) is
/// `WEAVEC_BORROWED`.
bool holdsBorrowed(clang::QualType type, const clang::ASTContext &ast) {
  llvm::SmallPtrSet<const clang::Type *, 8> seen;
  return holdsBorrowed(type, ast, seen);
}

bool lendsElements(clang::QualType type, const clang::ASTContext &ast) {
  if (!type->isPointerType() && !type->isArrayType())
    return false;
  if (type->isPointerType())
    type = type->getPointeeType();
  while (const auto *array = ast.getAsArrayType(type))
    type = array->getElementType();
  return type->isPointerType() &&
         hasAnnotation(annotationsOf(type, ast), BorrowedAnnotation);
}

/// Whether an owner of `type` owns a block that holds pointers that are
/// borrowed: `struct slice *WEAVEC_OWNED`, `char *WEAVEC_BORROWED
/// *WEAVEC_OWNED`.
static bool ownsBorrowed(clang::QualType type, const clang::ASTContext &ast) {
  return type->isPointerType() &&
         hasAnnotation(annotationsOf(type, ast), OwnedAnnotation) &&
         (lendsElements(type, ast) ||
          holdsBorrowed(type->getPointeeType(), ast));
}

/// Whether `a` and `b` are one type but for qualifiers, at every level of
/// pointer: copying a `const char *` into a `char *` forges nothing.
static bool sameShape(clang::QualType a, clang::QualType b) {
  a = a.getCanonicalType().getUnqualifiedType();
  b = b.getCanonicalType().getUnqualifiedType();
  if (a->isPointerType() && b->isPointerType())
    return sameShape(a->getPointeeType(), b->getPointeeType());
  if (const auto *x = llvm::dyn_cast<clang::ConstantArrayType>(a.getTypePtr()))
    if (const auto *y =
            llvm::dyn_cast<clang::ConstantArrayType>(b.getTypePtr()))
      return x->getSize() == y->getSize() &&
             sameShape(x->getElementType(), y->getElementType());
  return a == b;
}

/// `char`, `signed char`, `unsigned char` or `void`.
static bool isByteType(clang::QualType type) {
  const clang::QualType canonical = type.getCanonicalType();
  return canonical->isVoidType() || canonical->isCharType();
}

/// RFC 0042 §3: a struct initializer whose count is a constant gives its
/// counted pointer at least that many elements (Clang may copy a constant
/// initializer as a whole, not field by field).
template <typename Report>
static void checkCountedInit(clang::ASTContext &ast,
                             const clang::InitListExpr &list,
                             const clang::RecordDecl &record, Report &report) {
  llvm::SmallVector<const clang::FieldDecl *, 8> fields(record.fields());
  for (unsigned i = 0; i < fields.size() && i < list.getNumInits(); ++i) {
    const clang::FieldDecl *field = fields[i];
    if (!field->getType()->isPointerType() || record.isUnion())
      continue;
    for (const TypeAnnotation &annotation :
         annotationsOf(field->getType(), ast)) {
      const bool sized = annotation.name == SizedByAnnotation ||
                         annotation.name == SizedByOrNullAnnotation;
      if (!sized && annotation.name != CountedByAnnotation &&
          annotation.name != CountedByOrNullAnnotation)
        continue;
      std::optional<std::uint64_t> count;
      unsigned long long literal = 0;
      if (!llvm::StringRef(annotation.argument).getAsInteger(0, literal))
        count = literal;
      for (unsigned j = 0; j < fields.size(); ++j)
        if (fields[j]->getName() == annotation.argument) {
          clang::Expr::EvalResult value;
          if (j < list.getNumInits() &&
              list.getInit(j)->EvaluateAsInt(value, ast))
            count = wordOf(value.Val.getInt());
          else if (j >= list.getNumInits())
            count = 0;
        }
      const clang::Expr *init = list.getInit(i);
      clang::Expr::EvalResult pointer;
      if (!count.has_value() ||
          init->isNullPointerConstant(
              ast, clang::Expr::NPC_ValueDependentIsNotNull) ||
          !init->EvaluateAsRValue(pointer, ast) || !pointer.Val.isLValue() ||
          pointer.Val.isNullPointer())
        continue;
      const clang::APValue::LValueBase base = pointer.Val.getLValueBase();
      clang::QualType object;
      if (const auto *declaration = base.dyn_cast<const clang::ValueDecl *>())
        object = declaration->getType();
      else if (const auto *expression = base.dyn_cast<const clang::Expr *>())
        object = expression->getType();
      if (object.isNull() || object->isIncompleteType() ||
          object->isFunctionType())
        continue;
      const std::int64_t size = ast.getTypeSizeInChars(object).getQuantity();
      const std::int64_t offset = pointer.Val.getLValueOffset().getQuantity();
      const clang::QualType pointee = field->getType()->getPointeeType();
      const std::uint64_t element =
          sized || pointee->isIncompleteType()
              ? 1
              : static_cast<std::uint64_t>(
                    ast.getTypeSizeInChars(pointee).getQuantity());
      if (offset >= 0 && offset <= size &&
          *count * element <= static_cast<std::uint64_t>(size - offset))
        continue;
      report(init->getExprLoc(), rule::CountedPair,
             "'" + field->getName().str() +
                 "' is initialized with fewer "
                 "bytes than '" +
                 annotation.argument + "' gives it",
             "initialize '" + annotation.argument +
                 "' with the number of elements '" + field->getName().str() +
                 "' points to");
    }
  }
}

/// RFC 0050 §2.5: whether the unit's C++ library checks its preconditions:
/// libc++ in the hardening mode `fast`, `extensive` or `debug` by name (a
/// number, or anything else, is none); libstdc++ with its assertions.
static bool libraryHardened(const clang::Preprocessor &preprocessor) {
  const auto macro = [&](llvm::StringRef name) {
    return preprocessor.getMacroInfo(preprocessor.getIdentifierInfo(name));
  };
  if (macro("_LIBCPP_VERSION") == nullptr)
    return macro("_GLIBCXX_ASSERTIONS") != nullptr;
  std::string name = "_LIBCPP_HARDENING_MODE";
  for (int depth = 0; depth < 4; ++depth) {
    if (name == "_LIBCPP_HARDENING_MODE_FAST" ||
        name == "_LIBCPP_HARDENING_MODE_EXTENSIVE" ||
        name == "_LIBCPP_HARDENING_MODE_DEBUG")
      return true;
    const clang::MacroInfo *named = macro(name);
    if (named == nullptr || named->getNumTokens() != 1 ||
        !named->getReplacementToken(0).is(clang::tok::identifier))
      return false;
    name = preprocessor.getSpelling(named->getReplacementToken(0));
  }
  return false;
}

/// RFC 0045 §2: the names of the unit's types declared in a function (a
/// member of a class declared in one too), and those of them that more than
/// one of the unit's types has (two functions' `struct Node`, the
/// instances of a template's local class, a local `Node` beside another
/// type of that name). Clang names a type in an allocation's
/// `!alloc_token` without the function it is declared in.
static void listLocalTypes(const clang::ASTContext &ast, SafeUnit &unit) {
  struct Tags final : CodeVisitor<Tags> {
    llvm::StringMap<llvm::SmallPtrSet<const clang::TagDecl *, 2>> byName;
    llvm::StringSet<> local;
    // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
    [[nodiscard]] static bool shouldVisitTemplateInstantiations() {
      return true;
    }
    bool VisitTagDecl(clang::TagDecl *tag) {
      llvm::StringRef name = tag->getName();
      if (name.empty())
        if (const clang::TypedefNameDecl *typedefName =
                tag->getTypedefNameForAnonDecl())
          name = typedefName->getName();
      if (name.empty())
        return true;
      byName[name].insert(tag->getCanonicalDecl());
      if (tag->getParentFunctionOrMethod() != nullptr)
        local.insert(name);
      return true;
    }
    // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
  } tags;
  tags.TraverseDecl(ast.getTranslationUnitDecl());
  for (const auto &entry : tags.local) {
    const llvm::StringRef name = entry.getKey();
    unit.localTypeNames.insert(name);
    if (tags.byName[name].size() > 1)
      unit.ambiguousTypeNames.insert(name);
  }
}

/// Whether `type`, or what it points to, is a struct, a union or an
/// enumeration that a file of the program declares.
static bool ofProgramsType(clang::QualType type,
                           const clang::SourceManager &sources) {
  while (type->isPointerType() || type->isReferenceType())
    type = type->getPointeeType();
  const clang::TagDecl *tag = type->getAsTagDecl();
  if (tag == nullptr)
    return false;
  if (const clang::TagDecl *definition = tag->getDefinition())
    tag = definition;
  return !sources.isInSystemHeader(sources.getExpansionLoc(tag->getLocation()));
}

bool isProgramsOwn(const clang::FunctionDecl &function) {
  const clang::SourceManager &sources =
      function.getASTContext().getSourceManager();
  const auto system = [&](const clang::FunctionDecl *declaration) {
    return declaration->isImplicit() ||
           sources.isInSystemHeader(
               sources.getExpansionLoc(declaration->getLocation()));
  };
  // (A header's own definition, glibc's fortified `strcpy`, is the
  // library's.)
  const clang::FunctionDecl *definition = nullptr;
  if (function.isDefined(definition))
    return !system(definition);
  if (llvm::any_of(function.redecls(), system) || builtinOf(function) != 0)
    return false;
  return !function.isExternallyVisible() ||
         ofProgramsType(function.getReturnType(), sources) ||
         llvm::any_of(function.parameters(),
                      [&](const clang::ParmVarDecl *parameter) {
                        return ofProgramsType(parameter->getType(), sources);
                      });
}

std::optional<core::LibraryMatch>
libraryRowOf(const clang::FunctionDecl &callee, unsigned arguments) {
  if (callee.getIdentifier() == nullptr)
    return std::nullopt;
  std::optional<core::LibraryMatch> match = core::LibrarySpec::shipped().lookup(
      std::string_view(callee.getName()), arguments);
  // (A template of the C++ library is not the C function of its name:
  // `std::bind`.)
  if (match &&
      (isProgramsOwn(callee) || callee.getPrimaryTemplate() != nullptr))
    return std::nullopt;
  return match;
}

core::LibraryMatch rowOf(const clang::CallExpr &call) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  if (callee == nullptr)
    return {};
  return libraryRowOf(*callee, call.getNumArgs())
      .value_or(core::LibraryMatch{});
}

bool givesBlock(const clang::CallExpr &call, const core::LibraryMatch &row) {
  if (row.entry == nullptr)
    return false;
  if (!row.entry->ownedIfNull)
    return row.entry->owned;
  for (unsigned i = 0; i < call.getNumArgs(); ++i)
    if (row.rowArgument(i) == static_cast<int>(*row.entry->ownedIfNull)) {
      const clang::Expr *given = call.getArg(i)->IgnoreParenCasts();
      const auto *number = llvm::dyn_cast<clang::IntegerLiteral>(given);
      return llvm::isa<clang::GNUNullExpr, clang::CXXNullPtrLiteralExpr>(
                 given) ||
             (number != nullptr && number->getValue().isZero());
    }
  return false;
}

bool releasesHandle(const clang::FunctionDecl &callee, unsigned index,
                    unsigned count, const clang::ASTContext &ast) {
  if (callee.isExternC() && index < callee.getNumParams() &&
      hasAnnotation(annotationsOf(callee.getParamDecl(index)->getType(), ast),
                    OwnedAnnotation))
    return true;
  const auto row = libraryRowOf(callee, count);
  const int at = row ? row->rowArgument(index) : -1;
  const core::LibraryParam *parameter =
      at < 0 ? nullptr : row->entry->param(static_cast<unsigned>(at));
  return parameter != nullptr && parameter->handle &&
         parameter->effect == core::LibraryParam::Effect::Release;
}

bool asksObjectSize(const clang::CallExpr &call) {
  const unsigned id = builtinCalled(call);
  return id == clang::Builtin::BI__builtin_object_size ||
         id == clang::Builtin::BI__builtin_dynamic_object_size;
}

bool resultPointsInto(const clang::CallExpr &call, unsigned index) {
  if (index >= call.getNumArgs())
    return false;
  // (RFC 0069 §4: of a pointer to a function, its type says it.)
  if (call.getDirectCallee() == nullptr)
    return !call.getType()->isVoidType() &&
           boundThrough(*call.getCallee(), index);
  const clang::FunctionDecl *callee = call.getDirectCallee();
  if (index < callee->getNumParams() &&
      callee->getParamDecl(index)->hasAttr<clang::LifetimeBoundAttr>())
    return true;
  const core::LibraryMatch row = rowOf(call);
  if (row.entry == nullptr)
    return false;
  const std::optional<std::uint8_t> &of =
      row.entry->resultOver ? row.entry->resultOver : row.entry->resultOf;
  return of && row.rowArgument(index) == static_cast<int>(*of);
}

/// RFC 0072 §2: whether what `call` returns of its argument `index` is one of
/// the pointers that this points to, `first(names, n)`, and no pointer into
/// where they are.
static bool returnsElement(const clang::CallExpr &call, unsigned index,
                           const clang::ASTContext &ast) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  if (callee == nullptr || index >= callee->getNumParams())
    return false;
  const clang::QualType type = callee->getParamDecl(index)->getType();
  return lendsElements(type, ast) && callee->getReturnType()->isPointerType() &&
         clang::ASTContext::hasSameUnqualifiedType(
             type->getPointeeType()->getPointeeType(),
             callee->getReturnType()->getPointeeType());
}

bool madeOwner(const clang::CallExpr &call, const clang::ASTContext &ast) {
  if (hasAnnotation(annotationsOf(call.getType(), ast), OwnedAnnotation))
    return true;
  if (call.getDirectCallee() == nullptr)
    return false;
  return hasAnnotation(
             annotationsOf(call.getDirectCallee()->getReturnType(), ast),
             OwnedAnnotation) ||
         givesBlock(call, rowOf(call));
}

void addReferred(clang::QualType type, const clang::ASTContext &ast,
                 OrderedTypes &blocks) {
  llvm::SmallPtrSet<const clang::Type *, 16> seen;
  llvm::SmallVector<clang::QualType, 16> left = {type};
  while (!left.empty()) {
    const clang::QualType each = ast.getBaseElementType(left.pop_back_val());
    if (each->isPointerType()) {
      const clang::QualType to = each->getPointeeType();
      if (hasAnnotation(annotationsOf(each, ast), OwnedAnnotation))
        blocks.insert(to.getCanonicalType().getUnqualifiedType().getTypePtr());
      if (!to->isFunctionType())
        left.push_back(to);
      continue;
    }
    const clang::RecordDecl *record = each->getAsRecordDecl();
    record = record == nullptr ? nullptr : record->getDefinition();
    if (record == nullptr ||
        !seen.insert(each.getCanonicalType().getTypePtr()).second)
      continue;
    for (const clang::FieldDecl *field : record->fields())
      left.push_back(field->getType());
  }
}

bool ownsWithin(clang::QualType type, const clang::ASTContext &ast,
                unsigned depth) {
  if (type->isPointerType())
    return hasAnnotation(annotationsOf(type, ast), OwnedAnnotation);
  if (const auto *array = ast.getAsArrayType(type))
    return ownsWithin(array->getElementType(), ast, depth + 1);
  const clang::RecordDecl *record = type->getAsRecordDecl();
  return depth <= 8 && record != nullptr &&
         record->getDefinition() != nullptr &&
         llvm::any_of(record->getDefinition()->fields(),
                      [&](const clang::FieldDecl *field) {
                        return ownsWithin(field->getType(), ast, depth + 1);
                      });
}

/// The array that `e`, a pointer to a `type`, points into: `a` for `&a[i]`,
/// `a + i` and `a`. Null when something else converts to one.
static const clang::Expr *arrayOf(const clang::Expr *e, clang::QualType type) {
  while (true) {
    e = e->IgnoreParenImpCasts();
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
      const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(
          address->getSubExpr()->IgnoreParens());
      if (element == nullptr)
        return nullptr;
      e = element->getBase();
      continue;
    }
    if (const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (!sum->isAdditiveOp() || !sum->getType()->isPointerType())
        return nullptr;
      e = sum->getLHS()->getType()->isPointerType() ? sum->getLHS()
                                                    : sum->getRHS();
      continue;
    }
    const clang::QualType given = e->getType();
    clang::QualType element;
    if (given->isPointerType())
      element = given->getPointeeType();
    else if (given->isArrayType())
      element = clang::QualType(given->getArrayElementTypeNoTypeQual(), 0);
    return !element.isNull() && !llvm::isa<clang::ExplicitCastExpr>(e) &&
                   clang::ASTContext::hasSameUnqualifiedType(element, type)
               ? e
               : nullptr;
  }
}

/// `value` without its parentheses and casts. (IgnoreParenCasts gives a pointer
/// to `const` for one.)
static clang::Expr *throughCasts(clang::Expr *value) {
  while (true) {
    if (auto *parens = llvm::dyn_cast<clang::ParenExpr>(value))
      value = parens->getSubExpr();
    else if (auto *cast = llvm::dyn_cast<clang::CastExpr>(value))
      value = cast->getSubExpr();
    else
      return value;
  }
}

/// The local or parameter that `value` reads; null for anything else.
static const clang::VarDecl *variableRead(const clang::Expr &value) {
  const auto *named =
      llvm::dyn_cast<clang::DeclRefExpr>(value.IgnoreParenCasts());
  const auto *variable = named == nullptr
                             ? nullptr
                             : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
  return variable != nullptr && variable->hasLocalStorage() ? variable
                                                            : nullptr;
}

/// The variable that `lvalue` names.
static const clang::VarDecl *variableNamed(const clang::Expr &lvalue) {
  const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(&lvalue);
  return named == nullptr ? nullptr
                          : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
}

/// The assignments that `statements` are, each of `p->tail = p->head = NULL`.
template <typename Statements>
static std::vector<const clang::BinaryOperator *>
assignmentsOf(const Statements &statements) {
  std::vector<const clang::BinaryOperator *> all;
  for (const clang::Stmt *statement : statements) {
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
    while (assign != nullptr && assign->getOpcode() == clang::BO_Assign) {
      all.push_back(assign);
      assign = llvm::dyn_cast<clang::BinaryOperator>(
          assign->getRHS()->IgnoreParenImpCasts());
    }
  }
  return all;
}

/// The same of the branch of an `if`; `leaves`, only if it returns.
static std::vector<const clang::BinaryOperator *>
assignmentsIn(const clang::Stmt *branch, bool leaves = false) {
  const auto *list = llvm::dyn_cast<clang::CompoundStmt>(branch);
  if (list == nullptr)
    return leaves ? std::vector<const clang::BinaryOperator *>()
                  : assignmentsOf(llvm::ArrayRef(branch));
  if (leaves &&
      (list->body_empty() || !llvm::isa<clang::ReturnStmt>(list->body_back())))
    return {};
  return assignmentsOf(list->body());
}

/// Whether `part` is in `whole`.
static bool within(const clang::Stmt *whole, const clang::Stmt &part) {
  bool any = false;
  forEachStatement(
      whole, [&](const clang::Stmt *each) { any = any || each == &part; });
  return any;
}

/// Whether no run of `body` has both `one` and `other`, as the two stand in the
/// branches of an `if`, or one of them in a branch that returns and the other
/// after the `if`.
static bool neverBoth(const clang::Stmt &body, const clang::Stmt &one,
                      const clang::Stmt &other) {
  bool apart = false;
  // (What stands before an `if` is seen before it.)
  bool before = false;
  forEachStatement(&body, [&](const clang::Stmt *each) {
    before = before || each == &one || each == &other;
    const auto *test = llvm::dyn_cast<clang::IfStmt>(each);
    if (test == nullptr)
      return;
    const bool first = within(test->getThen(), one);
    const bool second = within(test->getThen(), other);
    if (first == second)
      return;
    const auto *list = llvm::dyn_cast<clang::CompoundStmt>(test->getThen());
    const bool returns = list != nullptr && !list->body_empty() &&
                         llvm::isa<clang::ReturnStmt>(list->body_back());
    apart = apart || (returns && !before) ||
            within(test->getElse(), first ? other : one);
  });
  return apart;
}

/// Whether `first` stands under an `if` that `other` is not under.
static bool onlySometimes(const clang::Stmt &body, const clang::Stmt &first,
                          const clang::Stmt &other) {
  bool under = false;
  forEachStatement(&body, [&](const clang::Stmt *each) {
    under = under || (llvm::isa<clang::IfStmt>(each) && within(each, first) &&
                      !within(each, other));
  });
  return under;
}

/// Whether `value` is null, or what `p->head = p->tail = NULL` gives.
static bool givesNull(const clang::Expr *value, const clang::ASTContext &ast) {
  while (const auto *inner = llvm::dyn_cast<clang::BinaryOperator>(
             value->IgnoreParenImpCasts())) {
    if (inner->getOpcode() != clang::BO_Assign)
      return false;
    value = inner->getRHS();
  }
  // (It asks for a context that is not `const`, and changes nothing of it.)
  return value->isNullPointerConstant(
             const_cast<clang::ASTContext &>(ast), // NOLINT(*-const-cast)
             clang::Expr::NPC_ValueDependentIsNotNull) !=
         clang::Expr::NPCK_NotNull;
}

/// Calls `visit` with what `value` may be: each arm of a `?:`.
static void eachArm(clang::Expr &value,
                    llvm::function_ref<void(clang::Expr &)> visit) {
  const auto *either =
      llvm::dyn_cast<clang::ConditionalOperator>(throughCasts(&value));
  if (either == nullptr) {
    visit(*throughCasts(&value));
    return;
  }
  eachArm(*either->getTrueExpr(), visit);
  eachArm(*either->getFalseExpr(), visit);
}

/// The first of the links that `values` are, if they are two links of one node
/// that a local points to, and null or not.
static clang::MemberExpr *linksOfOne(llvm::ArrayRef<clang::Expr *> values,
                                     const clang::ASTContext &ast) {
  clang::MemberExpr *first = nullptr;
  bool several = false;
  bool only = true;
  for (clang::Expr *value : values)
    eachArm(*value, [&](clang::Expr &each) {
      if (givesNull(&each, ast))
        return;
      auto *link = llvm::dyn_cast<clang::MemberExpr>(&each);
      const clang::VarDecl *node = link == nullptr || !link->isArrow()
                                       ? nullptr
                                       : variableRead(*link->getBase());
      if (node == nullptr || !ownerLink(*link->getMemberDecl(), ast) ||
          (first != nullptr && variableRead(*first->getBase()) != node)) {
        only = false;
        return;
      }
      several = several || (first != nullptr &&
                            first->getMemberDecl() != link->getMemberDecl());
      if (first == nullptr)
        first = link;
    });
  return only && several ? first : nullptr;
}

/// `n->left`, where `value` is `n->left ? n->left : n->right`.
static clang::MemberExpr *linksIn(clang::Expr &value,
                                  const clang::ASTContext &ast) {
  return llvm::isa<clang::ConditionalOperator>(value)
             ? linksOfOne({&value}, ast)
             : nullptr;
}

Replacements::Replacements(const clang::Stmt *body,
                           const clang::ASTContext &ast) {
  using Assigns = llvm::SmallVector<const clang::BinaryOperator *, 8>;
  Assigns passes;
  Assigns stores;
  Parts parts;
  llvm::MapVector<const clang::VarDecl *, llvm::SmallVector<clang::Expr *, 2>>
      values;
  llvm::SmallPtrSet<const clang::VarDecl *, 2> exposed;
  std::vector<const clang::Stmt *> left;
  if (!ast.getLangOpts().CPlusPlus)
    left.push_back(body);
  while (!left.empty()) {
    const clang::Stmt *each = left.back();
    left.pop_back();
    if (each == nullptr)
      continue;
    left.insert(left.end(), each->child_begin(), each->child_end());
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(each);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf)
      if (const clang::VarDecl *local =
              variableNamed(*address->getSubExpr()->IgnoreParens())) {
        saved[local] = nullptr;
        exposed.insert(local);
      }
    if (const auto *test = llvm::dyn_cast<clang::IfStmt>(each);
        test != nullptr && test->getElse() != nullptr) {
      parts.ways.emplace_back(assignmentsIn(test->getThen()),
                              assignmentsIn(test->getElse()));
      parts.tests.push_back(test);
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(each);
        member != nullptr && member->isArrow() &&
        variableRead(*member->getBase()) != nullptr &&
        ownerLink(*member->getMemberDecl(), ast))
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      parts.owned.push_back(const_cast<clang::MemberExpr *>(member));
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(each))
      if (const clang::MemberExpr *in = nodeMember(*member);
          in == member && member->getType()->isPointerType() &&
          !hasAnnotation(annotationsOf(member->getType(), ast),
                         OwnedAnnotation) &&
          clang::ASTContext::hasSameUnqualifiedType(
              member->getType()->getPointeeType(),
              member->getBase()->getType()->getPointeeType()) &&
          llvm::isa<clang::DeclRefExpr>(
              member->getBase()->IgnoreParenImpCasts()))
        if (const clang::VarDecl *node = variableRead(*member->getBase()))
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          parts.backs[node] = const_cast<clang::MemberExpr *>(member);
    if (const auto *list = llvm::dyn_cast<clang::CompoundStmt>(each))
      parts.lists.push_back(list);
    // (What a loop, an `if` or a block declares is gone after it.)
    for (const clang::Stmt *child : each->children())
      if (const auto *declaration =
              llvm::dyn_cast_or_null<clang::DeclStmt>(child))
        for (const clang::Decl *declared : declaration->decls())
          if (const auto *local = llvm::dyn_cast<clang::VarDecl>(declared))
            scopes.try_emplace(local, each);
    if (const auto *list = llvm::dyn_cast<clang::CompoundStmt>(each))
      for (std::size_t i = 0; i < list->size(); ++i)
        if (const auto *test =
                llvm::dyn_cast<clang::IfStmt>(list->body_begin()[i]);
            test != nullptr && test->getElse() == nullptr)
          if (auto then = assignmentsIn(test->getThen(), /*leaves=*/true);
              !then.empty())
            parts.ways.emplace_back(
                std::move(then),
                assignmentsOf(llvm::drop_begin(list->body(), i + 1)));
    if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(each)) {
      for (const clang::Decl *declared : declaration->decls())
        if (const auto *local = llvm::dyn_cast<clang::VarDecl>(declared);
            local != nullptr && local->hasInit()) {
          parts.given.push_back(local->getInit());
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
          values[local].push_back(const_cast<clang::Expr *>(local->getInit()));
        }
    } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each)) {
      parts.given.insert(parts.given.end(), call->arg_begin(), call->arg_end());
    }
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
    if (assign != nullptr && assign->isEqualityOp())
      parts.equalities.push_back(assign);
    if (assign == nullptr || assign->getOpcode() != clang::BO_Assign)
      continue;
    parts.assigns.push_back(assign);
    parts.given.push_back(assign->getRHS());
    if (const clang::VarDecl *local =
            variableNamed(*assign->getLHS()->IgnoreParens());
        local != nullptr && local->getType()->isPointerType()) {
      const auto [known, first] =
          saved.try_emplace(local, throughCasts(assign->getRHS()));
      if (!first)
        known->second = nullptr;
      values[local].push_back(assign->getRHS());
    }
    const auto *to =
        llvm::dyn_cast<clang::MemberExpr>(assign->getLHS()->IgnoreParens());
    const auto *from =
        llvm::dyn_cast<clang::MemberExpr>(throughCasts(assign->getRHS()));
    const clang::MemberExpr *const in =
        to == nullptr ? nullptr : nodeMember(*to);
    const clang::MemberExpr *const of =
        from == nullptr ? nullptr : nodeMember(*from);
    if (in != nullptr && of != nullptr &&
        to->getMemberDecl() == from->getMemberDecl() &&
        ownerLink(*to->getMemberDecl(), ast)) {
      const clang::VarDecl *into = variableRead(*in->getBase());
      const clang::VarDecl *node = variableRead(*of->getBase());
      if (into != nullptr && node != nullptr && into != node &&
          llvm::isa<clang::DeclRefExpr>(of->getBase()->IgnoreParenImpCasts()))
        passes.push_back(assign);
    } else if (const clang::Expr *place = assign->getLHS()->IgnoreParens();
               !llvm::isa<clang::DeclRefExpr>(place) &&
               variableRead(*assign->getRHS()) != nullptr &&
               // (`*at`: the type of `at` need not say what it points to.)
               (llvm::isa<clang::UnaryOperator>(place) ||
                hasAnnotation(annotationsOf(place->getType(), ast),
                              OwnedAnnotation))) {
      stores.push_back(assign);
    }
  }
  for (const auto &[local, given] : values)
    if (local->hasLocalStorage() && !exposed.contains(local))
      if (clang::MemberExpr *link = linksOfOne(given, ast))
        picked.try_emplace(local, link);
  // (`next = old->next; … r->next = next;` gives it the rest too.)
  for (const clang::BinaryOperator *store : stores) {
    const auto *to =
        llvm::dyn_cast<clang::MemberExpr>(store->getLHS()->IgnoreParens());
    const clang::VarDecl *next = variableRead(*store->getRHS());
    const clang::Expr *value = next == nullptr ? nullptr : savedIn(*next);
    const auto *from =
        value == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::MemberExpr>(value->IgnoreParenCasts());
    if (to == nullptr || from == nullptr || values[next].size() != 1 ||
        exposed.contains(next) ||
        to->getMemberDecl() != from->getMemberDecl() ||
        !ownerLink(*to->getMemberDecl(), ast))
      continue;
    const clang::MemberExpr *in = nodeMember(*to);
    const clang::MemberExpr *of = nodeMember(*from);
    const clang::VarDecl *into =
        in == nullptr ? nullptr : variableRead(*in->getBase());
    const clang::VarDecl *node =
        of == nullptr ? nullptr : variableRead(*of->getBase());
    if (into != nullptr && node != nullptr && into != node && into != next &&
        llvm::isa<clang::DeclRefExpr>(of->getBase()->IgnoreParenImpCasts()))
      passes.push_back(store);
  }
  for (const clang::BinaryOperator *pass : passes) {
    const clang::MemberExpr *to = nodeMember(
        *llvm::cast<clang::MemberExpr>(pass->getLHS()->IgnoreParens()));
    clang::Expr *given = throughCasts(pass->getRHS());
    if (const clang::VarDecl *next = variableRead(*given))
      given = savedIn(*next)->IgnoreParenCasts();
    clang::MemberExpr *from = nodeMember(*llvm::cast<clang::MemberExpr>(given));
    const clang::VarDecl *into = variableRead(*to->getBase());
    const clang::VarDecl *node = variableRead(*from->getBase());
    bool replaces = false;
    bool inserts = false;
    for (const clang::BinaryOperator *store : stores) {
      if (variableRead(*store->getRHS()) != into ||
          neverBoth(*body, *pass, *store))
        continue;
      // (`r->next = at->next; at->next = r;` puts one after `at`.)
      const auto *member =
          llvm::dyn_cast<clang::MemberExpr>(store->getLHS()->IgnoreParens());
      const clang::MemberExpr *place =
          member == nullptr ? nullptr : nodeMember(*member);
      const bool after =
          place != nullptr && variableRead(*place->getBase()) == node;
      inserts = inserts || after;
      replaces = replaces || !after;
    }
    // (Of a tree's node, both links go on.)
    const clang::MemberExpr *const known = links.lookup(into);
    if (!replaces || inserts ||
        (known != nullptr && variableRead(*known->getBase()) != node))
      continue;
    links.try_emplace(into, from);
    passing.try_emplace(pass, llvm::cast<clang::MemberExpr>(given));
    for (const clang::BinaryOperator *store : stores)
      // (`if (found) { r->next = old->next; *at = r; } else { r->next = *at;
      // *at = r; }`: nothing is taken out in the second.)
      if (variableRead(*store->getRHS()) == into &&
          !neverBoth(*body, *pass, *store)) {
        putting.insert(store);
        if (onlySometimes(*body, *pass, *store))
          perhaps.try_emplace(store, llvm::cast<clang::MemberExpr>(
                                         pass->getLHS()->IgnoreParens()));
      }
  }
  findLast(parts, ast);
  findAlone(body, parts, ast);
  findFirst(parts, ast);
  for (const clang::CompoundStmt *list : parts.lists)
    findBefore(*list, parts, ast);
  for (const clang::IfStmt *test : parts.tests)
    findExchange(*test, parts, ast);
  parts.exposed = exposed;
  for (const clang::BinaryOperator *equality : parts.equalities) {
    findChild(*equality, parts, ast);
    findOther(*equality, parts, ast);
  }
}

/// Whether `place`, no local, is an owner.
static bool ownsPlace(const clang::Expr &place, const clang::ASTContext &ast) {
  const clang::Expr *bare = place.IgnoreParens();
  return (!llvm::isa<clang::DeclRefExpr>(bare) ||
          variableRead(*bare) == nullptr) &&
         place.getType()->isPointerType() &&
         hasAnnotation(annotationsOf(place.getType(), ast), OwnedAnnotation);
}

namespace {
/// What a statement is for `n->next = at; … P = n;` (amendment 264).
enum class Puts : std::uint8_t {
  /// It assigns other places, and calls nothing.
  Nothing,
  /// Each way through it has one `P = n`, and is as quiet otherwise.
  Once,
  /// Anything else.
  Other,
};
} // namespace

/// `found`: the stores `P = node` in `statement` (no `node`: of null), each to
/// an owner that is no local, and no link of `node` or `next`.
// NOLINTNEXTLINE(misc-no-recursion)
static Puts putsNode(const clang::Stmt *statement, const clang::VarDecl *node,
                     const clang::VarDecl &next, const clang::ASTContext &ast,
                     std::vector<const clang::BinaryOperator *> &found) {
  if (statement == nullptr || llvm::isa<clang::NullStmt>(statement))
    return Puts::Nothing;
  if (const auto *test = llvm::dyn_cast<clang::IfStmt>(statement)) {
    if (test->getInit() != nullptr || test->getConditionVariable() != nullptr ||
        test->getCond()->HasSideEffects(ast))
      return Puts::Other;
    const Puts then = putsNode(test->getThen(), node, next, ast, found);
    return putsNode(test->getElse(), node, next, ast, found) == then
               ? then
               : Puts::Other;
  }
  if (const auto *list = llvm::dyn_cast<clang::CompoundStmt>(statement)) {
    Puts all = Puts::Nothing;
    for (const clang::Stmt *each : list->body()) {
      const Puts one = putsNode(each, node, next, ast, found);
      if (one == Puts::Other || (one == Puts::Once && all == Puts::Once))
        return Puts::Other;
      all = std::max(all, one);
    }
    return all;
  }
  if (const auto *made = llvm::dyn_cast<clang::DeclStmt>(statement))
    return llvm::all_of(made->decls(),
                        [&](const clang::Decl *each) {
                          const auto *local =
                              llvm::dyn_cast<clang::VarDecl>(each);
                          return local != nullptr &&
                                 local->getType()->isScalarType() &&
                                 (local->getInit() == nullptr ||
                                  !local->getInit()->HasSideEffects(ast));
                        })
               ? Puts::Nothing
               : Puts::Other;
  const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(statement);
  if (assign == nullptr || !assign->isAssignmentOp() ||
      assign->getLHS()->HasSideEffects(ast) ||
      assign->getRHS()->HasSideEffects(ast))
    return Puts::Other;
  const clang::Expr *place = assign->getLHS()->IgnoreParens();
  const clang::VarDecl *local = variableNamed(*place);
  if (local != nullptr && (local == node || local == &next))
    return Puts::Other;
  if (assign->getOpcode() != clang::BO_Assign ||
      (node == nullptr ? !givesNull(assign->getRHS(), ast)
                       : variableRead(*assign->getRHS()) != node) ||
      (!llvm::isa<clang::UnaryOperator>(place) && !ownsPlace(*place, ast)))
    return Puts::Nothing;
  if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(place))
    if (const clang::MemberExpr *in = nodeMember(*member)) {
      const clang::VarDecl *of = variableRead(*in->getBase());
      if (of == &next || (of != nullptr && of == node))
        return Puts::Other;
    }
  found.push_back(assign);
  return Puts::Once;
}

void Replacements::findExchange(const clang::IfStmt &test, const Parts &parts,
                                const clang::ASTContext &ast) {
  // The nodes that the tests compare with an owner's place, and those places.
  llvm::SmallVector<std::pair<const clang::VarDecl *, const clang::Expr *>, 2>
      compared;
  const clang::VarDecl *with = nullptr;
  bool withNull = false;
  std::vector<const clang::Stmt *> left{&test};
  while (!left.empty()) {
    const clang::Stmt *each = left.back();
    left.pop_back();
    if (each == nullptr)
      continue;
    left.insert(left.end(), each->child_begin(), each->child_end());
    const auto *both = llvm::dyn_cast<clang::BinaryOperator>(each);
    if (both == nullptr)
      continue;
    if (both->isEqualityOp()) {
      const auto pair = [&](const clang::Expr *node, const clang::Expr *place) {
        const clang::VarDecl *named = variableRead(*node);
        if (named != nullptr && named->getType()->isPointerType() &&
            ownsPlace(*place->IgnoreParenImpCasts(), ast))
          compared.emplace_back(named, place->IgnoreParenImpCasts());
      };
      pair(both->getLHS(), both->getRHS());
      pair(both->getRHS(), both->getLHS());
    } else if (both->getOpcode() == clang::BO_Assign &&
               ownsPlace(*both->getLHS(), ast)) {
      const clang::VarDecl *given = variableRead(*both->getRHS());
      if (given != nullptr && given->getType()->isPointerType() &&
          given->hasLocalStorage() &&
          (!llvm::isa<clang::ParmVarDecl>(given) ||
           hasAnnotation(annotationsOf(given->getType(), ast),
                         OwnedAnnotation)))
        with = given;
      withNull = withNull || givesNull(both->getRHS(), ast);
    }
  }
  // (`z->up->left = NULL;`: a leaf.)
  if (with != nullptr ? withNull || links.contains(with) : !withNull)
    return;
  for (const auto &[node, place] : compared) {
    clang::MemberExpr *back = parts.backs.lookup(node);
    std::vector<const clang::BinaryOperator *> found;
    if (back == nullptr || node == with ||
        !clang::ASTContext::hasSameUnqualifiedType(
            node->getType()->getPointeeType(),
            place->getType()->getPointeeType()) ||
        putsNode(&test, with, *node, ast, found) != Puts::Once)
      continue;
    // (One of them is the place that was compared.)
    llvm::FoldingSetNodeID one;
    place->Profile(one, ast, /*Canonical=*/true);
    if (llvm::any_of(found, [&](const clang::BinaryOperator *store) {
          llvm::FoldingSetNodeID other;
          store->getLHS()->IgnoreParens()->Profile(other, ast,
                                                   /*Canonical=*/true);
          return one == other;
        }))
      for (const clang::BinaryOperator *store : found)
        exchanges.try_emplace(store, back);
  }
}

void Replacements::findChild(const clang::BinaryOperator &equality,
                             const Parts &parts, const clang::ASTContext &ast) {
  const auto look = [&](const clang::Expr &up, const clang::Expr &above) {
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(up.IgnoreParenImpCasts());
    const clang::VarDecl *parent = variableRead(above);
    const clang::VarDecl *node = member == nullptr || !member->isArrow()
                                     ? nullptr
                                     : variableRead(*member->getBase());
    const clang::MemberExpr *back =
        node == nullptr ? nullptr : parts.backs.lookup(node);
    if (back == nullptr || parent == nullptr || parent == node ||
        back->getMemberDecl() != member->getMemberDecl() ||
        !clang::ASTContext::hasSameUnqualifiedType(
            node->getType()->getPointeeType(),
            parent->getType()->getPointeeType()))
      return;
    // `z->right`, an owner.
    const auto linkOfParent = [&](const clang::Expr *value) {
      const auto *link =
          llvm::dyn_cast<clang::MemberExpr>(value->IgnoreParenImpCasts());
      return link != nullptr && link->isArrow() && ownsPlace(*link, ast) &&
                     ownerLink(*link->getMemberDecl(), ast) &&
                     variableRead(*link->getBase()) == parent
                 ? link
                 : nullptr;
    };
    const clang::Expr *from = nullptr;
    bool several = llvm::isa<clang::ParmVarDecl>(node);
    const auto given = [&](const clang::Expr *value) {
      // (`y = y->left;` goes on below.)
      const auto *step =
          llvm::dyn_cast<clang::MemberExpr>(value->IgnoreParenImpCasts());
      if (step != nullptr && step->isArrow() &&
          variableRead(*step->getBase()) == node &&
          ownerLink(*step->getMemberDecl(), ast))
        return;
      // (`y = z;` before it is no child, whose link back is not `z`.)
      if (variableRead(*value) == parent)
        return;
      several = several || from != nullptr;
      from = value;
    };
    if (node->hasInit())
      given(node->getInit());
    for (const clang::BinaryOperator *assign : parts.assigns)
      if (variableNamed(*assign->getLHS()->IgnoreParens()) == node)
        given(assign->getRHS());
    if (several || from == nullptr)
      return;
    const clang::MemberExpr *link = linkOfParent(from);
    const clang::Expr *owned = from;
    if (const auto *call =
            llvm::dyn_cast<clang::CallExpr>(from->IgnoreParenImpCasts()))
      for (const clang::Expr *argument : call->arguments())
        if (const clang::MemberExpr *each = linkOfParent(argument)) {
          if (link != nullptr)
            return;
          link = each;
          owned = argument;
        }
    if (link != nullptr)
      children.try_emplace(
          &equality,
          // NOLINTBEGIN(cppcoreguidelines-pro-type-const-cast)
          Child{.named = const_cast<clang::Expr *>(member->getBase()),
                .link = const_cast<clang::MemberExpr *>(link),
                .up = const_cast<clang::MemberExpr *>(member),
                .from = from,
                .owned = owned});
    // NOLINTEND(cppcoreguidelines-pro-type-const-cast)
  };
  look(*equality.getLHS(), *equality.getRHS());
  look(*equality.getRHS(), *equality.getLHS());
}

void Replacements::findOther(const clang::BinaryOperator &equality,
                             const Parts &parts, const clang::ASTContext &ast) {
  // The one value that a local has, if it is given no other.
  const auto onlyValue = [&](const clang::VarDecl &local) {
    const clang::Expr *value = local.getInit();
    bool several = parts.exposed.contains(&local);
    for (const clang::BinaryOperator *assign : parts.assigns)
      if (variableNamed(*assign->getLHS()->IgnoreParens()) == &local) {
        several = several || value != nullptr;
        value = assign->getRHS();
      }
    return several ? nullptr : value;
  };
  const auto look = [&](const clang::Expr &place, const clang::Expr &named) {
    const auto *link =
        llvm::dyn_cast<clang::MemberExpr>(place.IgnoreParenImpCasts());
    const clang::VarDecl *node = variableRead(named);
    const clang::VarDecl *parent = link == nullptr || !link->isArrow()
                                       ? nullptr
                                       : variableRead(*link->getBase());
    if (node == nullptr || parent == nullptr || node == parent ||
        llvm::isa<clang::ParmVarDecl>(parent) ||
        !ownerLink(*link->getMemberDecl(), ast) || !ownsPlace(*link, ast) ||
        parts.exposed.contains(node) ||
        llvm::any_of(parts.assigns, [&](const clang::BinaryOperator *assign) {
          return variableNamed(*assign->getLHS()->IgnoreParens()) == node;
        }))
      return;
    const auto *record =
        llvm::cast<clang::FieldDecl>(link->getMemberDecl())->getParent();
    if (llvm::count_if(record->fields(), [&](const clang::FieldDecl *field) {
          return ownerLink(*field, ast);
        }) != 2)
      return;
    // `p = n->up;`
    const clang::Expr *given = onlyValue(*parent);
    auto *back =
        given == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::MemberExpr>(
                  // NOLINTNEXTLINE(*-const-cast)
                  const_cast<clang::Expr *>(given)->IgnoreParenImpCasts());
    if (back == nullptr || !back->isArrow() ||
        variableRead(*back->getBase()) != node ||
        ownerLink(*back->getMemberDecl(), ast))
      return;
    const auto other =
        llvm::find_if(parts.owned, [&](const clang::MemberExpr *each) {
          return variableRead(*each->getBase()) == parent &&
                 each->getMemberDecl() != link->getMemberDecl();
        });
    // (`else if (p->right == n)` tells it by itself.)
    if (other == parts.owned.end() ||
        llvm::any_of(parts.equalities, [&](const clang::BinaryOperator *each) {
          const auto names = [&](const clang::Expr *side,
                                 const clang::Expr *with) {
            const auto *member =
                llvm::dyn_cast<clang::MemberExpr>(side->IgnoreParenImpCasts());
            return member != nullptr &&
                   member->getMemberDecl() == (*other)->getMemberDecl() &&
                   variableRead(*member->getBase()) == parent &&
                   variableRead(*with) == node;
          };
          return names(each->getLHS(), each->getRHS()) ||
                 names(each->getRHS(), each->getLHS());
        }))
      return;
    others.try_emplace(&equality,
                       // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
                       Child{.named = const_cast<clang::Expr *>(&named),
                             .link = *other,
                             .up = back,
                             .from = *other,
                             .owned = *other,
                             .other = true});
  };
  look(*equality.getLHS(), *equality.getRHS());
  look(*equality.getRHS(), *equality.getLHS());
}

void Replacements::findBefore(const clang::CompoundStmt &list,
                              const Parts &parts,
                              const clang::ASTContext &ast) {
  const std::vector<const clang::Stmt *> body(list.body_begin(),
                                              list.body_end());
  for (std::size_t i = 0; i < body.size(); ++i) {
    const auto *link = llvm::dyn_cast<clang::BinaryOperator>(body[i]);
    const auto *member =
        link == nullptr || link->getOpcode() != clang::BO_Assign
            ? nullptr
            : llvm::dyn_cast<clang::MemberExpr>(link->getLHS()->IgnoreParens());
    const clang::MemberExpr *in =
        member == nullptr ? nullptr : nodeMember(*member);
    if (in == nullptr || !ownerLink(*member->getMemberDecl(), ast))
      continue;
    const clang::VarDecl *node = variableRead(*in->getBase());
    const clang::VarDecl *next = variableRead(*link->getRHS());
    clang::MemberExpr *back =
        next == nullptr ? nullptr : parts.backs.lookup(next);
    if (node == nullptr || back == nullptr || node == next)
      continue;
    std::vector<const clang::BinaryOperator *> stores;
    const auto look = [&](bool first) {
      stores.clear();
      Puts found = Puts::Nothing;
      for (std::size_t k = i; found == Puts::Nothing;) {
        if (first ? ++k == body.size() : k-- == 0)
          break;
        found = putsNode(body[k], node, *next, ast, stores);
      }
      if (found != Puts::Once)
        return false;
      const Before before{.link = link, .back = back, .first = first};
      inserted[link] = before;
      for (const clang::BinaryOperator *store : stores)
        inserted[store] = before;
      return true;
    };
    if (!look(/*first=*/true))
      look(/*first=*/false);
  }
}

void Replacements::findFirst(const Parts &parts, const clang::ASTContext &ast) {
  // What `l->head = l->tail = n` gives.
  const auto given = [&ast](const clang::BinaryOperator &store) {
    const clang::Expr *value = store.getRHS();
    while (const auto *inner = llvm::dyn_cast<clang::BinaryOperator>(
               value->IgnoreParenImpCasts())) {
      if (inner->getOpcode() != clang::BO_Assign)
        break;
      value = inner->getRHS();
    }
    const clang::VarDecl *local = variableRead(*value);
    // (`from->head`, where a list goes behind another: as it is written.)
    std::string written;
    if (const auto *member =
            llvm::dyn_cast<clang::MemberExpr>(value->IgnoreParenImpCasts());
        member != nullptr && !member->HasSideEffects(ast)) {
      llvm::raw_string_ostream stream(written);
      member->printPretty(stream, nullptr, ast.getPrintingPolicy());
    }
    return std::pair(local, written);
  };
  const auto linkOf = [&](const clang::Expr *place) {
    const auto *link = llvm::dyn_cast<clang::MemberExpr>(place->IgnoreParens());
    return link != nullptr && nodeMember(*link) != nullptr &&
                   ownerLink(*link->getMemberDecl(), ast)
               ? nodeMember(*link)
               : nullptr;
  };
  // A member of a struct that is no node, or a global.
  const auto throughOne = [&](const clang::Expr *value) {
    value = value->IgnoreParenCasts();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(value))
      return !clang::ASTContext::hasSameUnqualifiedType(
          member->getType()->getPointeeType(),
          member->getBase()->getType()->isPointerType()
              ? member->getBase()->getType()->getPointeeType()
              : member->getBase()->getType());
    return llvm::isa<clang::DeclRefExpr>(value) &&
           variableRead(*value) == nullptr;
  };
  const auto look = [&](const Parts::Way &after, const Parts::Way &start) {
    const auto link = llvm::find_if(after, [&](const auto *store) {
      const clang::MemberExpr *in = linkOf(store->getLHS());
      if (in == nullptr)
        return false;
      // (`l->tail->next`, or of a local that is `l->tail`: a `prev` that walks
      // the list is null where the list says so.)
      const clang::VarDecl *local = variableRead(*in->getBase());
      if (local == nullptr)
        return true;
      const clang::Expr *tail = savedIn(*local);
      return tail != nullptr && throughOne(tail);
    });
    if (link == after.end())
      return;
    const auto node = given(**link);
    if (node.first == nullptr && node.second.empty())
      return;
    for (const clang::BinaryOperator *store : start)
      if (ownsPlace(*store->getLHS(), ast) &&
          linkOf(store->getLHS()) == nullptr && given(*store) == node)
        firsts.insert(store);
  };
  for (const auto &[one, other] : parts.ways) {
    look(one, other);
    look(other, one);
  }
}

void Replacements::findLast(const Parts &parts, const clang::ASTContext &ast) {
  // `n->prev`, of a local `n`: no owner, and of the type that `n` has.
  const auto backOf = [&](clang::Expr *value) -> clang::MemberExpr * {
    auto *member = llvm::dyn_cast<clang::MemberExpr>(throughCasts(value));
    clang::MemberExpr *in = member == nullptr ? nullptr : nodeMember(*member);
    const auto *node = in == nullptr
                           ? nullptr
                           : llvm::dyn_cast<clang::DeclRefExpr>(
                                 in->getBase()->IgnoreParenImpCasts());
    const clang::VarDecl *local =
        node == nullptr ? nullptr : variableRead(*node);
    if (local == nullptr || !member->getType()->isPointerType() ||
        ownerLink(*member->getMemberDecl(), ast) ||
        !clang::ASTContext::hasSameUnqualifiedType(
            member->getType()->getPointeeType(),
            local->getType()->getPointeeType()))
      return nullptr;
    return in;
  };
  const auto same = [&](const clang::Expr *a, const clang::Expr *b) {
    llvm::FoldingSetNodeID one;
    llvm::FoldingSetNodeID other;
    a->IgnoreParenImpCasts()->Profile(one, ast, /*Canonical=*/true);
    b->IgnoreParenImpCasts()->Profile(other, ast, /*Canonical=*/true);
    return one == other;
  };
  // The node whose `prev` a pointer is: `n->prev`, `prev`, or `p->tail`, which
  // was given one of them.
  const auto before = [&](clang::Expr *pointer) -> clang::MemberExpr * {
    const auto direct = [&](clang::Expr *value) {
      clang::MemberExpr *back = backOf(value);
      if (const clang::VarDecl *local =
              back == nullptr ? variableRead(*value) : nullptr)
        if (clang::Expr *first = savedIn(*local))
          back = backOf(first);
      return back;
    };
    if (clang::MemberExpr *back = direct(pointer))
      return back;
    // (`last = p->tail;`, after `p->tail = n->prev;`.)
    if (const clang::VarDecl *local = variableRead(*pointer))
      if (clang::Expr *first = savedIn(*local))
        pointer = first;
    if (!llvm::isa<clang::MemberExpr>(pointer->IgnoreParenImpCasts()))
      return nullptr;
    for (const clang::BinaryOperator *assign : parts.assigns)
      if (same(assign->getLHS(), pointer))
        if (clang::MemberExpr *back = direct(assign->getRHS()))
          return back;
    return nullptr;
  };
  // (`keep = p->first == n ? p->second : p->first;` moves either.)
  const auto movedFrom = [&](const clang::Expr *place) {
    return llvm::any_of(parts.given, [&](const clang::Expr *value) {
      bool moved = false;
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      eachArm(const_cast<clang::Expr &>(*value), [&](const clang::Expr &each) {
        moved = moved || same(&each, place);
      });
      return moved;
    });
  };
  for (const clang::BinaryOperator *assign : parts.assigns) {
    clang::Expr *place = assign->getLHS()->IgnoreParens();
    if (!ownsPlace(*place, ast) || !givesNull(assign->getRHS(), ast))
      continue;
    // `n->prev->next = NULL;`
    clang::MemberExpr *node = nullptr;
    if (auto *link = llvm::dyn_cast<clang::MemberExpr>(place)) {
      const clang::MemberExpr *in = nodeMember(*link);
      if (in != nullptr && ownerLink(*link->getMemberDecl(), ast))
        node = before(in->getBase());
    }
    // (`next = n->prev->next; n->prev->next = NULL;`: it was moved.)
    if (node == nullptr || movedFrom(place))
      continue;
    closing.try_emplace(assign, node);
    ends.insert(variableRead(*node->getBase()));
  }
  // `n->prev->next = n->next;`: the `n->prev` of it.
  const auto passedBy =
      [&](const clang::BinaryOperator &store) -> clang::MemberExpr * {
    auto *link =
        llvm::dyn_cast<clang::MemberExpr>(store.getLHS()->IgnoreParens());
    const clang::MemberExpr *in =
        link == nullptr || !ownerLink(*link->getMemberDecl(), ast)
            ? nullptr
            : nodeMember(*link);
    clang::MemberExpr *node = in == nullptr ? nullptr : before(in->getBase());
    auto *next =
        llvm::dyn_cast<clang::MemberExpr>(throughCasts(store.getRHS()));
    const clang::MemberExpr *from =
        node == nullptr || next == nullptr ||
                next->getMemberDecl() != link->getMemberDecl()
            ? nullptr
            : nodeMember(*next);
    return from != nullptr && variableRead(*from->getBase()) ==
                                  variableRead(*node->getBase())
               ? node
               : nullptr;
  };
  // `else l->head = NULL;`: that one was the first too.
  const auto look = [&](const Parts::Way &one, const Parts::Way &other) {
    clang::MemberExpr *node = nullptr;
    bool passes = false;
    for (const clang::BinaryOperator *store : one) {
      if (node == nullptr)
        node = closing.lookup(store);
      if (node == nullptr) {
        node = passedBy(*store);
        passes = node != nullptr;
      }
    }
    if (node == nullptr)
      return;
    for (const clang::BinaryOperator *store : other)
      if (ownsPlace(*store->getLHS(), ast) && givesNull(store->getRHS(), ast) &&
          clang::ASTContext::hasSameUnqualifiedType(
              store->getLHS()->getType()->getPointeeType(),
              node->getBase()->getType()->getPointeeType())) {
        closing.try_emplace(store, node);
        // (The only node that there was.)
        if (passes)
          ends.insert(variableRead(*node->getBase()));
      }
  };
  for (const auto &[one, other] : parts.ways) {
    look(one, other);
    look(other, one);
  }
}

void Replacements::findAlone(llvm::ArrayRef<const clang::Stmt *> list,
                             clang::MemberExpr *back,
                             const clang::ASTContext &ast) {
  const clang::VarDecl *node = variableRead(*back->getBase());
  // The assignments of null that `statement` is; none if it is anything else.
  const auto clears = [&](const clang::Stmt *statement) {
    std::vector<const clang::BinaryOperator *> all =
        assignmentsOf(llvm::ArrayRef(statement));
    if (all.empty() || !givesNull(all.back()->getRHS(), ast))
      all.clear();
    return all;
  };
  // (`node_free(n);`, whoever frees it.)
  const auto releases = [&](const clang::Stmt *statement) {
    const auto *call = llvm::dyn_cast<clang::CallExpr>(statement);
    return call != nullptr &&
           llvm::any_of(call->arguments(), [&](const clang::Expr *argument) {
             return variableRead(*argument) == node;
           });
  };
  for (std::size_t i = 0; i < list.size(); ++i) {
    if (!releases(list[i]))
      continue;
    std::vector<const clang::BinaryOperator *> stores;
    for (std::size_t at = i; at > 0 && !clears(list[at - 1]).empty(); --at)
      llvm::append_range(stores, clears(list[at - 1]));
    for (std::size_t at = i + 1; at < list.size() && !clears(list[at]).empty();
         ++at)
      llvm::append_range(stores, clears(list[at]));
    for (const clang::BinaryOperator *store : stores) {
      const clang::Expr &place = *store->getLHS()->IgnoreParens();
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(&place);
      if (ownsPlace(place, ast) &&
          // (Not a link of the node, which is cleared.)
          (member == nullptr || nodeMember(*member) == nullptr ||
           variableRead(*nodeMember(*member)->getBase()) != node) &&
          clang::ASTContext::hasSameUnqualifiedType(
              place.getType()->getPointeeType(),
              node->getType()->getPointeeType()))
        closing.try_emplace(store, back);
    }
  }
}

void Replacements::findAlone(const clang::Stmt *body, const Parts &parts,
                             const clang::ASTContext &ast) {
  // `n->up`, or a local that was given that alone.
  const auto backOf = [&](const clang::Expr *value) -> clang::MemberExpr * {
    const clang::VarDecl *local = variableRead(*value);
    const clang::Expr *first = local == nullptr ? value : savedIn(*local);
    if (first == nullptr ||
        (local != nullptr && local->hasInit() &&
         llvm::any_of(parts.assigns, [&](const clang::BinaryOperator *assign) {
           return variableNamed(*assign->getLHS()->IgnoreParens()) == local;
         })))
      return nullptr;
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(first->IgnoreParenImpCasts());
    const clang::VarDecl *node =
        member == nullptr ? nullptr : variableRead(*member->getBase());
    clang::MemberExpr *back =
        node == nullptr ? nullptr : parts.backs.lookup(node);
    return back != nullptr && back->getMemberDecl() == member->getMemberDecl()
               ? back
               : nullptr;
  };
  // What is null where `condition` is `truth`.
  const auto nullWhere = [&](const clang::Expr *condition,
                             bool truth) -> clang::MemberExpr * {
    condition = condition->IgnoreParenImpCasts();
    while (const auto *negated =
               llvm::dyn_cast<clang::UnaryOperator>(condition)) {
      if (negated->getOpcode() != clang::UO_LNot)
        return nullptr;
      truth = !truth;
      condition = negated->getSubExpr()->IgnoreParenImpCasts();
    }
    if (const auto *equality =
            llvm::dyn_cast<clang::BinaryOperator>(condition)) {
      if (!equality->isEqualityOp() ||
          truth != (equality->getOpcode() == clang::BO_EQ))
        return nullptr;
      const bool right = givesNull(equality->getRHS(), ast);
      if (!right && !givesNull(equality->getLHS(), ast))
        return nullptr;
      return backOf(right ? equality->getLHS() : equality->getRHS());
    }
    return truth ? nullptr : backOf(condition);
  };
  const auto statementsOf = [](const clang::Stmt *branch) {
    const auto *list = llvm::dyn_cast_or_null<clang::CompoundStmt>(branch);
    return list == nullptr ? llvm::ArrayRef<const clang::Stmt *>()
                           : llvm::ArrayRef<const clang::Stmt *>(
                                 list->body_begin(), list->body_end());
  };
  forEachStatement(body, [&](const clang::Stmt *each) {
    const auto *test = llvm::dyn_cast<clang::IfStmt>(each);
    if (test == nullptr)
      return;
    if (clang::MemberExpr *back = nullWhere(test->getCond(), true))
      findAlone(statementsOf(test->getThen()), back, ast);
    else if (clang::MemberExpr *other = nullWhere(test->getCond(), false))
      findAlone(statementsOf(test->getElse()), other, ast);
  });
  // `if (n->up) { …; return; } t->root = NULL; free(n);`
  for (const clang::CompoundStmt *list : parts.lists) {
    const llvm::ArrayRef<const clang::Stmt *> all = statementsOf(list);
    for (std::size_t i = 0; i < all.size(); ++i)
      if (const auto *test = llvm::dyn_cast<clang::IfStmt>(all[i]);
          test != nullptr && test->getElse() == nullptr)
        if (const auto then = statementsOf(test->getThen());
            !then.empty() && llvm::isa<clang::ReturnStmt>(then.back()))
          if (clang::MemberExpr *back = nullWhere(test->getCond(), false))
            findAlone(all.drop_front(i + 1), back, ast);
  }
}

clang::Expr *Replacements::savedIn(const clang::VarDecl &local) const {
  if (!local.hasLocalStorage() || llvm::isa<clang::ParmVarDecl>(local))
    return nullptr;
  if (local.hasInit())
    return const_cast<clang::Expr *>( // NOLINT(*-const-cast)
               local.getInit())
        ->IgnoreParenImpCasts();
  return saved.lookup(&local);
}

bool Replacements::inScope(const clang::VarDecl &local,
                           const clang::Stmt &at) const {
  const clang::Stmt *scope = scopes.lookup(&local);
  return scope == nullptr || within(scope, at);
}

/// `unlinkedBy`, wherever the node's local is declared.
static clang::MemberExpr *findUnlinkedBy(const clang::BinaryOperator &assign,
                                         const Replacements &replaced,
                                         const clang::ASTContext &ast) {
  if (clang::MemberExpr *back = replaced.lastOf(assign))
    return back;
  if (clang::MemberExpr *back = replaced.exchanged(assign))
    return back;
  if (replaced.passesOn(assign))
    return nullptr;
  clang::Expr *value = throughCasts(assign.getRHS());
  if (replaced.puts(assign))
    return replaced.linkOf(variableRead(*value));
  // (`n->next = at; at->prev->next = n;`: `at` was there.)
  if (const Replacements::Before before = replaced.before(assign);
      before.link != nullptr && before.link != &assign)
    return before.back;
  // (`struct node *next = n->next; … l->head = next;`)
  if (auto *named = llvm::dyn_cast<clang::DeclRefExpr>(value))
    if (const auto *local = llvm::dyn_cast<clang::VarDecl>(named->getDecl())) {
      if (clang::MemberExpr *either = replaced.pickedIn(*local))
        value = either;
      else if (clang::Expr *first = replaced.savedIn(*local))
        value = first;
    }
  if (clang::MemberExpr *either = linksIn(*value, ast))
    value = either;
  auto *member = llvm::dyn_cast<clang::MemberExpr>(value);
  clang::MemberExpr *link = member == nullptr ? nullptr : nodeMember(*member);
  if (assign.getOpcode() != clang::BO_Assign || link == nullptr ||
      !ownerLink(*member->getMemberDecl(), ast) ||
      !assign.getLHS()->getType()->isPointerType() ||
      !clang::ASTContext::hasSameUnqualifiedType(
          assign.getLHS()->getType()->getPointeeType(),
          link->getBase()->getType()->getPointeeType()))
    return nullptr;
  const auto *node = llvm::dyn_cast<clang::DeclRefExpr>(
      link->getBase()->IgnoreParenImpCasts());
  const auto *variable = node == nullptr
                             ? nullptr
                             : llvm::dyn_cast<clang::VarDecl>(node->getDecl());
  return variable != nullptr && variable->hasLocalStorage() ? link : nullptr;
}

clang::MemberExpr *unlinkedBy(const clang::BinaryOperator &assign,
                              const Replacements &replaced,
                              const clang::ASTContext &ast) {
  clang::MemberExpr *link = findUnlinkedBy(assign, replaced, ast);
  const clang::VarDecl *node =
      link == nullptr ? nullptr : variableRead(*link->getBase());
  // (`{ struct node *old = *at; n->next = old->next; free(old); } *at = n;`:
  // the comparison would read `old` where it is gone.)
  return node != nullptr && !replaced.inScope(*node, assign) ? nullptr : link;
}

clang::MemberExpr *nodeMember(clang::MemberExpr &link) {
  clang::MemberExpr *member = &link;
  while (member != nullptr && !member->isArrow())
    member =
        llvm::dyn_cast<clang::MemberExpr>(member->getBase()->IgnoreParens());
  return member;
}

const clang::MemberExpr *nodeMember(const clang::MemberExpr &link) {
  const clang::MemberExpr *member = &link;
  while (member != nullptr && !member->isArrow())
    member =
        llvm::dyn_cast<clang::MemberExpr>(member->getBase()->IgnoreParens());
  return member;
}

/// Calls `visit` with each link of `node`, one in a struct within it too, its
/// offset in bits and the names that lead to the struct it is in.
static void eachLink(const clang::RecordDecl &node, const clang::RecordDecl &in,
                     std::uint64_t offset, const std::string &path,
                     const clang::ASTContext &ast, unsigned depth,
                     llvm::function_ref<void(const clang::FieldDecl &,
                                             std::uint64_t, std::string)>
                         visit) {
  for (const clang::FieldDecl *field : in.fields()) {
    const std::uint64_t at = offset + ast.getFieldOffset(field);
    const std::string name = path + field->getName().str();
    const clang::QualType type = field->getType();
    if (type->isPointerType()) {
      const clang::RecordDecl *next = type->getPointeeType()->getAsRecordDecl();
      if (next != nullptr &&
          next->getCanonicalDecl() == node.getCanonicalDecl() &&
          hasAnnotation(annotationsOf(type, ast), OwnedAnnotation))
        visit(*field, at, name);
      continue;
    }
    const clang::RecordDecl *within = type->getAsRecordDecl();
    if (within != nullptr && within->getDefinition() != nullptr &&
        !within->isUnion() && depth != 0)
      eachLink(node, *within->getDefinition(), at,
               field->isAnonymousStructOrUnion() ? path : name + ".", ast,
               depth - 1, visit);
  }
}

/// How deep in a node its links may be.
constexpr unsigned LinkDepth = 2;

/// The struct that `link` points to, if it is a pointer to one.
static const clang::RecordDecl *nodeOf(const clang::FieldDecl &link) {
  if (!link.getType()->isPointerType())
    return nullptr;
  const clang::RecordDecl *node =
      link.getType()->getPointeeType()->getAsRecordDecl();
  return node == nullptr ? nullptr : node->getDefinition();
}

LinkIn linkIn(const clang::FieldDecl &link, const clang::ASTContext &ast) {
  LinkIn found;
  if (const clang::RecordDecl *node = nodeOf(link))
    eachLink(*node, *node, 0, "", ast, LinkDepth,
             [&](const clang::FieldDecl &field, std::uint64_t offset,
                 std::string name) {
               if (&field == &link)
                 found = {.offset = offset / ast.getCharWidth(),
                          .name = std::move(name)};
             });
  return found;
}

bool ownerLink(const clang::Decl &member, const clang::ASTContext &ast) {
  const auto *field = llvm::dyn_cast<clang::FieldDecl>(&member);
  if (field == nullptr || !field->getType()->isPointerType())
    return false;
  // (Amendment 149: `next` of `struct { struct node *next; } link`, too.)
  return hasAnnotation(annotationsOf(field->getType(), ast), OwnedAnnotation) &&
         !linkIn(*field, ast).name.empty();
}

llvm::SmallVector<const clang::FieldDecl *, 2>
linksReleased(const clang::CallExpr &call, const clang::ASTContext &ast) {
  llvm::SmallVector<const clang::FieldDecl *, 2> links;
  if (ast.getLangOpts().CPlusPlus || call.getNumArgs() != 1 ||
      call.getDirectCallee() == nullptr)
    return links;
  const core::LibraryMatch row = rowOf(call);
  const int argument = row.entry == nullptr ? -1 : row.rowArgument(0);
  const core::LibraryParam *released =
      argument < 0 ? nullptr
                   : row.entry->param(static_cast<unsigned>(argument));
  if (released == nullptr ||
      released->effect != core::LibraryParam::Effect::Release ||
      released->handle)
    return links;
  const auto *named =
      llvm::dyn_cast<clang::DeclRefExpr>(call.getArg(0)->IgnoreParenImpCasts());
  const auto *local = named == nullptr
                          ? nullptr
                          : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
  if (local == nullptr || !local->hasLocalStorage() ||
      !local->getType()->isPointerType())
    return links;
  const clang::RecordDecl *record =
      local->getType()->getPointeeType()->getAsRecordDecl();
  // (And the links of the struct that it begins with: `base.next`.)
  while (record != nullptr && record->getDefinition() != nullptr &&
         !record->isUnion()) {
    record = record->getDefinition();
    eachLink(*record, *record, 0, "", ast, LinkDepth,
             [&](const clang::FieldDecl &field, std::uint64_t,
                 const std::string &) { links.push_back(&field); });
    record = record->field_empty()
                 ? nullptr
                 : (*record->field_begin())->getType()->getAsRecordDecl();
  }
  return links;
}

/// The type of the elements that `call` moves, if it is a `memmove` of whole
/// elements within one array; null if not.
static clang::QualType elementsMoved(const clang::CallExpr &call,
                                     const clang::ASTContext &ast) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  const unsigned id = callee == nullptr ? 0 : builtinOf(*callee);
  if (ast.getLangOpts().CPlusPlus || call.getNumArgs() < 3 ||
      (id != clang::Builtin::BImemmove &&
       id != clang::Builtin::BI__builtin_memmove &&
       id != clang::Builtin::BI__builtin___memmove_chk))
    return {};
  const clang::Expr *to = call.getArg(0)->IgnoreParenImpCasts();
  if (!to->getType()->isPointerType() && !to->getType()->isArrayType())
    return {};
  const clang::QualType type =
      to->getType()->isPointerType()
          ? to->getType()->getPointeeType()
          : ast.getAsArrayType(to->getType())->getElementType();
  if (type->isVoidType() || type->isIncompleteType() || type->isFunctionType())
    return {};
  const clang::Expr *array = arrayOf(to, type);
  const clang::Expr *from = arrayOf(call.getArg(1), type);
  if (array == nullptr || from == nullptr)
    return {};
  llvm::FoldingSetNodeID a;
  llvm::FoldingSetNodeID b;
  array->Profile(a, ast, /*Canonical=*/true);
  from->Profile(b, ast, /*Canonical=*/true);
  if (a != b || array->HasSideEffects(ast))
    return {};
  // Whole elements: `n * sizeof *a`.
  const auto whole = [&](const clang::Expr *size, const auto &self) -> bool {
    size = size->IgnoreParenImpCasts();
    clang::Expr::EvalResult value;
    if (size->EvaluateAsInt(value, ast))
      return value.Val.getInt().getZExtValue() %
                 static_cast<std::uint64_t>(
                     ast.getTypeSizeInChars(type).getQuantity()) ==
             0;
    const auto *product = llvm::dyn_cast<clang::BinaryOperator>(size);
    if (product == nullptr)
      return false;
    if (product->getOpcode() == clang::BO_Mul)
      return self(product->getLHS(), self) || self(product->getRHS(), self);
    return product->isAdditiveOp() && self(product->getLHS(), self) &&
           self(product->getRHS(), self);
  };
  return whole(call.getArg(2), whole) ? type : clang::QualType();
}

bool movesElements(const clang::CallExpr &call, const clang::ASTContext &ast) {
  const clang::QualType type = elementsMoved(call, ast);
  return !type.isNull() && ownsWithin(type, ast);
}

bool movesWithin(const clang::CallExpr &call, const clang::ASTContext &ast) {
  return !elementsMoved(call, ast).isNull();
}

bool isPositionType(clang::QualType pointee) {
  return !pointee.isNull() && !pointee->isDependentType() &&
         (pointee->isVoidType() || pointee->isArithmeticType() ||
          pointee->isVectorType() ||
          (pointee->isEnumeralType() && !pointee->isIncompleteType()));
}

const clang::Expr *storedInto(const clang::CallExpr &call, unsigned index) {
  const core::LibraryMatch row = rowOf(call);
  if (row.entry == nullptr)
    return nullptr;
  const int at = row.rowArgument(index);
  const core::LibraryParam *param =
      at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
  if (param == nullptr || !param->into)
    return nullptr;
  for (unsigned i = 0; i < call.getNumArgs(); ++i)
    if (row.rowArgument(i) == static_cast<int>(*param->into))
      return call.getArg(i);
  return nullptr;
}

const clang::Expr *resultArgument(const clang::CallExpr &call) {
  const core::LibraryMatch row = rowOf(call);
  if (row.entry == nullptr || !row.entry->resultIsArgument)
    return nullptr;
  for (unsigned i = 0; i < call.getNumArgs(); ++i)
    if (resultPointsInto(call, i))
      return call.getArg(i);
  return nullptr;
}

/// Whether `function` only reads and changes what `parameter` points to, or
/// returns it: it stores the pointer nowhere, nor does a function it gives it.
// NOLINTNEXTLINE(misc-no-recursion): a few calls deep.
static bool onlyLooksInto(const clang::FunctionDecl &function,
                          const clang::ParmVarDecl &parameter,
                          unsigned depth = 0) {
  if (!function.hasBody() || depth > 3)
    return false;
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
  const clang::ParentMap parents(const_cast<clang::Stmt *>(function.getBody()));
  bool only = true;
  // NOLINTNEXTLINE(misc-no-recursion): the same.
  forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
    const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(each);
    if (!only || reference == nullptr || reference->getDecl() != &parameter)
      return;
    const clang::Stmt *use = parents.getParentIgnoreParenImpCasts(
        const_cast<clang::DeclRefExpr *>(reference)); // NOLINT
    if (const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(use)) {
      only = member->isArrow();
    } else if (const auto *unary =
                   llvm::dyn_cast_or_null<clang::UnaryOperator>(use)) {
      only = unary->getOpcode() == clang::UO_Deref ||
             unary->getOpcode() == clang::UO_LNot;
    } else if (const auto *binary =
                   llvm::dyn_cast_or_null<clang::BinaryOperator>(use)) {
      only = binary->isComparisonOp() || binary->isLogicalOp();
    } else if (const auto *call =
                   llvm::dyn_cast_or_null<clang::CallExpr>(use)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      callee = callee == nullptr ? nullptr : callee->getDefinition();
      for (unsigned i = 0; only && i < call->getNumArgs(); ++i)
        if (call->getArg(i)->IgnoreParenImpCasts() == reference)
          only = callee != nullptr && i < callee->getNumParams() &&
                 onlyLooksInto(*callee, *callee->getParamDecl(i), depth + 1);
    } else {
      only = llvm::isa_and_nonnull<clang::ReturnStmt, clang::IfStmt,
                                   clang::WhileStmt, clang::ArraySubscriptExpr>(
          use);
    }
  });
  return only;
}

const clang::Expr *returnedArgument(const clang::CallExpr &call) {
  const clang::FunctionDecl *callee = call.getDirectCallee();
  callee = callee == nullptr ? nullptr : callee->getDefinition();
  if (callee == nullptr ||
      callee->getLanguageLinkage() == clang::CXXLanguageLinkage)
    return nullptr;
  const clang::ASTContext &ast = callee->getASTContext();
  const auto owns = [&](clang::QualType type) {
    return hasAnnotation(annotationsOf(type, ast), OwnedAnnotation);
  };
  if (ast.getLangOpts().CPlusPlus ||
      !callee->getReturnType()->isPointerType() ||
      owns(callee->getReturnType()))
    return nullptr;
  const clang::ParmVarDecl *result = nullptr;
  bool other = false;
  const auto named = [](const clang::Expr *e) -> const clang::ParmVarDecl * {
    const auto *reference =
        llvm::dyn_cast<clang::DeclRefExpr>(e->IgnoreParenImpCasts());
    return reference == nullptr
               ? nullptr
               : llvm::dyn_cast<clang::ParmVarDecl>(reference->getDecl());
  };
  forEachStatement(callee->getBody(), [&](const clang::Stmt *each) {
    const auto *back = llvm::dyn_cast<clang::ReturnStmt>(each);
    if (back == nullptr)
      return;
    const clang::ParmVarDecl *given =
        back->getRetValue() == nullptr ? nullptr : named(back->getRetValue());
    other = other || given == nullptr || (result != nullptr && given != result);
    result = given;
  });
  if (other || result == nullptr || owns(result->getType()) ||
      !clang::ASTContext::hasSameUnqualifiedType(result->getType(),
                                                 callee->getReturnType()) ||
      result->getFunctionScopeIndex() >= call.getNumArgs())
    return nullptr;
  forEachStatement(callee->getBody(), [&](const clang::Stmt *each) {
    const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
    const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(each);
    // (`ref(o)`, which counts an owner more, gives a share of `o`.)
    const auto step = countStep(*each, ast);
    other = other || (step && step->by > 0 && named(step->object) == result) ||
            (assign != nullptr && assign->isAssignmentOp() &&
             named(assign->getLHS()) == result) ||
            (unary != nullptr &&
             (unary->isIncrementDecrementOp() ||
              unary->getOpcode() == clang::UO_AddrOf) &&
             named(unary->getSubExpr()) == result);
  });
  if (other || !onlyLooksInto(*callee, *result))
    return nullptr;
  const clang::Expr *given = call.getArg(result->getFunctionScopeIndex());
  const clang::Expr *e = given->IgnoreParenCasts();
  if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e);
      address != nullptr && address->getOpcode() == clang::UO_AddrOf)
    return llvm::isa<clang::DeclRefExpr>(address->getSubExpr()->IgnoreParens())
               ? given
               : nullptr;
  const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e);
  const auto *variable =
      reference == nullptr
          ? nullptr
          : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
  return llvm::isa<clang::CallExpr>(e) ||
                 (variable != nullptr && variable->hasLocalStorage())
             ? given
             : nullptr;
}

/// Whether every member of `record`, at any depth, is a plain number or
/// pointer where its type's alignment puts it.
static bool plainMembers(const clang::ASTContext &ast,
                         const clang::RecordDecl &record) {
  if (record.hasAttr<clang::PackedAttr>() || record.hasFlexibleArrayMember())
    return false;
  if (const auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(&record);
      cxx != nullptr && cxx->getNumBases() != 0)
    return false;
  return llvm::all_of(record.fields(), [&](const clang::FieldDecl *field) {
    if (field->isUnnamedBitField() || field->hasAttr<clang::PackedAttr>() ||
        field->hasAttr<clang::NoUniqueAddressAttr>())
      return false;
    const clang::QualType type = ast.getBaseElementType(field->getType());
    if (const clang::RecordDecl *inner = type->getAsRecordDecl())
      return !inner->field_empty() && plainMembers(ast, *inner);
    return type->isIntegralOrEnumerationType() || type->isPointerType() ||
           type->isReferenceType() ||
           type->isSpecificBuiltinType(clang::BuiltinType::Float) ||
           type->isSpecificBuiltinType(clang::BuiltinType::Double);
  });
}

/// PointerBounds::slots of a parameter of type `type`: what the C ABIs of
/// x86-64 and AArch64 say of a struct passed by value.
static unsigned argumentSlots(const clang::ASTContext &ast,
                              clang::QualType type) {
  if (type->isAnyComplexType())
    return 0;
  const clang::RecordDecl *record = type->getAsRecordDecl();
  if (record == nullptr)
    return 1;
  const clang::RecordDecl *definition = record->getDefinition();
  if (definition == nullptr)
    return 0;
  if (const auto *cxx = llvm::dyn_cast<clang::CXXRecordDecl>(definition);
      cxx != nullptr && !cxx->canPassInRegisters())
    return 1;
  const auto bytes =
      static_cast<std::uint64_t>(ast.getTypeSizeInChars(type).getQuantity());
  if (bytes > 16)
    return 1;
  const llvm::Triple &triple = ast.getTargetInfo().getTriple();
  const bool x86 =
      triple.getArch() == llvm::Triple::x86_64 && !triple.isOSWindows();
  if (definition->field_empty() || !(x86 || triple.isAArch64()) ||
      !plainMembers(ast, *definition) ||
      ast.getTypeAlignInChars(type).getQuantity() > 8)
    return 0;
  return x86 && bytes > 8 ? 2 : 1;
}

/// RFC 0063 §1: the conditions in the `type` of a declaration. `result`:
/// of a parameter, what its function returns; null for any other, which has
/// none.
static void
checkConditions(clang::QualType type, clang::SourceLocation at,
                const clang::ASTContext &ast,
                llvm::function_ref<void(clang::SourceLocation, llvm::StringRef,
                                        llvm::StringRef, llvm::StringRef)>
                    report,
                const clang::QualType *result = nullptr) {
  for (unsigned depth = 0;; ++depth) {
    if (const auto *array = ast.getAsArrayType(type)) {
      type = array->getElementType();
      continue;
    }
    if (const auto *function = type->getAs<clang::FunctionProtoType>()) {
      const clang::QualType returned = function->getReturnType();
      checkConditions(returned, at, ast, report);
      for (const clang::QualType parameter : function->getParamTypes())
        checkConditions(parameter, at, ast, report, &returned);
      return;
    }
    // RFC 0063 amendment 1: a struct that a parameter points to, or is.
    const bool record = type->isRecordType();
    if (!type->isPointerType() && !record)
      return;
    for (const TypeAnnotation &annotation : annotationsOf(type, ast)) {
      if (annotation.name != OwnedAnnotation || annotation.argument.empty())
        continue;
      if (result == nullptr || depth > 1)
        report(at, rule::BadAnnotation,
               "WEAVEC_OWNED_IF says when a function takes or leaves a "
               "block, and is for a parameter or what one points to",
               record ? "a struct is given with what it owns"
                      : "write 'WEAVEC_OWNED' here");
      else if (!(*result)->isScalarType())
        report(at, rule::BadAnnotation,
               "WEAVEC_OWNED_IF is over a result that is a number or a "
               "pointer, and the function returns '" +
                   result->getAsString(ast.getPrintingPolicy()) + "'",
               "return whether it succeeded, or write 'WEAVEC_OWNED'");
      else if (!resultsIf(annotation.argument, ast))
        report(at, rule::BadAnnotation,
               "'" + annotation.argument +
                   "' is not a condition of WEAVEC_OWNED_IF",
               "compare the result with zero: 'return == 0', 'return != "
               "NULL', 'return < 0', or 'return' alone; the other results "
               "are not told apart");
    }
    if (record)
      return;
    type = type->getPointeeType();
  }
}

/// Whether `body` tests `parameter` for null: `if (path)`, `path == NULL`.
static bool testsNull(const clang::Stmt *body,
                      const clang::ParmVarDecl &parameter,
                      clang::ASTContext &ast) {
  if (body == nullptr)
    return false;
  const auto names = [&](const clang::Expr *e) {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(e->IgnoreParenImpCasts());
    return named != nullptr && named->getDecl() == &parameter;
  };
  if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(body);
      cast != nullptr && cast->getCastKind() == clang::CK_PointerToBoolean &&
      names(cast->getSubExpr()))
    return true;
  // (In C, the condition is the pointer itself.)
  const clang::Expr *condition = nullptr;
  if (const auto *test = llvm::dyn_cast<clang::IfStmt>(body))
    condition = test->getCond();
  else if (const auto *loop = llvm::dyn_cast<clang::WhileStmt>(body))
    condition = loop->getCond();
  else if (const auto *either =
               llvm::dyn_cast<clang::AbstractConditionalOperator>(body))
    condition = either->getCond();
  else if (const auto *negation = llvm::dyn_cast<clang::UnaryOperator>(body);
           negation != nullptr && negation->getOpcode() == clang::UO_LNot)
    condition = negation->getSubExpr();
  if (condition != nullptr && names(condition))
    return true;
  if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(body)) {
    const auto null = [&](const clang::Expr *e) {
      return e->isNullPointerConstant(
                 ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
             clang::Expr::NPCK_NotNull;
    };
    if (binary->isLogicalOp()
            ? names(binary->getLHS()) || names(binary->getRHS())
            : binary->isEqualityOp() &&
                  ((names(binary->getLHS()) && null(binary->getRHS())) ||
                   (names(binary->getRHS()) && null(binary->getLHS()))))
      return true;
  }
  return llvm::any_of(body->children(), [&](const clang::Stmt *child) {
    return testsNull(child, parameter, ast);
  });
}

namespace {

/// The parameters' and result's bounds a declaration gives (§2).
class Declarations {
public:
  Declarations(clang::ASTContext &ast, clang::DiagnosticsEngine &diagnostics,
               const clang::Preprocessor *preprocessor,
               std::function<void(clang::SourceLocation, llvm::StringRef,
                                  llvm::StringRef, llvm::StringRef)>
                   report)
      : ast(ast), diagnostics(diagnostics), preprocessor(preprocessor),
        report(std::move(report)) {}

  PointerBounds boundsOf(const clang::FunctionDecl &function,
                         clang::QualType type, clang::SourceLocation at) {
    PointerBounds bounds;
    if (!ast.getLangOpts().CPlusPlus &&
        hasAnnotation(annotationsOf(type, ast), SendsAnnotation))
      report(at, rule::BadAnnotation,
             "WEAVEC_SENDS is Safe C++'s, for a callable that may run on "
             "another thread; C has none",
             "remove it; a safe C function does not start threads");
    // RFC 0048 §4: a reference the function keeps.
    if (type->isReferenceType())
      bounds.escapes =
          hasAnnotation(annotationsOf(type, ast), EscapesAnnotation);
    if (!type->isPointerType())
      return bounds;
    bounds.kind = PointerBounds::Kind::Single;
    const clang::QualType pointee = type->getPointeeType();
    bounds.ownedIf =
        static_cast<std::uint8_t>(ownedIf(type, ast).value_or(0U) |
                                  (ownedIf(pointee, ast).value_or(0U) << 3U));
    // RFC 0064 §2: the function may count a share of it, and keep that.
    if (!ast.getLangOpts().CPlusPlus && !pointee.isConstQualified() &&
        refcountOf(pointee) != nullptr)
      bounds.escapes = true;
    // RFC 0042 §5: the table gives a single pointer's size.
    bounds.pointeeSize = objectSize(pointee);
    for (const TypeAnnotation &annotation : annotationsOf(type, ast)) {
      const llvm::StringRef name = annotation.name;
      if (name == EscapesAnnotation || name == KeptByAnnotation) {
        bounds.escapes = true;
        continue;
      }
      if (isParameters(name) && name != SharesAnnotation)
        continue;
      if (name == SharesAnnotation) {
        const auto *record = pointee->getAsRecordDecl();
        if (record != nullptr && record->getDefinition() == nullptr)
          continue;
        if (refcountOf(pointee) == nullptr)
          report(at, rule::BadAnnotation,
                 "WEAVEC_SHARES is for a pointer to a struct that counts its "
                 "owners",
                 "declare the member that counts them 'WEAVEC_REFCOUNT'");
        continue;
      }
      if (name == BorrowedAnnotation) {
        report(
            at, rule::BadAnnotation,
            "WEAVEC_BORROWED is for a field of a struct, the pointers that a "
            "parameter points to ('T *WEAVEC_BORROWED *p'), or a parameter "
            "that is a struct passed by value",
            "remove it: a parameter with no annotation is borrowed for the "
            "call, and a result points into what a WEAVEC_LIFETIMEBOUND "
            "parameter does");
        continue;
      }
      // RFC 0043 §2: an owner is a heap block: not a stack address either.
      if (name == OwnedAnnotation) {
        bounds.owned = true;
        bounds.escapes = true;
        continue;
      }
      if (name == NullTerminatedAnnotation ||
          name == NullTerminatedOrNullAnnotation) {
        bounds.kind = PointerBounds::Kind::NullTerminated;
        bounds.orNull = name == NullTerminatedOrNullAnnotation;
        continue;
      }
      const bool sized =
          name == SizedByAnnotation || name == SizedByOrNullAnnotation;
      bounds.orNull =
          name == CountedByOrNullAnnotation || name == SizedByOrNullAnnotation;
      const int parameter = parameterNamed(function, annotation.argument);
      if (name == EndedByAnnotation) {
        if (parameter < 0 ||
            !function.getParamDecl(static_cast<unsigned>(parameter))
                 ->getType()
                 ->isPointerType()) {
          report(at, rule::BadAnnotation,
                 "'" + annotation.argument +
                     "' in WEAVEC_ENDED_BY names no pointer parameter of '" +
                     function.getName().str() + "'",
                 "name another pointer parameter of the function");
          continue;
        }
        bounds.kind = PointerBounds::Kind::Ended;
        bounds.end = parameter;
        continue;
      }
      bounds.kind = PointerBounds::Kind::Counted;
      if (!sized) {
        if (pointee->isIncompleteType() || pointee->isFunctionType()) {
          report(at, rule::BadAnnotation,
                 "WEAVEC_COUNTED_BY needs a pointer to a complete type",
                 "use WEAVEC_SIZED_BY(n) to give the bound in bytes");
          continue;
        }
        bounds.elementSize = static_cast<std::uint64_t>(
            ast.getTypeSizeInChars(pointee).getQuantity());
      }
      unsigned long long constant = 0;
      if (!llvm::StringRef(annotation.argument).getAsInteger(0, constant)) {
        bounds.constant = constant;
        continue;
      }
      // RFC 0057 §3.2: `*p`, the integer a parameter of a contract points
      // to when the call is made.
      if (llvm::StringRef pointed = annotation.argument;
          pointed.consume_front("*")) {
        const int pointer = parameterNamed(function, pointed.trim());
        const clang::QualType counted =
            pointer < 0 ? clang::QualType()
                        : function.getParamDecl(static_cast<unsigned>(pointer))
                              ->getType();
        const bool contract = contractDeclaration(function) != nullptr &&
                              type != function.getReturnType();
        if (!contract || counted.isNull() || !counted->isPointerType() ||
            !counted->getPointeeType()->isIntegerType()) {
          report(at, rule::BadAnnotation,
                 !contract
                     ? "'" + annotation.argument +
                           "' in the bound is a count read through a pointer, "
                           "which only a parameter of a contract (a "
                           "WEAVEC_FOREIGN declaration with no body) may have"
                     : "'" + annotation.argument +
                           "' in the bound names no parameter of '" +
                           function.getName().str() +
                           "' that points to an integer",
                 !contract ? "take the count by value: a function of the "
                             "program reads it where its caller can see it"
                           : "name a parameter of the declaration whose type "
                             "is a pointer to an integer");
          bounds.kind = PointerBounds::Kind::Single;
          continue;
        }
        bounds.countPointee = pointer;
        bounds.pointeeWidth =
            static_cast<unsigned>(sizeOf(counted->getPointeeType()));
        continue;
      }
      if (parameter < 0) {
        if (ambiguousMacro(annotation.argument)) {
          reportAmbiguous(at, annotation.argument);
          bounds.kind = PointerBounds::Kind::Single;
          continue;
        }
        if (const auto value = macroConstant(annotation.argument)) {
          bounds.constant = *value;
          continue;
        }
        if (memberCount(function, type, annotation.argument, bounds))
          continue;
        if (const auto value = enumerator(annotation.argument)) {
          bounds.constant = *value;
          continue;
        }
      }
      if (parameter < 0 ||
          !function.getParamDecl(static_cast<unsigned>(parameter))
               ->getType()
               ->isIntegerType()) {
        report(at, rule::BadAnnotation,
               "'" + annotation.argument +
                   "' in the bound names no integer parameter of '" +
                   function.getName().str() + "'",
               isName(annotation.argument)
                   ? "name an integer parameter of the function, an integer "
                     "literal, a macro that expands to one, or a constant of "
                     "an enum"
                   : "a bound is a parameter or a constant, and is not "
                     "computed: take the number of elements as a parameter of "
                     "its own, or leave the bound out, and the program finds "
                     "it when it runs");
        bounds.kind = PointerBounds::Kind::Single;
        continue;
      }
      bounds.count = parameter;
      bounds.countSigned =
          function.getParamDecl(static_cast<unsigned>(parameter))
              ->getType()
              ->isSignedIntegerType();
    }
    // RFC 0056 §6, §9: from the declaration alone, whatever the unit's
    // `-fweavec-safe-bounds`, so that a body and its callers in units of
    // either mode agree on its parameters (a unit that finds no bound passes
    // and reads none).
    bounds.held =
        bounds.kind == PointerBounds::Kind::Single && bounds.pointeeSize != 0;
    bounds.position = bounds.kind == PointerBounds::Kind::Single &&
                      !bounds.owned && isPositionType(pointee);
    return bounds;
  }

  /// RFC 0047 §1.1: the result of a member function that is not static,
  /// counted by an integer data member of its class.
  bool memberCount(const clang::FunctionDecl &function, clang::QualType type,
                   llvm::StringRef name, PointerBounds &bounds) const {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    if (method == nullptr || method->isStatic() ||
        type != function.getReturnType())
      return false;
    const clang::CXXRecordDecl *record = method->getParent();
    for (const clang::FieldDecl *field : record->fields()) {
      if (field->getName() != name || field->isBitField() ||
          !field->getType()->isIntegerType())
        continue;
      if (!record->isDependentContext() && record->isCompleteDefinition() &&
          !record->isInvalidDecl()) {
        const clang::ASTRecordLayout &layout = ast.getASTRecordLayout(record);
        bounds.memberOffset = static_cast<std::int64_t>(
            ast
                .toCharUnitsFromBits(static_cast<std::int64_t>(
                    layout.getFieldOffset(field->getFieldIndex())))
                .getQuantity());
        bounds.memberWidth = sizeOf(field->getType());
      }
      bounds.countSigned = field->getType()->isSignedIntegerType();
      return true;
    }
    return false;
  }

  /// Whether a bound is one name, not something to compute.
  [[nodiscard]] static bool isName(llvm::StringRef bound) {
    return llvm::all_of(
        bound, [](char each) { return llvm::isAlnum(each) || each == '_'; });
  }

  /// What the bound `name` is, where it names no member and no parameter.
  [[nodiscard]] std::optional<std::uint64_t>
  constantNamed(llvm::StringRef name) const {
    const std::optional<std::uint64_t> value = macroConstant(name);
    return value ? value : enumerator(name);
  }

  /// A bound that names an object-like macro whose expansion is an integer
  /// constant (`#define SIZE 21`, `#define PIXELS (WIDTH * HEIGHT)`).
  [[nodiscard]] std::optional<std::uint64_t>
  macroConstant(llvm::StringRef name) const {
    if (ambiguousMacro(name))
      return std::nullopt;
    if (name.find_first_of("+-*/%<>(") != llvm::StringRef::npos)
      return constantWritten(name);
    const clang::IdentifierInfo *identifier = identifierOf(name);
    const clang::MacroInfo *macro =
        identifier == nullptr ? nullptr
                              : preprocessor->getMacroInfo(identifier);
    return macro == nullptr ? std::nullopt : literalOf(*macro);
  }

  /// RFC 0041 amendment 44: the value of a bound that is written as a constant
  /// expression of literals, macros and enumerators: `ROWS * 4`, `(MAX + 1)`.
  [[nodiscard]] std::optional<std::uint64_t>
  constantWritten(llvm::StringRef written) const {
    if (preprocessor == nullptr)
      return std::nullopt;
    const std::string text = written.str();
    clang::Lexer lexer({}, ast.getLangOpts(), text.data(), text.data(),
                       text.data() + text.size());
    std::vector<clang::Token> tokens;
    // (The digits of an enumerator's value; a token points to them.)
    std::list<std::string> digits;
    clang::Token token;
    for (bool last = false; !last && tokens.size() <= 256;) {
      last = lexer.LexFromRawLexer(token);
      if (token.is(clang::tok::eof))
        break;
      if (token.isNot(clang::tok::raw_identifier)) {
        tokens.push_back(token);
        continue;
      }
      const llvm::StringRef name = token.getRawIdentifier();
      const std::optional<std::uint64_t> value = constantNamed(name);
      if (!value)
        return std::nullopt;
      const std::string &spelled = digits.emplace_back(std::to_string(*value));
      token.startToken();
      token.setKind(clang::tok::numeric_constant);
      token.setLiteralData(spelled.data());
      token.setLength(static_cast<unsigned>(spelled.size()));
      tokens.push_back(token);
    }
    llvm::ArrayRef<clang::Token> left = tokens;
    const std::optional<std::uint64_t> value = constantOf(left, 0);
    return left.empty() ? value : std::nullopt;
  }

  /// RFC 0041 amendment 38: a bound that names a constant of an `enum` which
  /// is declared outside of functions (`enum { BLOCK = 16 };`).
  [[nodiscard]] std::optional<std::uint64_t>
  enumerator(llvm::StringRef name) const {
    const clang::IdentifierInfo *identifier = identifierOf(name);
    if (identifier == nullptr || ambiguousMacro(name))
      return std::nullopt;
    for (const clang::NamedDecl *each :
         ast.getTranslationUnitDecl()->lookup(identifier))
      if (const auto *constant = llvm::dyn_cast<clang::EnumConstantDecl>(each);
          constant != nullptr && !constant->getInitVal().isNegative())
        return constant->getInitVal().tryZExtValue();
    return std::nullopt;
  }

  /// Whether `name` is a macro the unit undefines, or defines to more than
  /// one value: the rules run at the end of the unit, where the value may
  /// not be the one the bound was written with.
  [[nodiscard]] bool ambiguousMacro(llvm::StringRef name,
                                    unsigned depth = 0) const {
    const clang::IdentifierInfo *identifier = identifierOf(name);
    if (identifier == nullptr || depth > 8)
      return false;
    std::optional<std::optional<std::uint64_t>> first;
    for (const clang::MacroDirective *directive =
             preprocessor->getLocalMacroDirectiveHistory(identifier);
         directive != nullptr; directive = directive->getPrevious()) {
      if (directive->getKind() == clang::MacroDirective::MD_Undefine)
        return true;
      const auto *definition =
          llvm::dyn_cast<clang::DefMacroDirective>(directive);
      if (definition == nullptr)
        continue;
      const auto value = literalOf(*definition->getInfo(), depth);
      if (first.has_value() && *first != value)
        return true;
      first = value;
    }
    return false;
  }

  void reportAmbiguous(clang::SourceLocation at, llvm::StringRef name) {
    report(at, rule::BadAnnotation,
           "the macro '" + name.str() +
               "' in the bound is undefined or redefined in this unit, so "
               "its value where the bound is written is not known",
           "give the bound as an integer literal, or as a macro defined once");
  }

  /// A struct's bounds name its own fields, a literal or a macro that
  /// expands to one (their counts are not used at run time, amendment 1,
  /// but a bound that names nothing is a mistake).
  void checkRecord(const clang::RecordDecl &record) {
    if (!ast.getLangOpts().CPlusPlus)
      checkCount(record);
    for (const clang::FieldDecl *field : record.fields())
      checkConditions(field->getType(), field->getLocation(), ast, report);
    for (const clang::FieldDecl *field : record.fields())
      for (const TypeAnnotation &annotation :
           annotationsOf(field->getType(), ast)) {
        const llvm::StringRef name = annotation.name;
        if (name == SharesAnnotation) {
          report(field->getLocation(), rule::BadAnnotation,
                 "WEAVEC_SHARES is for a parameter",
                 "a member that holds a share is 'WEAVEC_OWNED'");
          continue;
        }
        if (name == PreservesAnnotation) {
          report(field->getLocation(), rule::BadAnnotation,
                 "WEAVEC_PRESERVES is for a parameter",
                 "write it on the parameters of the functions that change the "
                 "struct and release nothing of it");
          continue;
        }
        if (name == SendsAnnotation) {
          report(field->getLocation(), rule::BadAnnotation,
                 "WEAVEC_SENDS is for a parameter",
                 "it says that a function may run the callable on another "
                 "thread; threads that share an object call one that it holds "
                 "under a 'std::mutex' beside it");
          continue;
        }
        if (name == EscapesAnnotation) {
          report(field->getLocation(), rule::BadAnnotation,
                 "WEAVEC_ESCAPES is for a parameter",
                 "a member that only refers to what it points to needs none; "
                 "one that borrows it is WEAVEC_BORROWED");
          continue;
        }
        if (name == KeptByAnnotation) {
          report(field->getLocation(), rule::BadAnnotation,
                 "WEAVEC_KEPT_BY is for a parameter",
                 "a member that keeps what a parameter points to is "
                 "WEAVEC_BORROWED");
          continue;
        }
        if (name == LockedAnnotation || name == UnsharedAnnotation) {
          report(field->getLocation(), rule::BadAnnotation,
                 std::string(name == LockedAnnotation ? "WEAVEC_LOCKED"
                                                      : "WEAVEC_UNSHARED") +
                     " is for a parameter",
                 "it says what the callers of a function did before the call");
          continue;
        }
        if (isParameters(name) || name == BorrowedAnnotation ||
            name == OwnedAnnotation || name == NullTerminatedAnnotation ||
            name == NullTerminatedOrNullAnnotation)
          continue;
        unsigned long long literal = 0;
        if (!llvm::StringRef(annotation.argument).getAsInteger(0, literal))
          continue;
        const bool named =
            namesField(record, annotation.argument, name == EndedByAnnotation);
        if (!named && ambiguousMacro(annotation.argument)) {
          reportAmbiguous(field->getLocation(), annotation.argument);
          continue;
        }
        if (!named && !macroConstant(annotation.argument).has_value() &&
            (name == EndedByAnnotation ||
             !enumerator(annotation.argument).has_value()))
          report(field->getLocation(), rule::BadAnnotation,
                 "'" + annotation.argument + "' in the bound of field '" +
                     field->getName().str() + "' names no field of the struct",
                 isName(annotation.argument)
                     ? "name an integer field of the same struct (a pointer "
                       "field for WEAVEC_ENDED_BY), an integer literal, a "
                       "macro that expands to one, or a constant of an enum"
                     : "a bound is a field, and is not computed: keep the "
                       "number of elements in a field of its own, or leave "
                       "the bound out, and the program finds it when it runs");
      }
  }

  /// RFC 0064 §1: a struct's count is an integer, and it has one.
  void checkCount(const clang::RecordDecl &record) {
    const clang::FieldDecl *first = nullptr;
    for (const clang::FieldDecl *field : record.fields()) {
      const bool own = hasAnnotateAttr(*field, RefcountAnnotation);
      if (!own && (!field->getType()->isRecordType() ||
                   refcountOf(field->getType()) == nullptr))
        continue;
      const std::string name = field->getName().str();
      const clang::QualType type = field->getType().getAtomicUnqualifiedType();
      if (own &&
          (record.isUnion() || field->isBitField() || !type->isIntegerType() ||
           type->isBooleanType() || type->isAnyCharacterType()))
        report(field->getLocation(), rule::BadAnnotation,
               "WEAVEC_REFCOUNT is on '" + name +
                   "', which cannot count owners",
               "put it on a member of a struct, of an integer type or an "
               "atomic one, that is no bit-field");
      else if (first != nullptr)
        report(field->getLocation(), rule::BadAnnotation,
               "the struct has two counts of its owners: '" +
                   first->getName().str() + "' and '" + name + "'",
               "keep WEAVEC_REFCOUNT on the one that says when the block is "
               "released");
      else
        first = field;
    }
  }

  /// RFC 0066 §1: where `WEAVEC_PRESERVES` may stand.
  void checkPreserves(const clang::ParmVarDecl &parameter) {
    const clang::QualType type = parameter.getType();
    const std::vector<TypeAnnotation> annotations = annotationsOf(type, ast);
    if (!hasAnnotation(annotations, PreservesAnnotation))
      return;
    const char *message = nullptr;
    if (hasAnnotation(annotations, OwnedAnnotation) ||
        hasAnnotation(annotations, DropsAnnotation))
      message = "WEAVEC_PRESERVES is on a parameter whose block, or what it "
                "owns, the function takes";
    else if (type->isPointerType() && type->getPointeeType().isConstQualified())
      message = "WEAVEC_PRESERVES is on a pointer to 'const', through which "
                "nothing is released";
    else if (OrderedTypes blocks;
             !type->isPointerType() ||
             (!type->getPointeeType()->isIncompleteType() &&
              (addReferred(type->getPointeeType(), ast, blocks),
               blocks.empty())))
      message = "WEAVEC_PRESERVES is on a parameter that points to nothing "
                "that owns a block";
    if (message != nullptr)
      report(parameter.getLocation(), rule::BadAnnotation, message,
             "remove it: it says that the function releases nothing that what "
             "the parameter points to owns");
  }

  /// RFC 0067 §4: where `WEAVEC_LOCKED` and `WEAVEC_UNSHARED` may stand.
  void checkLocked(const clang::ParmVarDecl &parameter) {
    ThreadKinds threads(ast);
    const clang::QualType type = parameter.getType();
    const std::vector<TypeAnnotation> annotations = annotationsOf(type, ast);
    const bool locked = hasAnnotation(annotations, LockedAnnotation);
    const bool unshared = hasAnnotation(annotations, UnsharedAnnotation);
    if (!locked && !unshared)
      return;
    const std::string macro = locked ? "WEAVEC_LOCKED" : "WEAVEC_UNSHARED";
    if (locked && unshared)
      report(parameter.getLocation(), rule::BadAnnotation,
             "the parameter is WEAVEC_LOCKED and WEAVEC_UNSHARED",
             "keep one: an object that no other thread has needs no lock");
    else if (hasAnnotation(annotations, OwnedAnnotation))
      report(parameter.getLocation(), rule::BadAnnotation,
             macro + " is on a parameter whose block the function takes",
             "remove it: an owner's block is the function's alone");
    else if (!type->isPointerType() ||
             (!type->getPointeeType()->isIncompleteType() &&
              (type->getPointeeType()->isPointerType() ||
               !(unshared
                     ? threads.guards(type->getPointeeType()) ||
                           threads.mayLoosen(type->getPointeeType())
                     : threads.lockOf(type->getPointeeType()) != nullptr))))
      report(parameter.getLocation(), rule::BadAnnotation,
             macro + " is on a parameter that points to no struct with a lock",
             "it is for a pointer to a struct with one 'pthread_mutex_t' (or "
             "another lock) among its members");
  }

  /// RFC 0064 §3 and §4: where its annotations may stand on a function.
  void checkShares(const clang::FunctionDecl &function) {
    if (hasAnnotation(annotationsOf(function.getReturnType(), ast),
                      SharesAnnotation))
      report(function.getLocation(), rule::BadAnnotation,
             "WEAVEC_SHARES is for a parameter",
             "a result that is a share is 'WEAVEC_OWNED'");
    if (hasAnnotation(annotationsOf(function.getReturnType(), ast),
                      PreservesAnnotation))
      report(function.getLocation(), rule::BadAnnotation,
             "WEAVEC_PRESERVES is for a parameter",
             "a result that points into what a parameter owns says "
             "WEAVEC_LIFETIMEBOUND after that parameter's name");
    for (const TypeAnnotation &each :
         annotationsOf(function.getReturnType(), ast))
      if (each.name == LockedAnnotation || each.name == UnsharedAnnotation)
        report(function.getLocation(), rule::BadAnnotation,
               std::string(each.name == LockedAnnotation ? "WEAVEC_LOCKED"
                                                         : "WEAVEC_UNSHARED") +
                   " is for a parameter",
               "a function that takes a lock gives it back before it returns");
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      const clang::QualType type = parameter->getType();
      if (function.isMain() && type->isPointerType() &&
          (hasAnnotation(annotationsOf(type, ast), OwnedAnnotation) ||
           (type->getPointeeType()->isPointerType() &&
            hasAnnotation(annotationsOf(type->getPointeeType(), ast),
                          OwnedAnnotation))))
        report(parameter->getLocation(), rule::BadAnnotation,
               "WEAVEC_OWNED is on what the system gives 'main', which is no "
               "block of the heap",
               "remove it; what the program changes goes into a copy that it "
               "allocates");
      checkPreserves(*parameter);
      checkLocked(*parameter);
      if (type->isPointerType())
        continue;
      const std::vector<TypeAnnotation> annotations = annotationsOf(type, ast);
      if (hasAnnotation(annotations, SharesAnnotation))
        report(parameter->getLocation(), rule::BadAnnotation,
               "WEAVEC_SHARES is for a pointer to a struct that counts its "
               "owners",
               "write it after the '*' of the parameter's type");
      if (const auto *record = type->getAsRecordDecl();
          hasAnnotation(annotations, BorrowedAnnotation) &&
          (record == nullptr ||
           (record->getDefinition() != nullptr && !ownsWithin(type, ast))))
        report(parameter->getLocation(), rule::BadAnnotation,
               "WEAVEC_BORROWED is on a parameter that is passed by value and "
               "owns nothing",
               "remove it: the function has a copy, and nothing of the "
               "caller's to give back");
    }
  }

  /// RFC 0063 amendment 5: an annotation of a type that says nothing where it
  /// stands: after the parameter list, where C++ alone says of a member
  /// function what it does with its object; and on a number.
  void checkPlaces(const clang::FunctionDecl &function) {
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
    const auto written = [](const TypeAnnotation &annotation) {
      const bool conditional =
          annotation.name == OwnedAnnotation && !annotation.argument.empty();
      return "WEAVEC_" + annotation.name.drop_front(7).upper() +
             (conditional ? "_IF" : "");
    };
    for (const TypeAnnotation &annotation :
         annotationsOf(function.getType(), ast)) {
      if (method != nullptr && !method->isStatic() &&
          (annotation.name == EscapesAnnotation ||
           annotation.name == BorrowedAnnotation))
        continue;
      report(function.getLocation(), rule::BadAnnotation,
             written(annotation) + " is after the parameters of '" +
                 function.getNameAsString() + "', where it says nothing",
             "write it after the '*' of the parameter, of the result or of "
             "what a parameter points to: 'struct node *" +
                 written(annotation) + " p'");
      return;
    }
    if (ast.getLangOpts().CPlusPlus)
      return;
    const auto number = [&](clang::QualType type, clang::SourceLocation at) {
      if (!type->isArithmeticType() && !type->isEnumeralType())
        return;
      std::vector<TypeAnnotation> annotations = annotationsOf(type, ast);
      // (These have rules of their own.)
      std::erase_if(annotations, [](const TypeAnnotation &each) {
        return each.name == SharesAnnotation ||
               each.name == BorrowedAnnotation ||
               each.name == PreservesAnnotation ||
               each.name == LockedAnnotation || each.name == UnsharedAnnotation;
      });
      if (!annotations.empty())
        report(at, rule::BadAnnotation,
               written(annotations.front()) +
                   " is on a number, and is for a pointer",
               "remove it, or write it after the '*' of the pointer that it is "
               "about");
    };
    number(function.getReturnType(), function.getLocation());
    for (const clang::ParmVarDecl *parameter : function.parameters())
      number(parameter->getType(), parameter->getLocation());
  }

  /// RFC 0069 §1: `WEAVEC_KEPT_BY(p)` is on a pointer that the function
  /// borrows, and `p` points to a struct that can keep it.
  void checkKeepers(const clang::FunctionDecl &function) {
    const auto wrong = [&](clang::SourceLocation at, const std::string &why,
                           llvm::StringRef fix) {
      report(at, rule::BadAnnotation, "WEAVEC_KEPT_BY " + why, fix);
    };
    if (llvm::any_of(annotationsOf(function.getReturnType(), ast),
                     [](const TypeAnnotation &each) {
                       return each.name == KeptByAnnotation;
                     }))
      wrong(function.getLocation(), "is on a result, and is for a parameter",
            "a result that points into what a parameter does says so on the "
            "parameter: WEAVEC_LIFETIMEBOUND, after its name");
    const auto check = [&](const clang::ParmVarDecl *parameter,
                           const clang::ParmVarDecl *keeper) {
      const std::string name = parameter->getName().str();
      const clang::QualType to =
          keeper == nullptr || !keeper->getType()->isPointerType()
              ? clang::QualType()
              : keeper->getType()->getPointeeType();
      if (keeper == nullptr || keeper == parameter)
        wrong(parameter->getLocation(),
              "on '" + name + "' names no other parameter of '" +
                  function.getNameAsString() + "'",
              "name the parameter that points to the struct that keeps it");
      else if (to.isNull() || to.isConstQualified() ||
               (!to->isRecordType() && !to->isPointerType()))
        wrong(
            parameter->getLocation(),
            "on '" + name + "' names '" + keeper->getName().str() +
                "', which is no pointer to a struct, or to pointers, that the "
                "function may change",
            "name the parameter that points to the struct that keeps it");
      else if (!to->isIncompleteType() && !holdsBorrowed(to, ast) &&
               !lendsElements(keeper->getType(), ast) && !ownsBorrowed(to, ast))
        wrong(parameter->getLocation(),
              "on '" + name + "' names '" + keeper->getName().str() +
                  (to->isPointerType()
                       ? "', and the pointers it points to are not "
                         "WEAVEC_BORROWED"
                       : "', whose struct has no WEAVEC_BORROWED member to "
                         "keep it in"),
              to->isPointerType()
                  ? "say that they are borrowed ('T *WEAVEC_BORROWED *'), or "
                    "declare the parameter WEAVEC_ESCAPES"
                  : "declare the member that keeps it WEAVEC_BORROWED (after "
                    "its '*'), or the parameter WEAVEC_ESCAPES");
      else if ((!parameter->getType()->isPointerType() &&
                (!parameter->getType()->isRecordType() ||
                 !holdsBorrowed(parameter->getType(), ast))) ||
               hasAnnotation(annotationsOf(parameter->getType(), ast),
                             OwnedAnnotation))
        wrong(parameter->getLocation(),
              "is on '" + name +
                  "', which is no pointer that is borrowed, nor a struct that "
                  "holds one",
              "remove it");
    };
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      const std::optional<Keepers> at =
          keeperOf(function, parameter->getFunctionScopeIndex(), ast);
      if (!at)
        continue;
      if (at->anywhere)
        check(parameter, nullptr);
      for (const unsigned keeper : at->in)
        check(parameter, function.getParamDecl(keeper));
    }
  }

  FunctionBounds tableOf(const clang::FunctionDecl &function) {
    FunctionBounds table;
    if (!ast.getSourceManager().isInSystemHeader(function.getLocation()))
      checkPlaces(function);
    if (!ast.getLangOpts().CPlusPlus &&
        !ast.getSourceManager().isInSystemHeader(function.getLocation())) {
      checkShares(function);
      checkKeepers(function);
      const clang::QualType result = function.getReturnType();
      checkConditions(result, function.getLocation(), ast, report);
      for (const clang::ParmVarDecl *parameter : function.parameters())
        checkConditions(parameter->getType(), parameter->getLocation(), ast,
                        report, &result);
    }
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      PointerBounds bounds =
          boundsOf(function, parameter->getType(), parameter->getLocation());
      // RFC 0041 amendment 32: a string that the body tests for null may be.
      if (const clang::FunctionDecl *definition = function.getDefinition();
          definition != nullptr && !bounds.orNull &&
          bounds.kind == PointerBounds::Kind::NullTerminated)
        bounds.orNull = testsNull(
            definition->getBody(),
            *definition->getParamDecl(parameter->getFunctionScopeIndex()), ast);
      bounds.lifetimeBound = parameter->hasAttr<clang::LifetimeBoundAttr>();
      bounds.slots = argumentSlots(ast, parameter->getType());
      table.parameters.push_back(bounds);
    }
    table.result =
        boundsOf(function, function.getReturnType(), function.getLocation());
    // The end a WEAVEC_ENDED_BY names points past the elements, not to an
    // object: neither its entry nor its callers check it as one.
    for (std::size_t i = 0; i < table.parameters.size(); ++i)
      if (const int end = table.parameters[i].end;
          table.parameters[i].kind == PointerBounds::Kind::Ended && end >= 0 &&
          static_cast<std::size_t>(end) < table.parameters.size() &&
          table.parameters[static_cast<std::size_t>(end)].kind ==
              PointerBounds::Kind::Single) {
        PointerBounds &past = table.parameters[static_cast<std::size_t>(end)];
        past.kind = PointerBounds::Kind::None;
        past.pointeeSize = 0;
        past.position = false;
      }
    // RFC 0047 §1.1: in C++, `main`'s `argv` has `argc` elements.
    if (ast.getLangOpts().CPlusPlus && function.isMain() &&
        table.parameters.size() >= 2 &&
        function.getParamDecl(0)->getType()->isIntegerType() &&
        table.parameters[1].kind == PointerBounds::Kind::Single) {
      PointerBounds &arguments = table.parameters[1];
      arguments.kind = PointerBounds::Kind::Counted;
      arguments.count = 0;
      arguments.countSigned = true;
      arguments.elementSize = arguments.pointeeSize;
    }
    return table;
  }

  /// The bytes a pointer to one object of `type` has: `sizeOf`, and 0 for a
  /// struct whose objects the C library cuts short (`struct dirent`; the
  /// table's `cut`), so that its accesses are checked and not the whole.
  [[nodiscard]] std::uint64_t objectSize(clang::QualType type) const {
    return PointerPlaces::cutShort(type, ast) ? 0 : sizeOf(type);
  }

  /// The bytes of a complete object type; 0 for `void`, an incomplete or a
  /// variably modified type, or a function.
  [[nodiscard]] std::uint64_t sizeOf(clang::QualType type) const {
    if (type->isIncompleteType() || type->isFunctionType() ||
        type->isVoidType() || type->isVariablyModifiedType() ||
        type->isDependentType())
      return 0;
    // RFC 0048 §2.1: an object of a class with a virtual base may be a base
    // of another, whose virtual base lies outside its own size: its bytes
    // are not known from its type.
    if (const auto *record = type->getAsCXXRecordDecl();
        record != nullptr && record->hasDefinition() &&
        record->getNumVBases() != 0)
      return 0;
    return static_cast<std::uint64_t>(
        ast.getTypeSizeInChars(type).getQuantity());
  }

  /// RFC 0042 §5: gives each pointer field of `record` the
  /// implicit `weavec.field` annotation, and each field that counts one a
  /// `weavec.count`. A bound that names something else than a sibling
  /// integer field or a constant gives none: the field's loads keep their
  /// guards. `WEAVEC_ENDED_BY` makes a position of the field and of the one
  /// it names (RFC 0056 amendment 49).
  void annotateFields(clang::RecordDecl &record, bool fast) {
    if (record.isInvalidDecl() || record.isDependentType() ||
        record.getDefinition() != &record)
      return;
    // RFC 0047 §1.4: a C++ class's members are annotated only where one
    // declares a bound, so that a class without one compiles as before.
    // RFC 0048 §2.1: in a fast unit every pointer member is, so that a safe
    // function believes what it loads (what a reference member refers to, it
    // believes with no annotation).
    const bool cxx = ast.getLangOpts().CPlusPlus && !fast;
    // (A string member keeps its guards: amendment 17.)
    const auto counted = [&](clang::QualType type) {
      return llvm::any_of(annotationsOf(type, ast), [](const auto &each) {
        return each.name == CountedByAnnotation ||
               each.name == CountedByOrNullAnnotation ||
               each.name == SizedByAnnotation ||
               each.name == SizedByOrNullAnnotation;
      });
    };
    if (cxx && llvm::none_of(record.fields(), [&](const clang::FieldDecl *f) {
          return f->getType()->isPointerType() && counted(f->getType());
        }))
      return;
    for (clang::FieldDecl *field : record.fields())
      annotateField(record, field, cxx);
  }

  /// Whether another field of `record` is `WEAVEC_ENDED_BY(field)`.
  bool endsAnother(const clang::RecordDecl &record,
                   const clang::FieldDecl &field) const {
    return llvm::any_of(record.fields(), [&](const clang::FieldDecl *other) {
      return llvm::any_of(annotationsOf(other->getType(), ast),
                          [&](const TypeAnnotation &each) {
                            return each.name == EndedByAnnotation &&
                                   field.getName() ==
                                       llvm::StringRef(each.argument);
                          });
    });
  }

  /// One field of `annotateFields`: `field` of `record`, whose bound its
  /// type states (RFC 0057 §3.3: a type a contract gave it).
  void annotateField(clang::RecordDecl &record, clang::FieldDecl *field,
                     bool cxx) {
    const auto counted = [&](clang::QualType type) {
      return llvm::any_of(annotationsOf(type, ast), [](const auto &each) {
        return each.name == CountedByAnnotation ||
               each.name == CountedByOrNullAnnotation ||
               each.name == SizedByAnnotation ||
               each.name == SizedByOrNullAnnotation;
      });
    };
    const clang::ASTRecordLayout &layout = ast.getASTRecordLayout(&record);
    auto offsetOf = [&](const clang::FieldDecl &field) {
      return static_cast<std::int64_t>(
          ast
              .toCharUnitsFromBits(static_cast<std::int64_t>(
                  layout.getFieldOffset(field.getFieldIndex())))
              .getQuantity());
    };
    if (field->isBitField() || field->isInvalidDecl())
      return;
    clang::QualType type = field->getType();
    FieldBounds bounds;
    if (const auto *array = ast.getAsConstantArrayType(type)) {
      type = array->getElementType();
      bounds.flags |= FieldBounds::Array;
    }
    // (Not a reference member: Clang's annotation of one is at the object it
    // refers to, where it would say of that object's first pointer, a vtable
    // pointer too, what is true of the reference.)
    if (!type->isPointerType() ||
        (cxx && ((bounds.flags & FieldBounds::Array) != 0 || !counted(type))))
      return;
    bounds.elementSize =
        static_cast<std::int64_t>(sizeOf(type->getPointeeType()));
    clang::FieldDecl *count = nullptr;
    bool known = true;
    // RFC 0058 §4.1: an array of owners the field points to.
    if (type->getPointeeType()->isPointerType() &&
        llvm::any_of(annotationsOf(type->getPointeeType(), ast),
                     [](const TypeAnnotation &each) {
                       return each.name == OwnedAnnotation;
                     }))
      bounds.flags |= FieldBounds::ElementOwner;
    for (const TypeAnnotation &annotation : annotationsOf(type, ast)) {
      const llvm::StringRef name = annotation.name;
      if (name == OwnedAnnotation)
        bounds.flags |= FieldBounds::Owner;
      if (name == BorrowedAnnotation)
        bounds.flags |= FieldBounds::Borrowed;
      if (name == EscapesAnnotation || name == BorrowedAnnotation ||
          name == OwnedAnnotation || isParameters(name))
        continue;
      if (name == NullTerminatedAnnotation ||
          name == NullTerminatedOrNullAnnotation) {
        bounds.kind = FieldBounds::Kind::NullTerminated;
        if (name == NullTerminatedOrNullAnnotation)
          bounds.flags |= FieldBounds::OrNull;
        continue;
      }
      // (A cursor of any type: its end is where its elements end.)
      if (name == EndedByAnnotation) {
        bounds.flags |= FieldBounds::Position;
        continue;
      }
      if ((bounds.flags & FieldBounds::Array) != 0) {
        known = false;
        continue;
      }
      bounds.kind = FieldBounds::Kind::Counted;
      if (name == SizedByAnnotation || name == SizedByOrNullAnnotation)
        bounds.elementSize = 1;
      if (name == CountedByOrNullAnnotation || name == SizedByOrNullAnnotation)
        bounds.flags |= FieldBounds::OrNull;
      unsigned long long literal = 0;
      if (!llvm::StringRef(annotation.argument).getAsInteger(0, literal)) {
        bounds.countOffset = static_cast<std::int64_t>(literal);
        continue;
      }
      if (const auto value = macroConstant(annotation.argument)) {
        bounds.countOffset = static_cast<std::int64_t>(*value);
        continue;
      }
      count = nullptr;
      for (clang::FieldDecl *other : record.fields())
        if (other->getName() == annotation.argument && !other->isBitField() &&
            other->getType()->isIntegerType())
          count = other;
      if (count == nullptr) {
        if (const auto value = enumerator(annotation.argument))
          bounds.countOffset = static_cast<std::int64_t>(*value);
        else
          known = false;
        continue;
      }
      bounds.countOffset = offsetOf(*count) - offsetOf(*field);
      bounds.countWidth = static_cast<std::int64_t>(sizeOf(count->getType()));
      if (count->getType()->isSignedIntegerType())
        bounds.flags |= FieldBounds::CountSigned;
    }
    if (!known ||
        (bounds.kind == FieldBounds::Kind::Counted && bounds.elementSize == 0))
      return;
    if (bounds.kind == FieldBounds::Kind::Single)
      bounds.elementSize =
          static_cast<std::int64_t>(objectSize(type->getPointeeType()));
    if (bounds.kind != FieldBounds::Kind::Single)
      bounds.flags &= ~FieldBounds::Position;
    else if ((bounds.flags & FieldBounds::Owner) == 0 &&
             (isPositionType(type->getPointeeType()) ||
              endsAnother(record, *field)))
      bounds.flags |= FieldBounds::Position;
    // A pointee completed later: its size is the end of the unit's.
    if (bounds.kind == FieldBounds::Kind::Single && bounds.elementSize == 0 &&
        type->getPointeeType()->isIncompleteType() &&
        type->getPointeeType()->isRecordType()) {
      laterPointees.push_back(type->getPointeeType());
      bounds.pointee = static_cast<std::int64_t>(laterPointees.size());
    }
    if (bounds.kind == FieldBounds::Kind::Single &&
        (bounds.flags & (FieldBounds::Position | FieldBounds::Owner |
                         FieldBounds::Array)) == 0 &&
        type->getPointeeType()->isRecordType()) {
      laterSteps.push_back(field);
      bounds.step = static_cast<std::int64_t>(laterSteps.size());
    }
    addAnnotation(*field, FieldAnnotation,
                  {static_cast<std::int64_t>(bounds.kind), bounds.elementSize,
                   bounds.countOffset, bounds.countWidth,
                   static_cast<std::int64_t>(bounds.flags), bounds.pointee,
                   bounds.step});
    if (count != nullptr)
      addAnnotation(*count, CountAnnotation,
                    {offsetOf(*field) - offsetOf(*count), bounds.elementSize,
                     static_cast<std::int64_t>(bounds.flags)});
  }

  /// RFC 0057 §3.3: `WEAVEC_FOREIGN_FIELD(type, field, annotations)`, a
  /// typedef of the member's type with the annotations: from here the
  /// member's type is the typedef's, so that every rule and the passes
  /// read the annotations as if the member's declaration carried them.
  /// With `annotate`, the member gets its implicit annotation for the
  /// passes too.
  void foreignField(const clang::TypedefNameDecl &contract, bool annotate,
                    bool fast) {
    if (contract.isInvalidDecl())
      return;
    const clang::QualType stated = contract.getUnderlyingType();
    clang::FieldDecl *field = nullptr;
    clang::QualType current = stated;
    for (unsigned depth = 0; depth < 16 && field == nullptr; ++depth) {
      if (const auto *of =
              llvm::dyn_cast<clang::TypeOfExprType>(current.getTypePtr())) {
        if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(
                of->getUnderlyingExpr()->IgnoreParens()))
          field = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
        break;
      }
      const clang::QualType next = current.getSingleStepDesugaredType(ast);
      if (next == current)
        break;
      current = next;
    }
    std::string named = "the member";
    for (const auto *attribute : contract.specific_attrs<clang::AnnotateAttr>())
      if (attribute->getAnnotation() == ForeignFieldAnnotation &&
          attribute->args_size() == 2) {
        const auto *record = llvm::dyn_cast<clang::StringLiteral>(
            (*attribute->args_begin())->IgnoreParenCasts());
        const auto *member = llvm::dyn_cast<clang::StringLiteral>(
            (*(attribute->args_begin() + 1))->IgnoreParenCasts());
        if (record != nullptr && member != nullptr)
          named = "'" + member->getString().str() + "' of '" +
                  record->getString().str() + "'";
      }
    // (The typedef's name is the macro's own text: the errors are at the
    // line that uses the macro.)
    const clang::SourceLocation at =
        ast.getSourceManager().getExpansionLoc(contract.getLocation());
    if (field == nullptr || field->isBitField() ||
        !field->getType()->isPointerType()) {
      report(at, rule::BadAnnotation,
             "WEAVEC_FOREIGN_FIELD names " + named +
                 ", which is no pointer member of a struct or a union",
             "name a member whose type is a pointer: WEAVEC_FOREIGN_FIELD("
             "struct iovec, iov_base, WEAVEC_SIZED_BY(iov_len))");
      return;
    }
    std::string text;
    for (const TypeAnnotation &annotation : annotationsOf(stated, ast)) {
      const llvm::StringRef name = annotation.name;
      if ((isParameters(name) && name != SharesAnnotation) ||
          name == SendsAnnotation) {
        report(at, rule::BadAnnotation,
               "WEAVEC_FOREIGN_FIELD gives " + named +
                   " an annotation that is a parameter's",
               "a member's contract is a bound (WEAVEC_COUNTED_BY, "
               "WEAVEC_SIZED_BY, WEAVEC_NULL_TERMINATED), WEAVEC_OWNED or "
               "WEAVEC_BORROWED");
        return;
      }
      text += (name + "(" + annotation.argument + ")").str();
    }
    const auto earlier = foreignFields.find(field);
    if (earlier != foreignFields.end()) {
      if (earlier->second != text)
        report(at, rule::BadAnnotation,
               "a second WEAVEC_FOREIGN_FIELD for " + named +
                   " says something else than the first",
               "keep one contract for the member, in one header");
      return;
    }
    if (!annotationsOf(field->getType(), ast).empty()) {
      report(at, rule::BadAnnotation,
             "WEAVEC_FOREIGN_FIELD names " + named +
                 ", whose own declaration has an annotation",
             "a member of a struct the program defines is annotated where "
             "it is declared");
      return;
    }
    foreignFields.try_emplace(field, text);
    field->setType(stated);
    clang::RecordDecl *record = field->getParent();
    if (record != nullptr)
      record = record->getDefinition();
    if (!annotate || record == nullptr || record->isInvalidDecl() ||
        record->isDependentType())
      return;
    // What the struct's own definition gave the member (one object) goes.
    if (field->hasAttrs())
      llvm::erase_if(field->getAttrs(), [](const clang::Attr *attribute) {
        const auto *annotation = llvm::dyn_cast<clang::AnnotateAttr>(attribute);
        return annotation != nullptr &&
               annotation->getAnnotation() == FieldAnnotation;
      });
    annotateField(*record, field, ast.getLangOpts().CPlusPlus && !fast);
  }

  /// The sizes of the pointees `annotateFields` left to the end of the
  /// unit.
  [[nodiscard]] std::vector<std::uint64_t> laterSizes() const {
    std::vector<std::uint64_t> sizes;
    sizes.reserve(laterPointees.size());
    for (const clang::QualType type : laterPointees)
      sizes.push_back(sizeOf(type));
    return sizes;
  }

  /// RFC 0056 amendment 75: whether each member that `annotateFields` left to
  /// the end of the unit is a position.
  [[nodiscard]] std::vector<bool> laterPositions(const SafeUnit &unit) const {
    std::vector<bool> positions;
    positions.reserve(laterSteps.size());
    for (const clang::FieldDecl *field : laterSteps)
      positions.push_back(isPositionMember(*field, unit, ast));
    return positions;
  }

private:
  std::vector<clang::QualType> laterPointees;
  std::vector<const clang::FieldDecl *> laterSteps;
  /// RFC 0057 §3.3: the members a contract gave annotations, with them.
  llvm::DenseMap<const clang::FieldDecl *, std::string> foreignFields;
  clang::ASTContext &ast;
  [[maybe_unused]] clang::DiagnosticsEngine &diagnostics;
  const clang::Preprocessor *preprocessor;
  std::function<void(clang::SourceLocation, llvm::StringRef, llvm::StringRef,
                     llvm::StringRef)>
      report;

  /// An implicit `annotate(name, values...)`, its arguments constants of
  /// type `long long`, as Sema would have made them.
  void addAnnotation(clang::Decl &declaration, llvm::StringRef name,
                     llvm::ArrayRef<std::int64_t> values) {
    llvm::SmallVector<clang::Expr *, 5> arguments;
    for (const std::int64_t value : values) {
      const llvm::APSInt integer(
          llvm::APInt(64, static_cast<std::uint64_t>(value), /*isSigned=*/true),
          /*isUnsigned=*/false);
      auto *literal =
          clang::IntegerLiteral::Create(ast, integer, ast.LongLongTy, {});
      arguments.push_back(
          clang::ConstantExpr::Create(ast, literal, clang::APValue(integer)));
    }
    declaration.addAttr(clang::AnnotateAttr::CreateImplicit(
        ast, name, arguments.data(), static_cast<unsigned>(arguments.size())));
  }

  [[nodiscard]] const clang::IdentifierInfo *
  identifierOf(llvm::StringRef name) const {
    if (preprocessor == nullptr || name.empty())
      return nullptr;
    return preprocessor->getIdentifierInfo(name);
  }

  /// The number that the object-like macro `macro` expands to, if it is a
  /// constant expression of literals and other such macros (RFC 0041
  /// amendment 39): `21`, `(WIDTH * HEIGHT)`.
  [[nodiscard]] std::optional<std::uint64_t>
  literalOf(const clang::MacroInfo &macro, unsigned depth = 0) const {
    std::vector<clang::Token> tokens;
    if (!expand(macro, tokens, depth))
      return std::nullopt;
    llvm::ArrayRef<clang::Token> left = tokens;
    const std::optional<std::uint64_t> value = constantOf(left, 0);
    return left.empty() ? value : std::nullopt;
  }

  /// The tokens of `macro`, with those of the macros that it names. Each stands
  /// for a number of its own, or for an operator.
  [[nodiscard]] bool expand(const clang::MacroInfo &macro,
                            std::vector<clang::Token> &out,
                            unsigned depth) const {
    if (macro.isFunctionLike() || depth > 8)
      return false;
    for (const clang::Token &token : macro.tokens()) {
      const clang::IdentifierInfo *name =
          token.isAnyIdentifier() ? token.getIdentifierInfo() : nullptr;
      if (name == nullptr) {
        out.push_back(token);
      } else {
        const clang::MacroInfo *inner =
            ambiguousMacro(name->getName(), depth + 1)
                ? nullptr
                : preprocessor->getMacroInfo(name);
        if (inner == nullptr || !expand(*inner, out, depth + 1))
          return false;
      }
      if (out.size() > 256)
        return false;
    }
    return true;
  }

  /// The value of the constant expression that `left` starts with, of the
  /// operators that bind at least as tightly as `level` says: `<<` and `>>`
  /// (0), `+` and `-` (1), `*`, `/` and `%` (2). One that is no `int` on the
  /// way has none.
  static std::optional<std::uint64_t>
  constantOf(llvm::ArrayRef<clang::Token> &left, unsigned level) {
    if (level == 3) {
      if (left.empty())
        return std::nullopt;
      const clang::Token token = left.front();
      left = left.drop_front();
      if (token.is(clang::tok::l_paren)) {
        const std::optional<std::uint64_t> value = constantOf(left, 0);
        if (left.empty() || left.front().isNot(clang::tok::r_paren))
          return std::nullopt;
        left = left.drop_front();
        return value;
      }
      if (token.isNot(clang::tok::numeric_constant))
        return std::nullopt;
      const llvm::StringRef spelled =
          llvm::StringRef(token.getLiteralData(), token.getLength())
              .rtrim("uUlL");
      unsigned long long value = 0;
      if (spelled.getAsInteger(0, value))
        return std::nullopt;
      return value;
    }
    std::optional<std::uint64_t> value = constantOf(left, level + 1);
    while (value && !left.empty()) {
      const clang::tok::TokenKind kind = left.front().getKind();
      const bool shift =
          kind == clang::tok::lessless || kind == clang::tok::greatergreater;
      const bool sum = kind == clang::tok::plus || kind == clang::tok::minus;
      const bool product = kind == clang::tok::star ||
                           kind == clang::tok::slash ||
                           kind == clang::tok::percent;
      const bool ours = (level == 0 && shift) || (level == 1 && sum) ||
                        (level > 1 && product);
      if (!ours)
        break;
      left = left.drop_front();
      const std::optional<std::uint64_t> other = constantOf(left, level + 1);
      value = other ? combined(*value, kind, *other) : std::nullopt;
    }
    return value;
  }
  static std::optional<std::uint64_t>
  combined(std::uint64_t one, clang::tok::TokenKind kind, std::uint64_t other) {
    constexpr std::uint64_t Most = std::numeric_limits<std::int32_t>::max();
    if (one > Most || other > Most)
      return std::nullopt;
    std::uint64_t value = 0;
    if (kind == clang::tok::plus)
      value = one + other;
    else if (kind == clang::tok::minus && one >= other)
      value = one - other;
    else if (kind == clang::tok::star)
      value = one * other;
    else if (kind == clang::tok::slash && other != 0)
      value = one / other;
    else if (kind == clang::tok::percent && other != 0)
      value = one % other;
    else if (kind == clang::tok::lessless && other < 31)
      value = one << other;
    else if (kind == clang::tok::greatergreater && other < 31)
      value = one >> other;
    else
      return std::nullopt;
    return value <= Most ? std::optional(value) : std::nullopt;
  }

  /// Whether `record`, or an anonymous struct or union in it, has a field
  /// `name` of the kind a bound needs (a pointer for WEAVEC_ENDED_BY).
  static bool namesField(const clang::RecordDecl &record, llvm::StringRef name,
                         bool pointer) {
    return llvm::any_of(record.fields(), [&](const clang::FieldDecl *field) {
      if (field->isAnonymousStructOrUnion())
        if (const clang::RecordDecl *inner =
                field->getType()->getAsRecordDecl())
          return namesField(*inner, name, pointer);
      return field->getName() == name &&
             (pointer ? field->getType()->isPointerType()
                      : field->getType()->isIntegerType());
    });
  }

  static int parameterNamed(const clang::FunctionDecl &function,
                            llvm::StringRef name) {
    // RFC 0057 §3.1: a declaration that took its contract's types names
    // parameters as the contract does.
    if (const clang::FunctionDecl *contract = contractDeclaration(function);
        contract != nullptr && contract != &function &&
        contract->getNumParams() == function.getNumParams())
      return parameterNamed(*contract, name);
    for (unsigned i = 0; i < function.getNumParams(); ++i)
      if (function.getParamDecl(i)->getName() == name)
        return static_cast<int>(i);
    return -1;
  }
};

/// The rules for one safe function's body.
class FunctionCheck final : public CodeVisitor<FunctionCheck> {
public:
  using Report = std::function<void(clang::SourceLocation, llvm::StringRef,
                                    llvm::StringRef, llvm::StringRef)>;

  FunctionCheck(clang::ASTContext &ast, const clang::FunctionDecl &function,
                const SafeUnit &unit, Report report, FixPlanner *fixes)
      : ast(ast), function(function), unit(unit), report(std::move(report)),
        fixes(fixes) {}

  /// RFC 0047 §1.2: the rules of bounds only (`index-single`, `call-args`,
  /// `counted-pair`, `string-index`, `string-write`, `field-address`) over a
  /// safe C++ function, whose other rules are Safe C++'s; `tableOf` gives a
  /// callee's bounds from its declaration.
  FunctionCheck(
      clang::ASTContext &ast, const clang::FunctionDecl &function,
      const SafeUnit &unit, Report report,
      std::function<FunctionBounds(const clang::FunctionDecl &)> tableOf,
      FixPlanner *fixes)
      : ast(ast), function(function), unit(unit), report(std::move(report)),
        fixes(fixes), cxx(true), cxxTable(std::move(tableOf)) {}

  /// The results that `run` found to point into the function's own storage.
  [[nodiscard]] std::set<clang::SourceLocation> takeGone() {
    return std::move(gone);
  }

  void run() {
    inferLocals();
    if (cxx)
      collectSteps(function.getBody());
    collectContainers(function.getBody());
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(&function)) {
      for (const clang::CXXCtorInitializer *initializer : constructor->inits())
        if (initializer->isWritten()) {
          TraverseStmt(initializer->getInit());
          if (const clang::FieldDecl *member = initializer->getMember();
              cxx && member != nullptr && member->getType()->isPointerType())
            usedBounds = usedBounds || isPositionMember(*member, unit, ast);
          // RFC 0049 §4: as an assignment to the member is.
          if (initializer->isAnyMemberInitializer())
            singleIntoBound(
                *initializer->getInit(), initializer->getAnyMember()->getType(),
                "field '" + initializer->getAnyMember()->getName().str() + "'",
                initializer->getAnyMember());
          if (cxx && initializer->isAnyMemberInitializer())
            positionIntoSingle(
                *initializer->getInit(), initializer->getAnyMember()->getType(),
                "stored in '" + initializer->getAnyMember()->getName().str() +
                    "'",
                initializer->getAnyMember());
        }
      pairedInitializers(*constructor);
    }
    TraverseStmt(function.getBody());
    // RFC 0051 §4: what the function may not assert, in both languages.
    checkUndefined(ast, function, report, fixes);
    if (!cxx)
      givesBytes();
    checkVariadic(ast, function, unit, report);
    checkIndexes(
        ast, function,
        [&](llvm::StringRef name) -> std::optional<std::uint64_t> {
          return unit.constantNamed ? unit.constantNamed(name) : std::nullopt;
        },
        report);
  }

  /// RFC 0069 amendment 6: callers in other files go by the types: what the
  /// function keeps, or returns, of a struct that holds borrows may point into
  /// the struct itself only if a member of it has the type.
  void givesBytes() {
    if (llvm::all_of(function.redecls(), [&](const auto *each) {
          return inSourceFile(ast.getSourceManager(), each->getLocation());
        }))
      return;
    for (const clang::ParmVarDecl *parameter : function.parameters()) {
      const auto cast = unit.seenAsBytes.find(parameter);
      if (cast == unit.seenAsBytes.end() ||
          !holdsBorrowed(parameter->getType()->getPointeeType(), ast))
        continue;
      const std::optional<Keepers> keepers =
          keeperOf(function, parameter->getFunctionScopeIndex(), ast);
      const bool kept = keepers && !keepers->in.empty();
      const auto shows = [&](clang::QualType holder) {
        return refersInto(holder, parameter->getType()->getPointeeType());
      };
      if (kept ? llvm::all_of(keepers->in,
                              [&](unsigned keeper) {
                                return shows(function.getParamDecl(keeper)
                                                 ->getType()
                                                 ->getPointeeType());
                              })
               : !parameter->hasAttr<clang::LifetimeBoundAttr>() ||
                     shows(function.getReturnType()))
        continue;
      const std::string name = parameter->getName().str();
      report(cast->second->getExprLoc(), rule::Escape,
             "what is " + std::string(kept ? "kept" : "returned") +
                 " may point to the bytes of what '" + name +
                 "' points to, which callers take to be only what that holds",
             "take the pointer to the bytes as a parameter of its own");
    }
  }

  /// RFC 0041, amendment 24: the borrowed parameters the function's results
  /// may point into, as `VisitReturnStmt` finds them.
  [[nodiscard]] llvm::SmallVector<const clang::ParmVarDecl *, 2> returned() {
    inferLocals();
    const bool owned = hasAnnotation(
        annotationsOf(function.getReturnType(), ast), OwnedAnnotation);
    llvm::SmallVector<const clang::ParmVarDecl *, 2> parameters;
    const auto visit = [&](const clang::Stmt *statement,
                           const auto &self) -> void {
      if (statement == nullptr)
        return;
      if (const auto *made = llvm::dyn_cast<clang::ReturnStmt>(statement);
          made != nullptr && made->getRetValue() != nullptr)
        for (const clang::NamedDecl *origin : originsOf(made->getRetValue()))
          if (const auto *parameter =
                  llvm::dyn_cast<clang::ParmVarDecl>(origin);
              parameter != nullptr && !owned)
            parameters.push_back(parameter);
      if (const auto *made = llvm::dyn_cast<clang::ReturnStmt>(statement);
          made != nullptr && made->getRetValue() != nullptr && owned) {
        llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
        eachLent(
            *made->getRetValue(),
            [&](const clang::Expr &lent) {
              for (const clang::NamedDecl *origin : originsOf(&lent))
                if (const auto *parameter =
                        llvm::dyn_cast<clang::ParmVarDecl>(origin))
                  parameters.push_back(parameter);
            },
            seen);
      }
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    visit(function.getBody(), visit);
    return parameters;
  }

  /// RFC 0072 §4: the origins of what the function keeps longer than the call,
  /// as the rule `escape` finds them.
  [[nodiscard]] Origins leaked() {
    Origins found;
    blamed = &found;
    inferLocals();
    TraverseStmt(function.getBody());
    blamed = nullptr;
    return found;
  }

  /// Parameters, each with the one that points to the struct that keeps it.
  using KeptPairs = llvm::SmallVector<
      std::pair<const clang::ParmVarDecl *, const clang::ParmVarDecl *>, 2>;

  /// RFC 0069 §3: the parameters that could say WEAVEC_KEPT_BY and do not, as
  /// `storesBorrowed` and `VisitCallExpr` find them.
  [[nodiscard]] KeptPairs kept() {
    inferLocals();
    KeptPairs found;
    const auto note = [&](const clang::Expr &value,
                          const clang::VarDecl &into) {
      KeptPairs lacking;
      if (!originsOf(&value).empty() && !keptWithin(value, into, lacking))
        found.append(lacking);
    };
    eachPart(function.getBody(), [&](const clang::Stmt *each) {
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
          (assign->getType()->isPointerType() ||
           assign->getType()->isRecordType())) {
        const clang::Expr *place = assign->getLHS()->IgnoreParens();
        if (const Root root = rootOf(*place);
            !cxx && root.pointer != nullptr &&
            ownsBorrowed(place->getType(), ast)) {
          // (RFC 0070 §2: `*out = lines;`, by what the block refers to.)
          llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
          if (const clang::VarDecl *keeper = structAt(*root.pointer))
            eachLent(
                *assign->getRHS(),
                [&](const clang::Expr &lent) { note(lent, *keeper); }, seen);
        } else if (const clang::VarDecl *into = keeperIn(place)) {
          note(*assign->getRHS(), *into);
        }
      }
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      for (unsigned i = 0; call != nullptr && i < call->getNumArgs(); ++i)
        if (const std::optional<Keepers> at = keptAt(*call, i, ast);
            at && !originsOf(call->getArg(i)).empty())
          for (const unsigned keeper : at->in) {
            KeptPairs lacking;
            if (!keptWithin(*call, i, *call->getArg(keeper), lacking))
              found.append(lacking);
          }
    });
    return found;
  }

  /// RFC 0047 §1.2: whether the function indexes or steps a pointer, passes
  /// an array as one or names a member with a bound, which the guard passes
  /// then check against bounds (GuardSafe.cpp).
  [[nodiscard]] bool usesBounds() const { return usedBounds; }

  // RecursiveASTVisitor's names.
  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool TraverseCallExpr(clang::CallExpr *call) {
    return asksObjectSize(*call) ||
           clang::RecursiveASTVisitor<FunctionCheck>::TraverseCallExpr(call);
  }
  bool VisitArraySubscriptExpr(clang::ArraySubscriptExpr *subscript) {
    const clang::Expr *base = subscript->getBase();
    if (cxx && base->getType()->isPointerType() && noElement(base))
      readsEnd(subscript->getExprLoc(), base);
    if (cxx && base->getType()->isPointerType() && !decayed(base))
      usedBounds = true;
    if (base->getType()->isPointerType() && !isZero(subscript->getIdx()) &&
        !runsOn(subscript->getExprLoc(), base) && !bounded(base))
      single(subscript->getExprLoc(), base);
    if (base->getType()->isPointerType() && nullTerminated(base) &&
        !forwardConstant(subscript->getIdx(), false))
      stringIndex(subscript->getExprLoc(), base, subscript->getIdx());
    return true;
  }

  bool VisitUnaryOperator(clang::UnaryOperator *op) {
    if (cxx && op->getOpcode() == clang::UO_Deref &&
        noElement(op->getSubExpr()))
      readsEnd(op->getExprLoc(), op->getSubExpr());
    if (cxx && op->getOpcode() == clang::UO_Deref)
      usedBounds = usedBounds || mayBeEnd(*op->getSubExpr());
    if (op->isIncrementDecrementOp() &&
        op->getSubExpr()->getType()->isPointerType())
      usedBounds =
          usedBounds || (cxx && !libraryIterator(op->getSubExpr()->getType()));
    if (op->isIncrementDecrementOp() &&
        op->getSubExpr()->getType()->isPointerType() &&
        !runsOn(op->getExprLoc(), op->getSubExpr()) &&
        !bounded(op->getSubExpr()))
      single(op->getExprLoc(), op->getSubExpr());
    if (op->isDecrementOp() && op->getSubExpr()->getType()->isPointerType() &&
        nullTerminated(op->getSubExpr()))
      stringIndex(op->getExprLoc(), op->getSubExpr());
    // A count stepped up or down alone is checked at run time (amendment
    // 2: growth against the shadow).
    if (op->isIncrementDecrementOp())
      writesString(*op->getSubExpr(), op->getExprLoc());
    if (!cxx && op->getOpcode() == clang::UO_AddrOf)
      checkLibraryAddress(*op);
    return true;
  }

  /// RFC 0054 §2.1 (amendment 18): an indirect call may pass a struct that
  /// holds pointers as a `void *` without a bound, since its callee is a
  /// safe function, which reaches the bytes only through a checked
  /// conversion, or code that is not safe, which is trusted to keep them.
  /// A library function that writes through a pointer it is given is
  /// neither, so a safe function does not take its address.
  void checkLibraryAddress(const clang::Expr &address) {
    const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(
        (llvm::isa<clang::UnaryOperator>(address)
             ? llvm::cast<clang::UnaryOperator>(address).getSubExpr()
             : llvm::cast<clang::CastExpr>(address).getSubExpr())
            ->IgnoreParens());
    const auto *taken =
        reference != nullptr
            ? llvm::dyn_cast<clang::FunctionDecl>(reference->getDecl())
            : nullptr;
    if (taken == nullptr)
      return;
    // The callee of a direct call is not an address taken.
    for (const clang::DynTypedNode &parent : ast.getParents(address))
      if (const auto *call = parent.get<clang::CallExpr>();
          call != nullptr && call->getCallee()->IgnoreParens() == &address)
        return;
    const auto match = libraryRowOf(*taken, taken->getNumParams());
    if (!match.has_value())
      return;
    for (const core::LibraryParam &parameter : match->entry->params)
      if (parameter.type == core::LibraryParam::Type::Pointer &&
          parameter.effect == core::LibraryParam::Effect::Borrow &&
          (parameter.access == core::LibraryParam::Access::Write ||
           parameter.access == core::LibraryParam::Access::ReadWrite)) {
        report(address.getExprLoc(), rule::PointerBytes,
               "'" + taken->getName().str() +
                   "' writes bytes through a pointer it is given; called "
                   "through its address, it could forge the pointers of "
                   "what it writes",
               "call '" + taken->getName().str() +
                   "' by name, where its arguments are checked, or take its "
                   "address in a function that is not safe");
        return;
      }
  }

  bool VisitBinaryOperator(clang::BinaryOperator *op) {
    if (op->isAdditiveOp() || op->getOpcode() == clang::BO_AddAssign ||
        op->getOpcode() == clang::BO_SubAssign) {
      const clang::Expr *pointer = nullptr;
      if (op->getLHS()->getType()->isPointerType() &&
          op->getRHS()->getType()->isIntegerType())
        pointer = op->getLHS();
      else if (op->getRHS()->getType()->isPointerType() &&
               op->getLHS()->getType()->isIntegerType())
        pointer = op->getRHS();
      const clang::Expr *offset =
          pointer == op->getLHS() ? op->getRHS() : op->getLHS();
      if (cxx && pointer != nullptr && !libraryIterator(pointer->getType()))
        usedBounds = true;
      if (pointer != nullptr && !isZero(offset) &&
          !runsOn(op->getExprLoc(), pointer) && !bounded(pointer))
        single(op->getExprLoc(), pointer);
      if (pointer != nullptr && nullTerminated(pointer) &&
          !forwardConstant(offset, op->getOpcode() == clang::BO_Sub ||
                                       op->getOpcode() == clang::BO_SubAssign))
        stringIndex(op->getExprLoc(), pointer,
                    op->getOpcode() == clang::BO_Add ||
                            op->getOpcode() == clang::BO_AddAssign
                        ? offset
                        : nullptr);
    }
    if (op->getOpcode() == clang::BO_Assign && !isLocalSlot(op->getLHS()) &&
        slotsOf(op->getLHS()) == nullptr)
      keepsElements(*op->getRHS(), op->getLHS()->IgnoreParens()->getType(),
                    op->getExprLoc(), "stored here", op->getLHS());
    if (!cxx && op->getOpcode() == clang::BO_Assign &&
        !isLocalSlot(op->getLHS()) && !isBorrowedSlot(op->getLHS()) &&
        slotsOf(op->getLHS()) == nullptr)
      storesBorrowed(op->getRHS(), op->getExprLoc(), localField(op->getLHS()),
                     op->getLHS());
    if (op->isAssignmentOp()) {
      writesString(*op->getLHS(), op->getExprLoc());
      const bool decrease =
          op->getOpcode() == clang::BO_SubAssign ||
          op->getOpcode() == clang::BO_AddAssign ||
          (op->getOpcode() == clang::BO_Assign && isZero(op->getRHS()));
      assignsCount(*op->getLHS(), *op, decrease);
      if (op->getOpcode() == clang::BO_Assign && !isLocalSlot(op->getLHS()) &&
          !keepsSlot(*op->getRHS(), placeType(*op->getLHS())))
        leavesWithFieldAddress(*op->getRHS());
      if (op->getOpcode() == clang::BO_Assign)
        if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(
                op->getLHS()->IgnoreParenImpCasts())) {
          singleIntoBound(*op->getRHS(), member->getMemberDecl()->getType(),
                          "field '" + member->getMemberDecl()->getName().str() +
                              "'",
                          member->getMemberDecl());
          if (cxx)
            positionIntoSingle(
                *op->getRHS(), member->getMemberDecl()->getType(),
                "stored in '" + member->getMemberDecl()->getName().str() + "'",
                member->getMemberDecl());
        }
    }
    return true;
  }

  bool VisitCastExpr(clang::CastExpr *cast) {
    // RFC 0047 §1.1: in C++ an array passed as a pointer keeps its length;
    // Safe C++'s own rules decide the casts.
    if (cxx) {
      // (An array of `const` characters was passed as a string before.)
      if (cast->getCastKind() == clang::CK_ArrayToPointerDecay &&
          !subscripted.contains(cast) &&
          !(cast->getType()->getPointeeType().isConstQualified() &&
            cast->getType()->getPointeeType()->isAnyCharacterType()))
        usedBounds = true;
      return true;
    }
    switch (cast->getCastKind()) {
    case clang::CK_IntegralToPointer:
      // RFC 0051 §4.3: a constant a system header spells as a function
      // pointer (SIG_IGN, SIG_DFL) is not a pointer anything calls.
      if (cast->getType()->isFunctionPointerType() &&
          ast.getSourceManager().isInSystemMacro(cast->getExprLoc()))
        break;
      // RFC 0067 §5: `(void *)(intptr_t)index`, for a thread that takes one.
      if (onlyCompared(*cast, ast) || passesNumber(*cast, function, ast, unit))
        break;
      report(cast->getExprLoc(), rule::IntToPointer,
             "an integer cannot become a pointer in a safe function",
             "keep the pointer itself rather than its address as an "
             "integer, or convert it in a WEAVEC_GUARDED helper function");
      break;
    case clang::CK_BitCast:
      if (cast->getType()->isPointerType() &&
          cast->getSubExpr()->getType()->isPointerType() &&
          !containerCasts.contains(cast)) {
        checkConstObject(*cast);
        checkPointerCast(*cast);
      }
      break;
    case clang::CK_NoOp:
      if (cast->getType()->isPointerType() &&
          cast->getSubExpr()->getType()->isPointerType())
        checkConstObject(*cast);
      break;
    case clang::CK_FunctionToPointerDecay:
      checkLibraryAddress(*cast);
      break;
    case clang::CK_LValueBitCast:
    case clang::CK_LValueToRValueBitCast:
      if (holdsPointers(cast->getType()))
        report(cast->getExprLoc(), rule::PointerCast,
               "reinterpreting bytes as a type that holds pointers could "
               "forge a pointer",
               "copy the value as its own type, or reinterpret it in a "
               "WEAVEC_GUARDED helper function");
      break;
    default:
      break;
    }
    return true;
  }

  bool VisitMemberExpr(clang::MemberExpr *member) {
    if (cxx && member->isArrow() && noElement(member->getBase()))
      readsEnd(member->getExprLoc(), member->getBase());
    if (cxx) {
      const auto *field =
          llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
      usedBounds =
          usedBounds ||
          boundedBy(annotationsOf(member->getMemberDecl()->getType(), ast)) ||
          (field != nullptr && isPositionMember(*field, unit, ast)) ||
          (member->isArrow() && mayBeEnd(*member->getBase()));
      return true;
    }
    const clang::QualType base =
        member->isArrow() ? member->getBase()->getType()->getPointeeType()
                          : member->getBase()->getType();
    const clang::RecordDecl *record = base->getAsRecordDecl();
    // RFC 0054 §3: a tagged union's member is read under its tag's check.
    if (record == nullptr || !record->isUnion() ||
        !holdsPointers(member->getType()) || isAssignedTo(*member) ||
        taggedMember(*member))
      return true;
    // RFC 0054 §4, E9: the tag the code already tests.
    std::string tag;
    if (auto wanted = tagWant(*member, ast, &tag))
      want(member->getMemberLoc(), std::move(*wanted));
    report(
        member->getMemberLoc(), rule::UnionPointer,
        "reading union member '" +
            memberName(*llvm::cast<clang::FieldDecl>(member->getMemberDecl())) +
            "' may reinterpret another member's bytes as a pointer",
        untaggedNote(*record, ast, tag));
    return true;
  }

  /// RFC 0051 amendment 27: arguments that no declaration gives types to, which
  /// nothing compares with what the function reads. (Clang's warning is an
  /// error in a unit that is safe, but for a function that nothing declares.)
  void checkDeclared(const clang::CallExpr &call,
                     const clang::FunctionDecl *callee) {
    const clang::QualType called = call.getCallee()->getType();
    // (`__builtin_constant_p` has no parameters to say, and no declaration.)
    if (!called->isPointerType() ||
        called->getPointeeType()->getAs<clang::FunctionNoProtoType>() ==
            nullptr ||
        (callee != nullptr && builtinOf(*callee) != 0))
      return;
    const bool declared = callee == nullptr || !callee->isImplicit();
    // (In a newer C it is Clang's error already.)
    if (!declared &&
        ast.getDiagnostics().getDiagnosticLevel(
            clang::diag::ext_implicit_function_decl_c99, call.getExprLoc()) >=
            clang::DiagnosticsEngine::Error &&
        ast.getLangOpts().C99)
      return;
    if (declared && (call.getNumArgs() == 0 ||
                     ast.getDiagnostics().getDiagnosticLevel(
                         clang::diag::warn_strict_uses_without_prototype,
                         call.getExprLoc()) >= clang::DiagnosticsEngine::Error))
      return;
    const std::string name =
        callee == nullptr ? "a function" : "'" + callee->getName().str() + "'";
    report(call.getExprLoc(), rule::Variadic,
           declared ? name + " is declared without its parameters, and nothing "
                             "compares what this call passes with them"
                    : name + " is called, and nothing declares it",
           declared ? "declare the parameters: 'int f(char *p, int n);'"
                    : "include the header that declares it, or define it above "
                      "this function");
  }

  bool VisitCallExpr(clang::CallExpr *call) {
    for (const auto &[index, argument] : llvm::enumerate(call->arguments()))
      if (const clang::MemberExpr *member =
              endOfString(*call, static_cast<unsigned>(index))) {
        // `strtol(s, &p->end, 10)` stores what `p->end = end` would.
        if (!isBorrowedSlot(member))
          storesBorrowed(storedInto(*call, static_cast<unsigned>(index)),
                         argument->getExprLoc(), nullptr, member);
      } else if (!reorders(*call, *argument) &&
                 !outParameter(*call, static_cast<unsigned>(index)) &&
                 !onlyReadsField(*call, static_cast<unsigned>(index))) {
        leavesWithFieldAddress(*argument);
      }
    const clang::FunctionDecl *callee = call->getDirectCallee();
    if (!cxx) {
      checkDeclared(*call, callee);
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        givesElements(*call, i);
    }
    // RFC 0069 §4: the type of the pointer says what the function keeps.
    if (callee == nullptr && !cxx)
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (keptAt(*call, i, ast))
          passedToKeeper(*call, i, nullptr);
    if (callee == nullptr)
      return true;
    if (cxx) {
      // A member operator's object is its first argument.
      const unsigned skip = objectArguments(*call);
      llvm::SmallVector<const clang::Expr *, 8> arguments;
      for (unsigned i = skip; i < call->getNumArgs(); ++i)
        arguments.push_back(call->getArg(i));
      checkArguments(*callee, arguments);
      libraryAccess(*call, *callee);
      return true;
    }
    checkBuiltin(*call, *callee);
    // RFC 0050 §5.1 (D4): Safe C rejects when it compiles what it stopped
    // when it ran, as safe C++ has since RFC 0048.
    libraryAccess(*call, *callee);
    for (unsigned i = 0; i < call->getNumArgs() && i < callee->getNumParams();
         ++i)
      passesString(*call->getArg(i), *callee->getParamDecl(i), *callee);
    const auto *prototype =
        callee->getType()->getAs<clang::FunctionProtoType>();
    // RFC 0057 §3.6: a variadic function with no body in the unit is the
    // foreign rules' (SafeForeign.cpp): what its call passes through `...`
    // decides.
    if (prototype != nullptr && prototype->isVariadic() &&
        callee->isDefined() && !readsByFormat(*callee, unit) &&
        !libraryRowOf(*callee, call->getNumArgs()).has_value()) {
      // RFC 0041 amendment 34.
      const std::string name = callee->getName().str();
      const std::string format = formatOfCall(*callee, *call);
      if (!format.empty() && fixes != nullptr)
        wantFormat(*callee, format, call->getExprLoc(), ast.getSourceManager(),
                   *fixes);
      report(call->getExprLoc(), rule::Variadic,
             "'" + name + "' is variadic, and nothing says what it reads",
             format.empty()
                 ? "give it a format attribute if it reads a printf format, "
                   "call a variant that takes its arguments by type, or call "
                   "it from a WEAVEC_GUARDED helper function"
                 : "declare '" + name + "' with '__attribute__((" + format +
                       "))', and the compiler compares each call with its "
                       "format");
    }
    const FunctionBounds *table = unit.find(callee->getName());
    for (unsigned i = 0; i < call->getNumArgs() && i < callee->getNumParams();
         ++i) {
      const clang::Expr *argument = call->getArg(i);
      const clang::ParmVarDecl *parameter = callee->getParamDecl(i);
      const PointerBounds *bounds =
          table != nullptr && i < table->parameters.size()
              ? &table->parameters[i]
              : nullptr;
      if (bounds != nullptr)
        callArgument(*argument, *parameter, *callee, *bounds);
      if (hasAnnotation(annotationsOf(parameter->getType(), ast),
                        OwnedAnnotation))
        givesBorrow(*call, i,
                    hasAnnotation(annotationsOf(parameter->getType(), ast),
                                  EscapesAnnotation));
      else if ((bounds != nullptr && bounds->escapes) ||
               // (Before the unit's bounds are read: `leaked`.)
               (blamed != nullptr &&
                escapesAnywhere(parameter->getType(), ast)) ||
               (parameter->getType()->isRecordType() && keptAt(*call, i, ast)))
        passedToKeeper(*call, i, parameter);
    }
    return true;
  }

  /// RFC 0072 §3: what the pointers that `pointer` leads to borrow, where `to`,
  /// the type of the place that it goes to, does not say WEAVEC_BORROWED of
  /// them.
  Origins unsaid(const clang::Expr &pointer, clang::QualType to,
                 unsigned depth = 0) const {
    Origins found;
    clang::QualType held = pointer.IgnoreParenCasts()->getType();
    if ((!held->isPointerType() && !held->isArrayType()) || depth > 4)
      return found;
    if (held->isPointerType())
      held = held->getPointeeType();
    while (const auto *array = ast.getAsArrayType(held))
      held = array->getElementType();
    if (!held->isPointerType() || held->isFunctionPointerType())
      return found;
    // (`split(text, &lines)`: what is in the block that `lines` owns.)
    if (!lendsElements(to, ast) &&
        !(to->isPointerType() && ownsBorrowed(to->getPointeeType(), ast))) {
      addLoaded(&pointer, found);
      found.remove_if([&](const clang::NamedDecl *origin) {
        return elsewhere(*origin, held);
      });
    }
    if (!held->getPointeeType()->isPointerType())
      return found;
    // (`T ***`: what the pointers in its elements lead to.)
    Slots slots;
    slotsAt(&pointer, slots);
    const clang::QualType next =
        to->isPointerType() ? to->getPointeeType() : to;
    const auto within = [&](const clang::Expr *value) {
      const Origins more = unsaid(*value, next, depth + 1);
      found.insert(more.begin(), more.end());
    };
    for (const clang::VarDecl *local : slots.locals)
      if (const auto values = valuesOf.find(local); values != valuesOf.end())
        for (const clang::Expr *value : values->second)
          within(value);
    for (const clang::Expr *made : slots.made)
      if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(made))
        for (const clang::Expr *value : list->inits())
          if (value != nullptr)
            within(value);
    return found;
  }

  /// RFC 0072 §3: `value`, a pointer to pointers, goes to a place of the type
  /// `to`, `where`, by which others read them.
  void keepsElements(const clang::Expr &value, clang::QualType to,
                     clang::SourceLocation at, const std::string &where,
                     const clang::Expr *into = nullptr) {
    if (cxx || to.isNull())
      return;
    const Origins origins = unsaid(value, to);
    if (origins.empty())
      return;
    blame(origins);
    // (`*out = lines;`: the caller's array holds what this one borrows.)
    const auto *place =
        into == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::UnaryOperator>(into->IgnoreParens());
    if (const clang::VarDecl *out =
            place == nullptr || place->getOpcode() != clang::UO_Deref
                ? nullptr
                : structAt(*place->getSubExpr());
        out != nullptr && llvm::isa<clang::ParmVarDecl>(out))
      want(at, {.kind = Want::Kind::Lent,
                .declaration = out,
                .subjects = {&firstOf(origins)},
                .depth = 2,
                .level = "certain"});
    report(at, rule::Escape,
           borrowed(firstOf(origins)) +
               " and what reads it by the pointer that is " + where +
               " may keep it",
           "say that the pointers it points to are borrowed: 'T "
           "*WEAVEC_BORROWED *'");
  }

  /// RFC 0072 §3: `call` is given a pointer to pointers in its argument `i`,
  /// and may keep those, unless the parameter says that it only borrows them.
  void givesElements(const clang::CallExpr &call, unsigned i) {
    const clang::Expr *argument = call.getArg(i);
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (rowOf(call).entry != nullptr ||
        (callee != nullptr && builtinOf(*callee) != 0))
      return;
    const clang::ParmVarDecl *parameter =
        callee != nullptr && i < callee->getNumParams()
            ? callee->getParamDecl(i)
            : nullptr;
    clang::QualType to = argument->getType();
    if (parameter != nullptr)
      to = parameter->getType();
    else if (const auto *type = call.getCallee()->getType()->isPointerType()
                                    ? call.getCallee()
                                          ->getType()
                                          ->getPointeeType()
                                          ->getAs<clang::FunctionProtoType>()
                                    : nullptr;
             type != nullptr && i < type->getNumParams())
      to = type->getParamType(i);
    const Origins origins = unsaid(*argument, to);
    if (origins.empty())
      return;
    blame(origins);
    const std::string name = callee == nullptr
                                 ? "the function"
                                 : "'" + callee->getName().str() + "'";
    const std::string which =
        parameter == nullptr || parameter->getName().empty()
            ? "parameter " + std::to_string(i + 1)
            : "parameter '" + parameter->getName().str() + "'";
    const bool said =
        to->isPointerType() && to->getPointeeType()->isPointerType();
    const bool here = callee != nullptr && callee->isDefined();
    const bool lent =
        parameter != nullptr && unit.lends.contains(lentKey(*parameter));
    if (parameter != nullptr && said && (lent || !here))
      want(argument->getExprLoc(),
           {.kind = Want::Kind::Lent,
            .declaration = parameter,
            .subjects = {&firstOf(origins)},
            .depth = 1,
            .level = lent ? "certain" : "choice",
            .description = lent ? "" : " if " + name + " keeps none of them",
            .rests = lent || fixes == nullptr
                         ? std::vector<std::string>{}
                         : std::vector<std::string>{
                               fixes->factOf("lends", *parameter)}});
    else if (llvm::isa<clang::ParmVarDecl>(firstOf(origins)))
      want(argument->getExprLoc(), {.kind = Want::Kind::Escapes,
                                    .declaration = &firstOf(origins),
                                    .subjects = {}});
    report(argument->getExprLoc(), rule::Escape,
           borrowed(firstOf(origins)) + " and " + name +
               (here && !lent ? " keeps it, or gives it to a function that may:"
                              : " may keep it:") +
               " the pointers that " + which +
               " points to are not WEAVEC_BORROWED",
           said ? "declare the parameter 'T *WEAVEC_BORROWED *" +
                      (parameter == nullptr || parameter->getName().empty()
                           ? std::string("p")
                           : parameter->getName().str()) +
                      "', if the function keeps none of those pointers longer "
                      "than the call"
                : "give the function a parameter of the type 'T "
                  "*WEAVEC_BORROWED *', which says that it keeps none of those "
                  "pointers longer than the call");
  }

  /// `call` may keep its argument `i`, of `parameter` (null for one of a call
  /// through a pointer): no borrow, unless it is kept where that ends first.
  void passedToKeeper(const clang::CallExpr &call, unsigned i,
                      const clang::ParmVarDecl *parameter) {
    const clang::Expr *argument = call.getArg(i);
    Origins origins = originsOf(argument);
    // RFC 0069 §2: a struct that is this function's own may keep it, and
    // so may its caller's, if the parameter says so here too.
    const std::optional<Keepers> kept = keptAt(call, i, ast);
    const bool inOne = kept && kept->known();
    const llvm::ArrayRef<unsigned> keepersOf =
        inOne ? llvm::ArrayRef<unsigned>(kept->in) : llvm::ArrayRef<unsigned>();
    KeptPairs lacking;
    if (!cxx && !origins.empty() &&
        leavesUnseen(*argument, "passed to what keeps it"))
      return;
    // The first that this function's caller has, or others.
    const auto *const beyond = llvm::find_if(keepersOf, [&](unsigned keeper) {
      // RFC 0070 §3: or a block that this function made.
      const clang::VarDecl *block =
          cxx ? nullptr : localPointerOf(call.getArg(keeper));
      KeptPairs without;
      if ((!origins.empty() &&
           keptWithin(call, i, *call.getArg(keeper), without)) ||
          (block != nullptr && isMade(*block)))
        return false;
      lacking.append(without);
      return without.empty();
    });
    if (inOne && beyond == keepersOf.end() && lacking.empty())
      return;
    if (beyond != keepersOf.end())
      lacking.clear();
    if (argument->getType()->isRecordType()) {
      // (`parse((struct slice){text, n}, &r)`, of two of its locals.)
      if (inOne && !cxx && origins.empty() &&
          llvm::all_of(keepersOf, [&](unsigned keeper) {
            const clang::VarDecl *into = structAt(*call.getArg(keeper));
            return into != nullptr && isOwnStruct(*into) &&
                   !llvm::isa<clang::ParmVarDecl>(into);
          }))
        return;
      passesWhole(call, *argument, origins, lacking);
      return;
    }
    // (RFC 0064 §2: a caller knows that one may be kept. Amendment 10:
    // and a pointer to one that was read from an object with none inside
    // it does not point into that object.)
    const clang::QualType passed = argument->getType();
    const bool counted = !cxx && passed->isPointerType() &&
                         !passed->getPointeeType().isConstQualified() &&
                         refcountOf(passed->getPointeeType()) != nullptr;
    origins.remove_if([&](const clang::NamedDecl *origin) {
      const auto *given = llvm::dyn_cast<clang::ParmVarDecl>(origin);
      if (cxx || given == nullptr || !given->getType()->isPointerType())
        return false;
      const clang::QualType object = given->getType()->getPointeeType();
      return (!object.isConstQualified() && refcountOf(object) != nullptr) ||
             (counted &&
              // (`p->file` is no pointer to bytes of `*p`.)
              !holdsCounted(object, !llvm::isa<clang::MemberExpr>(
                                        argument->IgnoreParenImpCasts())));
    });
    blame(origins);
    // (A member that says WEAVEC_BORROWED: one that says both is that
    // still.)
    const bool field =
        !origins.empty() && llvm::isa<clang::FieldDecl>(firstOf(origins));
    std::vector<const clang::Decl *> keepers;
    if (parameter != nullptr)
      keepers.push_back(parameter);
    if (!origins.empty() && !field &&
        !wantKeepers(lacking, argument->getExprLoc()))
      want(argument->getExprLoc(), {.kind = Want::Kind::Escapes,
                                    .declaration = &firstOf(origins),
                                    .expression = localGiven(call, i),
                                    .keeper = nullptr,
                                    .subjects = std::move(keepers)});
    const std::string name =
        parameter == nullptr
            ? "parameter " + std::to_string(i + 1) +
                  " of "
                  "the function"
            : "'" +
                  (call.getDirectCallee() == nullptr
                       ? parameter->getName()
                       : parameterName(*call.getDirectCallee(), i))
                      .str() +
                  "'";
    const clang::FunctionDecl *callee = call.getDirectCallee();
    // (No declaration says that one is kept: it may be, as it is counted.)
    if (!origins.empty() && counted && !inOne &&
        (parameter == nullptr ||
         !hasAnnotation(annotationsOf(parameter->getType(), ast),
                        EscapesAnnotation))) {
      report(argument->getExprLoc(), rule::Escape,
             borrowed(firstOf(origins)) + ", and " +
                 (callee == nullptr ? std::string("the function")
                                    : "'" + callee->getNameAsString() + "'") +
                 " may keep what it is given as one of its owners, which '" +
                 passed->getPointeeType().getUnqualifiedType().getAsString(
                     ast.getPrintingPolicy()) +
                 "' counts",
             "declare the parameter a pointer to 'const', if the function only "
             "reads it, or mark '" +
                 firstOf(origins).getName().str() + "' WEAVEC_ESCAPES too");
      return;
    }
    if (!origins.empty())
      report(argument->getExprLoc(), rule::Escape,
             borrowed(firstOf(origins)) +
                 (inOne ? " and cannot be passed to " +
                              (callee == nullptr
                                   ? "a function that keeps it"
                                   : "'" + callee->getNameAsString() +
                                         "', which keeps it") +
                              (keptInOne(call, beyond != keepersOf.end()
                                                   ? *beyond
                                                   : keepersOf.front())
                                   ? " in a struct that is not this function's"
                                   : " where it outlives this call")
                        : " and cannot be passed to the escaping "
                          "parameter " +
                              (parameter == nullptr
                                   ? std::to_string(i + 1) + " of the function"
                                   : name)),
             field ? "remove WEAVEC_BORROWED from the member '" +
                         firstOf(origins).getName().str() +
                         "' (a parameter that is stored in it is then "
                         "WEAVEC_ESCAPES), or pass a copy of what it "
                         "points to"
                   : "mark '" + firstOf(origins).getName().str() +
                         "' WEAVEC_ESCAPES too, or pass a copy of what it "
                         "points to");
  }

  /// RFC 0072 §2: whether `call` keeps what it keeps in its argument `keeper`
  /// in the block of the owner that this points to.
  bool fillsBlock(const clang::CallExpr &call, unsigned keeper) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    const clang::QualType type =
        callee != nullptr && keeper < callee->getNumParams()
            ? callee->getParamDecl(keeper)->getType()
            : clang::QualType();
    return !cxx && !type.isNull() && type->isPointerType() &&
           ownsBorrowed(type->getPointeeType(), ast);
  }

  /// Whether argument `keeper` of `call` points to a struct, and not to
  /// pointers (RFC 0072).
  static bool keptInOne(const clang::CallExpr &call, unsigned keeper) {
    const clang::QualType type = call.getArg(keeper)->getType();
    return !type->isPointerType() || !type->getPointeeType()->isPointerType();
  }

  /// RFC 0069 amendment 1: `call` keeps what the struct `argument` holds, in
  /// one that is not this function's.
  void passesWhole(const clang::CallExpr &call, const clang::Expr &argument,
                   const Origins &origins, const KeptPairs &lacking) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    const std::string where =
        " and cannot be passed to " +
        (callee == nullptr
             ? std::string("a function that keeps it")
             : "'" + callee->getNameAsString() + "', which keeps it") +
        " in a struct that is not this function's";
    if (const auto own = ownStorage(argument, /*all=*/true)) {
      report(argument.getExprLoc(), rule::Escape,
             "'" + text(&argument) + "' points to " + *own + "," + where,
             "give it something that lives as long as that struct");
      return;
    }
    if (origins.empty())
      return;
    blame(origins);
    wantKeepers(lacking, argument.getExprLoc());
    report(argument.getExprLoc(), rule::Escape,
           borrowed(firstOf(origins)) + where, keptWhole());
  }
  /// The note for a struct whose contents are kept, and nothing says so.
  static const char *keptWhole() {
    return "take the struct by value, and say where what its WEAVEC_BORROWED "
           "members point to is kept: 'struct s WEAVEC_KEPT_BY(p) v', for a "
           "struct that the parameter 'p' points to";
  }

  /// Whether an object of `type` may have one inside it that counts its
  /// owners: one of its members, or in its bytes.
  /// `bytes`: its characters may be those of another object.
  static bool holdsCounted(clang::QualType type, bool bytes) {
    while (const clang::ArrayType *array = type->getAsArrayTypeUnsafe())
      type = array->getElementType();
    if (type->isPointerType() || type->isRealFloatingType() ||
        type->isEnumeralType())
      return false;
    if (type->isIntegerType())
      return bytes && (type->isAnyCharacterType() || type->isStdByteType());
    const clang::RecordDecl *record = type->getAsRecordDecl();
    record = record == nullptr ? nullptr : record->getDefinition();
    return record == nullptr || refcountOf(type) != nullptr ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return holdsCounted(field->getType(),
                                 bytes && field->getType()->isArrayType());
           });
  }

  /// The field of a local struct that `lvalue` names.
  static const clang::FieldDecl *localField(const clang::Expr *lvalue) {
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(lvalue->IgnoreParenImpCasts());
    return member != nullptr && containerOf(member) != nullptr
               ? llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl())
               : nullptr;
  }

  /// An argument beside argument `index` that is the address of a local
  /// struct, in which the callee may keep what it is given.
  static const clang::Expr *localGiven(const clang::CallExpr &call,
                                       unsigned index) {
    for (unsigned i = 0; i < call.getNumArgs(); ++i)
      if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
              call.getArg(i)->IgnoreParenImpCasts());
          i != index && address != nullptr &&
          address->getOpcode() == clang::UO_AddrOf &&
          address->getSubExpr()->getType()->isRecordType() &&
          containerOf(address->getSubExpr()) != nullptr)
        return address->getSubExpr();
    return nullptr;
  }

  /// RFC 0047 §1.2: a constructor's arguments, as a call's.
  bool VisitCXXConstructExpr(clang::CXXConstructExpr *construct) {
    if (!cxx || construct->getConstructor() == nullptr)
      return true;
    llvm::SmallVector<const clang::Expr *, 8> arguments(construct->arguments());
    checkArguments(*construct->getConstructor(), arguments);
    return true;
  }

  bool VisitReturnStmt(clang::ReturnStmt *statement) {
    const clang::Expr *value = statement->getRetValue();
    if (value == nullptr)
      return true;
    if (!returnsSlot(*value))
      leavesWithFieldAddress(*value);
    singleIntoBound(*value, function.getReturnType(), "the result", &function);
    if (cxx) {
      positionIntoSingle(*value, function.getReturnType(), "returned",
                         &function);
      return true;
    }
    const auto own = ownStorage(*value, /*all=*/false);
    if (own) {
      gone.insert(value->getExprLoc());
      report(value->getExprLoc(), rule::Escape,
             "the address of " + *own +
                 " cannot be returned: it is gone when "
                 "'" +
                 function.getNameAsString() + "' returns",
             "return the value, write it through a pointer the caller "
             "passes, or allocate it and return a WEAVEC_OWNED pointer");
    }
    if (!own && leavesUnseen(*value, "returned"))
      return true;
    // RFC 0072 §3: callers know what a parameter's own elements are; and what
    // a pointer to bytes is that a function returns.
    if (llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
        elementsOf(*value, seen) == nullptr)
      keepsElements(*value, function.getReturnType(), value->getExprLoc(),
                    "returned");
    returnsBytes(*value);
    // (An owner is returned, or `owner-source` says that it is none.)
    if (hasAnnotation(annotationsOf(function.getReturnType(), ast),
                      OwnedAnnotation)) {
      if (!own)
        leavesWithBorrow(*value, value->getExprLoc(), Leaves::Returned);
      return true;
    }
    for (const clang::NamedDecl *origin : originsOf(value))
      if (!origin->hasAttr<clang::LifetimeBoundAttr>() ||
          !llvm::isa<clang::ParmVarDecl>(origin)) {
        if (llvm::isa<clang::ParmVarDecl>(origin))
          want(value->getExprLoc(), {.kind = Want::Kind::Lifetime,
                                     .declaration = origin,
                                     .expression = nullptr,
                                     .keeper = nullptr,
                                     .subjects = {}});
        report(value->getExprLoc(), rule::Escape,
               borrowed(*origin) + " and cannot be returned",
               llvm::isa<clang::ParmVarDecl>(origin)
                   ? "mark the parameter WEAVEC_LIFETIMEBOUND (after its "
                     "name), so that callers treat the result as borrowed "
                     "from it"
                   : "return an offset or a copy instead: a pointer from a "
                     "borrowed field or a local holding one cannot leave "
                     "the call");
        break;
      }
    return true;
  }

  /// RFC 0072 §2: a caller takes what a function returns that is given
  /// `const char *WEAVEC_BORROWED *names` for one of those, not for the bytes
  /// of the array.
  void returnsBytes(const clang::Expr &value) {
    const clang::QualType result = function.getReturnType();
    if (!result->isPointerType() || (!result->isVoidPointerType() &&
                                     !result->getPointeeType()->isCharType()))
      return;
    for (const clang::NamedDecl *origin : originsOf(&value)) {
      const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(origin);
      llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
      if (parameter == nullptr || !lendsElements(parameter->getType(), ast) ||
          !parameter->hasAttr<clang::LifetimeBoundAttr>() ||
          originsOf(&value).size() != 1 || heldWithin(&value, *parameter, seen))
        continue;
      report(value.getExprLoc(), rule::Escape,
             "what is returned may point to where the pointers of '" +
                 parameter->getName().str() +
                 "' are, not to what they point to",
             "return one of the pointers, or take no 'WEAVEC_BORROWED *' here");
    }
  }

  bool VisitVarDecl(clang::VarDecl *variable) {
    // RFC 0047 §1.2: a reference that could change a bounded member or its
    // count apart from the other.
    if (cxx && variable->hasInit() &&
        variable->getType()->isLValueReferenceType() &&
        !variable->getType()->getPointeeType().isConstQualified())
      if (const clang::FieldDecl *field = pairedMember(variable->getInit()))
        fieldReference(variable->getInit()->getExprLoc(), *field);
    if (cxx)
      return true;
    if (!llvm::isa<clang::ParmVarDecl>(variable))
      checkConditions(variable->getType(), variable->getLocation(), ast,
                      [&](clang::SourceLocation at, llvm::StringRef rule,
                          llvm::StringRef message, llvm::StringRef fix) {
                        report(at, rule, message.str(), fix.str());
                      });
    if (variable->hasInit() && !variable->hasLocalStorage()) {
      storesBorrowed(variable->getInit(), variable->getLocation());
      keepsElements(*variable->getInit(), variable->getType(),
                    variable->getLocation(), "stored here");
    }
    if (variable->hasInit() && !variable->hasLocalStorage())
      leavesWithFieldAddress(*variable->getInit());
    return true;
  }

  /// RFC 0057 amendment 22: an initializer stores a member with a bound
  /// without naming it, and a checked C++ unit compares that store too (a
  /// contract may give the struct to foreign code, which believes the
  /// member's bound).
  void storesBounded(const clang::RecordDecl *record) {
    if (record == nullptr)
      return;
    usedBounds =
        usedBounds ||
        llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
          return boundedBy(annotationsOf(field->getType(), ast)) ||
                 (field->getType()->isPointerType() &&
                  isPositionMember(*field, unit, ast));
        });
  }

  /// RFC 0056 amendments 74 and 75: whether `pointer`, to a struct, may be
  /// where an array ends inside a larger object: the shadow, which a checked
  /// unit asks, says nothing of that end.
  bool mayBeEnd(const clang::Expr &pointer) {
    const clang::QualType type = pointer.getType();
    return !unit.fast && type->isPointerType() &&
           type->getPointeeType()->isRecordType() && positions.mayEnd(pointer);
  }

  bool VisitCXXParenListInitExpr(clang::CXXParenListInitExpr *list) {
    if (cxx)
      storesBounded(list->getType()->getAsRecordDecl());
    return true;
  }

  bool VisitInitListExpr(clang::InitListExpr *visited) {
    // A local aggregate's WEAVEC_BORROWED fields may take borrowed pointers.
    const clang::InitListExpr *list =
        visited->isSyntacticForm() && visited->getSemanticForm() != nullptr
            ? visited->getSemanticForm()
            : visited;
    const clang::RecordDecl *record = list->getType()->getAsRecordDecl();
    if (record != nullptr && list == visited)
      checkCountedInit(ast, *list, *record, report);
    if (cxx) {
      storesBounded(record);
      return true;
    }
    const bool local = initializesLocal(*list) || initializesLocal(*visited);
    const bool slots = initializesSlots(*list) || initializesSlots(*visited);
    unsigned index = 0;
    llvm::SmallVector<const clang::FieldDecl *, 8> fields;
    if (record != nullptr && !record->isUnion())
      fields.append(record->field_begin(), record->field_end());
    // (`{TEXT, {.text = name}}`: ownership's rules follow a member that owns.)
    else if (const clang::FieldDecl *one =
                 record == nullptr ? nullptr
                                   : list->getInitializedFieldInUnion();
             one != nullptr &&
             hasAnnotation(annotationsOf(one->getType(), ast), OwnedAnnotation))
      fields.push_back(one);
    for (const clang::Expr *element : list->inits()) {
      const clang::FieldDecl *field =
          index < fields.size() ? fields[index] : nullptr;
      ++index;
      if (element != nullptr &&
          (field == nullptr || !keepsSlot(*element, field->getType())))
        leavesWithFieldAddress(*element);
      if (element == nullptr || !(element->getType()->isPointerType() ||
                                  holdsBorrowed(element->getType(), ast)))
        continue;
      if (slots)
        continue;
      // RFC 0072 §2: `{{a, b}}`, in a member whose elements say
      // WEAVEC_BORROWED, and an owner that is given to a struct whose own
      // contents are followed.
      if (local && ((field == nullptr && inLentArray(*list)) ||
                    (field != nullptr &&
                     hasAnnotation(annotationsOf(field->getType(), ast),
                                   OwnedAnnotation) &&
                     holdsBorrowed(list->getType(), ast))))
        continue;
      if (field != nullptr)
        keepsElements(*element, field->getType(), element->getExprLoc(),
                      "stored in '" + field->getName().str() + "'");
      if (local && ((field != nullptr &&
                     hasAnnotation(annotationsOf(field->getType(), ast),
                                   BorrowedAnnotation)) ||
                    element->getType()->isRecordType()))
        continue;
      storesBorrowed(element, element->getExprLoc(),
                     local && !leavesLocals(*list) && !leavesLocals(*visited)
                         ? field
                         : nullptr);
    }
    return true;
  }

  bool VisitVAArgExpr(clang::VAArgExpr *argument) {
    if (cxx)
      return true;
    if (holdsPointers(argument->getType()))
      report(argument->getExprLoc(), rule::Variadic,
             "a variadic argument read as a type that holds pointers could "
             "forge a pointer",
             "take the arguments by type, or read them in a WEAVEC_GUARDED "
             "helper function");
    return true;
  }

  bool VisitGCCAsmStmt(clang::GCCAsmStmt *statement) {
    if (cxx)
      return true;
    // An empty template is a compiler barrier: it touches no memory itself.
    if (statement->getNumOutputs() == 0 && statement->getNumInputs() == 0 &&
        statement->getAsmString().empty())
      return true;
    forbidden(statement->getAsmLoc(), "inline assembly");
    return true;
  }
  bool VisitMSAsmStmt(clang::MSAsmStmt *statement) {
    if (cxx)
      return true;
    forbidden(statement->getAsmLoc(), "inline assembly");
    return true;
  }
  bool VisitIndirectGotoStmt(clang::IndirectGotoStmt *statement) {
    if (cxx)
      return true;
    forbidden(statement->getGotoLoc(), "a computed goto");
    return true;
  }
  bool VisitAddrLabelExpr(clang::AddrLabelExpr *label) {
    if (cxx)
      return true;
    forbidden(label->getExprLoc(), "a label's address");
    return true;
  }

  bool VisitAttributedStmt(clang::AttributedStmt *statement) {
    if (cxx)
      return true;
    for (const clang::Attr *attribute : statement->getAttrs())
      if (const auto *annotate = llvm::dyn_cast<clang::AnnotateAttr>(attribute);
          annotate != nullptr && annotate->getAnnotation() == UnsafeAnnotation)
        report(statement->getBeginLoc(), rule::UnsafeBlock,
               "a WEAVEC_UNSAFE block cannot be inside a safe function",
               "move the block into a WEAVEC_GUARDED or WEAVEC_UNSAFE "
               "function that the safe one calls");
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  clang::ASTContext &ast;
  const clang::FunctionDecl &function;
  const SafeUnit &unit;
  Report report;
  /// RFC 0049: the unit's fix planner (null: no fixes).
  FixPlanner *fixes = nullptr;
  /// RFC 0072 §4: where the origins of what the function keeps go.
  Origins *blamed = nullptr;
  void blame(const Origins &origins) const {
    if (blamed != nullptr)
      blamed->insert(origins.begin(), origins.end());
  }
  std::set<clang::SourceLocation> gone;
  /// Local pointer variables that always point into the function's own
  /// storage (`ownStorage`), and what they point into.
  llvm::DenseMap<const clang::VarDecl *, std::string> localOwn;
  /// Locals that may hold a pointer to more than one object.
  llvm::DenseMap<const clang::VarDecl *, bool> localBounded;
  llvm::DenseMap<const clang::VarDecl *, Origins> localOrigins;
  /// What each pointer variable and each local struct is given, a field of
  /// the struct too.
  llvm::DenseMap<const clang::VarDecl *, std::vector<const clang::Expr *>>
      valuesOf;
  /// Local structs that a call may fill with what `valuesOf` does not name.
  llvm::DenseSet<const clang::VarDecl *> filledUnseen;
  /// The structs taken by value that the function stores a borrow in (RFC 0069
  /// amendment 5): `valuesOf` has what, beside what the caller gave.
  llvm::DenseSet<const clang::VarDecl *> filledGiven;
  /// RFC 0070 §3: what the function stores in the WEAVEC_BORROWED members of a
  /// block that it made, by the local that owns the block.
  llvm::DenseMap<const clang::VarDecl *, std::vector<const clang::Expr *>>
      storedInBlock;
  /// And in its WEAVEC_OWNED members.
  llvm::DenseMap<const clang::VarDecl *, std::vector<const clang::Expr *>>
      ownersInBlock;
  /// RFC 0072 §2: what calls store in the block of a local that they are given
  /// the address of: `split(text, &lines)`.
  llvm::DenseMap<const clang::VarDecl *, std::vector<const clang::Expr *>>
      storedByCalls;
  /// Local structs with `WEAVEC_BORROWED` fields that hold nothing but what
  /// `localOrigins` says: pointers from the function's parameters, from
  /// memory and to globals, never to its own locals or blocks.
  llvm::DenseSet<const clang::VarDecl *> knownStructs;
  /// RFC 0072 §2: what the owners in a local struct are given.
  llvm::DenseMap<const clang::VarDecl *, std::vector<const clang::Expr *>>
      blocksOf;
  /// RFC 0042: locals that may hold a pointer into a string, or the
  /// address of a pointer field; variables assigned after their
  /// initialization; variables whose string `strlen` measures.
  llvm::DenseSet<const clang::VarDecl *> localStrings;
  /// Those that may hold what `c_str()` gives.
  llvm::DenseSet<const clang::VarDecl *> libraryStrings;
  llvm::DenseSet<const clang::VarDecl *> localFieldAddresses;
  llvm::DenseSet<const clang::VarDecl *> reassigned;
  llvm::DenseSet<const clang::VarDecl *> assignedOnce;
  llvm::DenseSet<const clang::VarDecl *> measuredStrings;
  /// Where each variable is changed after its declaration, and where
  /// `strlen` measures its string; variables whose address is taken; and
  /// the loops.
  llvm::DenseMap<const clang::VarDecl *, std::vector<clang::SourceLocation>>
      changes;
  llvm::DenseMap<const clang::VarDecl *, std::vector<clang::SourceLocation>>
      measurements;
  llvm::DenseSet<const clang::VarDecl *> pointedAt;
  std::vector<clang::SourceRange> loops;
  /// The values each local pointer variable is assigned, and the variables
  /// that only ever point into a string whose length the function has.
  llvm::DenseMap<const clang::VarDecl *, std::vector<const clang::Expr *>>
      pointerValues;
  llvm::DenseSet<const clang::VarDecl *> measuredPointers;
  /// The locals whose address the function takes.
  llvm::DenseSet<const clang::VarDecl *> addressedLocals;
  /// And those to a block in which it stores a pointer: `v->at = text;`.
  llvm::DenseSet<const clang::VarDecl *> filledBlocks;
  /// What an integer variable declared with no value is assigned.
  llvm::DenseMap<const clang::VarDecl *, const clang::Expr *> integerValues;

  /// What a local pointer variable is assigned: its initializer and every
  /// `=`; a local whose address is taken may be written through it.
  void inferLocals() {
    llvm::DenseMap<const clang::VarDecl *, std::vector<const clang::Expr *>>
        assigned;
    llvm::DenseSet<const clang::VarDecl *> addressed;
    collectAssignments(function.getBody(), assigned, addressed);
    addressedLocals = addressed;
    collectOrigins(function.getBody());
    for (auto &[variable, values] : assigned)
      localBounded[variable] = true;
    for (const clang::VarDecl *variable : addressed)
      localBounded[variable] =
          boundedBy(annotationsOf(variable->getType(), ast));
    // (A pointer that may hold something else as well is the run time's.)
    for (bool changed = !cxx; changed;) {
      changed = false;
      for (const auto &[variable, values] : assigned) {
        if (addressed.contains(variable) || localOwn.contains(variable) ||
            values.empty())
          continue;
        std::optional<std::string> own;
        for (const clang::Expr *value : values)
          if (own = ownStorage(*value, /*all=*/true); !own)
            break;
        if (own) {
          localOwn[variable] = *own;
          changed = true;
        }
      }
    }
    collectTyped(function.getBody());
    pointerValues = assigned;
    findMeasuredPointers();
    for (bool changed = true; changed;) {
      changed = false;
      for (auto &[variable, values] : assigned) {
        for (const clang::Expr *value : values) {
          if (!localStrings.contains(variable) && nullTerminated(value)) {
            localStrings.insert(variable);
            changed = true;
          }
          if (cxx && !libraryStrings.contains(variable) &&
              libraryString(value)) {
            libraryStrings.insert(variable);
            changed = true;
          }
          if (!localFieldAddresses.contains(variable) &&
              carriesFieldAddress(*value)) {
            localFieldAddresses.insert(variable);
            changed = true;
          }
        }
        if (addressed.contains(variable))
          continue;
        bool isBounded = true;
        for (const clang::Expr *value : values)
          isBounded = isBounded && bounded(value);
        if (isBounded != localBounded[variable]) {
          localBounded[variable] = isBounded;
          changed = true;
        }
      }
    }
  }

  /// What each pointer variable of the function, a parameter too, may be
  /// given: by an assignment, or by a library call that stores a pointer
  /// into another argument in it (`strtol(s, &end, 10)`).
  void collectOrigins(const clang::Stmt *body) {
    // Local structs whose address may be written through.
    llvm::DenseSet<const clang::VarDecl *> written;
    // What is stored in the block that a local points to.
    // (`assigned`: as an element, `*v = p`.)
    struct InBlock {
      const clang::VarDecl *block = nullptr;
      const clang::Expr *value = nullptr;
      bool assigned = false;
    };
    std::vector<InBlock> inBlocks;
    const auto pointerOf =
        [](const clang::Expr *lvalue) -> const clang::VarDecl * {
      const auto *reference =
          llvm::dyn_cast<clang::DeclRefExpr>(lvalue->IgnoreParenImpCasts());
      const auto *variable =
          reference == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
      return variable != nullptr && variable->hasLocalStorage() &&
                     variable->getType()->isPointerType()
                 ? variable
                 : nullptr;
    };
    const auto givenStruct =
        [&](const clang::Expr *lvalue) -> const clang::ParmVarDecl * {
      const auto *parameter =
          cxx ? nullptr
              : llvm::dyn_cast_or_null<clang::ParmVarDecl>(containerOf(lvalue));
      if (parameter == nullptr || !parameter->getType()->isRecordType() ||
          !holdsBorrowed(parameter->getType(), ast))
        parameter = nullptr;
      if (parameter != nullptr && filledGiven.insert(parameter).second)
        knownStructs.insert(parameter);
      return parameter;
    };
    // The struct that what is given its `address` may store in.
    const auto changedStruct =
        [&](const clang::UnaryOperator &address) -> const clang::VarDecl * {
      const clang::Expr *place = address.getSubExpr();
      const clang::VarDecl *local = structOf(place);
      const bool isGiven =
          local == nullptr && !cxx && place->getType()->isRecordType();
      if ((local == nullptr && !isGiven) || onlyRead(address))
        return nullptr;
      return isGiven ? givenStruct(place) : local;
    };
    const auto collect = [&](const clang::Stmt *statement,
                             const auto &self) -> void {
      if (statement == nullptr)
        return;
      if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(statement))
        for (const clang::Decl *decl : declaration->decls())
          if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl);
              variable != nullptr &&
              (isLocalPointer(*variable) || isLocalView(*variable) ||
               isSlots(*variable))) {
            if (isLocalView(*variable))
              knownStructs.insert(variable);
            if (variable->hasInit())
              valuesOf[variable].push_back(variable->getInit());
          }
      if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(statement);
          op != nullptr && op->getOpcode() == clang::BO_Assign) {
        if (const clang::VarDecl *variable = pointerOf(op->getLHS()))
          valuesOf[variable].push_back(op->getRHS());
        else if (const clang::VarDecl *slots = slotsOf(op->getLHS()))
          valuesOf[slots].push_back(op->getRHS());
        else if (const clang::VarDecl *base = structOf(op->getLHS()))
          (hasAnnotation(annotationsOf(op->getLHS()->getType(), ast),
                         OwnedAnnotation)
               ? blocksOf
               : valuesOf)[base]
              .push_back(op->getRHS());
        else if (const clang::VarDecl *given =
                     hasAnnotation(annotationsOf(op->getLHS()->getType(), ast),
                                   OwnedAnnotation)
                         ? nullptr
                         : givenStruct(op->getLHS()))
          valuesOf[given].push_back(op->getRHS());
        else if (const clang::VarDecl *block = blockOf(*op->getLHS()))
          inBlocks.push_back(
              {.block = block,
               .value = op->getRHS(),
               .assigned =
                   block->getType()->getPointeeType()->isPointerType()});
        else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(
                     op->getLHS()->IgnoreParens());
                 member != nullptr && member->isArrow() &&
                 hasAnnotation(
                     annotationsOf(member->getMemberDecl()->getType(), ast),
                     OwnedAnnotation))
          if (const clang::VarDecl *made = localPointerOf(member->getBase()))
            ownersInBlock[made].push_back(op->getRHS());
      }
      if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(statement);
          address != nullptr && address->getOpcode() == clang::UO_AddrOf)
        if (const clang::VarDecl *base = changedStruct(*address)) {
          // RFC 0069 §2: a call that fills it stores what it is said to keep.
          if (const auto values = filledWith(*address))
            llvm::append_range(valuesOf[base], *values);
          else
            written.insert(base);
        }
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement))
        for (unsigned i = 0; i < call->getNumArgs(); ++i) {
          if (const clang::FunctionDecl *callee = call->getDirectCallee();
              callee != nullptr && i < callee->getNumParams() &&
              hasAnnotation(
                  annotationsOf(callee->getParamDecl(i)->getType(), ast),
                  OwnedAnnotation))
            for (unsigned j = 0; j < call->getNumArgs(); ++j)
              if (const clang::VarDecl *block = localPointerOf(call->getArg(j));
                  block != nullptr && mayKeepBlock(*call, j, i))
                ownersInBlock[block].push_back(call->getArg(i));
          if (const std::optional<Keepers> at = keptAt(*call, i, ast))
            for (const unsigned keeper : at->in)
              if (const clang::VarDecl *block =
                      localPointerOf(call->getArg(keeper)))
                inBlocks.push_back({.block = block, .value = call->getArg(i)});
          const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
              call->getArg(i)->IgnoreParenCasts());
          if (address == nullptr || address->getOpcode() != clang::UO_AddrOf)
            continue;
          const clang::VarDecl *variable = pointerOf(address->getSubExpr());

          if (variable == nullptr)
            variable = slotsOf(address->getSubExpr());
          if (variable != nullptr)
            if (const clang::Expr *into = storedInto(*call, i))
              valuesOf[variable].push_back(into);
          // RFC 0072 §2: `next(&p, text)`, which stores `text` in `p`.
          for (unsigned j = 0; variable != nullptr && j < call->getNumArgs();
               ++j)
            if (const std::optional<Keepers> at = keptAt(*call, j, ast);
                at && at->says(i))
              (fillsBlock(*call, i) ? storedByCalls : valuesOf)[variable]
                  .push_back(call->getArg(j));
        }
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    collect(body, collect);
    // (Stored by one name of a block, it is there by the others too.)
    for (const auto &[block, value, assigned] : inBlocks) {
      llvm::SmallPtrSet<const clang::VarDecl *, 4> names;
      sameBlock(*block, names);
      filledBlocks.insert(block);
      filledBlocks.insert(names.begin(), names.end());
      // (`struct node **link = find(t, key); *link = n;`: in what others have,
      // where `escape` looks at what is stored.)
      for (const clang::VarDecl *name : names)
        if (!assigned || isMade(*name))
          storedInBlock[name].push_back(value);
    }
    for (const clang::VarDecl *variable : written) {
      knownStructs.erase(variable);
      filledUnseen.insert(variable);
    }
    // (A struct that is only given what it owns.)
    for (const auto &[variable, values] : blocksOf)
      valuesOf.try_emplace(variable);
    for (bool changed = true; changed;) {
      changed = false;
      for (const auto &[variable, values] : valuesOf)
        if (knownStructs.contains(variable) &&
            (!llvm::all_of(values,
                           [&](const clang::Expr *value) {
                             llvm::SmallPtrSet<const clang::VarDecl *, 8> seen;
                             return fromOutside(value, seen);
                           }) ||
             !blocksOutside(*variable))) {
          knownStructs.erase(variable);
          changed = true;
        }
    }
    for (bool changed = true; changed;) {
      changed = false;
      for (const auto &[variable, values] : valuesOf) {
        Origins origins;
        const auto lent = [&](const clang::Expr &value) {
          for (const clang::NamedDecl *origin : originsOf(&value))
            origins.insert(origin);
        };
        llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
        for (const clang::Expr *value : values) {
          lent(*value);
          // RFC 0072 §2: `v = realloc(v, n)` keeps what is in the block.
          if (const auto *call =
                  llvm::dyn_cast<clang::CallExpr>(value->IgnoreParenCasts());
              call != nullptr && variable->getType()->isPointerType())
            eachLent(*call, lent, seen);
        }
        if (const auto blocks = blocksOf.find(variable);
            blocks != blocksOf.end())
          for (const clang::Expr *value : blocks->second)
            eachLent(*value, lent, seen);
        if (const auto stored = storedInBlock.find(variable);
            stored != storedInBlock.end())
          for (const clang::Expr *value : stored->second)
            lent(*value);
        if (const auto stored = storedByCalls.find(variable);
            stored != storedByCalls.end())
          for (const clang::Expr *value : stored->second)
            lent(*value);
        Origins &known = localOrigins[variable];
        const std::size_t before = known.size();
        known.insert(origins.begin(), origins.end());
        changed = changed || known.size() != before;
      }
    }
  }

  /// A local struct (or array of them) with `WEAVEC_BORROWED` fields.
  bool isLocalView(const clang::VarDecl &variable) const {
    return variable.hasLocalStorage() &&
           !llvm::isa<clang::ParmVarDecl>(variable) &&
           !variable.getType()->isPointerType() &&
           holdsBorrowed(variable.getType(), ast);
  }

  /// The local variable `lvalue` is, or is in: `v`, `v.a.b`, `v[i].a`.
  static const clang::VarDecl *containerOf(const clang::Expr *lvalue) {
    for (const clang::Expr *e = lvalue->IgnoreParenImpCasts();;) {
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
        if (member->isArrow())
          return nullptr;
        e = member->getBase()->IgnoreParenImpCasts();
        continue;
      }
      if (const auto *subscript =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
        const auto *decay = llvm::dyn_cast<clang::CastExpr>(
            subscript->getBase()->IgnoreParens());
        if (decay == nullptr ||
            decay->getCastKind() != clang::CK_ArrayToPointerDecay)
          return nullptr;
        e = decay->getSubExpr()->IgnoreParenImpCasts();
        continue;
      }
      const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e);
      const auto *variable =
          reference == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
      return variable != nullptr && variable->hasLocalStorage() ? variable
                                                                : nullptr;
    }
  }
  /// Amendment 28: a local array of pointers: what is stored in it stays in the
  /// frame, as in a local pointer.
  static bool isSlots(const clang::VarDecl &variable) {
    clang::QualType type = variable.getType();
    if (!variable.hasLocalStorage() || !type->isArrayType())
      return false;
    while (const auto *array = type->getAsArrayTypeUnsafe())
      type = array->getElementType();
    return type->isPointerType();
  }
  static const clang::VarDecl *slotsOf(const clang::Expr *lvalue) {
    const clang::VarDecl *variable = containerOf(lvalue);
    return variable != nullptr && isSlots(*variable) ? variable : nullptr;
  }

  /// The local pointers, and arrays of them, that `pointer` may point to; the
  /// initializers of those made in place.
  struct Slots {
    llvm::SmallPtrSet<const clang::VarDecl *, 4> locals;
    llvm::SmallPtrSet<const clang::Expr *, 2> made;
    /// RFC 0072: the pointers, and the arrays, whose elements say that they are
    /// borrowed.
    llvm::SmallPtrSet<const clang::Expr *, 2> lending;
    llvm::SmallPtrSet<const clang::Expr *, 16> seen;
  };
  void slotsAt(const clang::Expr *pointer, Slots &slots) const {
    const clang::Expr *e = pointer->IgnoreParens();
    if (!slots.seen.insert(e).second)
      return;
    if (saysLent(*e))
      slots.lending.insert(e);
    const auto place = [&](const clang::Expr *lvalue) {
      const clang::Expr *at = lvalue->IgnoreParenImpCasts();
      if (at->getType()->isArrayType() && lendsElements(at->getType(), ast)) {
        slots.lending.insert(at);
      } else if (const auto *literal =
                     llvm::dyn_cast<clang::CompoundLiteralExpr>(at)) {
        slots.made.insert(literal->getInitializer());
      } else if (const clang::VarDecl *local = containerOf(at)) {
        if (isSlots(*local) || local->getType()->isPointerType())
          slots.locals.insert(local);
      } else if (const auto *subscript =
                     llvm::dyn_cast<clang::ArraySubscriptExpr>(at)) {
        slotsAt(subscript->getBase(), slots);
      } else if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(at);
                 op != nullptr && op->getOpcode() == clang::UO_Deref) {
        slotsAt(op->getSubExpr(), slots);
      }
    };
    // What a value read from `lvalue` points to: what was stored there.
    const auto stored = [&](const clang::VarDecl *local) {
      if (const auto found = valuesOf.find(local); found != valuesOf.end())
        for (const clang::Expr *value : found->second) {
          slotsAt(value, slots);
          if (const clang::Expr *kept = cxx ? nullptr : reallocated(*value))
            slotsAt(kept, slots);
        }
    };
    const auto loaded = [&](const clang::Expr *from) {
      Slots at;
      at.seen = slots.seen;
      slotsAt(from, at);
      for (const clang::VarDecl *local : at.locals)
        stored(local);
      for (const clang::Expr *made : at.made)
        slotsAt(made, slots);
    };
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
      if (cast->getCastKind() == clang::CK_ArrayToPointerDecay)
        place(cast->getSubExpr());
      else
        slotsAt(cast->getSubExpr(), slots);
    } else if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e)) {
      for (const clang::Expr *each : list->inits())
        if (each != nullptr)
          slotsAt(each, slots);
    } else if (llvm::isa<clang::DeclRefExpr>(e)) {
      if (const clang::VarDecl *local = containerOf(e)) {
        stored(local);
        if (storedInBlock.contains(local) &&
            local->getType()->isPointerType() &&
            local->getType()->getPointeeType()->isPointerType())
          slots.locals.insert(local);
      }
    } else if (const auto *subscript =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
      loaded(subscript->getBase());
    } else if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (op->getOpcode() == clang::UO_AddrOf)
        place(op->getSubExpr());
      else if (op->getOpcode() == clang::UO_Deref)
        loaded(op->getSubExpr());
      else
        slotsAt(op->getSubExpr(), slots);
    } else if (const auto *both = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (both->getType()->isPointerType()) {
        if (both->getOpcode() != clang::BO_Assign &&
            both->getOpcode() != clang::BO_Comma)
          slotsAt(both->getLHS(), slots);
        slotsAt(both->getRHS(), slots);
      }
    } else if (const auto *conditional =
                   llvm::dyn_cast<clang::AbstractConditionalOperator>(e)) {
      slotsAt(conditional->getTrueExpr(), slots);
      slotsAt(conditional->getFalseExpr(), slots);
    } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (resultPointsInto(*call, i) && !returnsElement(*call, i, ast))
          slotsAt(call->getArg(i), slots);
    }
  }
  /// The origins of a pointer read through `pointer`: of what was stored in the
  /// locals it may point to, and of what elements that say that they are
  /// borrowed (RFC 0072) are in. (Any other memory holds references.)
  void addLoaded(const clang::Expr *pointer, Origins &origins) const {
    Slots slots;
    slotsAt(pointer, slots);
    for (const clang::VarDecl *local : slots.locals)
      addHeld(*local, origins);
    for (const clang::Expr *made : slots.made)
      addOrigins(made, origins);
    for (const clang::Expr *lending : slots.lending)
      addLending(*lending, origins);
  }

  /// RFC 0072 §1: whether what `pointer` points to says WEAVEC_BORROWED. (A
  /// parameter's declaration may have been given it: `inferLent`.)
  bool saysLent(const clang::Expr &pointer) const {
    if (cxx || !pointer.getType()->isPointerType())
      return false;
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(&pointer);
    return lendsElements(named == nullptr ? pointer.getType()
                                          : named->getDecl()->getType(),
                         ast);
  }

  /// What the elements that `lending` points to borrow from: what the struct
  /// that they are in, or that owns their block, does.
  void addLending(const clang::Expr &lending, Origins &origins) const {
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(&lending)) {
      addHolder(*member, origins);
      return;
    }
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(&lending)) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      if (variable != nullptr && (llvm::isa<clang::ParmVarDecl>(variable) ||
                                  !variable->hasLocalStorage()))
        origins.insert(variable);
      if (variable != nullptr && variable->hasLocalStorage())
        addHeld(*variable, origins);
      return;
    }
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(&lending))
      addLoaded(subscript->getBase(), origins);
    else if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(&lending);
             op != nullptr && op->getOpcode() == clang::UO_Deref)
      addLoaded(op->getSubExpr(), origins);
    else
      addOrigins(&lending, origins);
  }

  /// The origins of what the local or the parameter `variable` holds.
  void addHeld(const clang::VarDecl &variable, Origins &origins) const {
    if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(&variable))
      addParameter(*parameter, origins);
    else if (const auto found = localOrigins.find(&variable);
             found != localOrigins.end())
      origins.insert(found->second.begin(), found->second.end());
  }

  /// Whether `parameter`, named by `use`, no longer holds what the caller gave:
  /// `base = copy(pool, base); p->base = base;`, by a statement of its own of
  /// the function's body, which every way to `use` runs.
  bool overwritten(const clang::ParmVarDecl &parameter,
                   const clang::Expr &use) const {
    if (cxx || !localOrigins.contains(&parameter))
      return false;
    if (!overwrites) {
      overwrites.emplace();
      const auto *body =
          llvm::dyn_cast_or_null<clang::CompoundStmt>(function.getBody());
      if (body == nullptr || holdsLabel(*body))
        return false;
      for (const clang::Stmt *each : body->body())
        if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(each);
            op != nullptr && op->getOpcode() == clang::BO_Assign)
          if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
                  op->getLHS()->IgnoreParens()))
            overwrites->try_emplace(named->getDecl(), op->getEndLoc());
    }
    const auto found = overwrites->find(&parameter);
    const clang::SourceManager &sources = ast.getSourceManager();
    return found != overwrites->end() &&
           sources.isBeforeInTranslationUnit(
               sources.getExpansionLoc(found->second),
               sources.getExpansionLoc(use.getExprLoc()));
  }
  static bool holdsLabel(const clang::Stmt &statement) {
    return llvm::isa<clang::LabelStmt>(statement) ||
           llvm::any_of(statement.children(), [](const clang::Stmt *each) {
             return each != nullptr && holdsLabel(*each);
           });
  }
  /// Where each variable is first assigned so.
  mutable std::optional<
      llvm::DenseMap<const clang::ValueDecl *, clang::SourceLocation>>
      overwrites;

  void addParameter(const clang::ParmVarDecl &parameter, Origins &origins,
                    const clang::Expr *use = nullptr) const {
    if (parameter.getType()->isPointerType() &&
        (use == nullptr || !overwritten(parameter, *use)) &&
        !parameter.getType()->isFunctionPointerType() &&
        !escapesAnywhere(parameter.getType(), ast) &&
        !hasAnnotation(annotationsOf(parameter.getType(), ast),
                       OwnedAnnotation) &&
        !takenOut(parameter) && !shared(parameter, function))
      origins.insert(&parameter);
    // (One given another value is a borrow of that, too.)
    if (const auto found = localOrigins.find(&parameter);
        found != localOrigins.end())
      origins.insert(found->second.begin(), found->second.end());
    // A struct taken by value holds the caller's borrowed pointers.
    if (parameter.getType()->isRecordType() &&
        holdsBorrowed(parameter.getType(), ast))
      origins.insert(&parameter);
  }

  /// What a WEAVEC_BORROWED `member` holds is borrowed for as long as the
  /// struct it was loaded from: the origins of the struct's pointer or local,
  /// or the field itself when those are not known.
  void addHolder(const clang::MemberExpr &member, Origins &origins) const {
    // (In a block that the struct owns.)
    if (const Root root = rootOf(member); root.blocks != 0) {
      const std::size_t before = origins.size();
      if (root.local != nullptr && isLocalView(*root.local)) {
        addContents(*root.local, origins);
        return;
      }
      if (root.local != nullptr)
        addHeld(*root.local, origins);
      else if (root.pointer != nullptr)
        addOrigins(root.pointer, origins);
      if (origins.size() != before)
        return;
    }
    if (const clang::VarDecl *local =
            member.isArrow() ? nullptr : structOf(member.getBase())) {
      addContents(*local, origins);
      return;
    }
    // (A call's value and a struct made in place are values.)
    Origins base;
    const clang::Expr *value = valueOf(member.getBase());
    if (member.isArrow() ||
        llvm::isa<clang::CallExpr, clang::CompoundLiteralExpr>(value))
      addOrigins(value, base);
    else
      addAddressOrigins(member.getBase(), base);
    if (base.empty())
      origins.insert(member.getMemberDecl());
    else
      origins.insert(base.begin(), base.end());
  }

  const clang::VarDecl *structOf(const clang::Expr *lvalue) const {
    const clang::VarDecl *variable = containerOf(lvalue);
    if (variable == nullptr)
      variable = rootOf(*lvalue).local;
    return variable != nullptr && isLocalView(*variable) ? variable : nullptr;
  }

  /// RFC 0072 §2: what a place is in: a block that a struct owns is a part of
  /// it (`l.items[i].text` is in `l`, and `q->items[i]` in what `q` points to).
  struct Root {
    /// The local, or the parameter, that it is a part of.
    const clang::VarDecl *local = nullptr;
    /// Or the pointer to what it is a part of.
    const clang::Expr *pointer = nullptr;
    /// How many blocks out.
    unsigned blocks = 0;
  };
  Root rootOf(const clang::Expr &place) const {
    Root root;
    const clang::Expr *e = place.IgnoreParenImpCasts();
    for (unsigned depth = 0; depth < 32; ++depth) {
      const clang::Expr *pointer = nullptr;
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
        pointer = member->getBase();
        if (!member->isArrow()) {
          e = pointer->IgnoreParenImpCasts();
          continue;
        }
      } else if (const auto *subscript =
                     llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
        pointer = subscript->getBase();
        if (pointer->IgnoreParenImpCasts()->getType()->isArrayType()) {
          e = pointer->IgnoreParenImpCasts();
          continue;
        }
      } else if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
                 op != nullptr && op->getOpcode() == clang::UO_Deref) {
        pointer = op->getSubExpr();
      } else {
        const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
        const auto *variable =
            named == nullptr ? nullptr
                             : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
        if (variable != nullptr && variable->hasLocalStorage())
          root.local = variable;
        return root;
      }
      const clang::Expr *from = stepped(*pointer);
      if (cxx ||
          !llvm::isa<clang::MemberExpr, clang::ArraySubscriptExpr>(from) ||
          !hasAnnotation(annotationsOf(from->getType(), ast),
                         OwnedAnnotation)) {
        root.pointer = pointer;
        return root;
      }
      e = from;
      ++root.blocks;
    }
    return root;
  }

  /// `v` for `v`, `v + i` and `v++`.
  static const clang::Expr *stepped(const clang::Expr &pointer) {
    const clang::Expr *e = pointer.IgnoreParenImpCasts();
    while (true) {
      if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
          op != nullptr && op->isIncrementDecrementOp())
        e = op->getSubExpr()->IgnoreParenImpCasts();
      else if (const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(e);
               sum != nullptr && sum->isAdditiveOp() &&
               sum->getType()->isPointerType())
        e = (sum->getLHS()->getType()->isPointerType() ? sum->getLHS()
                                                       : sum->getRHS())
                ->IgnoreParenImpCasts();
      else
        return e;
    }
  }

  /// Whether `place` may hold a borrowed pointer: it says WEAVEC_BORROWED, or
  /// is a struct with a place that does.
  bool isLentPlace(const clang::Expr &place) const {
    const clang::Expr *e = place.IgnoreParenImpCasts();
    if (e->getType()->isRecordType())
      return holdsBorrowed(e->getType(), ast);
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(e);
    return e->getType()->isPointerType() &&
           hasAnnotation(annotationsOf(member == nullptr
                                           ? e->getType()
                                           : member->getMemberDecl()->getType(),
                                       ast),
                         BorrowedAnnotation);
  }

  /// RFC 0072 §2: whether the blocks that the struct `local` owns are this
  /// function's: made here, or given to it; and not those of a struct that it
  /// was copied from, which others have too.
  bool ownsBlocks(const clang::VarDecl &local,
                  llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    if (llvm::isa<clang::ParmVarDecl>(local) || !local.hasLocalStorage())
      return false;
    if (!seen.insert(&local).second)
      return true;
    if (const auto blocks = blocksOf.find(&local);
        blocks != blocksOf.end() &&
        !llvm::all_of(blocks->second, [&](const clang::Expr *each) {
          return ownsGiven(*each, seen);
        }))
      return false;
    const auto values = valuesOf.find(&local);
    return values == valuesOf.end() ||
           llvm::all_of(values->second, [&](const clang::Expr *each) {
             return !each->getType()->isRecordType() || ownsGiven(*each, seen);
           });
  }
  /// The same of `value`, an owner or a struct with some.
  bool ownsGiven(const clang::Expr &value,
                 llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    const clang::Expr *e = value.IgnoreParenCasts();
    if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(e))
      e = literal->getInitializer()->IgnoreParenCasts();
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e)) {
      bool all = true;
      eachOwned(*list, [&](const clang::Expr &each) {
        all = all && ownsGiven(each, seen);
      });
      return all;
    }
    if (e->isNullPointerConstant(ast,
                                 clang::Expr::NPC_ValueDependentIsNotNull) !=
            clang::Expr::NPCK_NotNull ||
        llvm::isa<clang::ImplicitValueInitExpr>(e))
      return true;
    if (const auto *either =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e))
      return ownsGiven(*either->getTrueExpr(), seen) &&
             ownsGiven(*either->getFalseExpr(), seen);
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e);
        op != nullptr && (op->getOpcode() == clang::BO_Assign ||
                          op->getOpcode() == clang::BO_Comma))
      return ownsGiven(*op->getRHS(), seen);
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e))
      return e->getType()->isRecordType() || madeOwner(*call, ast);
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr)
      return false;
    if (e->getType()->isRecordType())
      return ownsBlocks(*variable, seen);
    return hasAnnotation(annotationsOf(variable->getType(), ast),
                         OwnedAnnotation) ||
           (isLocalPointer(*variable) && isMade(*variable));
  }

  /// RFC 0072 §2: calls `then` for what the blocks hold that a struct which
  /// `list` makes is given.
  void eachInBlocks(const clang::InitListExpr &list,
                    llvm::function_ref<void(const clang::Expr &)> then) const {
    // (`*a = (struct pair){.first = a}` is wrong, and not followed for ever.)
    if (cxx || !followed.insert(&list).second)
      return;
    llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
    eachOwned(list, [&](const clang::Expr &owner) {
      if (owner.getType()->isPointerType())
        eachLent(owner, then, seen);
    });
    followed.erase(&list);
  }
  mutable llvm::SmallPtrSet<const clang::Expr *, 4> followed;

  /// Calls `then` for each value in `list` that an owner in the struct is
  /// given.
  void eachOwned(const clang::InitListExpr &list,
                 llvm::function_ref<void(const clang::Expr &)> then) const {
    const clang::InitListExpr &semantic =
        list.isSyntacticForm() && list.getSemanticForm() != nullptr
            ? *list.getSemanticForm()
            : list;
    const clang::RecordDecl *record = semantic.getType()->getAsRecordDecl();
    llvm::SmallVector<const clang::FieldDecl *, 8> fields;
    if (record != nullptr && !record->isUnion())
      fields.append(record->field_begin(), record->field_end());
    for (const auto &[index, value] : llvm::enumerate(semantic.inits())) {
      if (value == nullptr)
        continue;
      const clang::Expr *e = value->IgnoreParenImpCasts();
      if (const auto *inner = llvm::dyn_cast<clang::InitListExpr>(e))
        eachOwned(*inner, then);
      else if (e->getType()->isRecordType() ||
               (index < fields.size() &&
                hasAnnotation(annotationsOf(fields[index]->getType(), ast),
                              OwnedAnnotation)))
        then(*value);
    }
  }

  /// RFC 0069 §2: the call that `address` is an argument of, and which; null
  /// if it goes elsewhere.
  std::pair<const clang::CallExpr *, unsigned>
  givenToCall(const clang::UnaryOperator &address) const {
    const clang::Expr *at = &address;
    for (unsigned depth = 0; depth < 4; ++depth) {
      const auto parents = ast.getParents(*at);
      const auto *next =
          parents.empty() ? nullptr : parents[0].get<clang::Expr>();
      if (const auto *call = llvm::dyn_cast_or_null<clang::CallExpr>(next))
        for (unsigned i = 0; i < call->getNumArgs(); ++i)
          if (call->getArg(i) == at)
            return {call, i};
      if (next == nullptr ||
          !llvm::isa<clang::ImplicitCastExpr, clang::ParenExpr>(next))
        break;
      at = next;
    }
    return {nullptr, 0};
  }

  /// Whether the pointer `value` is only used to read the numbers and pointers
  /// in the struct that it points to, or compared: `next(&lexer)->kind`,
  /// `struct token *t = next(&lexer); if (t->kind == END)`.
  [[nodiscard]] bool onlyReadThrough(const clang::Expr &value,
                                     unsigned depth = 0) const {
    const clang::Expr *at = &value;
    const clang::Stmt *above = nullptr;
    const clang::VarDecl *named = nullptr;
    const auto up = [&] {
      const auto parents = ast.getParents(*at);
      above = parents.empty() ? nullptr : parents[0].get<clang::Stmt>();
      named = parents.empty() ? nullptr : parents[0].get<clang::VarDecl>();
    };
    for (up(); llvm::isa_and_nonnull<clang::ParenExpr, clang::CastExpr>(above);
         up())
      at = llvm::cast<clang::Expr>(above);
    if (named != nullptr) {
      if (depth > 1 || !isLocalPointer(*named))
        return false;
      bool reads = true;
      forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
        const auto *use = llvm::dyn_cast<clang::DeclRefExpr>(each);
        reads = reads && (use == nullptr || use->getDecl() != named ||
                          onlyReadThrough(*use, depth + 1));
      });
      return reads;
    }
    const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(above);
    if (member == nullptr) {
      const auto *binary = llvm::dyn_cast_or_null<clang::BinaryOperator>(above);
      const auto *unary = llvm::dyn_cast_or_null<clang::UnaryOperator>(above);
      return above != nullptr &&
             (!llvm::isa<clang::Expr, clang::ReturnStmt, clang::DeclStmt>(
                  above) ||
              (binary != nullptr &&
               (binary->isComparisonOp() || binary->isLogicalOp())) ||
              (unary != nullptr && unary->getOpcode() == clang::UO_LNot));
    }
    // (`t->at`, `t->now.at`: what is there is read as a value.)
    while (above != nullptr && llvm::isa<clang::MemberExpr>(above)) {
      if (at != &value && llvm::isa<clang::MemberExpr>(at) &&
          llvm::cast<clang::MemberExpr>(above)->isArrow())
        return false;
      at = llvm::cast<clang::Expr>(above);
      up();
    }
    const auto *read = llvm::dyn_cast_or_null<clang::CastExpr>(above);
    return read != nullptr && read->getCastKind() == clang::CK_LValueToRValue &&
           read->getType()->isScalarType();
  }

  /// RFC 0069 §2: what a call may store of its arguments in the local struct
  /// whose address is `address`: those that are kept there, or anywhere. None
  /// if it may store others, keep the address, or return what leads there.
  std::optional<llvm::SmallVector<const clang::Expr *, 2>>
  filledWith(const clang::UnaryOperator &address) const {
    const auto [call, index] = givenToCall(address);
    const clang::FunctionDecl *callee =
        call == nullptr ? nullptr : call->getDirectCallee();
    if (callee == nullptr || index >= callee->getNumParams() ||
        callee->isVariadic() || !callee->hasPrototype() ||
        escapesAnywhere(callee->getParamDecl(index)->getType(), ast) ||
        // (Unless it can only point to what the struct holds, or nothing is
        // stored through it.)
        (resultPointsInto(*call, index) &&
         (cxx || (!givesHeld(*call, index, call->getType()) &&
                  !onlyReadThrough(*call)))) ||
        hasAnnotateAttr(*callee, ForeignAnnotation) ||
        hasAnnotateAttr(*callee, GuardedAnnotation) ||
        hasAnnotateAttr(*callee, UnsafeAnnotation) ||
        libraryRowOf(*callee, call->getNumArgs()).has_value())
      return std::nullopt;
    // (`take(&rest, &line)`, which keeps what `rest` holds, and not where it
    // is: amendment 5.)
    if (const std::optional<Keepers> keepers = keeperOf(*callee, index, ast);
        keepers &&
        (cxx || !keepers->known() ||
         !llvm::all_of(keepers->in, [&](unsigned keeper) {
           return givesHeld(
               *call, index,
               callee->getParamDecl(keeper)->getType()->getPointeeType());
         })))
      return std::nullopt;
    llvm::SmallVector<const clang::Expr *, 2> values;
    for (unsigned i = 0; i < call->getNumArgs(); ++i)
      if (const std::optional<Keepers> at = keeperOf(*callee, i, ast);
          i != index &&
          (at ? !at->known() || at->says(index)
              : i < callee->getNumParams() &&
                    escapesAnywhere(callee->getParamDecl(i)->getType(), ast)))
        values.push_back(
            cxx || !callee->getParamDecl(index)->getType()->isPointerType()
                ? call->getArg(i)
                : &contentsOf(*call, i,
                              callee->getParamDecl(index)
                                  ->getType()
                                  ->getPointeeType()));
    return values;
  }

  /// Whether `address` (`&v`) is an argument the callee only reads through:
  /// for a parameter that points to `const`.
  bool onlyRead(const clang::UnaryOperator &address) const {
    const clang::Expr *at = &address;
    for (unsigned depth = 0; depth < 4; ++depth) {
      const auto parents = ast.getParents(*at);
      if (parents.empty())
        return false;
      const auto *next = parents[0].get<clang::Expr>();
      const auto *call = parents[0].get<clang::CallExpr>();
      if (call != nullptr) {
        const clang::FunctionDecl *callee = call->getDirectCallee();
        for (unsigned i = 0; callee != nullptr && i < call->getNumArgs() &&
                             i < callee->getNumParams();
             ++i)
          if (call->getArg(i) == at)
            return callee->getParamDecl(i)
                ->getType()
                ->getPointeeType()
                .isConstQualified();
        return false;
      }
      if (next == nullptr ||
          !llvm::isa<clang::ImplicitCastExpr, clang::ParenExpr>(next))
        return false;
      at = next;
    }
    return false;
  }

  /// Whether the pointers in `value` come from outside the function (its
  /// parameters, memory, globals, literals): none is to a local of its own,
  /// or to a block it owns, which are gone when it returns.
  bool fromOutside(const clang::Expr *value,
                   llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    const clang::Expr *e = valueOf(value);
    if (!e->getType()->isPointerType() && !e->getType()->isArrayType() &&
        !holdsBorrowed(e->getType(), ast))
      return true;
    if (e->isNullPointerConstant(ast,
                                 clang::Expr::NPC_ValueDependentIsNotNull) !=
            clang::Expr::NPCK_NotNull ||
        llvm::isa<clang::StringLiteral, clang::ImplicitValueInitExpr>(e))
      return true;
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e))
      return cast->getCastKind() == clang::CK_ArrayToPointerDecay
                 ? placeOutside(cast->getSubExpr(), seen)
                 : fromOutside(cast->getSubExpr(), seen);
    if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(e))
      return fromOutside(literal->getInitializer(), seen);
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e)) {
      // (A block that the struct is given goes with it, and what that holds has
      // to come from outside.)
      bool outside = true;
      eachInBlocks(*list, [&](const clang::Expr &lent) {
        outside = outside && fromOutside(&lent, seen);
      });
      if (!outside)
        return false;
      llvm::SmallPtrSet<const clang::Expr *, 4> owned;
      if (!cxx)
        eachOwned(*list, [&](const clang::Expr &owner) {
          if (owner.getType()->isPointerType())
            owned.insert(&owner);
        });
      return llvm::all_of(list->inits(), [&](const clang::Expr *each) {
        return each == nullptr || owned.contains(each) ||
               fromOutside(each, seen);
      });
    }
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      const auto *variable =
          llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
      if (variable == nullptr || !variable->hasLocalStorage())
        return true;
      if (llvm::isa<clang::ParmVarDecl>(variable) &&
          hasAnnotation(annotationsOf(variable->getType(), ast),
                        OwnedAnnotation))
        return false;
      if (isLocalView(*variable))
        return knownStructs.contains(variable);
      if (!seen.insert(variable).second)
        return true;
      const auto found = valuesOf.find(variable);
      return found == valuesOf.end() ||
             llvm::all_of(found->second, [&](const clang::Expr *each) {
               return fromOutside(each, seen);
             });
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      return member->isArrow() || fromOutside(member->getBase(), seen);
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e))
      return fromOutside(conditional->getTrueExpr(), seen) &&
             fromOutside(conditional->getFalseExpr(), seen);
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (op->getOpcode() == clang::UO_AddrOf)
        return placeOutside(op->getSubExpr(), seen);
      return op->getOpcode() == clang::UO_Deref ||
             (op->isIncrementDecrementOp() &&
              fromOutside(op->getSubExpr(), seen));
    }
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (op->getOpcode() == clang::BO_Assign ||
          op->getOpcode() == clang::BO_Comma)
        return fromOutside(op->getRHS(), seen);
      return (op->isAdditiveOp() || op->isCompoundAssignmentOp()) &&
             (!op->getLHS()->getType()->isPointerType() ||
              fromOutside(op->getLHS(), seen)) &&
             (!op->getRHS()->getType()->isPointerType() ||
              fromOutside(op->getRHS(), seen));
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      const core::LibraryMatch row = rowOf(*call);
      if (call->getDirectCallee() == nullptr || givesBlock(*call, row) ||
          hasAnnotation(
              annotationsOf(call->getDirectCallee()->getReturnType(), ast),
              OwnedAnnotation))
        return false;
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (resultPointsInto(*call, i) && !fromOutside(call->getArg(i), seen))
          return false;
      return true;
    }
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
      const clang::VarDecl *base = containerOf(subscript);
      return base == nullptr || knownStructs.contains(base);
    }
    return false;
  }

  /// The same of what is in the blocks that a local struct was given.
  bool blocksOutside(const clang::VarDecl &variable) const {
    const auto blocks = blocksOf.find(&variable);
    if (blocks == blocksOf.end())
      return true;
    bool outside = true;
    llvm::SmallPtrSet<const clang::VarDecl *, 4> followedLocals;
    for (const clang::Expr *owner : blocks->second)
      eachLent(
          *owner,
          [&](const clang::Expr &lent) {
            llvm::SmallPtrSet<const clang::VarDecl *, 8> seen;
            outside = outside && fromOutside(&lent, seen);
          },
          followedLocals);
    return outside;
  }

  /// Whether a place is not one of the function's own locals.
  bool placeOutside(const clang::Expr *lvalue,
                    llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    const clang::Expr *e = lvalue->IgnoreParens();
    if (llvm::isa<clang::StringLiteral>(e))
      return true;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      return member->isArrow() ? fromOutside(member->getBase(), seen)
                               : placeOutside(member->getBase(), seen);
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
      return fromOutside(subscript->getBase(), seen);
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e))
      return op->getOpcode() == clang::UO_Deref &&
             fromOutside(op->getSubExpr(), seen);
    const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const auto *variable =
        reference == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
    return reference != nullptr &&
           (variable == nullptr || !variable->hasLocalStorage());
  }

  /// The origins of the pointers a local struct holds: those it was given,
  /// or the struct itself where they are not known.
  void addContents(const clang::VarDecl &variable, Origins &origins) const {
    if (!knownStructs.contains(&variable)) {
      origins.insert(&variable);
      return;
    }
    if (const auto found = localOrigins.find(&variable);
        found != localOrigins.end())
      origins.insert(found->second.begin(), found->second.end());
  }

  static void collectAssignments(
      const clang::Stmt *statement,
      llvm::DenseMap<const clang::VarDecl *, std::vector<const clang::Expr *>>
          &assigned,
      llvm::DenseSet<const clang::VarDecl *> &addressed) {
    if (statement == nullptr)
      return;
    if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(statement))
      for (const clang::Decl *decl : declaration->decls())
        if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(decl);
            variable != nullptr && isLocalPointer(*variable)) {
          auto &values = assigned[variable];
          if (variable->hasInit())
            values.push_back(variable->getInit());
        }
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(statement);
        op != nullptr && op->getOpcode() == clang::BO_Assign)
      if (const clang::VarDecl *variable = localPointerOf(op->getLHS()))
        assigned[variable].push_back(op->getRHS());
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(statement);
        op != nullptr && op->getOpcode() == clang::UO_AddrOf)
      if (const clang::VarDecl *variable = localPointerOf(op->getSubExpr()))
        addressed.insert(variable);
    for (const clang::Stmt *child : statement->children())
      collectAssignments(child, assigned, addressed);
  }

  static bool isLocalPointer(const clang::VarDecl &variable) {
    return variable.hasLocalStorage() &&
           !llvm::isa<clang::ParmVarDecl>(variable) &&
           variable.getType()->isPointerType();
  }

  static const clang::VarDecl *localPointerOf(const clang::Expr *expression) {
    const auto *reference =
        llvm::dyn_cast<clang::DeclRefExpr>(expression->IgnoreParenImpCasts());
    if (reference == nullptr)
      return nullptr;
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
    return variable != nullptr && isLocalPointer(*variable) ? variable
                                                            : nullptr;
  }

  /// An lvalue that is a local variable or parameter itself (not memory a
  /// pointer reaches): storing a borrowed pointer there keeps it in the
  /// frame.
  static bool isLocalSlot(const clang::Expr *lvalue) {
    const auto *reference =
        llvm::dyn_cast<clang::DeclRefExpr>(lvalue->IgnoreParenImpCasts());
    if (reference == nullptr)
      return false;
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
    return variable != nullptr && variable->hasLocalStorage() &&
           variable->getType()->isPointerType();
  }

  /// Whether `expression` (a pointer) may point to more than one object:
  /// its bounds are known (§2).
  bool bounded(const clang::Expr *expression) const {
    const clang::Expr *e = expression->IgnoreParens();
    if (e->isNullPointerConstant(ast, clang::Expr::NPC_ValueDependentIsNotNull))
      return true;
    if (cxx) {
      if (const auto *wrapped = llvm::dyn_cast<clang::FullExpr>(e))
        return bounded(wrapped->getSubExpr());
      if (const auto *temporary =
              llvm::dyn_cast<clang::MaterializeTemporaryExpr>(e))
        return bounded(temporary->getSubExpr());
      if (libraryIterator(e->getType()) || programArguments(e))
        return true;
      // A lambda's copy of a pointer is a pointer to one object.
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
          named != nullptr && named->refersToEnclosingVariableOrCapture())
        return false;
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
        const auto [qualified, member] = libraryMember(*call);
        if (!qualified.empty() &&
            (core::LibrarySpec::shipped().countOf(qualified, member) ||
             core::LibrarySpec::shipped().classMember(qualified, "strings",
                                                      member)))
          return true;
      }
    }
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
      if (cast->getCastKind() == clang::CK_ArrayToPointerDecay)
        return true;
      if (cast->getCastKind() == clang::CK_LValueToRValue ||
          cast->getCastKind() == clang::CK_BitCast ||
          cast->getCastKind() == clang::CK_NoOp)
        return bounded(cast->getSubExpr());
      return false;
    }
    if (llvm::isa<clang::StringLiteral, clang::CompoundLiteralExpr>(e))
      return true;
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      const auto *variable =
          llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
      if (variable == nullptr)
        return false;
      if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(variable))
        return boundedBy(annotationsOf(parameter->getType(), ast));
      if (const auto found = localBounded.find(variable);
          found != localBounded.end())
        return found->second;
      return boundedBy(annotationsOf(variable->getType(), ast));
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      return boundedBy(annotationsOf(member->getMemberDecl()->getType(), ast));
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      if (callee == nullptr)
        return false;
      if (callee->hasAttr<clang::AllocSizeAttr>())
        return true;
      return boundedBy(annotationsOf(callee->getReturnType(), ast));
    }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (op->getOpcode() == clang::UO_AddrOf)
        return true;
      if (op->isIncrementDecrementOp())
        return bounded(op->getSubExpr());
      if (op->getOpcode() == clang::UO_Deref)
        return boundedBy(annotationsOf(op->getType(), ast));
      return false;
    }
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
      return boundedBy(annotationsOf(subscript->getType(), ast));
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (op->isAdditiveOp() || op->isCompoundAssignmentOp())
        return bounded(op->getLHS()->getType()->isPointerType() ? op->getLHS()
                                                                : op->getRHS());
      if (op->getOpcode() == clang::BO_Assign ||
          op->getOpcode() == clang::BO_Comma)
        return bounded(op->getRHS());
      return false;
    }
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e))
      return bounded(conditional->getTrueExpr()) &&
             bounded(conditional->getFalseExpr());
    return false;
  }

  /// What `value` points into when it is an address in the function's own
  /// storage, which is gone when it returns: a local, a parameter or a
  /// compound literal. With `all`, on every path of `value`; otherwise on
  /// some path a `?:` of it takes, which is as wrong to return.
  std::optional<std::string> ownStorage(const clang::Expr &value,
                                        bool all) const {
    const clang::Expr *e = value.IgnoreParens();
    if (e->getType()->isRecordType())
      if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(
              e->IgnoreParenImpCasts()))
        e = literal->getInitializer()->IgnoreParens();
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e)) {
      // A struct returned by value, with such an address in it.
      for (const clang::Expr *each : list->inits())
        if (const auto own = ownStorage(*each, all))
          return own;
      // (Or in a block that it owns.)
      std::optional<std::string> held;
      eachInBlocks(*list, [&](const clang::Expr &lent) {
        if (!held)
          held = ownStorage(lent, /*all=*/true);
      });
      return held;
    }
    // (A struct that a call returns may point into what the call was given.)
    if (!e->getType()->isPointerType() && !e->getType()->isRecordType())
      return std::nullopt;
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
      if (cast->getCastKind() == clang::CK_ArrayToPointerDecay)
        return ownObject(*cast->getSubExpr());
      if (cast->getCastKind() == clang::CK_LValueToRValue) {
        const clang::VarDecl *variable = localPointerOf(cast->getSubExpr());
        const auto found = localOwn.find(variable);
        return variable != nullptr && found != localOwn.end()
                   ? std::optional(found->second)
                   : std::nullopt;
      }
      return ownStorage(*cast->getSubExpr(), all);
    }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (op->getOpcode() == clang::UO_AddrOf)
        return ownObject(*op->getSubExpr());
      return op->isIncrementDecrementOp() ? ownStorage(*op->getSubExpr(), all)
                                          : std::nullopt;
    }
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (op->isAdditiveOp())
        return ownStorage(op->getLHS()->getType()->isPointerType()
                              ? *op->getLHS()
                              : *op->getRHS(),
                          all);
      return op->getOpcode() == clang::BO_Assign ||
                     op->getOpcode() == clang::BO_Comma
                 ? ownStorage(*op->getRHS(), all)
                 : std::nullopt;
    }
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e)) {
      const auto first = ownStorage(*conditional->getTrueExpr(), all);
      const auto second = ownStorage(*conditional->getFalseExpr(), all);
      if (all && !(first && second))
        return std::nullopt;
      return first ? first : second;
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      for (unsigned i = 0; callee == nullptr && i < call->getNumArgs(); ++i)
        if (resultPointsInto(*call, i))
          if (const auto own = ownStorage(*call->getArg(i), all))
            return own;
      if (callee == nullptr)
        return std::nullopt;
      const auto match =
          programDefines(*callee, ast) || callee->getDeclName().isEmpty()
              ? std::nullopt
              : libraryRowOf(*callee, call->getNumArgs());
      for (unsigned i = 0; i < call->getNumArgs() && i < callee->getNumParams();
           ++i)
        if ((callee->getParamDecl(i)->hasAttr<clang::LifetimeBoundAttr>() &&
             !returnsElement(*call, i, ast)) ||
            (match && match->entry != nullptr &&
             (match->entry->resultOf == i || match->entry->resultOver == i))) {
          // (`return first_word(&reader);`, of what the reader reads.)
          const clang::Expr &from =
              cxx ? *call->getArg(i) : contentsOf(*call, i, call->getType());
          if (&from != call->getArg(i) && leavesHeld(from))
            continue;
          if (const auto own = ownStorage(*call->getArg(i), all))
            return own;
        }
    }
    return std::nullopt;
  }

  /// `ownStorage` for the address of `lvalue`.
  std::optional<std::string> ownObject(const clang::Expr &lvalue) const {
    const clang::Expr *e = lvalue.IgnoreParens();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      return member->isArrow() ? ownStorage(*member->getBase(), true)
                               : ownObject(*member->getBase());
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
      return ownStorage(*subscript->getBase(), true);
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
        op != nullptr && op->getOpcode() == clang::UO_Deref)
      return ownStorage(*op->getSubExpr(), true);
    if (llvm::isa<clang::CompoundLiteralExpr>(e))
      return "a compound literal";
    const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const auto *variable =
        reference != nullptr
            ? llvm::dyn_cast<clang::VarDecl>(reference->getDecl())
            : nullptr;
    if (variable == nullptr || !variable->hasLocalStorage())
      return std::nullopt;
    return (llvm::isa<clang::ParmVarDecl>(variable) ? "parameter '"
                                                    : "local '") +
           variable->getNameAsString() + "'";
  }

  /// RFC 0043 amendment 281: the same where `value` is evaluated: `struct node
  /// *y = z; … y = least(z->right); … y->right->up = y;` stores no `z`.
  [[nodiscard]] Origins originsNow(const clang::Expr *value) const {
    const auto *read =
        llvm::dyn_cast<clang::DeclRefExpr>(value->IgnoreParenCasts());
    const auto *local = read == nullptr || cxx
                            ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(read->getDecl());
    Origins origins = originsOf(value);
    if (origins.empty() || local == nullptr || !local->hasLocalStorage() ||
        llvm::isa<clang::ParmVarDecl>(local) ||
        !local->getType()->isPointerType() || addressedLocals.contains(local) ||
        filledBlocks.contains(local))
      return origins;
    const std::optional<ValueSet> values =
        valuesAt(*local, *read, *function.getBody());
    if (!values)
      return origins;
    Origins now;
    for (const clang::Expr *each : *values)
      addOrigins(each, now);
    // (`p = text; p = p + 1;`: as before.)
    origins.remove_if(
        [&](const clang::NamedDecl *origin) { return !now.contains(origin); });
    return origins;
  }

  /// The borrowed parameters `expression` may derive from (§5).
  Origins originsOf(const clang::Expr *expression) const {
    Origins origins;
    addOrigins(expression, origins);
    return origins;
  }

  /// `expression` without parentheses, and the value itself where a member
  /// of it is read (`make(p).text`: Clang wraps the struct in a temporary).
  static const clang::Expr *valueOf(const clang::Expr *expression) {
    const clang::Expr *e = expression->IgnoreParens();
    if (const auto *made = llvm::dyn_cast<clang::MaterializeTemporaryExpr>(e))
      return made->getSubExpr()->IgnoreParens();
    return e;
  }

  /// Whether what `call` returns of its argument `index` points into blocks
  /// that the argument's object owns (`SafeUnit::intoBlocks`).
  [[nodiscard]] bool givesReference(const clang::CallExpr &call,
                                    unsigned index) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    return callee != nullptr && index < callee->getNumParams() &&
           unit.intoBlocks.contains(
               callee->getCanonicalDecl()->getParamDecl(index));
  }

  void addOrigins(const clang::Expr *expression, Origins &origins) const {
    const clang::Expr *e = valueOf(expression);
    // An integer (`c.offset`, `end - s`) carries no pointer.
    if (!e->getType()->isPointerType() && !e->getType()->isArrayType() &&
        !holdsBorrowed(e->getType(), ast))
      return;
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
      // An array in what a parameter points to is there as long as that is.
      if (cast->getCastKind() == clang::CK_ArrayToPointerDecay)
        addAddressOrigins(cast->getSubExpr(), origins);
      else
        addOrigins(cast->getSubExpr(), origins);
      return;
    }
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      if (const auto *parameter =
              llvm::dyn_cast<clang::ParmVarDecl>(reference->getDecl())) {
        addParameter(*parameter, origins, reference);
        return;
      }
      if (const auto *variable =
              llvm::dyn_cast<clang::VarDecl>(reference->getDecl())) {
        // A copy of a local aggregate copies its borrowed pointers.
        if (isLocalView(*variable))
          addContents(*variable, origins);
        else if (const auto found = localOrigins.find(variable);
                 found != localOrigins.end())
          origins.insert(found->second.begin(), found->second.end());
      }
      return;
    }
    // A struct made in place, or copied out of an array or from behind a
    // pointer, holds the borrowed pointers it was given.
    if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(e)) {
      addOrigins(literal->getInitializer(), origins);
      return;
    }
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e)) {
      for (const clang::Expr *element : list->inits())
        if (element != nullptr)
          addOrigins(element, origins);
      eachInBlocks(
          *list, [&](const clang::Expr &lent) { addOrigins(&lent, origins); });
      return;
    }
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
      if (e->getType()->isPointerType() || e->getType()->isArrayType()) {
        addLoaded(subscript->getBase(), origins);
        return;
      }
      if (const clang::VarDecl *base = structOf(subscript))
        addContents(*base, origins);
      else
        addOrigins(subscript->getBase(), origins);
      return;
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      if (hasAnnotation(annotationsOf(member->getMemberDecl()->getType(), ast),
                        BorrowedAnnotation)) {
        addHolder(*member, origins);
      } else if (e->getType()->isPointerType()) {
        // (A pointer that is no WEAVEC_BORROWED one was not given a borrow,
        // whatever the members beside it hold.)
      } else if (!member->isArrow() || holdsBorrowed(e->getType(), ast)) {
        addOrigins(member->getBase(), origins);
      }
      return;
    }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (op->getOpcode() == clang::UO_AddrOf)
        addAddressOrigins(op->getSubExpr(), origins);
      else if (op->isIncrementDecrementOp() ||
               (op->getOpcode() == clang::UO_Deref &&
                holdsBorrowed(e->getType(), ast)))
        addOrigins(op->getSubExpr(), origins);
      else if (op->getOpcode() == clang::UO_Deref)
        addLoaded(op->getSubExpr(), origins);
      return;
    }
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      // `end - s` is an integer: it carries no pointer.
      if (!e->getType()->isPointerType())
        return;
      if (op->isAdditiveOp() || op->isCompoundAssignmentOp()) {
        if (op->getLHS()->getType()->isPointerType())
          addOrigins(op->getLHS(), origins);
        if (op->getRHS()->getType()->isPointerType())
          addOrigins(op->getRHS(), origins);
      } else if (op->getOpcode() == clang::BO_Assign ||
                 op->getOpcode() == clang::BO_Comma) {
        addOrigins(op->getRHS(), origins);
      }
      return;
    }
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e)) {
      addOrigins(conditional->getTrueExpr(), origins);
      addOrigins(conditional->getFalseExpr(), origins);
      return;
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      for (unsigned i = 0; i < call->getNumArgs(); ++i) {
        if (!resultPointsInto(*call, i) || givesReference(*call, i))
          continue;
        const clang::Expr *from = call->getArg(i);
        // `strtok_r(NULL, d, &save)`: into what `save` was left in.
        if (from->isNullPointerConstant(
                ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
            clang::Expr::NPCK_NotNull) {
          for (unsigned j = 0; j < call->getNumArgs(); ++j)
            if (storedInto(*call, j) == from)
              addOrigins(call->getArg(j), origins);
          continue;
        }
        if (cxx) {
          addOrigins(from, origins);
          continue;
        }
        const clang::Expr &held = contentsOf(*call, i, call->getType());
        addOrigins(&held == from || leavesHeld(held) ? &held : from, origins);
      }
    }
  }

  /// `&base->field`, `&base[i]`: the origins of `base`.
  void addAddressOrigins(const clang::Expr *lvalue, Origins &origins) const {
    const clang::Expr *e = lvalue->IgnoreParens();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      if (member->isArrow())
        addOrigins(member->getBase(), origins);
      else
        addAddressOrigins(member->getBase(), origins);
      return;
    }
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
      addOrigins(subscript->getBase(), origins);
      return;
    }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
        op != nullptr && op->getOpcode() == clang::UO_Deref)
      addOrigins(op->getSubExpr(), origins);
    // `&(struct cursor){text}`: the literal is a local that holds it.
    if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(e))
      addOrigins(literal->getInitializer(), origins);
    // `&local`, where the local holds borrowed pointers.
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e))
      if (const auto *variable =
              llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
          variable != nullptr && variable->hasLocalStorage()) {
        if (holdsBorrowed(variable->getType(), ast))
          origins.insert(variable);
        // `&p`, for a pointer that is borrowed: through it, `p` is.
        else if (variable->getType()->isPointerType() || isSlots(*variable))
          addHeld(*variable, origins);
      }
  }

  /// How an error names an origin.
  static std::string borrowed(const clang::NamedDecl &origin) {
    if (llvm::isa<clang::FieldDecl>(origin))
      return "'" + origin.getName().str() +
             "' was loaded from a WEAVEC_BORROWED field, so it is borrowed,";
    if (!llvm::isa<clang::ParmVarDecl>(origin))
      return "'" + origin.getName().str() +
             "' holds borrowed pointers (WEAVEC_BORROWED fields),";
    return "'" + origin.getName().str() + "' is borrowed for this call";
  }

  /// `local.field` (through `.` only) where the field is WEAVEC_BORROWED: a
  /// borrowed pointer may be stored there, since the local dies with the
  /// frame and its address cannot leave it.
  bool isBorrowedSlot(const clang::Expr *lvalue) const {
    // RFC 0072 §2: `l.items[i] = p`, in a block that the local struct owns.
    if (const Root root = rootOf(*lvalue);
        root.local != nullptr &&
        (root.blocks != 0 || !lvalue->getType()->isRecordType())) {
      llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
      return isLentPlace(*lvalue) &&
             (root.blocks == 0 || ownsBlocks(*root.local, seen));
    }
    // A struct as a whole: only its WEAVEC_BORROWED fields hold any.
    if (lvalue->getType()->isRecordType())
      return containerOf(lvalue) != nullptr;
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(lvalue->IgnoreParenImpCasts());
    return member != nullptr &&
           hasAnnotation(annotationsOf(member->getMemberDecl()->getType(), ast),
                         BorrowedAnnotation) &&
           containerOf(member) != nullptr;
  }

  /// Whether `list` initializes a local array of pointers, or one made in
  /// place.
  bool initializesSlots(const clang::Expr &list) const {
    const clang::Expr *current = &list;
    while (true) {
      const auto parents = ast.getParents(*current);
      if (parents.empty())
        return false;
      if (const auto *variable = parents[0].get<clang::VarDecl>())
        return isSlots(*variable);
      current = parents[0].get<clang::Expr>();
      if (const auto *literal =
              llvm::dyn_cast_or_null<clang::CompoundLiteralExpr>(current)) {
        clang::QualType type = literal->getType();
        if (literal->isFileScope() || !type->isArrayType())
          return false;
        while (const auto *array = type->getAsArrayTypeUnsafe())
          type = array->getElementType();
        return type->isPointerType();
      }
      if (!llvm::isa_and_nonnull<clang::InitListExpr>(current))
        return false;
    }
  }

  /// Whether `list` initializes a local variable or a struct made in place
  /// (directly or nested).
  bool initializesLocal(const clang::Expr &list) const {
    const clang::Expr *current = &list;
    for (unsigned depth = 0; depth < 8; ++depth) {
      const auto parents = ast.getParents(*current);
      if (parents.empty())
        return false;
      if (const auto *variable = parents[0].get<clang::VarDecl>())
        return variable->hasLocalStorage();
      // A struct made in place is a local; what takes its value is checked.
      if (parents[0].get<clang::CompoundLiteralExpr>() != nullptr)
        return true;
      const auto *next = parents[0].get<clang::InitListExpr>();
      if (next == nullptr)
        return false;
      current = next;
    }
    return false;
  }

  /// Whether `list` gives the elements of an array that is a member, and that
  /// says that they are WEAVEC_BORROWED.
  bool inLentArray(const clang::InitListExpr &list) const {
    const auto whole = [](const clang::Expr *e) {
      const auto *each = llvm::dyn_cast_or_null<clang::InitListExpr>(e);
      return each != nullptr && each->isSyntacticForm() &&
                     each->getSemanticForm() != nullptr
                 ? each->getSemanticForm()
                 : e;
    };
    const clang::Expr *within = &list;
    while (within->getType()->isArrayType()) {
      const auto parents = ast.getParents(*within);
      const auto *next =
          parents.empty() ? nullptr : parents[0].get<clang::InitListExpr>();
      if (next == nullptr)
        return false;
      const auto *outer = llvm::cast<clang::InitListExpr>(whole(next));
      const clang::RecordDecl *record = outer->getType()->getAsRecordDecl();
      if (record != nullptr && !record->isUnion())
        for (const auto &[field, value] :
             llvm::zip(record->fields(), outer->inits()))
          if (whole(value) == whole(within))
            return lendsElements(field->getType(), ast);
      within = next;
    }
    return false;
  }

  /// Whether `list` makes a struct in place that is stored at once in memory
  /// that is no local's: `*n = (struct node){.parent = parent};`. A member that
  /// borrows would be no use to it.
  bool leavesLocals(const clang::Expr &list) const {
    const clang::Expr *current = &list;
    for (unsigned depth = 0; depth < 12; ++depth) {
      const auto above = ast.getParents(*current);
      const auto *next = above.empty() ? nullptr : above[0].get<clang::Expr>();
      if (next == nullptr)
        return false;
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(next)) {
        const auto *variable = assign->getOpcode() == clang::BO_Assign &&
                                       assign->getRHS() == current
                                   ? llvm::dyn_cast<clang::DeclRefExpr>(
                                         assign->getLHS()->IgnoreParens())
                                   : nullptr;
        return variable == nullptr && assign->getRHS() == current &&
               localField(assign->getLHS()) == nullptr;
      }
      if (!llvm::isa<clang::InitListExpr, clang::CompoundLiteralExpr,
                     clang::CastExpr, clang::ParenExpr>(next))
        return false;
      current = next;
    }
    return false;
  }

  //===--------------------------------------------------------------------===//
  // RFC 0042 §3: typed memory's rules
  //===--------------------------------------------------------------------===//

  /// Variables assigned after their initialization, and those a `strlen`
  /// call measures.
  void collectTyped(const clang::Stmt *statement) {
    if (statement == nullptr)
      return;
    auto variableOf = [](const clang::Expr *e) -> const clang::VarDecl * {
      const auto *reference =
          llvm::dyn_cast<clang::DeclRefExpr>(e->IgnoreParenCasts());
      return reference == nullptr
                 ? nullptr
                 : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
    };
    // A variable declared without a value may be assigned once.
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(statement);
        op != nullptr && op->isAssignmentOp())
      if (const clang::VarDecl *variable = variableOf(op->getLHS());
          variable != nullptr &&
          (op->getOpcode() != clang::BO_Assign || variable->hasInit() ||
           llvm::isa<clang::ParmVarDecl>(variable) ||
           !assignedOnce.insert(variable).second))
        reassigned.insert(variable);
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(statement);
        op != nullptr && op->isAssignmentOp())
      if (const clang::VarDecl *variable = variableOf(op->getLHS())) {
        changes[variable].push_back(op->getExprLoc());
        if (op->getOpcode() == clang::BO_Assign &&
            variable->getType()->isIntegerType())
          integerValues[variable] = op->getRHS();
      }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(statement);
        op != nullptr &&
        (op->isIncrementDecrementOp() || op->getOpcode() == clang::UO_AddrOf))
      if (const clang::VarDecl *variable = variableOf(op->getSubExpr())) {
        reassigned.insert(variable);
        changes[variable].push_back(op->getExprLoc());
        if (op->getOpcode() == clang::UO_AddrOf)
          pointedAt.insert(variable);
      }
    if (llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt,
                  clang::CXXForRangeStmt>(statement))
      loops.push_back(statement->getSourceRange());
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(statement)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      if (callee != nullptr && call->getNumArgs() == 1 &&
          (builtinOf(*callee) == clang::Builtin::BIstrlen ||
           builtinOf(*callee) == clang::Builtin::BI__builtin_strlen))
        if (const clang::VarDecl *variable = variableOf(call->getArg(0))) {
          measuredStrings.insert(variable);
          measurements[variable].push_back(call->getExprLoc());
        }
    }
    for (const clang::Stmt *child : statement->children())
      collectTyped(child);
  }

  static bool isStringType(clang::QualType type, const clang::ASTContext &ast) {
    const auto annotations = annotationsOf(type, ast);
    return hasAnnotation(annotations, NullTerminatedAnnotation) ||
           hasAnnotation(annotations, NullTerminatedOrNullAnnotation);
  }

  /// Whether `expression` (a pointer) may point into a string through a
  /// null-terminated declaration (§3, `string-index`, `string-write`).
  bool nullTerminated(const clang::Expr *expression) const {
    const clang::Expr *e = expression->IgnoreParens();
    if (e->getType()->isPointerType() && isStringType(e->getType(), ast))
      return true;
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
      if (cast->getCastKind() == clang::CK_LValueToRValue ||
          cast->getCastKind() == clang::CK_BitCast ||
          cast->getCastKind() == clang::CK_NoOp)
        return nullTerminated(cast->getSubExpr());
      return false;
    }
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      const auto *variable =
          llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
      return variable != nullptr && (isStringType(variable->getType(), ast) ||
                                     localStrings.contains(variable));
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      return isStringType(member->getMemberDecl()->getType(), ast);
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      if (cxx) {
        const auto [qualified, member] = libraryMember(*call);
        if (!qualified.empty() && core::LibrarySpec::shipped().classMember(
                                      qualified, "strings", member))
          return true;
      }
      return callee != nullptr && isStringType(callee->getReturnType(), ast);
    }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e))
      return op->isIncrementDecrementOp() && nullTerminated(op->getSubExpr());
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (!e->getType()->isPointerType())
        return false;
      if (op->isAdditiveOp() || op->isCompoundAssignmentOp())
        return nullTerminated(op->getLHS()->getType()->isPointerType()
                                  ? op->getLHS()
                                  : op->getRHS());
      if (op->getOpcode() == clang::BO_Assign ||
          op->getOpcode() == clang::BO_Comma)
        return nullTerminated(op->getRHS());
      return false;
    }
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e))
      return nullTerminated(conditional->getTrueExpr()) ||
             nullTerminated(conditional->getFalseExpr());
    return false;
  }

  /// Whether `expression` may be a string inside an object of the library
  /// (`c_str()`), which no record of the program bounds.
  bool libraryString(const clang::Expr *expression) const {
    const clang::Expr *e = expression->IgnoreParenCasts();
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      const auto *variable =
          llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
      return variable != nullptr && libraryStrings.contains(variable);
    }
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e))
      return libraryString(op->getLHS()) || libraryString(op->getRHS());
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e))
      return op->isIncrementDecrementOp() && libraryString(op->getSubExpr());
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e))
      return libraryString(conditional->getTrueExpr()) ||
             libraryString(conditional->getFalseExpr());
    const auto *call = llvm::dyn_cast<clang::CallExpr>(e);
    if (call == nullptr)
      return false;
    const auto [qualified, member] = libraryMember(*call);
    return !qualified.empty() && core::LibrarySpec::shipped().classMember(
                                     qualified, "strings", member);
  }

  /// An integer constant that moves a string pointer forward (or not at
  /// all): `negated` for a subtraction.
  bool forwardConstant(const clang::Expr *offset, bool negated) const {
    clang::Expr::EvalResult value;
    if (!offset->EvaluateAsInt(value, ast))
      return false;
    const llvm::APSInt &integer = value.Val.getInt();
    return negated ? integer.isZero() : !integer.isNegative();
  }

  static const clang::VarDecl *variableIn(const clang::Expr *expression) {
    const auto *reference =
        llvm::dyn_cast<clang::DeclRefExpr>(expression->IgnoreParenImpCasts());
    return reference == nullptr
               ? nullptr
               : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
  }

  /// Whether `variable` has the value at `to` that it had at `from`, as the
  /// source reads: nothing changes it between them, nor in a loop around
  /// `to` that does not come through `from` again.
  bool unchanged(const clang::VarDecl *variable, clang::SourceLocation from,
                 clang::SourceLocation to) const {
    const clang::SourceManager &sources = ast.getSourceManager();
    const auto before = [&](clang::SourceLocation a, clang::SourceLocation b) {
      return sources.isBeforeInTranslationUnit(a, b);
    };
    const auto inside = [&](clang::SourceRange loop, clang::SourceLocation at) {
      return !before(at, loop.getBegin()) && !before(loop.getEnd(), at);
    };
    if (pointedAt.contains(variable) || before(to, from))
      return false;
    const auto found = changes.find(variable);
    return found == changes.end() ||
           llvm::none_of(found->second, [&](clang::SourceLocation change) {
             return (before(from, change) && before(change, to)) ||
                    llvm::any_of(loops, [&](clang::SourceRange loop) {
                      return inside(loop, change) && inside(loop, to) &&
                             !inside(loop, from);
                    });
           });
  }

  /// Whether two expressions without effects are written alike.
  bool sameValue(const clang::Expr *a, const clang::Expr *b) const {
    a = a->IgnoreParenImpCasts();
    b = b->IgnoreParenImpCasts();
    if (a->HasSideEffects(ast) || b->HasSideEffects(ast))
      return false;
    llvm::FoldingSetNodeID first;
    llvm::FoldingSetNodeID second;
    a->Profile(first, ast, /*Canonical=*/true);
    b->Profile(second, ast, /*Canonical=*/true);
    return first == second;
  }

  /// Whether `offset`, an integer, is where a library call stopped in the
  /// very string `pointer` is at (`s + strcspn(s, ",")`), or a variable that
  /// holds only that: a position of the string, not past its end. `whole`:
  /// the call is `strlen`, whose position is the end.
  bool stopsIn(const clang::Expr *pointer, const clang::Expr *offset,
               bool whole = false) const {
    const clang::SourceLocation at = pointer->getExprLoc();
    const clang::VarDecl *held = variableIn(offset);
    if (held != nullptr) {
      if (!held->hasLocalStorage() || pointedAt.contains(held) ||
          reassigned.contains(held))
        return false;
      offset = held->getInit();
      if (offset == nullptr) {
        const auto found = integerValues.find(held);
        if (found == integerValues.end())
          return false;
        offset = found->second;
      }
    }
    const auto *call =
        llvm::dyn_cast<clang::CallExpr>(offset->IgnoreParenCasts());
    const clang::FunctionDecl *callee =
        call != nullptr ? call->getDirectCallee() : nullptr;
    if (callee == nullptr || callee->getIdentifier() == nullptr ||
        programDefines(*callee, ast) ||
        (!isLibrary(*callee) && builtinOf(*callee) == 0))
      return false;
    const auto match = libraryRowOf(*callee, call->getNumArgs());
    if (!match || match->entry == nullptr || match->entry->wide)
      return false;
    const std::optional<unsigned> string = match->entry->stopsWithin();
    const int argument = string ? match->callArgument(*string) : -1;
    if (argument < 0 ||
        !sameValue(pointer, call->getArg(static_cast<unsigned>(argument))) ||
        (whole &&
         (!match->entry->value ||
          match->entry->value->kind != core::LibTerm::Kind::StringLength)))
      return false;
    if (held == nullptr)
      return true;
    const clang::VarDecl *variable = variableIn(pointer);
    return variable != nullptr && unchanged(variable, call->getExprLoc(), at);
  }

  /// Whether `pointer` points into a string whose length the function has
  /// (`size_t n = strlen(s);`), so that its bounds are known however it is
  /// moved: `s`, not changed since; what is stepped from it, `s + n - k`, or
  /// from its end, `s + strlen(s)`; and a local that is only given such.
  bool measuredString(const clang::Expr *pointer) const {
    pointer = pointer->IgnoreParenImpCasts();
    if (const clang::VarDecl *variable = variableIn(pointer)) {
      if (measuredPointers.contains(variable) ||
          (measuredStrings.contains(variable) &&
           !reassigned.contains(variable)))
        return true;
      const auto found = measurements.find(variable);
      return found != measurements.end() &&
             llvm::any_of(found->second, [&](clang::SourceLocation measured) {
               return unchanged(variable, measured, pointer->getExprLoc());
             });
    }
    const auto *op = llvm::dyn_cast<clang::BinaryOperator>(pointer);
    if (op == nullptr || !op->isAdditiveOp() || !op->getType()->isPointerType())
      return false;
    const bool left = op->getLHS()->getType()->isPointerType();
    const clang::Expr *base = left ? op->getLHS() : op->getRHS();
    return measuredString(base) ||
           (op->getOpcode() == clang::BO_Add &&
            stopsIn(base, left ? op->getRHS() : op->getLHS(), /*whole=*/true));
  }

  /// Whether `offset` steps from `pointer` to where a library call stopped in
  /// that string, or to a distance from its end (`s[strlen(s) - 1]`).
  bool stopsInString(const clang::Expr *pointer,
                     const clang::Expr *offset) const {
    if (stopsIn(pointer, offset))
      return true;
    const auto *op =
        llvm::dyn_cast<clang::BinaryOperator>(offset->IgnoreParenImpCasts());
    return op != nullptr && op->isAdditiveOp() &&
           stopsIn(pointer, op->getLHS(), /*whole=*/true);
  }

  /// The locals that are only given pointers into measured strings (or
  /// null), from what each is assigned.
  void findMeasuredPointers() {
    for (bool changed = true; changed;) {
      changed = false;
      for (const auto &[variable, values] : pointerValues) {
        if (pointedAt.contains(variable) || measuredPointers.contains(variable))
          continue;
        const auto null = [&](const clang::Expr *value) {
          return value->isNullPointerConstant(
                     ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
                 clang::Expr::NPCK_NotNull;
        };
        if (llvm::none_of(values, [&](const clang::Expr *value) {
              return !null(value) && measuredString(value);
            }))
          continue;
        // (`end = end - 1` moves it as `end--` does.)
        measuredPointers.insert(variable);
        if (llvm::all_of(values, [&](const clang::Expr *value) {
              return null(value) || measuredString(value);
            }))
          changed = true;
        else
          measuredPointers.erase(variable);
      }
    }
  }

  /// `string-index`, unless the function has the string's length, so that
  /// its bounds are known, or the step is to where a library call stopped in
  /// it. (An access the compiler cannot compare keeps its guard.)
  void stringIndex(clang::SourceLocation at, const clang::Expr *pointer,
                   const clang::Expr *forward = nullptr) {
    if (ast.getSourceManager().isInSystemMacro(at) || measuredString(pointer) ||
        (forward != nullptr && stopsInString(pointer, forward)))
      return;
    want(at, {.kind = Want::Kind::Subject,
              .declaration = nullptr,
              .expression = pointer,
              .keeper = nullptr,
              .subjects = {}});
    // RFC 0056 amendment 40: its bound is found, as an undeclared one's is.
    if (!libraryString(pointer) &&
        found(at, pointer, rule::StringIndex,
              "points into a string and is indexed or offset"))
      return;
    report(at, rule::StringIndex,
           "'" + text(pointer) +
               "' points into a string and is indexed or moved by a "
               "variable or backward; a string is read at its current byte "
               "and stepped forward by constants",
           "take the buffer with its size ('const char "
           "*WEAVEC_COUNTED_BY(n) s, size_t n'), or, to only read it, "
           "measure it first: 'size_t n = strlen(s);' with 's' not "
           "changed between that and the use");
  }

  /// `string-write`: a store through a pointer into a string.
  void writesString(const clang::Expr &lvalue, clang::SourceLocation at) {
    const clang::Expr *e = lvalue.IgnoreParens();
    const clang::Expr *base = nullptr;
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
        op != nullptr && op->getOpcode() == clang::UO_Deref)
      base = op->getSubExpr();
    else if (const auto *subscript =
                 llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
      base = subscript->getBase();
    if (base == nullptr || !base->getType()->isPointerType() ||
        !nullTerminated(base))
      return;
    want(at, {.kind = Want::Kind::Subject,
              .declaration = nullptr,
              .expression = base,
              .keeper = nullptr,
              .subjects = {}});
    report(at, rule::StringWrite,
           "store through '" + text(base) +
               "', which points into a string: safe code only reads a "
               "string",
           unit.foundBounds
               ? "a pointer that is written is not declared a string: leave "
                 "WEAVEC_NULL_TERMINATED out, and its bound is found when the "
                 "function runs, or take its size: 'char "
                 "*WEAVEC_COUNTED_BY(cap) s, size_t cap'"
               : "take the buffer and its size to write it: "
                 "'char *WEAVEC_COUNTED_BY(cap) s, size_t cap'");
  }

  /// RFC 0042 `call-args`: a pointer to one object
  /// stored where a declaration bounds it, or returned as a bounded result.
  void singleIntoBound(const clang::Expr &value, clang::QualType place,
                       const std::string &what, const clang::Decl *placed) {
    if (!place->isPointerType() || !boundedBy(annotationsOf(place, ast)) ||
        value.isNullPointerConstant(ast,
                                    clang::Expr::NPC_ValueDependentIsNotNull) ||
        bounded(&value))
      return;
    want(value.getExprLoc(), {.kind = Want::Kind::Bound,
                              .declaration = nullptr,
                              .expression = &value,
                              .keeper = nullptr,
                              .subjects = {placed}});
    // RFC 0056 §5: the declared bound is compared with the found one.
    if (!knownObject(&value) &&
        found(value.getExprLoc(), &value, rule::CallArgs,
              "goes where " + what + " has a bound", /*bytes=*/true))
      return;
    report(value.getExprLoc(), rule::CallArgs,
           "'" + text(&value) + "' points to one object, and " + what +
               " has a bound",
           "give its declaration the same bound (WEAVEC_COUNTED_BY, "
           "WEAVEC_SIZED_BY, WEAVEC_NULL_TERMINATED), or pass an array or "
           "an allocation");
  }

  /// Whether `callee` takes over the block it is given for `parameter`
  /// (`free` too, which writes nothing). It may write all of a string's bytes:
  /// what still points into the block reads a zero byte after it (RFC 0048,
  /// W3).
  [[nodiscard]] bool takesOver(const clang::FunctionDecl &callee,
                               const clang::ParmVarDecl &parameter) const {
    if (!ast.getLangOpts().CPlusPlus &&
        hasAnnotation(annotationsOf(parameter.getType(), ast), OwnedAnnotation))
      return true;
    const std::optional<core::LibraryMatch> row =
        libraryRowOf(callee, callee.getNumParams());
    if (!row || row->entry == nullptr)
      return false;
    const int index = row->rowArgument(parameter.getFunctionScopeIndex());
    return index >= 0 &&
           static_cast<std::size_t>(index) < row->entry->params.size() &&
           row->entry->params[static_cast<std::size_t>(index)].effect !=
               core::LibraryParam::Effect::Borrow;
  }

  /// `string-write`: a string passed where the callee may write it.
  void passesString(const clang::Expr &argument,
                    const clang::ParmVarDecl &parameter,
                    const clang::FunctionDecl &callee) {
    const clang::QualType type = parameter.getType();
    if (!type->isPointerType() || type->getPointeeType().isConstQualified() ||
        isStringType(type, ast) || !nullTerminated(&argument) ||
        takesOver(callee, parameter))
      return;
    const std::string name =
        parameter.getName().empty()
            ? "parameter " +
                  std::to_string(parameter.getFunctionScopeIndex() + 1) +
                  " of '" + callee.getName().str() + "'"
            : "'" + parameter.getName().str() + "' of '" +
                  callee.getName().str() + "'";
    want(argument.getExprLoc(), {.kind = Want::Kind::Subject,
                                 .declaration = nullptr,
                                 .expression = &argument,
                                 .keeper = nullptr,
                                 .subjects = {&parameter}});
    report(argument.getExprLoc(), rule::StringWrite,
           "'" + text(&argument) + "' points into a string, and " + name +
               " may write through it: safe code only reads a string",
           "pass a counted buffer, or declare what the parameter points to "
           "'const' ('const char *')");
  }

  /// The pointer fields of `count`'s struct whose bound names it.
  llvm::SmallVector<const clang::FieldDecl *, 2>
  countedBy(const clang::FieldDecl &count) const {
    llvm::SmallVector<const clang::FieldDecl *, 2> found;
    for (const clang::FieldDecl *field : count.getParent()->fields()) {
      if (!field->getType()->isPointerType())
        continue;
      for (const TypeAnnotation &annotation :
           annotationsOf(field->getType(), ast))
        if ((annotation.name == CountedByAnnotation ||
             annotation.name == CountedByOrNullAnnotation ||
             annotation.name == SizedByAnnotation ||
             annotation.name == SizedByOrNullAnnotation) &&
            annotation.argument == count.getName())
          found.push_back(field);
    }
    return found;
  }

  static bool containsCall(const clang::Stmt *statement) {
    if (statement == nullptr)
      return false;
    if (llvm::isa<clang::CallExpr>(statement))
      return true;
    return llvm::any_of(statement->children(), containsCall);
  }

  /// Whether `a` and `b` are the same number when they are read one after the
  /// other: a literal, a variable, a member of the same struct, or a sum, a
  /// difference or a product of such.
  static bool sameNumber(const clang::Expr *a, const clang::Expr *b) {
    a = a->IgnoreParenImpCasts();
    b = b->IgnoreParenImpCasts();
    if (const auto *x = llvm::dyn_cast<clang::IntegerLiteral>(a)) {
      const auto *y = llvm::dyn_cast<clang::IntegerLiteral>(b);
      return y != nullptr &&
             llvm::APInt::isSameValue(x->getValue(), y->getValue());
    }
    if (const auto *x = llvm::dyn_cast<clang::BinaryOperator>(a)) {
      const auto *y = llvm::dyn_cast<clang::BinaryOperator>(b);
      return y != nullptr && x->getOpcode() == y->getOpcode() &&
             (x->isAdditiveOp() || x->getOpcode() == clang::BO_Mul) &&
             sameNumber(x->getLHS(), y->getLHS()) &&
             sameNumber(x->getRHS(), y->getRHS());
    }
    return !a->getType().isVolatileQualified() && sameBase(a, b);
  }

  /// Whether `a` and `b` name the same struct: a variable, or a member, an
  /// element or dereference of the same.
  static bool sameBase(const clang::Expr *a, const clang::Expr *b) {
    a = a->IgnoreParenImpCasts();
    b = b->IgnoreParenImpCasts();
    if (llvm::isa<clang::CXXThisExpr>(a) && llvm::isa<clang::CXXThisExpr>(b))
      return true;
    if (const auto *x = llvm::dyn_cast<clang::DeclRefExpr>(a))
      if (const auto *y = llvm::dyn_cast<clang::DeclRefExpr>(b))
        return x->getDecl() == y->getDecl();
    if (const auto *x = llvm::dyn_cast<clang::MemberExpr>(a))
      if (const auto *y = llvm::dyn_cast<clang::MemberExpr>(b))
        return x->getMemberDecl() == y->getMemberDecl() &&
               x->isArrow() == y->isArrow() &&
               sameBase(x->getBase(), y->getBase());
    if (const auto *x = llvm::dyn_cast<clang::ArraySubscriptExpr>(a))
      if (const auto *y = llvm::dyn_cast<clang::ArraySubscriptExpr>(b))
        return sameBase(x->getBase(), y->getBase()) &&
               sameNumber(x->getIdx(), y->getIdx());
    if (const auto *x = llvm::dyn_cast<clang::UnaryOperator>(a))
      if (const auto *y = llvm::dyn_cast<clang::UnaryOperator>(b))
        return x->getOpcode() == clang::UO_Deref &&
               y->getOpcode() == clang::UO_Deref &&
               sameBase(x->getSubExpr(), y->getSubExpr());
    return false;
  }

  /// Whether `statement` assigns one of `pointers` of the struct `base`.
  static bool assignsPointer(const clang::Stmt *statement,
                             llvm::ArrayRef<const clang::FieldDecl *> pointers,
                             const clang::Expr *base) {
    if (statement != nullptr)
      statement = statement->stripLabelLikeStatements();
    const auto *op = llvm::dyn_cast_or_null<clang::BinaryOperator>(statement);
    if (op == nullptr || op->getOpcode() != clang::BO_Assign)
      return false;
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(op->getLHS()->IgnoreParenImpCasts());
    return member != nullptr &&
           llvm::is_contained(pointers, member->getMemberDecl()) &&
           member->isArrow() == llvm::isa<clang::PointerType>(
                                    base->getType().getCanonicalType()) &&
           sameBase(member->getBase(), base);
  }

  /// The local struct that `base` is in, or that it points to, if `block`
  /// declares it and all of it is zero there: a local that is not copied
  /// from another, or a pointer to an allocation (the runtime zeroes it).
  static const clang::VarDecl *startedIn(const clang::CompoundStmt &block,
                                         const clang::Expr *base) {
    base = base->IgnoreParenImpCasts();
    bool arrow = base->getType()->isPointerType();
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(base)) {
      // (Below another pointer is another object.)
      if (arrow)
        return nullptr;
      arrow = member->isArrow();
      base = member->getBase()->IgnoreParenImpCasts();
    }
    const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(base);
    const auto *variable =
        reference == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
    if (variable == nullptr || !variable->hasLocalStorage() ||
        llvm::none_of(block.body(), [&](const clang::Stmt *each) {
          const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(each);
          return declaration != nullptr &&
                 llvm::is_contained(declaration->decls(), variable);
        }))
      return nullptr;
    const clang::Expr *init = variable->getInit();
    if (!arrow)
      return variable->getType()->isRecordType() &&
                     (init == nullptr || llvm::isa<clang::InitListExpr>(
                                             init->IgnoreParenImpCasts()))
                 ? variable
                 : nullptr;
    const auto *call =
        init == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::CallExpr>(init->IgnoreParenCasts());
    const clang::FunctionDecl *callee =
        call == nullptr ? nullptr : call->getDirectCallee();
    return callee != nullptr && callee->hasAttr<clang::AllocSizeAttr>() &&
                   builtinOf(*callee) != clang::Builtin::BIrealloc
               ? variable
               : nullptr;
  }

  /// The same for a struct that the function was given, which a statement of
  /// `block` before `assignment` sets as a whole: `*v = (struct vec){0};`.
  static bool clearedIn(const clang::CompoundStmt &block,
                        const clang::MemberExpr &count,
                        const clang::Expr &assignment) {
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
        count.getBase()->IgnoreParenImpCasts());
    if (!count.isArrow() || named == nullptr)
      return false;
    const auto names = [&](const clang::Expr *e) {
      const auto *other =
          llvm::dyn_cast<clang::DeclRefExpr>(e->IgnoreParenImpCasts());
      return other != nullptr && other->getDecl() == named->getDecl();
    };
    bool cleared = false;
    for (const clang::Stmt *each : block.body()) {
      bool here = false;
      bool moves = false;
      const auto look = [&](const auto &self, const clang::Stmt *in) -> void {
        if (in == nullptr)
          return;
        here = here || in == &assignment;
        if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(in);
            op != nullptr && op->isAssignmentOp())
          moves = moves || names(op->getLHS());
        if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(in);
            op != nullptr && (op->isIncrementDecrementOp() ||
                              op->getOpcode() == clang::UO_AddrOf))
          moves = moves || names(op->getSubExpr());
        for (const clang::Stmt *child : in->children())
          self(self, child);
      };
      look(look, each);
      if (here)
        return cleared && !moves;
      const auto *op = llvm::dyn_cast<clang::BinaryOperator>(each);
      const auto *through = op == nullptr || op->getOpcode() != clang::BO_Assign
                                ? nullptr
                                : llvm::dyn_cast<clang::UnaryOperator>(
                                      op->getLHS()->IgnoreParens());
      if (through != nullptr && through->getOpcode() == clang::UO_Deref &&
          names(through->getSubExpr()))
        cleared = llvm::isa<clang::CompoundLiteralExpr>(
            op->getRHS()->IgnoreParenImpCasts());
      if (moves)
        return false;
    }
    return false;
  }

  /// Whether `block` sets up a struct that starts as zero, and `assignment`
  /// gives it the only count it has there, before or after one of `pointers`
  /// is assigned: `s->p = calloc(n, …); if (!s->p) return …; s->n = n;`. The
  /// pair is never wrong meanwhile, since a count of 0 is true of any
  /// pointer and a null pointer has no elements whatever its count; and what
  /// each store says is compared with the block when it runs.
  static bool startsPair(const clang::CompoundStmt &block,
                         const clang::MemberExpr &count,
                         const clang::Expr &assignment,
                         llvm::ArrayRef<const clang::FieldDecl *> pointers) {
    if (startedIn(block, count.getBase()) == nullptr &&
        !clearedIn(block, count, assignment))
      return false;
    bool pointer = false;
    bool again = false;
    const auto look = [&](const auto &self, const clang::Stmt *in) -> void {
      if (in == nullptr)
        return;
      pointer = pointer || assignsPointer(in, pointers, count.getBase());
      if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(in);
          op != nullptr && op->isAssignmentOp() && op != &assignment)
        if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(
                op->getLHS()->IgnoreParenImpCasts());
            member != nullptr &&
            member->getMemberDecl() == count.getMemberDecl()) {
          const auto *zero = llvm::dyn_cast<clang::IntegerLiteral>(
              op->getRHS()->IgnoreParenCasts());
          again = again || op->getOpcode() != clang::BO_Assign ||
                  zero == nullptr || zero->getValue() != 0;
        }
      for (const clang::Stmt *child : in->children())
        self(self, child);
    };
    look(look, &block);
    return pointer && !again;
  }

  /// The first use of one of `pointers` in `block` between its assignment and
  /// that of its count, which is 0 until then: an access that is always
  /// outside (RFC 0042 amendment 45). A test and a release are none.
  static const clang::MemberExpr *
  usedBefore(const clang::CompoundStmt &block, const clang::MemberExpr &count,
             const clang::Expr &assignment,
             llvm::ArrayRef<const clang::FieldDecl *> pointers) {
    const clang::MemberExpr *use = nullptr;
    bool given = false;
    bool ends = false;
    const auto passes = [&](const clang::Expr *e) {
      e = e->IgnoreParenImpCasts();
      if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e);
          address != nullptr && address->getOpcode() == clang::UO_AddrOf)
        e = address->getSubExpr()->IgnoreParenImpCasts();
      return sameBase(e, count.getBase());
    };
    const auto accessed = [&](const clang::Expr *e) {
      const auto *member =
          llvm::dyn_cast<clang::MemberExpr>(e->IgnoreParenCasts());
      if (use == nullptr && !given && member != nullptr &&
          llvm::is_contained(pointers, member->getMemberDecl()) &&
          sameBase(member->getBase(), count.getBase()))
        use = member;
    };
    bool assigned = false;
    const auto look = [&](const auto &self, const clang::Stmt *in) -> void {
      if (in == nullptr || ends || use != nullptr)
        return;
      if (in == &assignment) {
        ends = true;
        return;
      }
      // (`sizeof *p->at` reads nothing.)
      if (llvm::isa<clang::UnaryExprOrTypeTraitExpr>(in))
        return;
      for (const clang::Stmt *child : in->children())
        self(self, child);
      if (!assigned)
        return;
      if (const auto *element = llvm::dyn_cast<clang::ArraySubscriptExpr>(in)) {
        accessed(element->getBase());
      } else if (const auto *load = llvm::dyn_cast<clang::UnaryOperator>(in);
                 load != nullptr && load->getOpcode() == clang::UO_Deref) {
        accessed(load->getSubExpr());
      } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(in)) {
        const core::LibraryMatch row = rowOf(*call);
        const clang::FunctionDecl *callee = call->getDirectCallee();
        for (unsigned i = 0; i < call->getNumArgs(); ++i) {
          // (A function of the program may set the count.)
          given = given || (row.entry == nullptr && passes(call->getArg(i)));
          if (row.entry != nullptr) {
            const int at = row.rowArgument(i);
            const core::LibraryParam *param =
                at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
            if (param != nullptr &&
                param->access != core::LibraryParam::Access::None)
              accessed(call->getArg(i));
          } else if (callee != nullptr && i < callee->getNumParams() &&
                     hasAnnotation(
                         annotationsOf(callee->getParamDecl(i)->getType(),
                                       callee->getASTContext()),
                         CountedByAnnotation)) {
            accessed(call->getArg(i));
          }
        }
      }
    };
    for (const clang::Stmt *each : block.body()) {
      look(look, each);
      if (ends || use != nullptr)
        break;
      assigned = assigned || assignsPointer(each, pointers, count.getBase());
    }
    return use;
  }

  /// Whether `statement` may stand between the assignments of a count and its
  /// pointer (RFC 0042 amendment 44): it gives a number to something else
  /// (`g->end = cap - tail;`), calls nothing, names neither of the two, and
  /// does not change which struct `count` is of (`i++`, of `blocks[i].len`).
  static bool leavesPair(const clang::Stmt &statement,
                         const clang::MemberExpr &count,
                         llvm::ArrayRef<const clang::FieldDecl *> pointers) {
    const clang::Expr *given = nullptr;
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(&statement);
        op != nullptr && op->isAssignmentOp())
      given = op->getLHS();
    else if (const auto *step =
                 llvm::dyn_cast<clang::UnaryOperator>(&statement);
             step != nullptr && step->isIncrementDecrementOp())
      given = step->getSubExpr();
    if (given == nullptr || !given->getType()->isArithmeticType() ||
        given->getType().isVolatileQualified() ||
        given->getType()->isAtomicType() || containsCall(&statement))
      return false;
    const auto names = [&](const auto &self, const clang::Stmt *in) -> bool {
      const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(in);
      if (member != nullptr &&
          (member->getMemberDecl() == count.getMemberDecl() ||
           llvm::is_contained(pointers, member->getMemberDecl())))
        return true;
      return in != nullptr &&
             llvm::any_of(in->children(), [&](const clang::Stmt *child) {
               return self(self, child);
             });
    };
    if (names(names, &statement))
      return false;
    // What it changes: a variable or a member, or an element of one.
    given = given->IgnoreParens();
    while (const auto *element =
               llvm::dyn_cast<clang::ArraySubscriptExpr>(given)) {
      const clang::Expr *array = element->getBase()->IgnoreParenImpCasts();
      if (!array->getType()->isArrayType())
        break;
      given = array;
    }
    const clang::ValueDecl *changed = nullptr;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(given))
      changed = member->getMemberDecl();
    else if (const auto *variable = llvm::dyn_cast<clang::DeclRefExpr>(given))
      changed = variable->getDecl();
    // (`x[k] = 1;`, `*n = 1;`: any number in memory.)
    if (changed == nullptr)
      return llvm::isa<clang::DeclRefExpr, clang::CXXThisExpr>(
          count.getBase()->IgnoreParenImpCasts());
    const auto uses = [&](const auto &self, const clang::Stmt *in) -> bool {
      const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(in);
      const auto *variable = llvm::dyn_cast_or_null<clang::DeclRefExpr>(in);
      return (member != nullptr && member->getMemberDecl() == changed) ||
             (variable != nullptr && variable->getDecl() == changed) ||
             (in != nullptr &&
              llvm::any_of(in->children(), [&](const clang::Stmt *child) {
                return self(self, child);
              }));
    };
    return !uses(uses, count.getBase());
  }

  /// RFC 0042 amendment 48: whether `test` being `holds` says that `value` is
  /// not more than `count`: `n <= s->n`, `s->n > n`, and where they are joined.
  static bool saysNoMore(const clang::Expr &test, bool holds,
                         const clang::Expr &value, const clang::Expr &count) {
    const clang::Expr *e = test.IgnoreParenImpCasts();
    if (const auto *negated = llvm::dyn_cast<clang::UnaryOperator>(e);
        negated != nullptr && negated->getOpcode() == clang::UO_LNot)
      return saysNoMore(*negated->getSubExpr(), !holds, value, count);
    const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e);
    if (op == nullptr)
      return false;
    if (op->getOpcode() == (holds ? clang::BO_LAnd : clang::BO_LOr))
      return saysNoMore(*op->getLHS(), holds, value, count) ||
             saysNoMore(*op->getRHS(), holds, value, count);
    if (!op->isRelationalOp() && !op->isEqualityOp())
      return false;
    clang::BinaryOperatorKind kind = op->getOpcode();
    if (!holds)
      kind = clang::BinaryOperator::negateComparisonOp(kind);
    if (sameNumber(op->getLHS(), &value) && sameNumber(op->getRHS(), &count))
      return kind == clang::BO_LT || kind == clang::BO_LE;
    return sameNumber(op->getLHS(), &count) &&
           sameNumber(op->getRHS(), &value) &&
           (kind == clang::BO_GT || kind == clang::BO_GE);
  }

  /// RFC 0042 amendment 48: whether `assignment` visibly makes `count` no more
  /// than it was: a step of it (`s->n = s->n - k`, `s->n /= 2`), the smaller of
  /// two numbers, or what a test around it or before it compared with it. (The
  /// program compares them, as it does for `s->n -= k;`.)
  bool onlyShrinks(const clang::MemberExpr &count,
                   const clang::Expr &assignment) const {
    const auto *op = llvm::dyn_cast<clang::BinaryOperator>(&assignment);
    if (op == nullptr || !op->isAssignmentOp())
      return false;
    if (op->getOpcode() != clang::BO_Assign)
      return op->getOpcode() == clang::BO_DivAssign ||
             op->getOpcode() == clang::BO_ShrAssign ||
             op->getOpcode() == clang::BO_RemAssign ||
             op->getOpcode() == clang::BO_AndAssign;
    const clang::Expr &value = *op->getRHS()->IgnoreParenCasts();
    if (const auto *of = llvm::dyn_cast<clang::BinaryOperator>(&value);
        of != nullptr && sameNumber(of->getLHS(), &count) &&
        (of->isAdditiveOp() || of->getOpcode() == clang::BO_Div ||
         of->getOpcode() == clang::BO_Shr || of->getOpcode() == clang::BO_Rem ||
         of->getOpcode() == clang::BO_And))
      return true;
    if (const auto *either = llvm::dyn_cast<clang::ConditionalOperator>(&value))
      return (sameNumber(either->getTrueExpr(), &count) &&
              saysNoMore(*either->getCond(), false, *either->getFalseExpr(),
                         count)) ||
             (sameNumber(either->getFalseExpr(), &count) &&
              saysNoMore(*either->getCond(), true, *either->getTrueExpr(),
                         count));
    // The tests that every way to it goes through.
    const clang::Stmt *inside = &assignment;
    for (unsigned depth = 0; depth < 16; ++depth) {
      const auto parents = ast.getParents(*inside);
      const auto *above =
          parents.empty() ? nullptr : parents[0].get<clang::Stmt>();
      if (above == nullptr)
        return false;
      if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(above);
          branch != nullptr &&
          (inside == branch->getThen() || inside == branch->getElse()) &&
          saysNoMore(*branch->getCond(), inside == branch->getThen(), value,
                     count))
        return true;
      if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(above))
        for (const clang::Stmt *each : block->body()) {
          if (each == inside)
            break;
          if (const auto *early = llvm::dyn_cast<clang::IfStmt>(each);
              early != nullptr && early->getElse() == nullptr &&
              neverGoesOn(*early->getThen()) &&
              saysNoMore(*early->getCond(), false, value, count))
            return true;
        }
      inside = above;
    }
    return false;
  }
  /// Whether nothing after `statement` runs once it did.
  static bool neverGoesOn(const clang::Stmt &statement) {
    const clang::Stmt *last = &statement;
    while (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(last)) {
      if (block->body_empty())
        return false;
      last = block->body_back();
    }
    const auto *call = llvm::dyn_cast<clang::CallExpr>(last);
    return llvm::isa<clang::ReturnStmt, clang::BreakStmt, clang::ContinueStmt,
                     clang::GotoStmt>(last) ||
           (call != nullptr && call->getDirectCallee() != nullptr &&
            call->getDirectCallee()->isNoReturn());
  }

  /// The statement list that `statement` is within.
  const clang::CompoundStmt *blockAround(const clang::Stmt &statement) {
    const clang::Stmt *each = &statement;
    while (each != nullptr) {
      const auto parents = ast.getParents(*each);
      each = parents.empty() ? nullptr : parents[0].get<clang::Stmt>();
      if (const auto *outer = llvm::dyn_cast_or_null<clang::CompoundStmt>(each))
        return outer;
    }
    return nullptr;
  }

  /// `counted-pair`: a count is assigned in the statement next to its
  /// pointer's, the second of the two calling nothing, or stepped by `++`,
  /// `--`, `+=`, `-=` or set to 0 alone (checked at run time).
  void assignsCount(const clang::Expr &lvalue, const clang::Expr &assignment,
                    bool decrease) {
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(lvalue.IgnoreParenImpCasts());
    const auto *field =
        member == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (field == nullptr || decrease)
      return;
    const auto pointers = countedBy(*field);
    if (pointers.empty() || onlyShrinks(*member, assignment))
      return;
    const std::string count = field->getName().str();
    const std::string pointer = pointers.front()->getName().str();
    // The statement, under its `case` or label if it has one.
    const clang::Stmt *statement = &assignment;
    const clang::CompoundStmt *block = nullptr;
    for (unsigned depth = 0; depth < 8 && block == nullptr; ++depth) {
      const auto parents = ast.getParents(*statement);
      if (parents.empty())
        break;
      block = parents[0].get<clang::CompoundStmt>();
      const auto *label = parents[0].get<clang::Stmt>();
      if (block == nullptr &&
          !llvm::isa_and_nonnull<clang::SwitchCase, clang::LabelStmt>(label))
        break;
      if (block == nullptr)
        statement = label;
    }
    // (The struct may be started further out: `if (!v->p) return 0; else {
    // v->n = n; … }`.)
    const clang::CompoundStmt *started = nullptr;
    for (const clang::CompoundStmt *around = blockAround(assignment);
         around != nullptr && started == nullptr; around = blockAround(*around))
      if (startsPair(*around, *member, assignment, pointers))
        started = around;
    if (started != nullptr) {
      if (const clang::MemberExpr *early =
              usedBefore(*started, *member, assignment, pointers))
        report(early->getExprLoc(), rule::CountedPair,
               "'" + early->getMemberDecl()->getNameAsString() +
                   "' is used before its count '" + count + "' is set",
               "'" + count +
                   "' is still 0 here, so that nothing may be read or written; "
                   "assign it next to '" +
                   early->getMemberDecl()->getNameAsString() + "'");
      return;
    }
    if (block != nullptr) {
      const clang::Stmt *previous = nullptr;
      for (const auto *it = block->body_begin(); it != block->body_end();
           ++it) {
        if (*it != statement) {
          if (!leavesPair(**it, *member, pointers))
            previous = *it;
          continue;
        }
        const auto *following = std::next(it);
        while (following != block->body_end() &&
               leavesPair(**following, *member, pointers))
          ++following;
        const clang::Stmt *next =
            following == block->body_end() ? nullptr : *following;
        const bool before =
            assignsPointer(previous, pointers, member->getBase());
        const bool after = assignsPointer(next, pointers, member->getBase());
        if (next != nullptr)
          next = next->stripLabelLikeStatements();
        if ((before && !containsCall(&assignment)) ||
            (after && !containsCall(next)))
          return;
        if (before || after) {
          report(assignment.getExprLoc(), rule::CountedPair,
                 (llvm::Twine("'") + count + "' and '" + pointer +
                  "' are assigned with a call between them")
                     .str(),
                 (llvm::Twine("compute the new values into locals first, "
                              "then assign '") +
                  pointer + "' and '" + count + "' in two adjacent statements")
                     .str());
          return;
        }
        break;
      }
    }
    // (`t->at = calloc(n, …); t->mark = calloc(n, …); if (…) abort(); t->size
    // = n;`, in a function that starts the struct.)
    const auto *given = llvm::dyn_cast<clang::DeclRefExpr>(
        member->getBase()->IgnoreParenImpCasts());
    const bool starts =
        block != nullptr && member->isArrow() && given != nullptr &&
        llvm::any_of(block->body(), [&](const clang::Stmt *each) {
          return assignsPointer(each, pointers, member->getBase());
        });
    const std::string first =
        starts ? "if this starts '*" + given->getDecl()->getNameAsString() +
                     "', set it as a whole first: '*" +
                     given->getDecl()->getNameAsString() + " = (" +
                     shownType(given->getType()->getPointeeType(), ast) +
                     "){0};'; else "
               : std::string();
    report(assignment.getExprLoc(), rule::CountedPair,
           "'" + count + "' bounds '" + pointer +
               "' and is assigned without it",
           first + "assign '" + pointer +
               "' in the statement before this or after "
               "it, with no test between them (a block is tested in a local, "
               "before it is stored), or '" +
               pointer + " = " + pointer + "' if only the count shrinks");
  }

  /// Whether `expression` is or holds the address of a pointer field (or of
  /// an element of an array of them).
  bool carriesFieldAddress(const clang::Expr &expression) const {
    const clang::Expr *e = expression.IgnoreParens();
    auto pointerMember = [this](const clang::Expr *lvalue, bool array) {
      if (cxx)
        return !array && pairedMember(lvalue) != nullptr;
      const auto *member =
          llvm::dyn_cast<clang::MemberExpr>(lvalue->IgnoreParens());
      if (member == nullptr)
        return false;
      const clang::QualType type = member->getType();
      // (`&t->thread`: a handle, whatever it is made of.)
      if (libraryType(type, ast))
        return false;
      if (array)
        return type->isArrayType() &&
               type->getAsArrayTypeUnsafe()->getElementType()->isPointerType();
      return type->isPointerType();
    };
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e)) {
      if (cast->getCastKind() == clang::CK_ArrayToPointerDecay)
        return pointerMember(cast->getSubExpr(), true);
      if (cast->getCastKind() == clang::CK_LValueToRValue ||
          cast->getCastKind() == clang::CK_BitCast ||
          cast->getCastKind() == clang::CK_NoOp)
        return carriesFieldAddress(*cast->getSubExpr());
      return false;
    }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (op->getOpcode() != clang::UO_AddrOf)
        return false;
      const clang::Expr *lvalue = op->getSubExpr()->IgnoreParens();
      if (const auto *subscript =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(lvalue))
        return carriesFieldAddress(*subscript->getBase());
      return pointerMember(lvalue, false);
    }
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (op->isAdditiveOp() && e->getType()->isPointerType())
        return carriesFieldAddress(op->getLHS()->getType()->isPointerType()
                                       ? *op->getLHS()
                                       : *op->getRHS());
      if (op->getOpcode() == clang::BO_Assign ||
          op->getOpcode() == clang::BO_Comma)
        return carriesFieldAddress(*op->getRHS());
      return false;
    }
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e))
      return carriesFieldAddress(*conditional->getTrueExpr()) ||
             carriesFieldAddress(*conditional->getFalseExpr());
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e))
      if (const auto *variable =
              llvm::dyn_cast<clang::VarDecl>(reference->getDecl()))
        return localFieldAddresses.contains(variable);
    return false;
  }

  /// Whether `call` is a library call that only reorders the elements of the
  /// array `argument` (`qsort(s->names, …)`, `memmove(&s->names[0],
  /// &s->names[1], …)`): it stores no other pointers into the field, and keeps
  /// no address of it.
  bool reorders(const clang::CallExpr &call,
                const clang::Expr &argument) const {
    if (movesWithin(call, ast))
      return true;
    const clang::FunctionDecl *callee = call.getDirectCallee();
    const clang::Expr *array = argument.IgnoreParenCasts();
    if (callee == nullptr || callee->getIdentifier() == nullptr ||
        programDefines(*callee, ast) || !array->getType()->isArrayType())
      return false;
    const auto match = libraryRowOf(*callee, call.getNumArgs());
    return match &&
           permutesWhole(
               call, *match,
               array->getType()->getAsArrayTypeUnsafe()->getElementType(), ast);
  }

  /// RFC 0042 amendment 27: whether argument `index` of `call` is `&s->field`
  /// for a parameter of the program that says of the pointer exactly what the
  /// field does, where neither names a count. What the callee stores there is
  /// what the field may hold, by the callee's own rules (`escape`), as it is
  /// for `&local`; and an owner (amendment 31) is taken over and left as a
  /// local's is.
  bool outParameter(const clang::CallExpr &call, unsigned index) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (cxx || callee == nullptr || index >= callee->getNumParams() ||
        ast.getSourceManager().isInSystemHeader(callee->getLocation()) ||
        llvm::any_of(callee->redecls(), [](const auto *each) {
          return llvm::any_of(
              each->template specific_attrs<clang::AnnotateAttr>(),
              [](const auto *attribute) {
                return attribute->getAnnotation() == ForeignAnnotation;
              });
        }))
      return false;
    const clang::Expr *place = call.getArg(index)->IgnoreParenImpCasts();
    const auto *address = llvm::dyn_cast<clang::UnaryOperator>(place);
    const bool taken =
        address != nullptr && address->getOpcode() == clang::UO_AddrOf;
    if (taken)
      place = address->getSubExpr()->IgnoreParens();
    // (Amendment 36: `&s->slots[i]`, and `s->slots`, whose elements say it.)
    bool element = !taken;
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(place);
        subscript != nullptr && taken) {
      place = subscript->getBase()->IgnoreParenImpCasts();
      element = true;
    }
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(place);
    const clang::QualType parameter = callee->getParamDecl(index)->getType();
    // (Amendment 46: a local that walks along links, `list = &n->child`: each
    // field that it may name. Amendment 47: or that a `?:` chooses, `put(key <
    // n->key ? &n->left : &n->right, key)`.)
    if (member == nullptr && !taken && parameter->isPointerType() &&
        llvm::isa<clang::DeclRefExpr, clang::AbstractConditionalOperator>(
            place)) {
      Addressed at;
      at.anywhere = true;
      return slotsAt(*place, at) && !at.types.empty() &&
             llvm::all_of(at.types, [&](clang::QualType type) {
               return saysTheSame(type, parameter->getPointeeType());
             });
    }
    if (member == nullptr || !parameter->isPointerType() ||
        (taggedMember(*member) && !lendsPart(call, index, ast)))
      return false;
    clang::QualType stored = member->getMemberDecl()->getType();
    if (element) {
      const clang::ArrayType *array = ast.getAsArrayType(stored);
      if (array == nullptr)
        return false;
      stored = array->getElementType();
    }
    return saysTheSame(stored, parameter->getPointeeType());
  }

  /// Whether `place`, what a pointer to a field may point to, says of the
  /// pointer in it exactly what `field` does, where neither names a count.
  bool saysTheSame(clang::QualType field, clang::QualType place) const {
    for (; field->isPointerType() && place->isPointerType();
         field = field->getPointeeType(), place = place->getPointeeType()) {
      const auto facts = annotationsOf(field, ast);
      auto stated = annotationsOf(place, ast);
      // (RFC 0072 §3: it stores there only what it says, and keeps nothing.)
      if (!hasAnnotation(facts, BorrowedAnnotation))
        std::erase_if(stated, [](const TypeAnnotation &each) {
          return each.name == BorrowedAnnotation;
        });
      if (facts.size() != stated.size() ||
          !llvm::all_of(facts, [&](const TypeAnnotation &fact) {
            return (fact.name == NullTerminatedAnnotation ||
                    fact.name == OwnedAnnotation ||
                    fact.name == BorrowedAnnotation) &&
                   hasAnnotation(stated, fact.name);
          }))
        return false;
    }
    return clang::ASTContext::hasSameType(field, place);
  }

  /// The pointers in memory whose address `value` may be, by the types they are
  /// declared with, and the parameters through which it reaches them.
  struct Addressed {
    llvm::SmallVector<clang::QualType, 4> types;
    llvm::SmallSetVector<const clang::ParmVarDecl *, 2> below;
    llvm::DenseSet<const clang::VarDecl *> seen;
    /// Through what it is reached does not matter (`escape` looks at that).
    bool anywhere = false;
  };
  /// Fills `at`; false if `value` may be the address of another.
  bool slotsAt(const clang::Expr &value, Addressed &at) const {
    const clang::Expr *e = value.IgnoreParenImpCasts();
    if (e->isNullPointerConstant(ast, clang::Expr::NPC_ValueDependentIsNotNull))
      return true;
    if (const auto *either =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e))
      return slotsAt(*either->getTrueExpr(), at) &&
             slotsAt(*either->getFalseExpr(), at);
    if (const auto *sum = llvm::dyn_cast<clang::BinaryOperator>(e))
      return sum->isAdditiveOp() &&
             slotsAt(sum->getLHS()->getType()->isPointerType() ? *sum->getLHS()
                                                               : *sum->getRHS(),
                     at);
    // The pointer that `e` is, or whose elements `e` is the address of.
    const clang::Expr *pointer = e;
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
      const clang::Expr *lvalue = address->getSubExpr()->IgnoreParens();
      if (const auto *element =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(lvalue)) {
        pointer = element->getBase()->IgnoreParenImpCasts();
      } else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(lvalue);
                 member != nullptr && !taggedMember(*member)) {
        at.types.push_back(member->getMemberDecl()->getType());
        return reachedFrom(*member, at);
      } else {
        return false;
      }
    }
    const clang::ValueDecl *declared = nullptr;
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(pointer)) {
      declared = taggedMember(*member) ? nullptr : member->getMemberDecl();
    } else if (const auto *named =
                   llvm::dyn_cast<clang::DeclRefExpr>(pointer)) {
      declared = named->getDecl();
      const auto *local = llvm::dyn_cast<clang::VarDecl>(declared);
      if (local == nullptr)
        return false;
      if (local->hasLocalStorage() && !llvm::isa<clang::ParmVarDecl>(local) &&
          local->getType()->isPointerType()) {
        if (!at.seen.insert(local).second)
          return true;
        const auto values = pointerValues.find(local);
        return values != pointerValues.end() && !values->second.empty() &&
               llvm::all_of(values->second, [&](const clang::Expr *each) {
                 return slotsAt(*each, at);
               });
      }
    }
    if (declared == nullptr)
      return false;
    const clang::QualType type = declared->getType();
    if (const clang::ArrayType *array = ast.getAsArrayType(type))
      at.types.push_back(array->getElementType());
    else if (type->isPointerType())
      at.types.push_back(type->getPointeeType());
    else
      return false;
    return reachedFrom(*pointer, at);
  }

  /// The parameter that `place` is reached through. (What a local that walks
  /// along links started from is among its values.)
  bool reachedFrom(const clang::Expr &place, Addressed &at) const {
    if (at.anywhere)
      return true;
    const clang::Expr *e = place.IgnoreParenImpCasts();
    while (true) {
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
        e = member->getBase()->IgnoreParenImpCasts();
      else if (const auto *element =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
        e = element->getBase()->IgnoreParenImpCasts();
      else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
               unary != nullptr && (unary->getOpcode() == clang::UO_Deref ||
                                    unary->getOpcode() == clang::UO_AddrOf))
        e = unary->getSubExpr()->IgnoreParenImpCasts();
      else
        break;
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr)
      return false;
    if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(variable)) {
      at.below.insert(parameter);
      return true;
    }
    if (!variable->hasLocalStorage())
      return true;
    if (!at.seen.insert(variable).second)
      return true;
    const auto values = pointerValues.find(variable);
    return values != pointerValues.end() && !values->second.empty() &&
           llvm::all_of(values->second, [&](const clang::Expr *each) {
             return reachedFrom(*each, at);
           });
  }

  /// Whether `place`, what a pointer to a pointer in memory points to, is
  /// declared as each of `types` is; or is not declared an owner where they
  /// are, which `owner-source` says.
  bool declaredAs(llvm::ArrayRef<clang::QualType> types,
                  clang::QualType place) const {
    if (types.empty())
      return false;
    if (llvm::all_of(types, [&](clang::QualType type) {
          return saysTheSame(type, place);
        }))
      return true;
    return annotationsOf(place, ast).empty() &&
           llvm::all_of(types, [&](clang::QualType type) {
             const auto facts = annotationsOf(type, ast);
             return facts.size() == 1 &&
                    facts.front().name == OwnedAnnotation &&
                    clang::ASTContext::hasSameUnqualifiedType(
                        type->getPointeeType(), place->getPointeeType());
           });
  }

  /// The type that the place `lvalue` is declared with.
  static clang::QualType placeType(const clang::Expr &lvalue) {
    const clang::Expr *e = lvalue.IgnoreParens();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      return member->getMemberDecl()->getType();
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e))
      return named->getDecl()->getType();
    return {};
  }

  /// RFC 0043 amendment 148: whether `value`, stored where `declared` says what
  /// is there, is the address of a pointer that is declared as that says
  /// (`q->tail = &job->next`, with `struct job *WEAVEC_OWNED *tail`): each
  /// store through it is checked as one to the member itself is.
  bool keepsSlot(const clang::Expr &value, clang::QualType declared) const {
    Addressed at;
    at.anywhere = true;
    return !cxx && !declared.isNull() && declared->isPointerType() &&
           declared->getPointeeType()->isPointerType() &&
           carriesFieldAddress(value) && slotsAt(value, at) &&
           declaredAs(at.types, declared->getPointeeType());
  }

  /// RFC 0043 amendment 90: whether `value`, which the function returns, is
  /// the address of a pointer in memory (`struct entry *WEAVEC_OWNED
  /// *find(struct table *t WEAVEC_LIFETIMEBOUND, …)`, a link that the caller
  /// reads and assigns), and the function's declaration says what is there and
  /// where it is.
  bool returnsSlot(const clang::Expr &value) {
    const clang::QualType result = function.getReturnType();
    Addressed at;
    if (cxx || !carriesFieldAddress(value) || !result->isPointerType() ||
        !result->getPointeeType()->isPointerType() || !slotsAt(value, at) ||
        at.types.empty() || at.below.empty())
      return false;
    const clang::QualType place = result->getPointeeType();
    // (`owner-source` says that it does not say that the pointer is an owner,
    // and `escape`, where it can, that it does not say what it is below.)
    if (!declaredAs(at.types, place))
      return false;
    const auto *silent =
        llvm::find_if(at.below, [](const clang::ParmVarDecl *each) {
          return !each->hasAttr<clang::LifetimeBoundAttr>();
        });
    if (silent == at.below.end() || !originsOf(&value).empty())
      return true;
    want(value.getExprLoc(), {.kind = Want::Kind::Lifetime,
                              .declaration = *silent,
                              .expression = nullptr,
                              .keeper = nullptr,
                              .subjects = {},
                              .into = true});
    const std::string through = "'" + (*silent)->getName().str() + "'";
    report(value.getExprLoc(), rule::FieldAddress,
           "the address of a pointer field is returned, and the declaration of "
           "'" +
               function.getNameAsString() + "' does not say that it is below " +
               through,
           "mark " + through + " WEAVEC_LIFETIMEBOUND (after its name)");
    return true;
  }

  /// RFC 0042 amendment 29: the field whose address is argument `index` of a
  /// library call that stores there a pointer into a string it is given
  /// (`strtod(p->at, &p->at)`): one that says nothing, or that it is a
  /// string.
  const clang::MemberExpr *endOfString(const clang::CallExpr &call,
                                       unsigned index) const {
    if (cxx || storedInto(call, index) == nullptr)
      return nullptr;
    const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
        call.getArg(index)->IgnoreParenCasts());
    const auto *member =
        address != nullptr && address->getOpcode() == clang::UO_AddrOf
            ? llvm::dyn_cast<clang::MemberExpr>(
                  address->getSubExpr()->IgnoreParens())
            : nullptr;
    if (member == nullptr || taggedMember(*member) ||
        !member->getType()->isPointerType() ||
        !member->getType()->getPointeeType()->isAnyCharacterType())
      return nullptr;
    return llvm::all_of(annotationsOf(member->getMemberDecl()->getType(), ast),
                        [](const TypeAnnotation &stated) {
                          return stated.name == NullTerminatedAnnotation;
                        })
               ? member
               : nullptr;
  }

  /// RFC 0042 amendment 29: whether argument `index` of `call` is `&s->field`
  /// or `s->pointers` (an array member) for a parameter that only reads the
  /// pointer (`char *const *argv`), and believes nothing of it that the field
  /// does not say.
  bool onlyReadsField(const clang::CallExpr &call, unsigned index) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (cxx || callee == nullptr || index >= callee->getNumParams())
      return false;
    const clang::QualType parameter = callee->getParamDecl(index)->getType();
    if (!parameter->isPointerType())
      return false;
    const clang::QualType place = parameter->getPointeeType();
    if (!place->isPointerType() || !place.isConstQualified())
      return false;
    return onlyReadsField(*call.getArg(index), place);
  }
  /// The same of `value`, or each value that a `?:` chooses from, where the
  /// parameter points to `place`.
  bool onlyReadsField(const clang::Expr &value, clang::QualType place) const {
    const clang::Expr *given = value.IgnoreParenImpCasts();
    if (const auto *either = llvm::dyn_cast<clang::ConditionalOperator>(given))
      return onlyReadsField(*either->getTrueExpr(), place) &&
             onlyReadsField(*either->getFalseExpr(), place);
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(given);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf)
      given = address->getSubExpr()->IgnoreParens();
    else if (!given->getType()->isArrayType())
      return false;
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(given);
    if (member == nullptr || taggedMember(*member))
      return false;
    clang::QualType field = member->getMemberDecl()->getType();
    if (const clang::ArrayType *array = ast.getAsArrayType(field))
      field = array->getElementType();
    if (!field->isPointerType() || field->getPointeeType()->isPointerType() ||
        !clang::ASTContext::hasSameUnqualifiedType(field->getPointeeType(),
                                                   place->getPointeeType()))
      return false;
    const auto facts = annotationsOf(field, ast);
    return !hasAnnotation(facts, OwnedAnnotation) &&
           llvm::all_of(annotationsOf(place, ast),
                        [&](const TypeAnnotation &stated) {
                          // (RFC 0072: it keeps none, whether that is said or
                          // not.)
                          return stated.name == BorrowedAnnotation ||
                                 (stated.name == NullTerminatedAnnotation &&
                                  hasAnnotation(facts, stated.name));
                        });
  }

  /// `field-address`: the address of a pointer field stays in the function,
  /// where each access through it is known to be the field's.
  void leavesWithFieldAddress(const clang::Expr &expression) {
    if (!carriesFieldAddress(expression))
      return;
    report(expression.getExprLoc(), rule::FieldAddress,
           "the address of a pointer field cannot leave a safe function",
           "pass the struct that holds the field, or read the field into a "
           "local, pass that, and assign the field back");
  }

  /// RFC 0042 §3, `pointer-cast` tightened: memory
  /// that holds a pointer is viewed only as itself, `void` or `const` bytes,
  /// and a `void *` (which may hide such memory) becomes another type only
  /// where an allocation made it. A view larger than its object needs no
  /// rule: its accesses are compared with the object's bounds.
  void checkTypedCast(const clang::CastExpr &cast, clang::QualType from,
                      clang::QualType to) {
    if (to->isVoidType() || (isByteType(to) && to.isConstQualified()))
      return;
    const std::string names =
        "'" + nameOf(from) + " *' to '" + nameOf(to) + " *'";
    if (holdsPointers(from)) {
      if (!isByteType(to))
        report(cast.getExprLoc(), rule::PointerCast,
               "converting " + names + ": '" + nameOf(from) +
                   "' holds a pointer",
               "convert only between types without pointers, or in a "
               "WEAVEC_GUARDED helper function");
      return;
    }
    if (from->isVoidType() && isAllocation(*cast.getSubExpr())) {
      checkAllocationType(cast, to);
      return;
    }
    if (isAllocation(*cast.getSubExpr()) ||
        !(from->isVoidType() || from->isIncompleteType()))
      return;
    report(cast.getExprLoc(), rule::PointerCast,
           "converting " + names +
               " in a safe function: a 'void *' may hide memory that holds "
               "pointers",
           "convert an allocation's result where it is made, take a '" +
               nameOf(to) +
               " *' parameter, or convert in a WEAVEC_GUARDED helper");
  }

  /// RFC 0045 §2: an allocation that becomes a `T *` is sized by `T` when
  /// its size names a type: its block is reused for the type its size
  /// names. Bytes of a type without pointers may be any such type's.
  void checkAllocationType(const clang::CastExpr &cast, clang::QualType to) {
    const auto *call = llvm::dyn_cast<clang::CallExpr>(
        cast.getSubExpr()->IgnoreParenImpCasts());
    if (call == nullptr)
      return;
    // RFC 0054 §2.1: a reallocation keeps its block's bytes: it gives a type
    // that holds pointers only from a pointer of that type (or null).
    if (const clang::FunctionDecl *callee = call->getDirectCallee();
        callee != nullptr && call->getNumArgs() > 0 && holdsPointers(to))
      if (const auto match = libraryRowOf(*callee, call->getNumArgs());
          match && match->entry != nullptr && !match->entry->params.empty() &&
          match->entry->params[0].effect ==
              core::LibraryParam::Effect::Realloc) {
        const clang::Expr *old = call->getArg(0)->IgnoreParenImpCasts();
        if (!old->isNullPointerConstant(
                ast, clang::Expr::NPC_ValueDependentIsNotNull) &&
            !(old->getType()->isPointerType() &&
              clang::ASTContext::hasSameUnqualifiedType(
                  old->getType()->getPointeeType(), to))) {
          report(cast.getExprLoc(), rule::PointerCast,
                 "'" + callee->getNameAsString() +
                     "' keeps the bytes of its block: they become a '" +
                     nameOf(to) + "' only from a '" + nameOf(to) + " *'",
                 "reallocate a pointer of the type it holds, or allocate a "
                 "new block and copy into it");
          return;
        }
      }
    clang::QualType sized =
        clang::infer_alloc::inferPossibleType(call, ast, &cast);
    // (`sizeof(T[n])` sizes `T`s, and `T (*rows)[n]` points to `T`s.)
    sized = sized.isNull() ? sized : ast.getBaseElementType(sized);
    const clang::QualType pointer = ast.getPointerType(to);
    to = ast.getBaseElementType(to);
    if (sized.isNull() || sized->isVoidType() ||
        clang::ASTContext::hasSameUnqualifiedType(sized, to) ||
        // (`const char **p = calloc(n, sizeof(char *))`.)
        ast.hasSimilarType(sized, to) ||
        (isByteType(to) && !holdsPointers(sized)))
      return;
    report(cast.getExprLoc(), rule::PointerCast,
           "converting an allocation sized by '" + nameOf(sized) + "' to '" +
               nameOf(pointer) + "': its block is reused for a '" +
               nameOf(sized) + "'",
           "size it by what it holds: 'malloc(sizeof *p)' or "
           "'calloc(n, sizeof *p)'");
  }

  /// RFC 0041 amendment 30: the parameter `p` where `lvalue` is a field of
  /// what `p` points to, or of a struct in it (`p->token.start`), and no
  /// other object can be meant: `p` keeps its value.
  const clang::ParmVarDecl *fieldOfParameter(const clang::Expr *lvalue) const {
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(lvalue->IgnoreParenImpCasts());
    while (member != nullptr) {
      const clang::Expr *base = member->getBase()->IgnoreParenImpCasts();
      if (!member->isArrow()) {
        if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(base);
            op != nullptr && op->getOpcode() == clang::UO_Deref) {
          base = op->getSubExpr()->IgnoreParenImpCasts();
        } else {
          member = llvm::dyn_cast<clang::MemberExpr>(base);
          continue;
        }
      }
      const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(base);
      const auto *parameter =
          reference == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::ParmVarDecl>(reference->getDecl());
      return parameter != nullptr && !reassigned.contains(parameter) ? parameter
                                                                     : nullptr;
    }
    return nullptr;
  }

  /// A local struct, or an array of them.
  static bool isOwnStruct(const clang::VarDecl &variable) {
    return variable.hasLocalStorage() &&
           (variable.getType()->isRecordType() ||
            (variable.getType()->isArrayType() &&
             variable.getType()->getBaseElementTypeUnsafe()->isRecordType()));
  }

  /// RFC 0069 §2: the struct that `pointer` points to: a local of the function,
  /// or what a parameter points to, or a part of one; null if another may be.
  const clang::VarDecl *structAt(const clang::Expr &pointer,
                                 unsigned depth = 0) const {
    const clang::Expr *e = pointer.IgnoreParenImpCasts();
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf) {
      const clang::Expr *place = address->getSubExpr()->IgnoreParens();
      // (RFC 0072 §2: `&q->items[i]`.)
      if (const Root root = rootOf(*place); root.blocks != 0)
        return holderOf(root, depth);
      while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(place)) {
        if (member->isArrow())
          return depth > 4 ? nullptr : structAt(*member->getBase(), depth + 1);
        place = member->getBase()->IgnoreParens();
      }
      // (`&readers[i]`, of a local array.)
      if (const auto *element =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(place);
          element != nullptr &&
          element->getBase()->IgnoreParenImpCasts()->getType()->isArrayType())
        place = element->getBase()->IgnoreParenImpCasts();
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(place);
      const auto *variable =
          named == nullptr ? nullptr
                           : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      return variable != nullptr && isOwnStruct(*variable) ? variable : nullptr;
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
    if (named == nullptr)
      return nullptr;
    if (const auto *parameter =
            llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl()))
      return reassigned.contains(parameter) ? nullptr : parameter;
    // (`struct lexer *lx = &p->lexer;`)
    const auto *local = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (local != nullptr && isOwnStruct(*local))
      return local;
    const auto values = local == nullptr || !isLocalPointer(*local)
                            ? valuesOf.end()
                            : valuesOf.find(local);
    if (values == valuesOf.end() || values->second.size() != 1 || depth > 4)
      return nullptr;
    // (`struct state *st = s->state;`: a block that a struct owns is in it.)
    const clang::Expr &value = *values->second.front();
    const clang::Expr *from = stepped(value);
    if (!cxx && llvm::isa<clang::MemberExpr, clang::ArraySubscriptExpr>(from) &&
        hasAnnotation(annotationsOf(from->getType(), ast), OwnedAnnotation))
      return holderOf(rootOf(*from), depth);
    return structAt(value, depth + 1);
  }

  /// The struct that a block of `root` is in, as `structAt` finds it.
  const clang::VarDecl *holderOf(const Root &root, unsigned depth) const {
    if (root.pointer != nullptr)
      return depth > 4 ? nullptr : structAt(*root.pointer, depth + 1);
    llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
    return root.local != nullptr && isOwnStruct(*root.local) &&
                   ownsBlocks(*root.local, seen)
               ? root.local
               : nullptr;
  }

  /// The object that `place` is in, if it is an element of an array that is a
  /// member: `out->headers` for `out->headers[i]`.
  static const clang::Expr *withoutIndex(const clang::Expr *place) {
    place = place->IgnoreParenImpCasts();
    while (const auto *element =
               llvm::dyn_cast<clang::ArraySubscriptExpr>(place)) {
      const clang::Expr *array = element->getBase()->IgnoreParenImpCasts();
      if (!array->getType()->isArrayType() ||
          !llvm::isa<clang::MemberExpr, clang::ArraySubscriptExpr>(array))
        break;
      place = array;
    }
    return place;
  }

  /// The struct that `member` is a member of, as `structAt` finds it.
  const clang::VarDecl *structOfMember(const clang::MemberExpr &member) const {
    const clang::MemberExpr *at = &member;
    while (!at->isArrow()) {
      const clang::Expr *base = withoutIndex(at->getBase());
      if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(base);
          op != nullptr && op->getOpcode() == clang::UO_Deref)
        return structAt(*op->getSubExpr());
      at = llvm::dyn_cast<clang::MemberExpr>(base);
      if (at == nullptr)
        return nullptr;
    }
    return structAt(*at->getBase());
  }

  /// RFC 0069 amendment 1: the parameter that `value` is, or is a member of,
  /// if that is a struct given by value: it holds the caller's pointers.
  static const clang::ParmVarDecl *givenWhole(const clang::Expr &value) {
    const clang::Expr *e = value.IgnoreParenImpCasts();
    while (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      if (member->isArrow())
        return nullptr;
      e = member->getBase()->IgnoreParenImpCasts();
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const auto *parameter =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
    return parameter != nullptr && parameter->getType()->isRecordType()
               ? parameter
               : nullptr;
  }

  /// Whether `parameter`, a struct taken by value, was given something of this
  /// function's, or what no rule follows.
  [[nodiscard]] bool holdsUnseen(const clang::VarDecl *parameter) const {
    return filledGiven.contains(parameter) && !knownStructs.contains(parameter);
  }
  /// `value` leaves the function, `where`: an error if it is of such a struct.
  bool leavesUnseen(const clang::Expr &value, llvm::StringRef where) {
    const Origins origins = originsOf(&value);
    const auto unseen =
        llvm::find_if(origins, [&](const clang::NamedDecl *origin) {
          const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(origin);
          return parameter != nullptr && holdsUnseen(parameter);
        });
    if (unseen == origins.end())
      return false;
    blame({*unseen});
    const std::string name = "'" + (*unseen)->getName().str() + "'";
    report(value.getExprLoc(), rule::Escape,
           name +
               " was given a borrow that ends with this call, and cannot "
               "be " +
               where.str(),
           "give " + name +
               " only what its caller lent, or use a local struct for what is "
               "this function's own");
    return true;
  }

  /// Whether `value` is a pointer that a parameter gives, one into what that
  /// points to, or what a WEAVEC_BORROWED member of its struct holds (RFC 0069
  /// amendment 3), which a caller knows of its own struct: not what one of
  /// another struct holds, that a member of this points to.
  bool givenItself(const clang::Expr &value,
                   llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    if (originsOf(&value).empty())
      return true;
    const clang::Expr *e = value.IgnoreParens();
    if (const clang::ParmVarDecl *parameter = givenWhole(*e)) {
      const auto filled = valuesOf.find(parameter);
      return !holdsUnseen(parameter) &&
             (filled == valuesOf.end() || !filledGiven.contains(parameter) ||
              !seen.insert(parameter).second ||
              llvm::all_of(filled->second, [&](const clang::Expr *each) {
                return givenItself(*each, seen);
              }));
    }
    // (`(struct source){read, user}`)
    if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(e))
      return givenItself(*literal->getInitializer(), seen);
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e))
      return llvm::all_of(list->inits(), [&](const clang::Expr *each) {
        return each == nullptr || givenItself(*each, seen);
      });
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e))
      return givenItself(*cast->getSubExpr(), seen);
    if (e->getType()->isRecordType() &&
        (cxx || !llvm::isa<clang::CallExpr, clang::AbstractConditionalOperator,
                           clang::BinaryOperator>(e))) {
      // (Amendment 5: `out->line = in->line;`, `*out = *in;`: what the struct
      // of a parameter holds, as each of its members would be.)
      if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
          !cxx && op != nullptr && op->getOpcode() == clang::UO_Deref)
        return llvm::isa_and_nonnull<clang::ParmVarDecl>(
            structAt(*op->getSubExpr()));
      if (const auto *member =
              llvm::dyn_cast<clang::MemberExpr>(withoutIndex(e));
          !cxx && member != nullptr &&
          llvm::isa_and_nonnull<clang::ParmVarDecl>(structOfMember(*member)))
        return true;
      // (`struct chunk c = {in.data + at, n}; *out = c;`, and `*out = m.line`)
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
      const clang::VarDecl *local = cxx ? nullptr : containerOf(e);
      if (cxx && named != nullptr)
        local = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      if (local == nullptr || !isLocalView(*local) ||
          filledUnseen.contains(local))
        return false;
      if (!seen.insert(local).second)
        return true;
      const auto values = valuesOf.find(local);
      return values != valuesOf.end() &&
             llvm::all_of(values->second, [&](const clang::Expr *each) {
               return givenItself(*each, seen);
             });
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      const bool holds =
          hasAnnotation(annotationsOf(member->getMemberDecl()->getType(), ast),
                        BorrowedAnnotation);
      const bool ofParameter =
          !cxx &&
          llvm::isa_and_nonnull<clang::ParmVarDecl>(structOfMember(*member));
      // (`word.at + 1`, of a local struct: what the whole struct holds.)
      if (holds && !ofParameter)
        return !cxx && !member->isArrow() &&
               givenItself(*member->getBase(), seen);
      return member->isArrow() ? givenItself(*member->getBase(), seen)
                               : partOfGiven(*member->getBase(), seen);
    }
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
      // (RFC 0072: a borrowed element is what somebody else gave.)
      Slots slots;
      slotsAt(subscript->getBase(), slots);
      return slots.lending.empty() && givenItself(*subscript->getBase(), seen);
    }
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      const auto *local = llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
      if (local == nullptr)
        return false;
      if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(local);
          parameter != nullptr && !pointedAt.contains(parameter) &&
          (!reassigned.contains(parameter) || !valuesOf.contains(parameter)))
        return true;
      if (!seen.insert(local).second)
        return true;
      const auto found = valuesOf.find(local);
      return found != valuesOf.end() &&
             (!llvm::isa<clang::ParmVarDecl>(local) ||
              !pointedAt.contains(local)) &&
             llvm::all_of(found->second, [&](const clang::Expr *each) {
               return givenItself(*each, seen);
             });
    }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e))
      return op->getOpcode() == clang::UO_AddrOf
                 ? partOfGiven(*op->getSubExpr(), seen)
                 : op->isIncrementDecrementOp() &&
                       givenItself(*op->getSubExpr(), seen);
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (op->getOpcode() == clang::BO_Assign ||
          op->getOpcode() == clang::BO_Comma)
        return givenItself(*op->getRHS(), seen);
      return (op->isAdditiveOp() || op->isCompoundAssignmentOp()) &&
             givenItself(*op->getLHS(), seen) &&
             givenItself(*op->getRHS(), seen);
    }
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e))
      return givenItself(*conditional->getTrueExpr(), seen) &&
             givenItself(*conditional->getFalseExpr(), seen);
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (resultPointsInto(*call, i) && !givenItself(*call->getArg(i), seen))
          return false;
      return true;
    }
    return false;
  }
  /// Of the object `place`, `p->tokens[i].text` before its address is taken.
  bool partOfGiven(const clang::Expr &place,
                   llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    const clang::Expr *e = place.IgnoreParens();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      return member->isArrow() ? givenItself(*member->getBase(), seen)
                               : partOfGiven(*member->getBase(), seen);
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
      return givenItself(*subscript->getBase(), seen);
    const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
    return op != nullptr && op->getOpcode() == clang::UO_Deref &&
           givenItself(*op->getSubExpr(), seen);
  }

  /// RFC 0069 amendments 5 and 6: whether what `call` keeps of the struct that
  /// its argument `index` points to in an object of the type `holder`, or
  /// returns of it as one, is only what the struct holds: the function's body
  /// says so, or no pointer in the object may point to a part of the struct, by
  /// the types.
  bool givesHeld(const clang::CallExpr &call, unsigned index,
                 clang::QualType holder) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    const clang::FunctionDecl *defined =
        callee == nullptr ? nullptr : callee->getDefinition();
    if (defined != nullptr && index < defined->getNumParams()) {
      const clang::ParmVarDecl *parameter = defined->getParamDecl(index);
      if (unit.onlyHeld.contains(parameter))
        return true;
      if (unit.seenAsBytes.contains(parameter))
        return false;
    }
    const clang::QualType given =
        call.getArg(index)->IgnoreParenImpCasts()->getType();
    return given->isPointerType() &&
           !holdsOwner(given->getPointeeType(), ast) &&
           !refersInto(holder, given->getPointeeType());
  }
  /// The argument `index` of `call`, which keeps it in an object of the type
  /// `holder`; or, for the address of a local struct of which only what it
  /// holds is kept, that struct.
  const clang::Expr &contentsOf(const clang::CallExpr &call, unsigned index,
                                clang::QualType holder) const {
    const clang::Expr &given = *call.getArg(index);
    const auto *address =
        llvm::dyn_cast<clang::UnaryOperator>(given.IgnoreParenImpCasts());
    if (address == nullptr || address->getOpcode() != clang::UO_AddrOf)
      return given;
    const clang::Expr &place = *address->getSubExpr()->IgnoreParens();
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(&place);
    const auto *local = named == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return local != nullptr && local->getType()->isRecordType() &&
                   (isLocalView(*local) || givenWhole(place) != nullptr) &&
                   givesHeld(call, index, holder)
               ? place
               : given;
  }
  /// Whether a pointer in the bytes of an object of `keeper` may point to a
  /// struct in one of `type`, by the types.
  bool refersInto(clang::QualType keeper, clang::QualType type) const {
    keeper = ast.getBaseElementType(keeper);
    if (keeper->isPointerType()) {
      const clang::QualType to = keeper->getPointeeType();
      return to->isVoidType() || to->isIncompleteType() || mayHold(type, to);
    }
    const clang::RecordDecl *record = keeper->getAsRecordDecl();
    if (record == nullptr)
      return false;
    record = record->getDefinition();
    return record == nullptr ||
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return refersInto(field->getType(), type);
           });
  }

  /// RFC 0069 §2: whether `value`, a borrow, may be kept in the struct that
  /// `keeper` points to: one of this function, which ends before what it was
  /// given does, or the one of a parameter by which `value`'s says it is kept.
  /// What could say so, and does not, is `lacking`.
  bool keptWithin(const clang::CallExpr &call, unsigned index,
                  const clang::Expr &keeper, KeptPairs &lacking) const {
    const bool isPlain = cxx || !keeper.getType()->isPointerType();
    const clang::Expr &value =
        isPlain ? *call.getArg(index)
                : contentsOf(call, index, keeper.getType()->getPointeeType());
    // (`read_name(&p->reader, &p->request);`: what a part of the struct holds
    // is kept in another.)
    if (const clang::VarDecl *of = isPlain ? nullptr : structAt(value);
        of != nullptr && of == structAt(keeper) &&
        givesHeld(call, index, keeper.getType()->getPointeeType()))
      return true;
    // (RFC 0072: `next(&p, text)`, of a local pointer.)
    if (const auto *address =
            llvm::dyn_cast<clang::UnaryOperator>(keeper.IgnoreParenImpCasts());
        address != nullptr && address->getOpcode() == clang::UO_AddrOf)
      if (const clang::VarDecl *local = containerOf(address->getSubExpr());
          local != nullptr &&
          (local->getType()->isPointerType() || isSlots(*local)))
        return true;
    // (`next(&lx->at, text)`: in a member that says so.)
    if (keeper.getType()->isPointerType() &&
        keeper.getType()->getPointeeType()->isPointerType()) {
      const auto *address =
          llvm::dyn_cast<clang::UnaryOperator>(keeper.IgnoreParenImpCasts());
      if (address == nullptr || address->getOpcode() != clang::UO_AddrOf) {
        llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
        const clang::ParmVarDecl *parameter = elementsOf(keeper, seen);
        // (`char *WEAVEC_BORROWED *WEAVEC_OWNED *out`)
        if (parameter == nullptr &&
            ownsBorrowed(keeper.getType()->getPointeeType(), ast))
          parameter =
              llvm::dyn_cast_or_null<clang::ParmVarDecl>(structAt(keeper));
        return parameter != nullptr && keptWithin(value, *parameter, lacking);
      }
      if (!isLentPlace(*address->getSubExpr()) &&
          !ownsBorrowed(address->getSubExpr()->getType(), ast))
        return false;
    }
    const clang::VarDecl *into = structAt(keeper);
    return into != nullptr &&
           (isOwnStruct(*into) || keptWithin(value, *into, lacking));
  }
  bool keptWithin(const clang::Expr &value, const clang::VarDecl &into,
                  KeptPairs &lacking) const {
    const auto *keeper = llvm::dyn_cast<clang::ParmVarDecl>(&into);
    if (keeper == nullptr)
      return false;
    llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
    if (heldWithin(&value, *keeper, seen))
      return true;
    seen.clear();
    if (!givenItself(value, seen) ||
        keeper->getType()->getPointeeType().isConstQualified())
      return false;
    bool all = true;
    for (const clang::NamedDecl *origin : originsOf(&value)) {
      const auto *given = llvm::dyn_cast<clang::ParmVarDecl>(origin);
      if (given == nullptr || given == keeper)
        return false;
      const std::optional<Keepers> says =
          keeperOf(function, given->getFunctionScopeIndex(), ast);
      if (says && says->says(keeper->getFunctionScopeIndex()))
        continue;
      all = false;
      if ((says && !says->known()) || keeper->getName().empty()) {
        lacking.clear();
        return false;
      }
      lacking.emplace_back(given, keeper);
    }
    return all;
  }

  /// The fix for each of `lacking`, at `at`: false if there is none.
  bool wantKeepers(const KeptPairs &lacking, clang::SourceLocation at) {
    for (const auto &[given, keeper] : lacking)
      want(at, {.kind = Want::Kind::Escapes,
                .declaration = given,
                .subjects = {keeper},
                .into = true});
    return !lacking.empty();
  }

  /// RFC 0070 §3: the local pointer to the block that `lvalue` is in, where it
  /// may hold what is borrowed: `lx->at`, `lx->part.at`, `*lx`; and RFC 0072
  /// §2: `lx->items[i]`, and `v[i]`, of a block of pointers.
  [[nodiscard]] const clang::VarDecl *blockOf(const clang::Expr &lvalue) const {
    const clang::Expr *e = lvalue.IgnoreParenImpCasts();
    if (cxx ||
        (!e->getType()->isPointerType() && !e->getType()->isRecordType()))
      return nullptr;
    const Root root = rootOf(*e);
    const clang::VarDecl *local = root.pointer == nullptr
                                      ? nullptr
                                      : localPointerOf(stepped(*root.pointer));
    const bool element = !llvm::isa<clang::MemberExpr>(e) &&
                         e->getType()->isPointerType() && root.blocks == 0 &&
                         directly(*e);
    return local != nullptr &&
                   (element ? !ownsElements(*local) : isLentPlace(*e))
               ? local
               : nullptr;
  }
  /// Whether `place` is `*v` or `v[i]`, for a pointer `v` that is no array.
  static bool directly(const clang::Expr &place) {
    if (const auto *subscript =
            llvm::dyn_cast<clang::ArraySubscriptExpr>(&place))
      return subscript->getBase()
          ->IgnoreParenImpCasts()
          ->getType()
          ->isPointerType();
    return llvm::isa<clang::UnaryOperator>(place);
  }
  bool ownsElements(const clang::VarDecl &local) const {
    return hasAnnotation(annotationsOf(local.getType()->getPointeeType(), ast),
                         OwnedAnnotation);
  }

  /// The locals that point into the blocks that `local` does: those it is given
  /// the value of, and what `realloc` was given.
  void sameBlock(const clang::VarDecl &local,
                 llvm::SmallPtrSetImpl<const clang::VarDecl *> &names) const {
    if (!names.insert(&local).second)
      return;
    const auto values = valuesOf.find(&local);
    if (values == valuesOf.end())
      return;
    for (const clang::Expr *value : values->second) {
      const clang::Expr *kept = reallocated(*value);
      if (const clang::VarDecl *other =
              localPointerOf(stepped(kept == nullptr ? *value : *kept)))
        sameBlock(*other, names);
    }
  }
  /// `v` for `realloc(v, n)`, which keeps what is in the block.
  static const clang::Expr *reallocated(const clang::Expr &value) {
    const auto *call =
        llvm::dyn_cast<clang::CallExpr>(value.IgnoreParenCasts());
    if (call == nullptr || call->getNumArgs() == 0 ||
        call->getDirectCallee() == nullptr)
      return nullptr;
    const auto match =
        libraryRowOf(*call->getDirectCallee(), call->getNumArgs());
    return match && match->entry != nullptr && !match->entry->params.empty() &&
                   match->entry->params[0].effect ==
                       core::LibraryParam::Effect::Realloc
               ? call->getArg(0)
               : nullptr;
  }

  /// Whether every block that `local` owns, or points into, was made by a call
  /// here.
  [[nodiscard]] bool isMade(const clang::VarDecl &local) const {
    llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
    return isMade(local, seen);
  }
  bool isMade(const clang::VarDecl &local,
              llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    if (!seen.insert(&local).second)
      return true;
    const auto values = valuesOf.find(&local);
    return values != valuesOf.end() &&
           llvm::all_of(values->second, [&](const clang::Expr *value) {
             const clang::Expr *e = value->IgnoreParenCasts();
             if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e))
               return madeOwner(*call, ast);
             if (const clang::VarDecl *other =
                     cxx ? nullptr : localPointerOf(stepped(*e)))
               return isMade(*other, seen);
             return e->isNullPointerConstant(
                        ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
                    clang::Expr::NPCK_NotNull;
           });
  }

  /// RFC 0070 §2: calls `then` for what the blocks that `value`, an owner, may
  /// own refer to, where the function's calls and stores show it.
  void eachLent(const clang::Expr &value,
                llvm::function_ref<void(const clang::Expr &)> then,
                llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    const clang::Expr *e = value.IgnoreParenCasts();
    if (const auto *either =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e)) {
      eachLent(*either->getTrueExpr(), then, seen);
      eachLent(*either->getFalseExpr(), then, seen);
      return;
    }
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e);
        op != nullptr && (op->getOpcode() == clang::BO_Assign ||
                          op->getOpcode() == clang::BO_Comma)) {
      eachLent(*op->getRHS(), then, seen);
      return;
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      if (!madeOwner(*call, ast))
        return;
      for (unsigned i = 0; i < call->getNumArgs(); ++i) {
        if (resultPointsInto(*call, i))
          then(*call->getArg(i));
        // (`lexer_with(lx, flags)`, which takes `lx` and returns it.)
        else if (call->getArg(i)->getType()->isPointerType())
          eachLent(*call->getArg(i), then, seen);
      }
      return;
    }
    // RFC 0072 §2: `l.items`, which a local struct owned.
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e);
        member != nullptr && !cxx) {
      const clang::VarDecl *holder = rootOf(*member).local;
      const clang::QualType type = member->getMemberDecl()->getType();
      if (holder == nullptr || !isLocalView(*holder) ||
          !type->isPointerType() ||
          (!lendsElements(type, ast) &&
           !holdsBorrowed(type->getPointeeType(), ast)) ||
          !seen.insert(holder).second)
        return;
      if (const auto values = valuesOf.find(holder); values != valuesOf.end())
        for (const clang::Expr *each : values->second)
          then(*each);
      if (const auto blocks = blocksOf.find(holder); blocks != blocksOf.end())
        for (const clang::Expr *each : blocks->second)
          eachLent(*each, then, seen);
      return;
    }
    const clang::VarDecl *local = localPointerOf(e);
    if (local == nullptr || !seen.insert(local).second)
      return;
    if (const auto values = valuesOf.find(local); values != valuesOf.end())
      for (const clang::Expr *each : values->second)
        eachLent(*each, then, seen);
    if (const auto stored = storedInBlock.find(local);
        stored != storedInBlock.end() && isMade(*local))
      for (const clang::Expr *each : stored->second)
        then(*each);
    if (const auto stored = storedByCalls.find(local);
        stored != storedByCalls.end())
      for (const clang::Expr *each : stored->second)
        then(*each);
    // (`p->lexer = lexer_new(text);`, in a block that is made here too.)
    if (const auto stored = ownersInBlock.find(local);
        stored != ownersInBlock.end() && isMade(*local))
      for (const clang::Expr *each : stored->second)
        eachLent(*each, then, seen);
  }

  /// Whether an object of `type`, or what it leads to, has a place that may own
  /// a block of `block`.
  bool mayOwn(clang::QualType type, clang::QualType block,
              llvm::SmallPtrSetImpl<const clang::RecordDecl *> &seen) const {
    if (type->isPointerType()) {
      const clang::QualType to = type->getPointeeType();
      if (hasAnnotation(annotationsOf(type, ast), OwnedAnnotation) &&
          (to->isVoidType() ||
           clang::ASTContext::hasSameUnqualifiedType(to, block)))
        return true;
      return !to.isConstQualified() && mayOwn(to, block, seen);
    }
    if (const auto *array = ast.getAsArrayType(type))
      return mayOwn(array->getElementType(), block, seen);
    const clang::RecordDecl *record = type->getAsRecordDecl();
    record = record == nullptr ? nullptr : record->getDefinition();
    return record != nullptr && seen.insert(record).second &&
           llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
             return mayOwn(field->getType(), block, seen);
           });
  }

  /// Whether what argument `place` of `call` points to has a place that may own
  /// the block that argument `i` gives.
  bool mayKeepBlock(const clang::CallExpr &call, unsigned place,
                    unsigned i) const {
    const clang::QualType type = call.getArg(place)->getType();
    const clang::QualType given = call.getArg(i)->getType();
    llvm::SmallPtrSet<const clang::RecordDecl *, 8> seen;
    return place != i && type->isPointerType() && given->isPointerType() &&
           !type->getPointeeType().isConstQualified() &&
           mayOwn(type->getPointeeType(), given->getPointeeType(), seen);
  }

  /// RFC 0070 §2: `call` takes the block of its argument `i`: to release it,
  /// or, if it says WEAVEC_ESCAPES or is given a place for it too, to keep it.
  void givesBorrow(const clang::CallExpr &call, unsigned i, bool escapes) {
    const clang::Expr &given = *call.getArg(i);
    if (rowOf(call).entry != nullptr || !given.getType()->isPointerType())
      return;
    for (unsigned j = 0; j < call.getNumArgs() && !escapes; ++j) {
      if (!mayKeepBlock(call, j, i))
        continue;
      // (A struct or a block of this function's goes when it says.)
      const clang::VarDecl *into = structAt(*call.getArg(j));
      const clang::VarDecl *block = localPointerOf(call.getArg(j));
      escapes = (into == nullptr || llvm::isa<clang::ParmVarDecl>(into)) &&
                (block == nullptr || !isMade(*block));
    }
    if (escapes)
      leavesWithBorrow(given, given.getExprLoc(), Leaves::Given);
  }

  /// How a block leaves the function that has it.
  enum class Leaves : std::uint8_t { Stored, Given, Returned };

  /// RFC 0070 §2: `value`, an owner, leaves the function at `at`: what its
  /// block refers to has to be there as long. (Callers know what
  /// WEAVEC_LIFETIMEBOUND says of a result.)
  /// (`keeper`: the struct that it is stored in, if that is known.)
  void leavesWithBorrow(const clang::Expr &value, clang::SourceLocation at,
                        Leaves how, const clang::VarDecl *keeper = nullptr) {
    const bool returned = how == Leaves::Returned;
    std::string where = "stored where it outlives the call";
    if (returned)
      where = "returned";
    else if (how == Leaves::Given)
      where = "given to what may keep it longer";
    bool done = false;
    llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
    eachLent(
        value,
        [&](const clang::Expr &lent) {
          if (done)
            return;
          const std::string name = "'" + text(&value) + "'";
          if (const auto own = ownStorage(lent, /*all=*/true)) {
            done = true;
            report(at, rule::Escape,
                   "what " + name + " owns refers to " + *own +
                       ", and cannot be " + where,
                   "keep it in a local pointer and release it here, or give "
                   "it something that lives as long");
            return;
          }
          KeptPairs lacking;
          if (keeper != nullptr && keptWithin(lent, *keeper, lacking))
            return;
          for (const clang::NamedDecl *origin : originsOf(&lent)) {
            const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(origin);
            if (!returned)
              blame({origin});
            if (parameter != nullptr && returned &&
                parameter->hasAttr<clang::LifetimeBoundAttr>())
              continue;
            done = true;
            if (parameter != nullptr && !wantKeepers(lacking, at))
              want(at, {.kind = returned ? Want::Kind::Lifetime
                                         : Want::Kind::Escapes,
                        .declaration = parameter,
                        .expression = nullptr,
                        .keeper = nullptr,
                        .subjects = {}});
            std::string what = "what ";
            what += name;
            what += " owns refers to '";
            what += origin->getName();
            what += "', which is borrowed for this call, and cannot be ";
            what += where;
            report(at, rule::Escape, what,
                   returned ? "mark the parameter WEAVEC_LIFETIMEBOUND (after "
                              "its name), so that callers keep what they give "
                              "for as long as the result"
                            : "mark the parameter WEAVEC_ESCAPES (after its "
                              "'*'), or keep it in a local pointer and release "
                              "it here");
            return;
          }
        },
        seen);
  }

  /// The struct with the WEAVEC_BORROWED member `into`, as `structAt` finds it,
  /// or with the struct `into` that has some, or that one itself (`*d`).
  const clang::VarDecl *keeperIn(const clang::Expr *into) const {
    if (into == nullptr)
      return nullptr;
    const clang::Expr *place = into->IgnoreParenImpCasts();
    if (const clang::ParmVarDecl *parameter = elementOf(*into))
      return parameter;
    // RFC 0072 §2: `q->items[i] = p`.
    if (const Root root = rootOf(*place);
        root.pointer != nullptr &&
        (root.blocks != 0 || !llvm::isa<clang::MemberExpr>(place)) &&
        (place->getType()->isPointerType() || root.blocks != 0))
      return isLentPlace(*place) ? structAt(*root.pointer) : nullptr;
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(place);
    if (place->getType()->isRecordType()) {
      if (!holdsBorrowed(place->getType(), ast))
        return nullptr;
      // (Amendment 5 of RFC 0069: `out->headers[n] = line;`.)
      if (!cxx)
        member = llvm::dyn_cast<clang::MemberExpr>(withoutIndex(place));
      if (member != nullptr)
        return structOfMember(*member);
      const auto *op = llvm::dyn_cast<clang::UnaryOperator>(place);
      return op != nullptr && op->getOpcode() == clang::UO_Deref
                 ? structAt(*op->getSubExpr())
                 : nullptr;
    }
    return member == nullptr ||
                   !hasAnnotation(
                       annotationsOf(member->getMemberDecl()->getType(), ast),
                       BorrowedAnnotation)
               ? nullptr
               : structOfMember(*member);
  }

  /// RFC 0072 §2: the parameter whose elements, which say that they are
  /// borrowed, `place` is one of: `*p`, `p[i]`, and by a local that steps along
  /// them. Null if it may be anything else.
  const clang::ParmVarDecl *elementOf(const clang::Expr &place) const {
    const clang::Expr *e = place.IgnoreParenImpCasts();
    const clang::Expr *pointer = nullptr;
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
      pointer = subscript->getBase();
    else if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
             op != nullptr && op->getOpcode() == clang::UO_Deref)
      pointer = op->getSubExpr();
    if (cxx || pointer == nullptr || !e->getType()->isPointerType())
      return nullptr;
    llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
    return elementsOf(*pointer, seen);
  }
  const clang::ParmVarDecl *
  elementsOf(const clang::Expr &pointer,
             llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    const clang::Expr *e = pointer.IgnoreParenImpCasts();
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
        op != nullptr && op->isIncrementDecrementOp())
      return elementsOf(*op->getSubExpr(), seen);
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e);
        op != nullptr && op->isAdditiveOp())
      return elementsOf(op->getLHS()->getType()->isPointerType()
                            ? *op->getLHS()
                            : *op->getRHS(),
                        seen);
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr || !variable->getType()->isPointerType())
      return nullptr;
    if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(variable))
      return lendsElements(parameter->getType(), ast) &&
                     !reassigned.contains(parameter)
                 ? parameter
                 : nullptr;
    const auto values = valuesOf.find(variable);
    if (values == valuesOf.end() || values->second.size() != 1 ||
        !seen.insert(variable).second)
      return nullptr;
    return elementsOf(*values->second.front(), seen);
  }

  /// The struct that `value` is a member of, or `value`: `b` of `b.part.at`.
  static const clang::Expr *wholeOf(const clang::Expr &value) {
    const clang::Expr *e = &value;
    while (const auto *member =
               llvm::dyn_cast<clang::MemberExpr>(e->IgnoreParenImpCasts())) {
      if (member->isArrow())
        break;
      e = member->getBase();
    }
    return e;
  }

  /// A value of a local struct that comes from the function's parameters, or
  /// that lasts: null, a number, a string, a global.
  bool holdsNoLocal(const clang::Expr &value) const {
    const clang::Expr *e = value.IgnoreParenCasts();
    if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(e))
      e = literal->getInitializer();
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e))
      return llvm::all_of(list->inits(), [&](const clang::Expr *each) {
        return each == nullptr || holdsNoLocal(*each);
      });
    if ((!value.getType()->isPointerType() &&
         !value.getType()->isRecordType()) ||
        llvm::isa<clang::StringLiteral, clang::ImplicitValueInitExpr>(e) ||
        value.isNullPointerConstant(ast,
                                    clang::Expr::NPC_ValueDependentIsNotNull))
      return true;
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf)
      e = wholeOf(*address->getSubExpr())->IgnoreParenImpCasts();
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e))
      if (const auto *variable =
              llvm::dyn_cast<clang::VarDecl>(named->getDecl());
          variable == nullptr || variable->hasGlobalStorage())
        return true;
    return !originsOf(&value).empty();
  }

  /// Amendment 6: `p->now = next(&p->lexer);`: whether what `call` returns of
  /// its argument `index` is only what the struct there holds, which is
  /// `*parameter`, or is in it: no pointer in the result may point to a part of
  /// it, by the types.
  bool readsHeld(const clang::CallExpr &call, unsigned index,
                 const clang::ParmVarDecl &parameter) const {
    const clang::Expr &given = *call.getArg(index)->IgnoreParenImpCasts();
    return !cxx && given.getType()->isPointerType() &&
           given.getType()->getPointeeType()->isRecordType() &&
           givesHeld(call, index, call.getType()) &&
           structAt(given) == &parameter;
  }
  /// The same of a local struct, `place`, that is gone when the function
  /// returns: what it was given is known, and none of it is a local's.
  bool leavesHeld(const clang::Expr &place) const {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(place.IgnoreParenImpCasts());
    const auto *local = named == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (local == nullptr || filledUnseen.contains(local))
      return false;
    const auto found = valuesOf.find(local);
    return found != valuesOf.end() &&
           llvm::all_of(found->second, [&](const clang::Expr *each) {
             return holdsNoLocal(*each);
           });
  }

  /// Whether all that `value` borrows is what a WEAVEC_BORROWED field of
  /// `*parameter` held: not `parameter`, nor a pointer into its struct.
  bool heldWithin(const clang::Expr *value, const clang::ParmVarDecl &parameter,
                  llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    if (originsOf(value).empty())
      return true;
    const clang::Expr *e = value->IgnoreParens();
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(e))
      return cast->getCastKind() != clang::CK_ArrayToPointerDecay &&
             heldWithin(cast->getSubExpr(), parameter, seen);
    if (elementOf(*e) == &parameter)
      return true;
    // (`struct bytes b = *r; b.p += n; *r = b;`, and `*r = skip(*r, n)`: a
    // struct as a whole is what it holds.)
    if (e->getType()->isRecordType() && !cxx) {
      if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
          op != nullptr && op->getOpcode() == clang::UO_Deref)
        return structAt(*op->getSubExpr()) == &parameter;
      // (`s->items[i] = s->items[--s->count];`, of an array in the struct.)
      if (const auto *member =
              llvm::dyn_cast<clang::MemberExpr>(withoutIndex(e));
          member != nullptr && llvm::isa<clang::ArraySubscriptExpr>(e))
        return structOfMember(*member) == &parameter;
      if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(e))
        return heldWithin(literal->getInitializer(), parameter, seen);
      if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e))
        return llvm::all_of(list->inits(), [&](const clang::Expr *each) {
          return each == nullptr || heldWithin(each, parameter, seen);
        });
    }
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(
            wholeOf(*e)->IgnoreParenImpCasts());
        named != nullptr && !cxx)
      if (const auto *local = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
          local != nullptr && !llvm::isa<clang::ParmVarDecl>(local) &&
          local->getType()->isRecordType() && isLocalView(*local) &&
          !filledUnseen.contains(local)) {
        if (!seen.insert(local).second)
          return true;
        const auto found = valuesOf.find(local);
        return found != valuesOf.end() &&
               llvm::all_of(found->second, [&](const clang::Expr *each) {
                 return holdsNoLocal(*each) &&
                        heldWithin(each, parameter, seen);
               });
      }
    if (const Root root = rootOf(*e);
        root.pointer != nullptr && !cxx && isLentPlace(*e) &&
        (root.blocks != 0 || !llvm::isa<clang::MemberExpr>(e)) &&
        !e->getType()->isRecordType())
      return structAt(*root.pointer) == &parameter;
    // (Of a struct in it, what the struct's own WEAVEC_BORROWED fields hold.)
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      return (e->getType()->isRecordType() ||
              hasAnnotation(
                  annotationsOf(member->getMemberDecl()->getType(), ast),
                  BorrowedAnnotation)) &&
             fieldOfParameter(member) == &parameter;
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      const auto *local = llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
      if (local == nullptr || llvm::isa<clang::ParmVarDecl>(local) ||
          !isLocalPointer(*local))
        return false;
      if (!seen.insert(local).second)
        return true;
      const auto found = valuesOf.find(local);
      return found != valuesOf.end() &&
             llvm::all_of(found->second, [&](const clang::Expr *each) {
               return heldWithin(each, parameter, seen);
             });
    }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e))
      return op->isIncrementDecrementOp() &&
             heldWithin(op->getSubExpr(), parameter, seen);
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (op->getOpcode() == clang::BO_Assign ||
          op->getOpcode() == clang::BO_Comma)
        return heldWithin(op->getRHS(), parameter, seen);
      return (op->isAdditiveOp() || op->isCompoundAssignmentOp()) &&
             heldWithin(op->getLHS(), parameter, seen) &&
             heldWithin(op->getRHS(), parameter, seen);
    }
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e))
      return heldWithin(conditional->getTrueExpr(), parameter, seen) &&
             heldWithin(conditional->getFalseExpr(), parameter, seen);
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      for (unsigned i = 0; i < call->getNumArgs(); ++i)
        if (resultPointsInto(*call, i) &&
            (call->getArg(i)->isNullPointerConstant(
                 ast, clang::Expr::NPC_ValueDependentIsNotNull) ||
             (!heldWithin(call->getArg(i), parameter, seen) &&
              !readsHeld(*call, i, parameter))))
          return false;
      return true;
    }
    return false;
  }

  static void eachPart(const clang::Stmt *statement,
                       llvm::function_ref<void(const clang::Stmt *)> visit) {
    if (statement == nullptr)
      return;
    visit(statement);
    for (const clang::Stmt *child : statement->children())
      eachPart(child, visit);
  }

  /// RFC 0043 amendment 70: a parameter that the function takes out of the
  /// place that owns it (`l->head = n->next;`), and gives to another owner:
  /// from there on it is this function's, as ownership checks.
  bool takenOut(const clang::ParmVarDecl &parameter) const {
    if (cxx || !parameter.getType()->isPointerType() || !function.hasBody())
      return false;
    const TakenOut found = takenOutOf(parameter, function);
    return found.taken && found.given;
  }
  /// RFC 0064 §2: a parameter of which `in` counts a share, itself or by a
  /// function that does.
  bool shared(const clang::ParmVarDecl &parameter,
              const clang::FunctionDecl &in) const {
    if (cxx || !parameter.getType()->isPointerType() ||
        refcountOf(parameter.getType()->getPointeeType()) == nullptr)
      return false;
    const auto [known, added] = sharedParameters.try_emplace(&parameter, false);
    if (!added)
      return known->second;
    bool found = false;
    const auto names = [&](const clang::Expr *value) {
      const auto *named =
          llvm::dyn_cast<clang::DeclRefExpr>(value->IgnoreParenCasts());
      return named != nullptr && named->getDecl() == &parameter;
    };
    // (`h->obj = o; h->obj->refs++;` too.)
    std::set<std::string> counted;
    eachPart(in.getBody(), [&](const clang::Stmt *each) {
      if (const std::optional<CountStep> step = countStep(*each, ast);
          step && step->by > 0)
        counted.insert(spelledPlace(step->object).value_or(std::string()));
    });
    eachPart(in.getBody(), [&](const clang::Stmt *each) {
      if (const std::optional<CountStep> step = countStep(*each, ast);
          step && step->by > 0 && names(step->object))
        found = true;
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
          names(assign->getRHS()))
        if (const auto into = spelledPlace(assign->getLHS()))
          found = found || counted.contains(*into);
      const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
      const clang::FunctionDecl *callee =
          call == nullptr ? nullptr : call->getDirectCallee();
      if (callee == nullptr)
        return;
      for (unsigned i = 0;
           i < call->getNumArgs() && i < callee->getNumParams() && !found; ++i)
        if (names(call->getArg(i))) {
          const clang::FunctionDecl *definition = callee->getDefinition();
          found = hasAnnotation(
                      annotationsOf(callee->getParamDecl(i)->getType(), ast),
                      SharesAnnotation) ||
                  (definition != nullptr && definition->hasBody() &&
                   !definition->isExternallyVisible() &&
                   shared(*definition->getParamDecl(i), *definition));
        }
    });
    sharedParameters[&parameter] = found;
    return found;
  }

  struct TakenOut {
    bool taken = false;
    bool given = false;
  };
  TakenOut takenOutOf(const clang::ParmVarDecl &parameter,
                      const clang::FunctionDecl &in) const {
    if (const auto [known, added] = takenOuts.try_emplace(&parameter); !added)
      return known->second;
    const auto owner = [&](clang::QualType type) {
      return hasAnnotation(annotationsOf(type, ast), OwnedAnnotation);
    };
    const auto names = [&](const clang::Expr *value) {
      const auto *named =
          llvm::dyn_cast<clang::DeclRefExpr>(value->IgnoreParenCasts());
      return named != nullptr && named->getDecl() == &parameter;
    };
    bool taken = false;
    bool given = false;
    const Replacements replaced(in.getBody(), ast);
    eachPart(in.getBody(), [&](const clang::Stmt *each) {
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          assign != nullptr && assign->getOpcode() == clang::BO_Assign &&
          owner(assign->getLHS()->getType())) {
        const clang::MemberExpr *link = unlinkedBy(*assign, replaced, ast);
        if (link != nullptr && names(link->getBase())) {
          taken = true;
          eachPart(assign->getLHS(), [&](const clang::Stmt *part) {
            if (const auto *expression = llvm::dyn_cast<clang::Expr>(part))
              given = given || names(expression);
          });
        }
        given = given || names(assign->getRHS());
      }
      // (`detach(l, n); attach(l, n);`: ownership knows what each does.)
      if (const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
          call != nullptr && call->getDirectCallee() != nullptr) {
        const clang::FunctionDecl *callee = call->getDirectCallee();
        const clang::FunctionDecl *body = callee->getDefinition();
        for (unsigned i = 0;
             i < std::min(call->getNumArgs(), callee->getNumParams()); ++i) {
          if (!names(call->getArg(i)))
            continue;
          given = given || owner(callee->getParamDecl(i)->getType());
          taken = taken || (body != nullptr && !body->isExternallyVisible() &&
                            takenOutOf(*body->getParamDecl(i), *body).taken);
        }
      }
      if (const auto *ret = llvm::dyn_cast<clang::ReturnStmt>(each);
          ret != nullptr && ret->getRetValue() != nullptr)
        given =
            given || (owner(in.getReturnType()) && names(ret->getRetValue()));
    });
    return takenOuts[&parameter] = {.taken = taken, .given = given};
  }
  mutable llvm::DenseMap<const clang::ParmVarDecl *, TakenOut> takenOuts;
  mutable DeclMap<const clang::ParmVarDecl *, bool> sharedParameters;

  /// Whether an object of type `inner` is an object of type `outer`, or a part
  /// of one.
  static bool isPartOf(clang::QualType inner, clang::QualType outer,
                       unsigned depth = 0) {
    outer = outer.getCanonicalType().getUnqualifiedType();
    if (depth > 8 || inner.getCanonicalType().getUnqualifiedType() == outer)
      return true;
    if (const auto *array =
            llvm::dyn_cast<clang::ArrayType>(outer.getTypePtr()))
      return isPartOf(inner, array->getElementType(), depth + 1);
    const clang::RecordDecl *record = outer->getAsRecordDecl();
    return record != nullptr &&
           (record->getDefinition() == nullptr ||
            llvm::any_of(record->getDefinition()->fields(),
                         [&](const clang::FieldDecl *field) {
                           return isPartOf(inner, field->getType(), depth + 1);
                         }));
  }

  /// RFC 0042 amendment 40: whether a pointer to a `to` may point into the
  /// bytes of an object of type `outer`, by the types.
  bool mayHold(clang::QualType outer, clang::QualType to) const {
    if (to->isRecordType())
      return isPartOf(to, outer);
    outer = ast.getBaseElementType(outer);
    if (const clang::RecordDecl *record = outer->getAsRecordDecl()) {
      record = record->getDefinition();
      return record == nullptr ||
             llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
               return mayHold(field->getType(), to);
             });
    }
    if (to->isPointerType() || outer->isPointerType())
      return to->isPointerType() && outer->isPointerType() &&
             (outer->isVoidPointerType() || to->isVoidPointerType() ||
              clang::ASTContext::hasSameUnqualifiedType(outer->getPointeeType(),
                                                        to->getPointeeType()));
    return outer->isIncompleteType() || to->isIncompleteType() ||
           ast.getTypeSize(outer) == ast.getTypeSize(to);
  }

  /// Whether what a WEAVEC_BORROWED member in an object of `type` points to may
  /// be, hold or lead to an object of `to`, by the types.
  bool lendsOne(clang::QualType type, clang::QualType to, bool borrowed,
                llvm::SmallDenseSet<std::pair<const clang::Type *, unsigned>, 8>
                    &seen) const {
    type = ast.getBaseElementType(type);
    if (type->isPointerType()) {
      const clang::QualType pointee = type->getPointeeType();
      if (const auto stated = annotationsOf(type, ast);
          !borrowed && !hasAnnotation(stated, BorrowedAnnotation)) {
        // (RFC 0072 §2: what a block that it owns holds, and its elements.)
        if (cxx || (!hasAnnotation(stated, OwnedAnnotation) &&
                    !lendsElements(type, ast)))
          return false;
        return lendsOne(pointee, to, /*borrowed=*/false, seen);
      }
      return pointee->isVoidType() || pointee->isIncompleteType() ||
             mayHold(pointee, to) || lendsOne(pointee, to, true, seen);
    }
    const clang::RecordDecl *record = type->getAsRecordDecl();
    record = record == nullptr ? nullptr : record->getDefinition();
    if (record == nullptr ||
        !seen.insert({type.getCanonicalType().getTypePtr(), borrowed ? 1U : 0U})
             .second)
      return false;
    return llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
      return lendsOne(field->getType(), to, borrowed, seen);
    });
  }

  /// RFC 0042 amendment 33: whether a pointer of type `type` that comes from
  /// what the parameter `origin` points to points outside of that object, by
  /// the types: into what it owns or refers to, which is on no stack. A pointer
  /// to characters may view the bytes of any object, unless it is a string
  /// (`isText`).
  bool elsewhere(const clang::NamedDecl &origin, clang::QualType type,
                 bool isText = false) const {
    const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(&origin);
    if (parameter == nullptr || !type->isPointerType() ||
        !parameter->getType()->isPointerType())
      return false;
    const clang::QualType to = type->getPointeeType();
    const clang::QualType from = parameter->getType()->getPointeeType();
    llvm::SmallDenseSet<std::pair<const clang::Type *, unsigned>, 8> seen;
    if (!from->isRecordType() || from->isIncompleteType() ||
        to->isIncompleteType() || to->isFunctionType() ||
        (!to->isRecordType() &&
         (cxx || (to->isAnyCharacterType() && !isText) ||
          (!to->isPointerType() && !to->isArithmeticType()))))
      return false;
    return !lendsOne(from, to, /*borrowed=*/false, seen) &&
           !mayHold(from, to) && (!to->isRecordType() || !isPartOf(from, to));
  }

  /// Whether every value of `pointer` is a string by its declaration.
  bool onlyStrings(const clang::Expr &pointer,
                   llvm::SmallPtrSetImpl<const clang::VarDecl *> &seen) const {
    const clang::Expr *e = pointer.IgnoreParenImpCasts();
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e))
      return call->getDirectCallee() != nullptr &&
             isStringType(call->getDirectCallee()->getReturnType(), ast);
    const clang::VarDecl *local = localPointerOf(e);
    if (local == nullptr || !seen.insert(local).second)
      return local != nullptr;
    const auto values = valuesOf.find(local);
    return values != valuesOf.end() &&
           llvm::all_of(values->second, [&](const clang::Expr *each) {
             return onlyStrings(*each, seen);
           });
  }

  /// `keeper`: the plain field of a local struct it is stored in; `into`:
  /// where it is stored, if that is known.
  void storesBorrowed(const clang::Expr *value, clang::SourceLocation at,
                      const clang::FieldDecl *keeper = nullptr,
                      const clang::Expr *into = nullptr) {
    Origins origins = originsNow(value);
    llvm::SmallPtrSet<const clang::VarDecl *, 4> read;
    const bool isText = !cxx && !origins.empty() && onlyStrings(*value, read);
    origins.remove_if([&](const clang::NamedDecl *origin) {
      return elsewhere(*origin, value->getType(), isText);
    });
    // (An owner: ownership's rules say what it may be given, `owner-source`;
    // RFC 0043 amendments 105 and 128. What its block refers to: RFC 0070.)
    if ((keeper != nullptr &&
         hasAnnotation(annotationsOf(keeper->getType(), ast),
                       OwnedAnnotation)) ||
        (into != nullptr &&
         hasAnnotation(annotationsOf(into->getType(), ast), OwnedAnnotation))) {
      // (A block that this function made: where that goes is looked at.)
      const auto *member =
          into == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::MemberExpr>(into->IgnoreParens());
      const clang::VarDecl *block = member == nullptr || !member->isArrow()
                                        ? nullptr
                                        : localPointerOf(member->getBase());
      const clang::Expr *base = into;
      while (const auto *part =
                 llvm::dyn_cast_or_null<clang::MemberExpr>(base)) {
        if (part->isArrow())
          break;
        base = part->getBase()->IgnoreParens();
      }
      const auto *named = llvm::dyn_cast_or_null<clang::DeclRefExpr>(base);
      const auto *own = named == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      if (!cxx && (block == nullptr || !isMade(*block)) &&
          (own == nullptr || !isOwnStruct(*own)))
        leavesWithBorrow(*value, at, Leaves::Stored,
                         into == nullptr || rootOf(*into).pointer == nullptr
                             ? nullptr
                             : structAt(*rootOf(*into).pointer));
      return;
    }
    if (origins.empty() || (!cxx && leavesUnseen(*value, "stored where it "
                                                         "outlives the call")))
      return;
    // RFC 0070 §3: `lx->at = text;`, in a block that this function made.
    if (const clang::VarDecl *block =
            into == nullptr || cxx ? nullptr : blockOf(*into);
        block != nullptr && isMade(*block))
      return;
    llvm::SmallPtrSet<const clang::VarDecl *, 4> seen;
    if (const clang::ParmVarDecl *parameter =
            into == nullptr || (!value->getType()->isPointerType() &&
                                !value->getType()->isRecordType())
                ? nullptr
                : fieldOfParameter(into);
        parameter != nullptr && heldWithin(value, *parameter, seen)) {
      const auto *member =
          llvm::cast<clang::MemberExpr>(into->IgnoreParenImpCasts());
      if (value->getType()->isRecordType() ||
          hasAnnotation(annotationsOf(member->getMemberDecl()->getType(), ast),
                        BorrowedAnnotation))
        return;
      keeper = llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    }
    // (`s->in = s->in;`, beside a count that shrinks.)
    if (into != nullptr && sameBase(value, into))
      return;
    // RFC 0072 §2: `*p = …`, of what `*p` was.
    if (const clang::ParmVarDecl *parameter =
            into == nullptr ? nullptr : elementOf(*into);
        parameter != nullptr && heldWithin(value, *parameter, seen))
      return;
    // RFC 0069 §2: `lx->at = text;`, with `text` WEAVEC_KEPT_BY(lx).
    KeptPairs lacking;
    if (const clang::VarDecl *of = keeperIn(into);
        of != nullptr &&
        (value->getType()->isPointerType() ||
         value->getType()->isRecordType()) &&
        keptWithin(*value, *of, lacking))
      return;
    blame(origins);
    const bool field = llvm::isa<clang::FieldDecl>(firstOf(origins));
    // (Of a pointer that is not to a struct, `{.at = text}`, nothing is said
    // of the struct's contents.)
    const auto *given = llvm::dyn_cast<clang::ParmVarDecl>(&firstOf(origins));
    const bool whole =
        !cxx && value->getType()->isRecordType() &&
        (given == nullptr || !given->getType()->isPointerType() ||
         given->getType()->getPointeeType()->isRecordType());
    // (`*word = text + n;`: §2 of RFC 0072.)
    const bool element =
        !field && !whole && wantsElement(into, firstOf(origins), at);
    const clang::FunctionDecl *gives = whole ? nullptr : boundCallee(*value);
    const std::string unbound =
        gives == nullptr
            ? std::string()
            : "if '" + gives->getNameAsString() +
                  "' returns a pointer into a block that its argument owns, "
                  "take WEAVEC_LIFETIMEBOUND out of its declaration instead: "
                  "what is stored is then a reference, which keeps the block";
    if (!element && !field && !wantKeepers(lacking, at) && !whole)
      want(at, {.kind = Want::Kind::Escapes,
                .declaration = &firstOf(origins),
                .expression = nullptr,
                .keeper = keeper,
                .subjects = {},
                .description = unbound});
    std::string note =
        "mark the parameter WEAVEC_ESCAPES (after its '*'; callers then cannot "
        "pass a stack address), store a copy of what it points to, or, to "
        "carry it in a local struct, make the field WEAVEC_BORROWED";
    if (gives != nullptr)
      note += "; " + unbound;
    if (whole)
      note = keptWhole();
    else if (field)
      note = "keep an offset beside the borrowed field and advance the offset, "
             "not the pointer, through a pointer to the struct";
    report(at, rule::Escape,
           borrowed(firstOf(origins)) +
               " and cannot be stored where it outlives the call",
           note);
  }

  /// The function that `value`, or the local that it names, is a result of, if
  /// that is bound to a parameter only by its declaration.
  [[nodiscard]] const clang::FunctionDecl *
  boundCallee(const clang::Expr &value) const {
    const clang::Expr *e = value.IgnoreParenImpCasts();
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e))
      if (const auto *local = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
          local != nullptr && !llvm::isa<clang::ParmVarDecl>(local) &&
          local->getInit() != nullptr)
        e = local->getInit()->IgnoreParenImpCasts();
    const auto *call = llvm::dyn_cast<clang::CallExpr>(e);
    const clang::FunctionDecl *callee =
        cxx || call == nullptr ? nullptr : call->getDirectCallee();
    if (callee == nullptr || callee->hasBody() || rowOf(*call).entry != nullptr)
      return nullptr;
    return llvm::any_of(callee->parameters(),
                        [](const clang::ParmVarDecl *parameter) {
                          return parameter->hasAttr<clang::LifetimeBoundAttr>();
                        })
               ? callee
               : nullptr;
  }

  /// RFC 0072 §4: `*word = text;`, for a parameter `const char **word` of which
  /// the function keeps nothing: the caller's pointers borrow from `text`.
  bool wantsElement(const clang::Expr *into, const clang::NamedDecl &stored,
                    clang::SourceLocation at) {
    if (into == nullptr || cxx || !llvm::isa<clang::ParmVarDecl>(stored) ||
        !directly(*into->IgnoreParenImpCasts()))
      return false;
    const Root root = rootOf(*into);
    const auto *named =
        root.pointer == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::DeclRefExpr>(stepped(*root.pointer));
    const auto *parameter =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
    if (parameter == nullptr || parameter == &stored ||
        !unit.lends.contains(lentKey(*parameter)))
      return false;
    want(at, {.kind = Want::Kind::Lent,
              .declaration = parameter,
              .subjects = {&stored},
              .depth = 1,
              .level = "certain",
              .description = ", and '" + stored.getName().str() +
                             "' WEAVEC_KEPT_BY(" + parameter->getName().str() +
                             ")"});
    return true;
  }

  /// RFC 0054 §2.1 (c): the parts of each container_of the function
  /// converts: its subtraction and its view of the member as bytes.
  void collectContainers(const clang::Stmt *statement) {
    if (statement == nullptr)
      return;
    if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(statement))
      if (const auto conversion = checkedConversion(*cast, ast);
          conversion && conversion->arithmetic != nullptr) {
        containerArithmetic.insert(
            conversion->arithmetic->getOperatorLoc().getRawEncoding());
        for (const clang::Expr *at = conversion->arithmetic->getLHS();;) {
          const auto *inner = llvm::dyn_cast<clang::CastExpr>(at);
          if (inner == nullptr) {
            if (const auto *paren = llvm::dyn_cast<clang::ParenExpr>(at)) {
              at = paren->getSubExpr();
              continue;
            }
            break;
          }
          containerCasts.insert(inner);
          at = inner->getSubExpr();
        }
      }
    for (const clang::Stmt *child : statement->children())
      collectContainers(child);
  }
  llvm::DenseSet<clang::SourceLocation::UIntTy> containerArithmetic;
  llvm::DenseSet<const clang::CastExpr *> containerCasts;

  /// The last member of `type` where it is an array that may run on past the
  /// struct: of no size, or of at most one element.
  [[nodiscard]] const clang::FieldDecl *trailing(clang::QualType type) const {
    const clang::RecordDecl *record = type->getAsRecordDecl();
    record = record == nullptr ? nullptr : record->getDefinition();
    if (record == nullptr || record->isUnion())
      return nullptr;
    const clang::FieldDecl *last = nullptr;
    for (const clang::FieldDecl *field : record->fields())
      last = field;
    if (last == nullptr)
      return nullptr;
    if (last->getType()->isIncompleteArrayType())
      return last;
    if (const auto *array = ast.getAsConstantArrayType(last->getType()))
      return array->getSize().ule(1) ? last : nullptr;
    return trailing(last->getType());
  }

  /// RFC 0056 amendment 56: `pointer`, which is indexed or stepped, points to
  /// a struct that holds a pointer and whose last member may run on past it.
  /// Where the next struct would be are that member's elements: read as a
  /// struct, they would be a pointer that the program did not make.
  bool runsOn(clang::SourceLocation at, const clang::Expr *pointer) {
    const clang::QualType type = pointer->getType()->getPointeeType();
    const clang::FieldDecl *last = trailing(type);
    if (last == nullptr || !holdsPointers(type) ||
        ast.getSourceManager().isInSystemMacro(at) ||
        ast.getSourceManager().isInSystemHeader(last->getLocation()))
      return false;
    const std::string name = last->getName().str();
    const std::string record = shownType(type, ast);
    const bool one =
        last->getType()->isConstantArrayType() &&
        !ast.getAsConstantArrayType(last->getType())->getSize().isZero();
    report(at, rule::IndexSingle,
           "'" + text(pointer) + "' is indexed or offset, and what follows '" +
               record + "' may be more of its last member '" + name +
               "', whose bytes would be read as pointers",
           one ? "if '" + name +
                     "' has one element, declare it without the "
                     "array; if it runs on, keep the structs apart: an array "
                     "of pointers to them"
               : "keep the structs apart: an array of pointers to them, each "
                 "in its own block");
    return true;
  }

  void single(clang::SourceLocation at, const clang::Expr *pointer) {
    // A system header's macro is not the program's to annotate: its access
    // keeps its guard, or has the bound the table states (`ptr:table`,
    // glibc's ctype through __ctype_b_loc).
    if (ast.getSourceManager().isInSystemMacro(at))
      return;
    // RFC 0054 §2.1 (c): container_of's subtraction is checked where its
    // result is converted.
    if (containerArithmetic.contains(at.getRawEncoding()))
      return;
    want(at, {.kind = Want::Kind::Bound,
              .declaration = nullptr,
              .expression = pointer,
              .keeper = nullptr,
              .subjects = {}});
    if (found(at, pointer, rule::IndexSingle, "is indexed or offset"))
      return;
    // RFC 0056 §10: what no record can answer.
    if (unit.foundBounds) {
      report(at, rule::IndexSingle,
             "'" + text(pointer) +
                 "' points to no element type and cannot be indexed or "
                 "offset",
             "convert it to a pointer to its elements' type first ('char *' "
             "for bytes); its bound is then found from the object it points "
             "into");
      return;
    }
    report(at, rule::IndexSingle,
           "'" + text(pointer) +
               "' points to one object and cannot be indexed or offset",
           cxx ? "give its declaration a bound: 'const T "
                 "*WEAVEC_COUNTED_BY(n) p' (or WEAVEC_ENDED_BY, "
                 "WEAVEC_NULL_TERMINATED), take a 'std::span', or index an "
                 "array or a container"
               : "give its declaration a bound: 'T *WEAVEC_COUNTED_BY(n) p' "
                 "(or WEAVEC_SIZED_BY, WEAVEC_ENDED_BY, "
                 "WEAVEC_NULL_TERMINATED), or index an array or an "
                 "allocation");
  }

  /// RFC 0056 §1: under `-fweavec-safe-bounds=found`, `pointer`, which has
  /// no declared and no known bound, is no error where `rule` reports one
  /// when it points to an object type: its bound is found when the function
  /// runs, and the unit lists it (§8) with what the want said before this
  /// call proposes. Whether that is so.
  bool found(clang::SourceLocation at, const clang::Expr *pointer,
             llvm::StringRef rule, const std::string &need,
             bool bytes = false) {
    if (!unit.foundBounds)
      return false;
    const clang::QualType type =
        pointer->IgnoreParenImpCasts()->getType().getCanonicalType();
    const clang::QualType pointee =
        type->isPointerType() ? type->getPointeeType() : clang::QualType();
    if (pointee.isNull() || (pointee->isVoidType() && !bytes) ||
        (pointee->isIncompleteType() && !pointee->isVoidType()) ||
        pointee->isFunctionType())
      return false;
    report(at, (rule::Found + rule).str(),
           "the bound of '" + text(pointer) + "', which " + need +
               ", is found when '" + function.getNameAsString() + "' runs",
           "");
    return true;
  }

  /// RFC 0049 §3: what the error reported next at `at` wants.
  void want(clang::SourceLocation at, Want wanted) {
    if (fixes != nullptr)
      fixes->want(at, std::move(wanted));
  }

  void forbidden(clang::SourceLocation at, llvm::StringRef what) {
    report(at, rule::NoAsm, (what + " cannot be in a safe function").str(),
           "move it into a WEAVEC_GUARDED helper function");
  }

  std::string text(const clang::Expr *expression) const {
    const clang::SourceManager &sources = ast.getSourceManager();
    const llvm::StringRef spelled = sourceText(
        clang::CharSourceRange::getTokenRange(expression->getSourceRange()),
        sources, ast.getLangOpts());
    if (!spelled.empty() && spelled.size() <= 48)
      return spelled.str();
    // A variable or field by its name, however a macro spelled it.
    const clang::Expr *bare = expression->IgnoreParenImpCasts();
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(bare))
      return reference->getDecl()->getName().str();
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(bare))
      return member->getMemberDecl()->getName().str();
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(bare);
        call != nullptr && call->getDirectCallee() != nullptr)
      return call->getDirectCallee()->getNameAsString() + "(...)";
    return "this pointer";
  }

  //===--------------------------------------------------------------------===//
  // RFC 0047 §1: bounds in Safe C++
  //===--------------------------------------------------------------------===//

  bool cxx = false;
  std::function<FunctionBounds(const clang::FunctionDecl &)> cxxTable;
  /// What usesBounds says.
  bool usedBounds = false;
  PointerPlaces positions{ast, unit};
  /// Arrays that are the base of a subscript: indexed in place.
  llvm::DenseSet<const clang::Expr *> subscripted;

  /// `call-args` for one argument whose parameter `bounds` describes.
  void callArgument(const clang::Expr &argument,
                    const clang::ParmVarDecl &parameter,
                    const clang::FunctionDecl &callee,
                    const PointerBounds &bounds) {
    if (!bounds.bounded())
      return;
    // A library's parameters are named by their place.
    const std::string name =
        parameter.getName().empty() || (cxx && isLibrary(callee))
            ? "argument " +
                  std::to_string(parameter.getFunctionScopeIndex() + 1)
            : "'" + parameter.getName().str() + "'";
    const bool null = argument.isNullPointerConstant(
                          ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
                      clang::Expr::NPCK_NotNull;
    if (null && !bounds.orNull &&
        bounds.kind == PointerBounds::Kind::NullTerminated)
      report(argument.getExprLoc(), rule::CallArgs,
             "null passed for " + name + " of '" + callee.getNameAsString() +
                 "', which points to a string",
             "declare the parameter WEAVEC_NULL_TERMINATED_OR_NULL if the "
             "function tests it for null, or pass a string");
    if (!null && !bounded(&argument))
      want(argument.getExprLoc(), {.kind = Want::Kind::Bound,
                                   .declaration = nullptr,
                                   .expression = &argument,
                                   .keeper = nullptr,
                                   .subjects = {&parameter}});
    if (!null && !bounded(&argument) && !knownObject(&argument) &&
        found(argument.getExprLoc(), &argument, rule::CallArgs,
              "is passed for " + name + " of '" + callee.getNameAsString() +
                  "'"))
      return;
    if (!null && !bounded(&argument))
      report(argument.getExprLoc(), rule::CallArgs,
             (name.starts_with('\'') ? "the argument for " + name : name) +
                 " of '" + callee.getNameAsString() +
                 "' must have bounds, and this pointer points to one object",
             cxx ? "pass an array, a container's 'data()', or a pointer whose "
                   "declaration has a bound (WEAVEC_COUNTED_BY, "
                   "WEAVEC_ENDED_BY, WEAVEC_NULL_TERMINATED)"
                 : "pass an array, an allocation, or a pointer whose "
                   "declaration has a bound (WEAVEC_COUNTED_BY, "
                   "WEAVEC_SIZED_BY, WEAVEC_ENDED_BY, WEAVEC_NULL_TERMINATED)");
  }

  /// The arguments of a call or a construction in a safe C++ function.
  void checkArguments(const clang::FunctionDecl &callee,
                      llvm::ArrayRef<const clang::Expr *> arguments) {
    const FunctionBounds table = cxxBoundsOf(callee);
    for (unsigned i = 0; i < arguments.size() && i < callee.getNumParams();
         ++i) {
      const clang::Expr *argument = arguments[i];
      if (llvm::isa<clang::CXXDefaultArgExpr>(argument))
        continue;
      const clang::ParmVarDecl &parameter = *callee.getParamDecl(i);
      passesString(*argument, parameter, callee);
      const clang::QualType type = parameter.getType();
      if (type->isLValueReferenceType() &&
          !type->getPointeeType().isConstQualified())
        if (const clang::FieldDecl *field = pairedMember(argument))
          fieldReference(argument->getExprLoc(), *field);
      if (i < table.parameters.size())
        callArgument(*argument, parameter, callee, table.parameters[i]);
      // (The end a WEAVEC_ENDED_BY names is no object: its table entry
      // gives it none.)
      if (!isLibrary(callee) && i < table.parameters.size() &&
          table.parameters[i].kind == PointerBounds::Kind::Single)
        positionIntoSingle(*argument, type,
                           "passed for '" + parameter.getName().str() +
                               "' of '" + callee.getNameAsString() + "'",
                           &parameter);
    }
  }

  //===--------------------------------------------------------------------===//
  // RFC 0048 §2.2: a pointer to one object is not a position
  //===--------------------------------------------------------------------===//

  /// The locals that hold a stepped pointer: stepped in place, or assigned
  /// one.
  llvm::DenseSet<const clang::VarDecl *> steppedLocals;

  void collectSteps(const clang::Stmt *body) {
    LocalValues assigned;
    localValues(body, assigned, &steppedLocals);
    for (bool changed = true; changed;) {
      changed = false;
      for (const auto &[variable, values] : assigned)
        if (!steppedLocals.contains(variable) &&
            llvm::any_of(values, [&](const clang::Expr *value) {
              return stepped(value);
            })) {
          steppedLocals.insert(variable);
          changed = true;
        }
    }
  }

  /// Whether `expression` (a pointer) may be past an object's start by
  /// arithmetic: a sum or difference, a step, or a local that holds one.
  bool stepped(const clang::Expr *expression) const {
    const clang::Expr *e = expression->IgnoreParenImpCasts();
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (op->isAdditiveOp() && e->getType()->isPointerType())
        return !isZero(op->getLHS()->getType()->isPointerType() ? op->getRHS()
                                                                : op->getLHS());
      if (op->isAssignmentOp())
        return stepped(op->getRHS()) ||
               op->getOpcode() == clang::BO_AddAssign ||
               op->getOpcode() == clang::BO_SubAssign;
      if (op->getOpcode() == clang::BO_Comma)
        return stepped(op->getRHS());
    }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e))
      return op->isIncrementDecrementOp();
    if (const auto *conditional =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e))
      return stepped(conditional->getTrueExpr()) ||
             stepped(conditional->getFalseExpr());
    if (const clang::VarDecl *variable = localPointer(e))
      return steppedLocals.contains(variable);
    return false;
  }

  /// `call-args`: a position stored, returned or passed where a pointer to
  /// one object is declared.
  void positionIntoSingle(const clang::Expr &value, clang::QualType place,
                          const std::string &what, const clang::Decl *placed) {
    // RFC 0056 (B3): with found bounds a pointer with no declaration is
    // not one object by a rule; a position that leaves is compared with its
    // bound where it does.
    if (unit.foundBounds)
      return;
    if (!place->isPointerType() || boundedBy(annotationsOf(place, ast)) ||
        hasAnnotation(annotationsOf(place, ast), NullTerminatedAnnotation) ||
        hasAnnotation(annotationsOf(place, ast),
                      NullTerminatedOrNullAnnotation) ||
        !stepped(&value) || !bounded(&value) || nullTerminated(&value) ||
        ast.getSourceManager().isInSystemMacro(value.getExprLoc()))
      return;
    want(value.getExprLoc(), {.kind = Want::Kind::End,
                              .declaration = placed,
                              .expression = &value,
                              .keeper = nullptr,
                              .subjects = {}});
    report(value.getExprLoc(), rule::CallArgs,
           "'" + text(&value) + "' is a position, " + what +
               " where a pointer to one object is declared",
           "declare it WEAVEC_COUNTED_BY(0) if it is an end or "
           "WEAVEC_ENDED_BY(limit) if it is a cursor, or take '&p[i]'");
  }

  /// A pointer whose declaration says it has no element: an end.
  bool noElement(const clang::Expr *expression) const {
    const clang::Expr *e = expression->IgnoreParenImpCasts();
    return llvm::any_of(annotationsOf(e->getType(), ast),
                        [](const TypeAnnotation &annotation) {
                          return (annotation.name == CountedByAnnotation ||
                                  annotation.name == SizedByAnnotation) &&
                                 annotation.argument == "0";
                        });
  }

  void readsEnd(clang::SourceLocation at, const clang::Expr *pointer) {
    report(at, rule::IndexSingle,
           "'" + text(pointer) + "' points to no element and is read",
           "an end is compared and subtracted, never read; read the element "
           "before it, or the pointer that walks to it");
  }

  /// RFC 0056 §10: a pointer to one object the function sees: `this`, or
  /// the address of an object that is no array's element. Its bound is
  /// known, not found.
  static bool knownObject(const clang::Expr *expression) {
    const clang::Expr *e = expression->IgnoreParenImpCasts();
    if (llvm::isa<clang::CXXThisExpr>(e))
      return true;
    const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
    return op != nullptr && op->getOpcode() == clang::UO_AddrOf &&
           !op->getSubExpr()->getType()->isArrayType() &&
           !llvm::isa<clang::ArraySubscriptExpr>(
               op->getSubExpr()->IgnoreParens());
  }

  /// Whether `expression` (a pointer) is one the passes believe points to
  /// one object: a parameter, a member or a function's result whose
  /// declaration gives no bound, `this`, or an object's address.
  bool oneObject(const clang::Expr *expression) const {
    const clang::Expr *e = expression->IgnoreParenImpCasts();
    if (llvm::isa<clang::CXXThisExpr>(e))
      return true;
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
        op != nullptr && op->getOpcode() == clang::UO_AddrOf)
      return !op->getSubExpr()->getType()->isArrayType() &&
             !llvm::isa<clang::ArraySubscriptExpr>(
                 op->getSubExpr()->IgnoreParens());
    if (!e->getType()->isPointerType() || bounded(e) || nullTerminated(e) ||
        boundedBy(annotationsOf(e->getType(), ast)))
      return false;
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e))
      return llvm::isa<clang::ParmVarDecl>(named->getDecl());
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      return llvm::isa<clang::FieldDecl>(member->getMemberDecl());
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e))
      return call->getDirectCallee() != nullptr &&
             !isLibrary(*call->getDirectCallee());
    return false;
  }

  /// The most a table term can be, from what is known of its leaves (a
  /// `min` of a constant and a string's length is at most the constant).
  static std::optional<std::int64_t>
  upperBound(const core::LibTerm &term, const core::LibTerm::Values &values) {
    if (term.kind != core::LibTerm::Kind::Min)
      return term.evaluate(values);
    const auto left = upperBound(term.operands[0], values);
    const auto right = upperBound(term.operands[1], values);
    if (left && right)
      return std::min(*left, *right);
    return left ? left : right;
  }

  /// RFC 0056 amendment 46: whether the bound of a `void *` the call is
  /// given is found: where its bytes are read (or cleared), and where they
  /// are written and a function has just returned them (`strcpy(xmalloc(n),
  /// s)`). Bytes written through a parameter or a member may be a pointer of
  /// the object it points to: its declaration says how many there are, and
  /// the callers are then held to objects without pointers. (Of a member that
  /// is `void *`, the count is often a product, which none can declare: what is
  /// there is asked when the call runs. RFC 0056 amendment 50.)
  bool bytesFound(const clang::CallExpr &call, int argument) const {
    if (argument < 0)
      return false;
    const auto index = static_cast<unsigned>(argument);
    switch (voidAccess(call, index, ast)) {
    case VoidAccess::None:
      return false;
    case VoidAccess::Read:
      return true;
    case VoidAccess::Write:
      return llvm::isa<clang::CallExpr, clang::MemberExpr>(
          call.getArg(index)->IgnoreParenImpCasts());
    }
    return false;
  }

  /// `call-args`: a C library function that accesses, through a pointer to
  /// one object, more bytes than it is known to have.
  void libraryAccess(const clang::CallExpr &call,
                     const clang::FunctionDecl &callee) {
    // (The table's are C functions, not a project's of the same name.
    // RFC 0050 §5.1: a C library's fortified macro, `memcpy` as
    // `__builtin___memcpy_chk`, is the program's call; its arguments are
    // the program's.)
    const clang::SourceManager &sources = ast.getSourceManager();
    if (llvm::isa<clang::CXXMethodDecl>(callee) ||
        callee.getIdentifier() == nullptr ||
        (!callee.isExternC() && !isLibrary(callee) && builtinOf(callee) == 0))
      return;
    const auto match = libraryRowOf(callee, call.getNumArgs());
    if (!match || match->entry == nullptr ||
        (sources.isInSystemMacro(call.getExprLoc()) && match->alias == nullptr))
      return;
    // The call's argument that carries the row's argument `i`.
    const auto argumentOf = [&](unsigned i) -> const clang::Expr * {
      const int at = match->callArgument(i);
      return at >= 0 && std::cmp_less(at, call.getNumArgs())
                 ? call.getArg(static_cast<unsigned>(at))
                 : nullptr;
    };
    core::LibTerm::Values values;
    values.argument = [&](unsigned i) -> std::optional<std::int64_t> {
      clang::Expr::EvalResult result;
      const clang::Expr *argument = argumentOf(i);
      if (argument != nullptr && !argument->isValueDependent() &&
          argument->EvaluateAsInt(result, ast))
        return wordOf(result.Val.getInt());
      return std::nullopt;
    };
    const std::vector<core::LibraryParam> &params = match->entry->params;
    for (unsigned i = 0; i < params.size(); ++i) {
      const core::LibraryParam &param = params[i];
      const clang::Expr *argument = argumentOf(i);
      if (argument == nullptr ||
          sources.isInSystemMacro(argument->getExprLoc()))
        continue;
      // RFC 0056 §5, §8: a string a row reads through a pointer with no
      // bound is given the pointer's found bound as its limit; the
      // declaration is listed with the others.
      if (unit.foundBounds && !match->entry->wide &&
          param.type == core::LibraryParam::Type::Pointer &&
          param.access == core::LibraryParam::Access::Read && param.string &&
          param.effect == core::LibraryParam::Effect::Borrow && !param.scan &&
          oneObject(argument) && !knownObject(argument)) {
        want(argument->getExprLoc(), {.kind = Want::Kind::Bound,
                                      .declaration = nullptr,
                                      .expression = argument,
                                      .keeper = nullptr,
                                      .subjects = {}});
        if (found(argument->getExprLoc(), argument, rule::CallArgs,
                  "'" + match->entry->name + "' reads as a string",
                  bytesFound(call, match->callArgument(i))))
          continue;
      }
      if (param.type != core::LibraryParam::Type::Pointer ||
          param.access == core::LibraryParam::Access::None || !param.bytes ||
          !oneObject(argument))
        continue;
      const clang::QualType pointee =
          argument->IgnoreParenImpCasts()->getType()->getPointeeType();
      const std::uint64_t size =
          pointee.isNull() || pointee->isIncompleteType() ||
                  pointee->isFunctionType()
              ? 0
              : static_cast<std::uint64_t>(
                    ast.getTypeSizeInChars(pointee).getQuantity());
      const std::optional<std::int64_t> bytes =
          upperBound(*param.bytes, values);
      if (bytes && std::cmp_greater_equal(*bytes, 0) &&
          std::cmp_less_equal(*bytes, size))
        continue;
      // RFC 0056 §10: with found bounds, the rule keeps what the compiler
      // decides (an object it sees, and more bytes than it has); the rest
      // is compared with the bound when the call runs (§5).
      if (unit.foundBounds && knownObject(argument) && !bytes)
        continue;
      want(argument->getExprLoc(), {.kind = Want::Kind::Bound,
                                    .declaration = nullptr,
                                    .expression = argument,
                                    .keeper = nullptr,
                                    .subjects = {}});
      if (!knownObject(argument) &&
          found(argument->getExprLoc(), argument, rule::CallArgs,
                "'" + match->entry->name + "' accesses",
                bytesFound(call, match->callArgument(i))))
        continue;
      if (size == 0) {
        report(argument->getExprLoc(), rule::CallArgs,
               "'" + match->entry->name + "' accesses bytes through '" +
                   text(argument) + "', and nothing says how many it has",
               "give its declaration a size ('void *WEAVEC_SIZED_BY(n)'), or "
               "a type that is not 'void'");
        continue;
      }
      report(argument->getExprLoc(), rule::CallArgs,
             "'" + text(argument) + "' points to one object, and '" +
                 match->entry->name + "' may access more than its " +
                 std::to_string(size) + (size == 1 ? " byte" : " bytes") +
                 " through it",
             "give its declaration a bound (WEAVEC_COUNTED_BY(n), "
             "WEAVEC_ENDED_BY(limit)) that the call stays inside, or pass "
             "an array or a container's 'data()'");
    }
  }

  /// A callee's bounds: its declaration's, or for a member of a library
  /// class the table's `counted` and `ended` clauses (§1.3).
  FunctionBounds cxxBoundsOf(const clang::FunctionDecl &callee) const {
    if (!isLibrary(callee))
      return cxxTable(callee);
    FunctionBounds table;
    for (const clang::ParmVarDecl *parameter : callee.parameters())
      table.parameters.push_back(
          {.slots = argumentSlots(ast, parameter->getType())});
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee);
    if (method == nullptr)
      return table;
    const std::string member = llvm::isa<clang::CXXConstructorDecl>(method)
                                   ? method->getParent()->getNameAsString()
                                   : method->getNameAsString();
    for (const core::ArgumentBound &bound :
         core::LibrarySpec::shipped().argumentBounds(
             CxxKinds::qualifiedName(*method->getParent()), member)) {
      if (bound.pointer >= callee.getNumParams() ||
          bound.count >= callee.getNumParams())
        continue;
      const clang::QualType pointer =
          callee.getParamDecl(bound.pointer)->getType();
      const clang::QualType count = callee.getParamDecl(bound.count)->getType();
      if (!pointer->isPointerType() ||
          (bound.ended ? !count->isPointerType() : !count->isIntegerType()))
        continue;
      PointerBounds &given = table.parameters[bound.pointer];
      given.kind = bound.ended ? PointerBounds::Kind::Ended
                               : PointerBounds::Kind::Counted;
      (bound.ended ? given.end : given.count) = static_cast<int>(bound.count);
    }
    return table;
  }

  /// The library member `call` calls, by the table's class and member names.
  static std::pair<std::string, std::string>
  libraryMember(const clang::CallExpr &call) {
    const auto *method =
        llvm::dyn_cast_or_null<clang::CXXMethodDecl>(call.getDirectCallee());
    if (method == nullptr || !isLibrary(*method) ||
        method->getIdentifier() == nullptr)
      return {};
    return {CxxKinds::qualifiedName(*method->getParent()),
            method->getName().str()};
  }

  /// `main`'s `argv`, which has `argc` elements.
  bool programArguments(const clang::Expr *expression) const {
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(expression);
    return named != nullptr && function.isMain() &&
           function.getNumParams() >= 2 &&
           named->getDecl() == function.getParamDecl(1);
  }

  /// Whether `base` (a subscript's) is an array indexed in place.
  bool decayed(const clang::Expr *base) {
    const auto *cast =
        llvm::dyn_cast<clang::ImplicitCastExpr>(base->IgnoreParens());
    if (cast == nullptr || cast->getCastKind() != clang::CK_ArrayToPointerDecay)
      return false;
    subscripted.insert(cast);
    return true;
  }

  /// A pointer type spelled as a member typedef of a library class (a
  /// container's `iterator` that happens to be a pointer), or as an argument of
  /// one (what an element is, `const T &`): arithmetic on it is the
  /// iterator's, and its accesses keep their guards.
  bool libraryIterator(clang::QualType type) const {
    for (unsigned depth = 0; depth < 16 && !type.isNull(); ++depth) {
      if (const auto *alias =
              llvm::dyn_cast<clang::TypedefType>(type.getTypePtr())) {
        const clang::TypedefNameDecl *declaration = alias->getDecl();
        if (isLibrary(*declaration) &&
            llvm::isa<clang::CXXRecordDecl>(declaration->getDeclContext()))
          return true;
      }
      if (const auto *argument =
              llvm::dyn_cast<clang::SubstTemplateTypeParmType>(
                  type.getTypePtr()))
        if (const clang::Decl *of = argument->getAssociatedDecl();
            of != nullptr && isLibrary(*of) &&
            llvm::isa<clang::CXXRecordDecl, clang::ClassTemplateDecl>(of))
          return true;
      const clang::QualType next = type.getSingleStepDesugaredType(ast);
      if (next == type)
        break;
      type = next;
    }
    return false;
  }

  /// The member `expression` names when it is a pointer member with a bound
  /// or a count of one (through parentheses and qualification only).
  const clang::FieldDecl *pairedMember(const clang::Expr *expression) const {
    const clang::Expr *e = expression->IgnoreParens();
    while (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(e)) {
      if (cast->getCastKind() != clang::CK_NoOp)
        return nullptr;
      e = cast->getSubExpr()->IgnoreParens();
    }
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(e);
    const auto *field =
        member == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (field == nullptr)
      return nullptr;
    if (field->getType()->isPointerType() &&
        boundedBy(annotationsOf(field->getType(), ast)))
      return field;
    return countedBy(*field).empty() ? nullptr : field;
  }

  void fieldReference(clang::SourceLocation at, const clang::FieldDecl &field) {
    report(at, rule::FieldAddress,
           "a reference to '" + field.getName().str() + "', which " +
               (field.getType()->isPointerType() ? "has a bound"
                                                 : "bounds a pointer") +
               ", would let one of the two change without the other",
           "pass the object that holds both, or copy the member into a "
           "local and assign the pair back");
  }

  /// `counted-pair` in a constructor's list: a count initialized there is
  /// initialized with a pointer it bounds.
  void pairedInitializers(const clang::CXXConstructorDecl &constructor) {
    llvm::SmallPtrSet<const clang::FieldDecl *, 8> written;
    for (const clang::CXXCtorInitializer *initializer : constructor.inits())
      if (initializer->isWritten() && initializer->getMember() != nullptr)
        written.insert(initializer->getMember());
    for (const clang::CXXCtorInitializer *initializer : constructor.inits()) {
      const clang::FieldDecl *count = initializer->getMember();
      if (!initializer->isWritten() || count == nullptr)
        continue;
      // A count of zero is empty, whatever its pointer holds (`n = 0`
      // alone is allowed in a body too).
      const clang::Expr *value = initializer->getInit()->IgnoreImplicit();
      if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(value))
        value = list->getNumInits() == 1 ? list->getInit(0) : nullptr;
      if (value == nullptr || llvm::isa<clang::ImplicitValueInitExpr>(value) ||
          isZero(value))
        continue;
      const auto pointers = countedBy(*count);
      if (pointers.empty() ||
          llvm::any_of(pointers, [&](const clang::FieldDecl *pointer) {
            return written.contains(pointer);
          }))
        continue;
      report(initializer->getSourceLocation(), rule::CountedPair,
             "'" + count->getName().str() + "' bounds '" +
                 pointers.front()->getName().str() +
                 "' and is initialized without it",
             "initialize '" + pointers.front()->getName().str() +
                 "' in the same constructor's list");
    }
  }

  /// An integer constant 0: indexing a single pointer by it is `*p`.
  bool isZero(const clang::Expr *index) const {
    clang::Expr::EvalResult value;
    return index->EvaluateAsInt(value, ast) && value.Val.getInt().isZero();
  }

  /// Whether `member` is the left side of `=` (written, not read).
  bool isAssignedTo(const clang::Expr &member) const {
    for (const clang::DynTypedNode &parent : ast.getParents(member)) {
      const auto *op = parent.get<clang::BinaryOperator>();
      if (op != nullptr && op->getOpcode() == clang::BO_Assign &&
          op->getLHS()->IgnoreParens() == &member)
        return true;
    }
    return false;
  }

  /// The call `expression` is directly an argument of (through parentheses
  /// and implicit conversions, or as an arm of a `?:`), and the argument's
  /// index.
  std::pair<const clang::CallExpr *, unsigned>
  argumentOf(const clang::Expr &expression) const {
    const clang::Expr *current = &expression;
    for (unsigned depth = 0; depth < 8; ++depth) {
      const auto parents = ast.getParents(*current);
      if (parents.empty())
        return {nullptr, 0};
      if (const auto *call = parents[0].get<clang::CallExpr>()) {
        for (unsigned i = 0; i < call->getNumArgs(); ++i)
          if (call->getArg(i) == current)
            return {call, i};
        return {nullptr, 0};
      }
      const auto *next = parents[0].get<clang::Expr>();
      const auto *either =
          llvm::dyn_cast_or_null<clang::ConditionalOperator>(next);
      const bool same =
          llvm::isa_and_nonnull<clang::ParenExpr, clang::ImplicitCastExpr>(
              next) ||
          (either != nullptr && either->getCond() != current);
      if (!same)
        return {nullptr, 0};
      current = next;
    }
    return {nullptr, 0};
  }

  /// RFC 0054 amendment 32: `cast` reads bytes that safe code may write as
  /// text (an arena's, a pool's) as `to`, which holds pointers. Given out by
  /// a safe function of the unit, or by this one.
  bool readsBytes(const clang::CastExpr &cast, clang::QualType to) {
    if (!unit.divided || !(holdsPointers(to) || holdsBool(to)))
      return false;
    const clang::Expr &value = *cast.getSubExpr();
    const clang::FunctionDecl *by = &function;
    const clang::ValueDecl *bytes = unit.divided->bytesOf(value, function);
    if (const auto *call =
            llvm::dyn_cast<clang::CallExpr>(value.IgnoreParenImpCasts());
        call != nullptr && bytes == nullptr) {
      by = call->getDirectCallee() != nullptr
               ? call->getDirectCallee()->getDefinition()
               : nullptr;
      if (by == nullptr || by->getIdentifier() == nullptr ||
          by->getBody() == nullptr || hasAnnotateAttr(*by, GuardedAnnotation) ||
          hasAnnotateAttr(*by, UnsafeAnnotation) ||
          !(unit.survey || unit.isSafe(by->getName())))
        return false;
      bytes = bytesGiven(*by->getBody(), *by);
    }
    if (bytes == nullptr)
      return false;
    const std::string name = "'" + by->getName().str() + "'";
    // (Not of a function that does more with the block than divide it.)
    if (fixes != nullptr && by != &function) {
      Want wanted;
      wanted.kind = Want::Kind::Write;
      wanted.level = "choice";
      wanted.aspect = "guarded";
      wanted.fact = "divides";
      wanted.declaration = by;
      wanted.macros = true;
      wanted.insertions.emplace_back(by->getCanonicalDecl()->getBeginLoc(),
                                     "WEAVEC_GUARDED ");
      wanted.description =
          "declare " + name +
          " WEAVEC_GUARDED: it is trusted to give out each "
          "part of the block once, and the audit lists it; or allocate each '" +
          nameOf(to) + "' on its own";
      fixes->want(cast.getExprLoc(), std::move(wanted));
    }
    report(cast.getExprLoc(), rule::PointerCast,
           (by == &function ? "bytes of '" + bytes->getName().str() + "'"
                            : name + " returns bytes of '" +
                                  bytes->getName().str() + "', which") +
               " cannot become a '" + nameOf(to) + "': it holds " +
               (holdsPointers(to) ? "pointers" : "a 'bool'") +
               ", and safe code may have written any value there",
           "allocate each '" + nameOf(to) +
               "' on its own; or divide the block among objects in a function "
               "of its own that is WEAVEC_GUARDED: it is trusted to give out "
               "each part once, and the audit lists it");
    return true;
  }

  /// The bytes that a `return` in `statement`, of `by`'s body, gives out.
  const clang::ValueDecl *bytesGiven(const clang::Stmt &statement,
                                     const clang::FunctionDecl &by) {
    if (const auto *exit = llvm::dyn_cast<clang::ReturnStmt>(&statement);
        exit != nullptr && exit->getRetValue() != nullptr)
      return unit.divided->bytesOf(*exit->getRetValue(), by);
    for (const clang::Stmt *child : statement.children())
      if (child != nullptr)
        if (const clang::ValueDecl *bytes = bytesGiven(*child, by))
          return bytes;
    return nullptr;
  }

  /// RFC 0051 §4, RFC 0067 amendment 21: a cast that would let a member, or a
  /// local, that is declared `const` change: the compiler goes by the `const`,
  /// and other threads read such a member with no lock. (A global is in memory
  /// that cannot be written.)
  void checkConstObject(const clang::CastExpr &cast) {
    const clang::Expr *from = cast.getSubExpr();
    if (cast.getType()->getPointeeType().isConstQualified() ||
        !ast.getBaseElementType(from->getType()->getPointeeType())
             .isConstQualified())
      return;
    const clang::Expr *place = from->IgnoreParens();
    // (`*(char **)(const void *)&job->name`)
    while (const auto *inner = llvm::dyn_cast<clang::CastExpr>(place)) {
      if (inner->getCastKind() != clang::CK_NoOp &&
          inner->getCastKind() != clang::CK_BitCast &&
          inner->getCastKind() != clang::CK_ArrayToPointerDecay)
        break;
      place = inner->getSubExpr()->IgnoreParens();
    }
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(place);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf)
      place = address->getSubExpr()->IgnoreParens();
    const clang::ValueDecl *object = nullptr;
    while (object == nullptr) {
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(place)) {
        if (ast.getBaseElementType(member->getMemberDecl()->getType())
                .isConstQualified())
          object = member->getMemberDecl();
        else if (member->isArrow())
          return;
        place = member->getBase()->IgnoreParens();
      } else if (const auto *element =
                     llvm::dyn_cast<clang::ArraySubscriptExpr>(place)) {
        const clang::Expr *base = element->getBase()->IgnoreParenImpCasts();
        if (!base->getType()->isArrayType())
          return;
        place = base;
      } else {
        const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(place);
        const auto *variable =
            named == nullptr ? nullptr
                             : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
        if (variable == nullptr || !variable->hasLocalStorage() ||
            !ast.getBaseElementType(variable->getType()).isConstQualified())
          return;
        object = variable;
      }
    }
    const std::string name = object->getName().str();
    report(
        cast.getExprLoc(), rule::PointerCast,
        "a cast removes 'const', and '" + name + "' is declared 'const'",
        llvm::isa<clang::FieldDecl>(object)
            ? "declare it without 'const': a member that nothing changes once "
              "other threads have its object needs no lock; or give it its "
              "value in the initializer of the object"
            : "declare it without 'const'");
  }

  void checkPointerCast(const clang::CastExpr &cast) {
    const clang::QualType from = cast.getSubExpr()->getType()->getPointeeType();
    const clang::QualType to = cast.getType()->getPointeeType();
    if (clang::ASTContext::hasSameUnqualifiedType(from, to) ||
        cast.getSubExpr()->isNullPointerConstant(
            ast, clang::Expr::NPC_ValueDependentIsNotNull))
      return;
    if (from->isVoidType() && readsBytes(cast, to))
      return;
    // RFC 0054 §2.1: the conversions checked where they are made, and a
    // struct taken as its first member.
    if (checkedConversion(cast, ast) || upcastToFirstMember(from, to))
      return;
    if (from->isFunctionType() || to->isFunctionType()) {
      report(cast.getExprLoc(), rule::PointerCast,
             "a function pointer cannot convert to another type in a safe "
             "function",
             "declare the function with the type it is called through");
      return;
    }
    if (holdsPointers(to)) {
      if (from->isVoidType() && isAllocation(*cast.getSubExpr())) {
        checkAllocationType(cast, to);
        return;
      }
      report(cast.getExprLoc(), rule::PointerCast,
             "converting '" + nameOf(from) + " *' to '" + nameOf(to) +
                 " *' would read memory as a type that holds pointers",
             // (`pthread_join(t, (void **)&result)`)
             to->isVoidPointerType() && llvm::isa<clang::UnaryOperator>(
                                            cast.getSubExpr()->IgnoreParens())
                 ? "give the call a 'void *' variable, and assign that to "
                   "yours after the call"
                 : "convert only between types without pointers, from an "
                   "allocation's result, or in a WEAVEC_GUARDED helper "
                   "function");
      return;
    }
    checkTypedCast(cast, from, to);
    if (isByteType(to) && !to.isConstQualified() && holdsPointers(from) &&
        !byteViewAllowed(cast, from))
      report(cast.getExprLoc(), rule::PointerBytes,
             "writing '" + nameOf(from) +
                 "' as bytes could forge the pointers it holds",
             "copy it as its own type ('*d = *s'), memcpy between two '" +
                 nameOf(from) +
                 "' objects, or memset it to 0 by whole objects ('sizeof "
                 "*p'); a block of another size is cleared by 'calloc'");
    // RFC 0051 §4.2: bytes written into a `bool` may make one that is
    // neither 0 nor 1.
    else if (isByteType(to) && !to.isConstQualified() && holdsBool(from) &&
             !byteViewAllowed(cast, from))
      report(cast.getExprLoc(), rule::PointerBytes,
             "writing '" + nameOf(from) +
                 "' as bytes could make a 'bool' that is neither 0 nor 1",
             "a 'bool' is 0 or 1: pass an 'int' and assign the 'bool' from "
             "it, give the member the type 'uint8_t', copy it as its own "
             "type, or pass it to a function that is not safe");
  }

  static bool isAllocation(const clang::Expr &expression) {
    const auto *call =
        llvm::dyn_cast<clang::CallExpr>(expression.IgnoreParenImpCasts());
    return call != nullptr && call->getDirectCallee() != nullptr &&
           call->getDirectCallee()->hasAttr<clang::AllocSizeAttr>();
  }

  /// Whether argument `index` of `call` is one a constant `printf` format
  /// prints with `%p`, whose `void *` is the only type it takes: the call
  /// reads nothing through it.
  static bool printsAddress(const clang::CallExpr &call, unsigned index,
                            const clang::ASTContext &ast) {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr || llvm::isa<clang::CXXMethodDecl>(callee))
      return false;
    int first = -1;
    int position = -1;
    if (const auto *format = callee->getAttr<clang::FormatAttr>();
        format != nullptr && format->getType() != nullptr) {
      if (!format->getType()->getName().contains("printf"))
        return false;
      first = format->getFirstArg() - 1;
      position = format->getFormatIdx() - 1;
    } else if (const auto match = libraryRowOf(*callee, call.getNumArgs());
               match.has_value() && match->entry->format.has_value() &&
               match->entry->format->kind == core::LibFormat::Kind::Printf) {
      // (The fortified forms, which the headers declare with no format.)
      first = match->callArgument(match->entry->format->first);
      position = match->callArgument(match->entry->format->format);
    }
    if (first < 0 || std::cmp_less(index, first) || position < 0 ||
        !std::cmp_less(position, call.getNumArgs()))
      return false;
    const auto *text = llvm::dyn_cast<clang::StringLiteral>(
        call.getArg(static_cast<unsigned>(position))->IgnoreParenImpCasts());
    if (text == nullptr || text->getCharByteWidth() != 1)
      return false;
    struct Handler : clang::analyze_format_string::FormatStringHandler {
      unsigned wanted = 0;
      bool address = false;
      bool other = false;
      bool HandlePrintfSpecifier(
          const clang::analyze_printf::PrintfSpecifier &specifier,
          const char * /*start*/, unsigned /*length*/,
          const clang::TargetInfo & /*target*/) override {
        for (const auto *amount :
             {&specifier.getFieldWidth(), &specifier.getPrecision()})
          if (amount->getHowSpecified() ==
                  clang::analyze_format_string::OptionalAmount::Arg &&
              amount->getArgIndex() == wanted)
            other = true;
        if (specifier.consumesDataArgument() &&
            specifier.getArgIndex() == wanted) {
          if (specifier.getConversionSpecifier().getKind() ==
              clang::analyze_format_string::ConversionSpecifier::pArg)
            address = true;
          else
            other = true;
        }
        return true;
      }
    } handler;
    handler.wanted = index - static_cast<unsigned>(first);
    const llvm::StringRef bytes = text->getString();
    clang::analyze_format_string::ParsePrintfString(
        handler, bytes.begin(), bytes.end(), ast.getLangOpts(),
        ast.getTargetInfo(), /*isFreeBSDKPrintf=*/false);
    return handler.address && !handler.other;
  }

  /// RFC 0054 amendment 34: whether the `void *` that `expression` makes is
  /// returned, or given to a variable or a member, whose declaration states no
  /// bound: a handle, as such a parameter is (§2.1).
  bool becomesHandle(const clang::Expr &expression) const {
    const auto plain = [&](clang::QualType type) {
      return type->isVoidPointerType() && !boundedBy(annotationsOf(type, ast));
    };
    const clang::Expr *current = &expression;
    for (unsigned depth = 0; depth < 8; ++depth) {
      const auto above = ast.getParents(*current);
      if (above.empty())
        return false;
      if (above[0].get<clang::ReturnStmt>() != nullptr)
        return plain(function.getReturnType());
      if (const auto *variable = above[0].get<clang::VarDecl>())
        return plain(variable->getType());
      const auto *next = above[0].get<clang::Expr>();
      if (next == nullptr)
        return false;
      // (`arg == t`, which looks at no byte.)
      if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(next))
        return assign->isComparisonOp() ||
               (assign->getOpcode() == clang::BO_Assign &&
                assign->getRHS() == current &&
                plain(assign->getLHS()->IgnoreParens()->getType()));
      if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(next)) {
        const clang::RecordDecl *record = list->getType()->getAsRecordDecl();
        if (record == nullptr || record->isUnion())
          return false;
        for (const clang::FieldDecl *field : record->fields())
          if (field->getFieldIndex() < list->getNumInits() &&
              list->getInit(field->getFieldIndex()) == current)
            return plain(field->getType());
        return false;
      }
      const auto *choice = llvm::dyn_cast<clang::ConditionalOperator>(next);
      const bool passes =
          llvm::isa<clang::ParenExpr, clang::ImplicitCastExpr>(next) ||
          (choice != nullptr && choice->getCond() != current);
      // (`FILE *out = user ? user : stdout;`: converted back, which is
      // checked as each conversion from a `void *` is.)
      if (const auto *back = llvm::dyn_cast<clang::CastExpr>(next);
          back != nullptr && back->getCastKind() == clang::CK_BitCast &&
          !back->getType()->isVoidPointerType() &&
          !isByteType(back->getType()->getPointeeType()))
        return true;
      if (!passes || !next->getType()->isVoidPointerType())
        return false;
      current = next;
    }
    return false;
  }

  /// The type as Clang prints it, without the annotations in it.
  std::string nameOf(clang::QualType type) const {
    std::string text = type.getAsString();
    return llvm::StringRef(text).contains("[[clang::annotate_type")
               ? shownType(type, ast)
               : text;
  }

  /// `size`, or what the local that holds it was set to, once: `size_t bytes =
  /// n * sizeof *all; ... memset(all, 0, bytes);`.
  const clang::Expr *heldSize(const clang::Expr *size) const {
    const auto *named =
        llvm::dyn_cast<clang::DeclRefExpr>(size->IgnoreParenImpCasts());
    const auto *local = named == nullptr
                            ? nullptr
                            : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return local != nullptr && local->hasLocalStorage() && local->hasInit() &&
                   clang::ASTContext::hasSameUnqualifiedType(
                       local->getType(), ast.getSizeType()) &&
                   onlyRead(*function.getBody(), *local)
               ? local->getInit()
               : size;
  }

  /// Whether `size` is that of the block that `given` points to: `struct obj *o
  /// = malloc(size); ... memset(o, 0, size);`, where the function assigns
  /// neither of them again.
  bool wholeBlock(const clang::Expr &given, const clang::Expr &size) const {
    const auto variableIn = [&](const clang::Expr &named) {
      const auto *reference =
          llvm::dyn_cast<clang::DeclRefExpr>(named.IgnoreParenCasts());
      const auto *variable =
          reference == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::VarDecl>(reference->getDecl());
      return variable != nullptr && variable->hasLocalStorage() &&
                     onlyRead(*function.getBody(), *variable)
                 ? variable
                 : nullptr;
    };
    const clang::VarDecl *block = variableIn(given);
    const clang::VarDecl *bytes = variableIn(size);
    if (block == nullptr || bytes == nullptr || !block->hasInit() ||
        !clang::ASTContext::hasSameType(size.getType(), ast.getSizeType()) ||
        !clang::ASTContext::hasSameUnqualifiedType(bytes->getType(),
                                                   ast.getSizeType()))
      return false;
    const auto *made =
        llvm::dyn_cast<clang::CallExpr>(block->getInit()->IgnoreParenCasts());
    return made != nullptr && isAllocation(*made) && made->getNumArgs() == 1 &&
           variableIn(*made->getArg(0)) == bytes;
  }

  /// Nothing in `statement` assigns `variable` or takes its address.
  static bool onlyRead(const clang::Stmt &statement,
                       const clang::VarDecl &variable) {
    const auto names = [&](const clang::Expr *place) {
      const auto *reference =
          llvm::dyn_cast<clang::DeclRefExpr>(place->IgnoreParens());
      return reference != nullptr && reference->getDecl() == &variable;
    };
    if (const auto *assigns = llvm::dyn_cast<clang::BinaryOperator>(&statement);
        assigns != nullptr && assigns->isAssignmentOp() &&
        names(assigns->getLHS()))
      return false;
    if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(&statement);
        step != nullptr &&
        (step->isIncrementDecrementOp() ||
         step->getOpcode() == clang::UO_AddrOf) &&
        names(step->getSubExpr()))
      return false;
    return llvm::all_of(statement.children(), [&](const clang::Stmt *child) {
      return child == nullptr || onlyRead(*child, variable);
    });
  }

  /// A byte view of `from`, which holds pointers, may be made only as a handle
  /// (a `void *` that states no bound) or as an argument: to a function that is
  /// not safe (its own code is guarded and keeps the object's pointers as it
  /// found them, S-A2), to a release, to a library call that reads it, or to a
  /// copy whose other side has the same type, or a fill with zero.
  bool byteViewAllowed(const clang::CastExpr &cast,
                       clang::QualType from) const {
    const auto [call, index] = argumentOf(cast);
    if (call == nullptr)
      return cast.getType()->getPointeeType()->isVoidType() &&
             becomesHandle(cast);
    if (printsAddress(*call, index, ast))
      return true;
    const clang::FunctionDecl *callee = call->getDirectCallee();
    // RFC 0054 §2.1: an indirect call's `void *` parameter without a bound
    // is a handle too (a vtable of callbacks given their object).
    if (callee == nullptr) {
      const clang::QualType calleeType = call->getCallee()->getType();
      const auto *prototype =
          calleeType->isPointerType()
              ? calleeType->getPointeeType()->getAs<clang::FunctionProtoType>()
              : nullptr;
      return prototype != nullptr &&
             cast.getType()->getPointeeType()->isVoidType() &&
             index < prototype->getNumParams() &&
             !boundedBy(annotationsOf(prototype->getParamType(index), ast));
    }
    const unsigned builtin = builtinOf(*callee);
    // RFC 0042: whole objects only, so that no
    // pointer is half written.
    // The size: memcpy's, memmove's and memset's third argument (their
    // fortified forms add the object's size after it), bzero's second.
    const bool whole = wholeObjects(
        *heldSize(call->getArg(std::min(2U, call->getNumArgs() - 1))), from,
        ast);
    if (builtin == clang::Builtin::BImemset ||
        builtin == clang::Builtin::BI__builtin_memset ||
        builtin == clang::Builtin::BI__builtin___memset_chk) {
      clang::Expr::EvalResult value;
      return call->getNumArgs() > 1 &&
             call->getArg(1)->EvaluateAsInt(value, ast) &&
             value.Val.getInt().isZero() &&
             (wholeObjects(*heldSize(call->getArg(2)), from, ast) ||
              wholeBlock(*call->getArg(0), *call->getArg(2)));
    }
    if (builtin == clang::Builtin::BIbzero ||
        builtin == clang::Builtin::BI__builtin_bzero)
      return whole;
    const auto match = libraryRowOf(*callee, call->getNumArgs());
    // RFC 0054 §2.1: a `void *` parameter without a bound is a handle: the
    // callee reaches the bytes only through a conversion, which is checked.
    if (!match.has_value() && cast.getType()->getPointeeType()->isVoidType() &&
        index < callee->getNumParams() &&
        !boundedBy(annotationsOf(callee->getParamDecl(index)->getType(), ast)))
      return true;
    if (!match.has_value())
      return !unit.isSafe(callee->getName()) &&
             !hasAnnotateAttr(*callee, SafeAnnotation);
    const int row = match->rowArgument(index);
    if (row < 0 || static_cast<std::size_t>(row) >= match->entry->params.size())
      return false;
    const core::LibraryParam &parameter =
        match->entry->params[static_cast<std::size_t>(row)];
    // Whole elements reordered (`qsort`) are the pointers they were.
    if (permutesWhole(*call, *match, from, ast))
      return true;
    if (parameter.effect != core::LibraryParam::Effect::Borrow ||
        parameter.access == core::LibraryParam::Access::None ||
        parameter.access == core::LibraryParam::Access::Read)
      return true;
    // A write: a copy from another argument of the same type.
    for (unsigned i = 0; i < call->getNumArgs(); ++i) {
      if (i == index)
        continue;
      const int other = match->rowArgument(i);
      if (other < 0 ||
          static_cast<std::size_t>(other) >= match->entry->params.size() ||
          match->entry->params[static_cast<std::size_t>(other)].access !=
              core::LibraryParam::Access::Read)
        continue;
      const clang::Expr *source = call->getArg(i)->IgnoreParenCasts();
      if (source->getType()->isPointerType() &&
          sameShape(source->getType()->getPointeeType(), from))
        return whole;
    }
    return false;
  }

  void checkBuiltin(const clang::CallExpr &call,
                    const clang::FunctionDecl &callee) {
    // RFC 0067 §5: what a thread is given is followed for the calls that the
    // table describes (SafeThreads.cpp).
    if (const auto match = libraryRowOf(callee, call.getNumArgs());
        match.has_value() && match->entry->spawns && !match->entry->spawn) {
      report(call.getExprLoc(), rule::NotModeled,
             "'" + callee.getName().str() +
                 "' starts a thread, and nothing says with what",
             "start it with 'pthread_create' or 'thrd_create', or in a "
             "WEAVEC_GUARDED function, which the audit lists");
      return;
    }
    if (callee.hasAttr<clang::ReturnsTwiceAttr>()) {
      forbidden(call.getExprLoc(), "'" + callee.getName().str() + "'");
      return;
    }
    switch (builtinOf(callee)) {
    case clang::Builtin::BIlongjmp:
    case clang::Builtin::BI_longjmp:
    case clang::Builtin::BIsiglongjmp:
    case clang::Builtin::BI__builtin_longjmp:
    case clang::Builtin::BI__builtin_setjmp:
    case clang::Builtin::BI__builtin_frame_address:
    case clang::Builtin::BI__builtin_return_address:
      forbidden(call.getExprLoc(), "'" + callee.getName().str() + "'");
      break;
    default:
      break;
    }
  }
};

/// RFC 0058 §4.1: the structure of the library's owners, whose members the
/// passes take as links. Its roots are the library classes Clang marks
/// `gsl::Owner` and the table's `shared` classes; it holds the library's
/// classes their members contain or point to, and their bases. A pointer
/// member of a root is structure unless the library's template writes its
/// type as one of its type arguments (`std::pair<Session *, int>::first`, a
/// node's value); a pointer member of another class of the structure only
/// when it points to a library class or to a pointer (a node's links, a
/// bucket array), so that a pointer to the program's object that a library
/// class merely holds (`std::reference_wrapper`) is the program's. A class
/// the structure reaches before it is complete is marked when it is. A
/// class a root holds by value (a member, a base, a union of its
/// representation) is part of the root's object and taken as a root.
class LibraryStructure {
public:
  explicit LibraryStructure(clang::ASTContext &ast) : ast(ast) {}

  /// `record`'s definition is complete.
  void defined(const clang::CXXRecordDecl &record) {
    if (!isLibrary(record) || record.isDependentType() ||
        record.isInvalidDecl())
      return;
    const auto *canonical = record.getCanonicalDecl();
    // (An owner the structure reached before it was complete, through
    // another class's pointer, is a root still: `std::unique_ptr<T>` after
    // `std::vector<std::unique_ptr<T>>`.)
    const bool owner = record.hasAttr<clang::OwnerAttr>() || shared(record);
    const auto pending = waiting.find(canonical);
    if (pending != waiting.end()) {
      const bool root = pending->second || owner;
      waiting.erase(pending);
      reach(record, root);
      return;
    }
    if (owner)
      reach(record, /*root=*/true);
  }

private:
  clang::ASTContext &ast;
  /// The classes marked (as roots, or not), and those reached incomplete.
  llvm::DenseMap<const clang::CXXRecordDecl *, bool> marked;
  llvm::DenseMap<const clang::CXXRecordDecl *, bool> waiting;

  [[nodiscard]] static bool shared(const clang::CXXRecordDecl &record) {
    return core::LibrarySpec::shipped().classIs(CxxKinds::qualifiedName(record),
                                                "shared");
  }

  /// The library class `type` names, or one a pointer (or an array) of it
  /// points to: what the structure reaches through a member of that type.
  [[nodiscard]] static const clang::CXXRecordDecl *
  libraryClass(clang::QualType type) {
    type = type.getCanonicalType();
    while (type->isPointerType() || type->isArrayType())
      type = type->isPointerType()
                 ? type->getPointeeType()
                 : clang::QualType(type->getPointeeOrArrayElementType(), 0);
    const auto *record = type->getAsCXXRecordDecl();
    return record != nullptr && isLibrary(*record) ? record : nullptr;
  }

  /// Whether `type` is one of the type arguments `record`, or a template
  /// around it, was made with (but for its qualifiers).
  [[nodiscard]] static bool isArgument(const clang::CXXRecordDecl &record,
                                       clang::QualType type) {
    const auto same = [&](const clang::TemplateArgument &argument) {
      return argument.getKind() == clang::TemplateArgument::Type &&
             clang::ASTContext::hasSameUnqualifiedType(argument.getAsType(),
                                                       type);
    };
    const clang::DeclContext *context = &record;
    for (; context != nullptr; context = context->getParent())
      if (const auto *made =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(context))
        for (const clang::TemplateArgument &argument :
             made->getTemplateArgs().asArray())
          if (argument.getKind() == clang::TemplateArgument::Pack
                  ? llvm::any_of(argument.pack_elements(), same)
                  : same(argument))
            return true;
    return false;
  }

  /// Whether the template `record` was made from writes `field`'s type as
  /// one of its type arguments: the parameter itself, or a type computed
  /// from it that is the argument (`std::optional`'s `remove_cv_t<_Tp>`,
  /// amendment 19). A type written as a pointer is the template's own.
  [[nodiscard]] static bool argumentType(const clang::CXXRecordDecl &record,
                                         const clang::FieldDecl &field) {
    const clang::CXXRecordDecl *pattern =
        record.getTemplateInstantiationPattern();
    if (pattern == nullptr)
      return false;
    unsigned index = 0;
    for (const clang::FieldDecl *each : pattern->fields()) {
      if (index++ != field.getFieldIndex())
        continue;
      clang::QualType written = each->getType().getCanonicalType();
      while (written->isArrayType())
        written = clang::QualType(written->getPointeeOrArrayElementType(), 0)
                      .getCanonicalType();
      if (llvm::isa<clang::TemplateTypeParmType>(written.getTypePtr()))
        return true;
      clang::QualType type = field.getType().getCanonicalType();
      while (type->isArrayType())
        type = clang::QualType(type->getPointeeOrArrayElementType(), 0)
                   .getCanonicalType();
      return written->isDependentType() && !written->isPointerType() &&
             isArgument(record, type);
    }
    return true;
  }

  void reach(const clang::CXXRecordDecl &record, bool root) {
    const auto *canonical = record.getCanonicalDecl();
    const auto at = marked.find(canonical);
    if (at != marked.end() && (at->second || !root))
      return;
    marked[canonical] = root;
    for (clang::FieldDecl *field : record.fields()) {
      if (field->isBitField() || field->isInvalidDecl() ||
          argumentType(record, *field))
        continue;
      clang::QualType type = field->getType().getCanonicalType();
      while (type->isArrayType())
        type = clang::QualType(type->getPointeeOrArrayElementType(), 0)
                   .getCanonicalType();
      const clang::CXXRecordDecl *next = libraryClass(type);
      if (type->isPointerType() &&
          (root || next != nullptr ||
           type->getPointeeType()->isPointerType()) &&
          !hasAnnotate(*field, LinkAnnotation))
        field->addAttr(clang::AnnotateAttr::CreateImplicit(ast, LinkAnnotation,
                                                           nullptr, 0));
      if (next != nullptr)
        visit(*next, root && !type->isPointerType());
    }
    for (const clang::CXXBaseSpecifier &base : record.bases())
      if (const clang::CXXRecordDecl *each = libraryClass(base.getType()))
        visit(*each, root);
  }

  void visit(const clang::CXXRecordDecl &record, bool root) {
    const clang::CXXRecordDecl *definition = record.getDefinition();
    if (definition == nullptr || definition->isBeingDefined()) {
      bool &waits = waiting[record.getCanonicalDecl()];
      waits = waits || root;
      return;
    }
    reach(*definition, root);
  }
};

/// The instances of the program's templates that others of them use, each with
/// one that does.
class InstanceMakers final : public CodeVisitor<InstanceMakers> {
public:
  using Makers =
      llvm::DenseMap<const clang::FunctionDecl *, const clang::FunctionDecl *>;
  explicit InstanceMakers(Makers &found) : found(found) {}

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  [[nodiscard]] static bool shouldVisitTemplateInstantiations() { return true; }
  bool TraverseDecl(clang::Decl *declaration) {
    if (declaration == nullptr ||
        (!llvm::isa<clang::TranslationUnitDecl>(declaration) &&
         isLibrary(*declaration)))
      return true;
    const auto *function = llvm::dyn_cast<clang::FunctionDecl>(declaration);
    const llvm::SaveAndRestore<const clang::FunctionDecl *> inside(
        maker, function != nullptr && instance(*function)
                   ? function->getCanonicalDecl()
                   : maker);
    return RecursiveASTVisitor::TraverseDecl(declaration);
  }
  bool VisitDeclRefExpr(clang::DeclRefExpr *named) {
    note(llvm::dyn_cast<clang::FunctionDecl>(named->getDecl()));
    return true;
  }
  bool VisitMemberExpr(clang::MemberExpr *named) {
    note(llvm::dyn_cast<clang::FunctionDecl>(named->getMemberDecl()));
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  static bool instance(const clang::FunctionDecl &function) {
    return function.isTemplateInstantiation() &&
           function.getPrimaryTemplate() != nullptr;
  }
  void note(const clang::FunctionDecl *used) {
    if (maker != nullptr && used != nullptr && instance(*used) &&
        used->getCanonicalDecl() != maker)
      found.try_emplace(used->getCanonicalDecl(), maker);
  }

  Makers &found;
  const clang::FunctionDecl *maker = nullptr;
};

/// The rules read with no word of which way of a branch is likely.
class HiddenHints {
public:
  explicit HiddenHints(BranchHints &hints) : hints(hints) { hints.hide(); }
  ~HiddenHints() { hints.show(); }
  HiddenHints(const HiddenHints &) = delete;
  HiddenHints &operator=(const HiddenHints &) = delete;
  HiddenHints(HiddenHints &&) = delete;
  HiddenHints &operator=(HiddenHints &&) = delete;

private:
  BranchHints &hints;
};

class SafeChecker final : public clang::ASTConsumer {
public:
  SafeChecker(clang::CompilerInstance &compiler, std::shared_ptr<SafeUnit> out,
              bool unitSafe)
      : compiler(compiler), out(std::move(out)), unitSafe(unitSafe) {}

  /// RFC 0048 §5.1: a C++ function's placed locals are marked before its
  /// code is made: as it is parsed, or, deferred, at the unit's end.
  bool HandleTopLevelDecl(clang::DeclGroupRef group) override {
    const HiddenHints hidden(hints);
    for (clang::Decl *declaration : group) {
      if (declaration->getASTContext().getLangOpts().CPlusPlus) {
        numberLambdas(*declaration, lastLambda);
        if (const auto *function =
                llvm::dyn_cast<clang::FunctionDecl>(declaration);
            function != nullptr && isLibrary(*function) &&
            !function->isDependentContext() && !function->isExternallyVisible())
          internals.push_back(function);
      }
      markIn(*declaration);
    }
    return true;
  }
  /// A function, or those of a namespace, made as the namespace closes.
  void markIn(clang::Decl &declaration) {
    if (auto *function = llvm::dyn_cast<clang::FunctionDecl>(&declaration)) {
      describeBuiltin(*function);
      // RFC 0057 §3.1: before the code of any function that follows.
      adoptContract(*function);
      dropParentheses(*function, joined);
      if (isSafe(*function, function->getASTContext().getSourceManager()))
        joinPairs(*function);
      hints.take(*function);
      inheritAnnotations(*function);
      // (Before the code of a function that calls it is made: what the marks
      // say and what the rules say is of one reading.)
      inferNoReturn(*function);
      noteAllocator(*function);
      markForCode(*function);
    } else if (llvm::isa<clang::NamespaceDecl, clang::LinkageSpecDecl,
                         clang::ExportDecl>(declaration)) {
      for (clang::Decl *each :
           llvm::cast<clang::DeclContext>(declaration).decls())
        markIn(*each);
    } else if (const auto *contract =
                   llvm::dyn_cast<clang::TypedefNameDecl>(&declaration);
               contract != nullptr &&
               hasAnnotateAttr(*contract, ForeignFieldAnnotation)) {
      // RFC 0057 §3.3: before the code of any function that follows.
      clang::ASTContext &ast = contract->getASTContext();
      declarationsFor(ast).foreignField(
          *contract,
          out->annotates &&
              ast.getTargetInfo().getPointerWidth(clang::LangAS::Default) == 64,
          out->fast);
    }
  }
  /// RFC 0055 amendment 17: a function that gives its caller a block may
  /// allocate it.
  void noteAllocator(const clang::FunctionDecl &function) {
    const clang::ASTContext &ast = function.getASTContext();
    if (!out->fast || !out->annotates || ast.getLangOpts().CPlusPlus ||
        function.getIdentifier() == nullptr ||
        !function.getReturnType()->isVoidPointerType() ||
        !hasAnnotation(annotationsOf(function.getReturnType(), ast),
                       OwnedAnnotation) ||
        ast.getSourceManager().isInSystemHeader(function.getLocation()) ||
        libraryRowOf(function, function.getNumParams()))
      return;
    out->allocators.insert(function.getName());
  }
  void HandleInlineFunctionDefinition(clang::FunctionDecl *function) override {
    const HiddenHints hidden(hints);
    hints.take(*function);
    inheritAnnotations(*function);
    markForCode(*function);
  }
  /// What the code of `function` is made with. (A unit that has an error gets
  /// no code, and its bodies may have expressions with no type.)
  void markForCode(clang::FunctionDecl &function) {
    if (compiler.getDiagnostics().hasUncompilableErrorOccurred())
      return;
    markPlaced(function);
    markTypes(function);
  }

  /// RFC 0042 §5: a C unit's struct is annotated when its definition
  /// is complete, before the code of any function that uses it is made.
  void HandleTagDeclDefinition(clang::TagDecl *tag) override {
    auto *record = llvm::dyn_cast<clang::RecordDecl>(tag);
    // RFC 0058 §4.1: the structure of the library's owners, before the
    // code of any function that stores into it is made.
    if (const auto *cxx = llvm::dyn_cast_or_null<clang::CXXRecordDecl>(record);
        cxx != nullptr && out->annotates &&
        tag->getASTContext().getTargetInfo().getPointerWidth(
            clang::LangAS::Default) == 64) {
      if (!structure)
        structure = std::make_unique<LibraryStructure>(tag->getASTContext());
      structure->defined(*cxx);
    }
    // Only the guard passes, on a 64-bit target, remove the annotations.
    if (record == nullptr || !out->annotates ||
        tag->getASTContext().getTargetInfo().getPointerWidth(
            clang::LangAS::Default) != 64 ||
        tag->getASTContext().getSourceManager().isInSystemHeader(
            tag->getLocation()))
      return;
    declarationsFor(tag->getASTContext()).annotateFields(*record, out->fast);
  }

  /// `S() : p_(no_such(q)) {}`: Clang said what is wrong, and leaves an
  /// expression that has no type, which nothing can walk: the constructors go
  /// on without it.
  static void dropUntyped(clang::ASTContext &ast) {
    struct Constructors final : CodeVisitor<Constructors> {
      clang::ASTContext *ast = nullptr;
      // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
      bool VisitCXXConstructorDecl(clang::CXXConstructorDecl *constructor) {
        llvm::SmallVector<clang::CXXCtorInitializer *, 8> typed;
        for (clang::CXXCtorInitializer *each : constructor->inits())
          if (each->getInit() != nullptr &&
              !each->getInit()->getType().isNull())
            typed.push_back(each);
        if (typed.size() == constructor->getNumCtorInitializers())
          return true;
        auto **kept = new (*ast)
            clang::CXXCtorInitializer *[std::max<std::size_t>(typed.size(), 1)];
        llvm::copy(typed, kept);
        constructor->setNumCtorInitializers(
            static_cast<unsigned>(typed.size()));
        constructor->setCtorInitializers(kept);
        return true;
      }
      // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
    } constructors;
    constructors.ast = &ast;
    constructors.TraverseDecl(ast.getTranslationUnitDecl());
  }

  void HandleTranslationUnit(clang::ASTContext &ast) override {
    // A unit that stopped at a fatal error (a missing header) has an AST the
    // rules cannot walk.
    if (compiler.getDiagnostics().hasFatalErrorOccurred())
      return;
    const HiddenHints hidden(hints);
    std::vector<std::pair<clang::SourceRange, clang::SourceRange>> untouched =
        hints.moved();
    for (const clang::SourceRange &each : joined)
      untouched.emplace_back(each, each);
    fixes().leave(std::move(untouched));
    if (ast.getLangOpts().CPlusPlus &&
        compiler.getDiagnostics().hasUncompilableErrorOccurred())
      dropUntyped(ast);
    // RFC 0054 §2.3: the rules read the code as it was written.
    if (typeMarks)
      typeMarks->undo();
    missingFormats(ast);
    Declarations &declarations = declarationsFor(ast);
    if (out->fast)
      listLocalTypes(ast, *out);
    if (ast.getLangOpts().CPlusPlus && compiler.hasSema())
      completeTypes(ast, compiler.getSema());
    if (ast.getLangOpts().CPlusPlus)
      findCursors(ast);
    if (out->annotates)
      findSteppedMembers(ast, *out);
    if (ast.getLangOpts().CPlusPlus && out->annotates) {
      // The functions whose code is made at the unit's end (inline ones,
      // instantiations of templates).
      struct Functions final : CodeVisitor<Functions> {
        SafeChecker *checker = nullptr;
        // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
        [[nodiscard]] static bool shouldVisitTemplateInstantiations() {
          return true;
        }
        bool VisitFunctionDecl(clang::FunctionDecl *function) {
          checker->hints.take(*function);
          checker->markPlaced(*function);
          // RFC 0054 §2.3: marked after the rules, from this walk.
          if (checker->typeMarks)
            checker->typeMarks->found.push_back(function);
          return true;
        }
        bool VisitLambdaExpr(clang::LambdaExpr *lambda) {
          return forEachInstance(*lambda, [this](clang::Decl *each) {
            return TraverseDecl(each);
          });
        }
        // RFC 0054 §1.1: the sites whose types the runtime needs layouts of.
        bool VisitCXXNewExpr(clang::CXXNewExpr *expression) {
          if (checker->typeMarks)
            checker->typeMarks->layouts.site(*expression);
          return true;
        }
        bool VisitCastExpr(clang::CastExpr *cast) {
          if (checker->typeMarks)
            checker->typeMarks->layouts.site(*cast);
          return true;
        }
        bool VisitCallExpr(clang::CallExpr *call) {
          if (checker->typeMarks)
            checker->typeMarks->layouts.site(*call);
          return true;
        }
        bool VisitVarDecl(clang::VarDecl *variable) {
          if (checker->typeMarks)
            checker->typeMarks->layouts.site(*variable);
          return true;
        }
        // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
      } functions;
      functions.checker = this;
      if (!typeMarks)
        typeMarks = std::make_unique<TypeMarks>(ast, *out);
      typeMarks->walked = true;
      functions.TraverseDecl(ast.getTranslationUnitDecl());
    }
    if (ast.getLangOpts().CPlusPlus) {
      // RFC 0044: Safe C++; RFC 0047: with Safe C's bounds.
      const auto reportTo =
          [this](clang::SourceLocation at, llvm::StringRef rule,
                 llvm::StringRef message,
                 llvm::StringRef fix) { report(at, rule, message, fix); };
      BoundsRules bounds;
      bounds.tableOf = [&](const clang::FunctionDecl &function) {
        return declarations.tableOf(function);
      };
      bounds.check = [&](const clang::FunctionDecl &function) {
        FunctionCheck check(ast, function, *out, reportTo, bounds.tableOf,
                            &fixes());
        check.run();
        checkTaggedUnions(ast, function, typeReport(), &fixes());
        return check.usesBounds();
      };
      bounds.checkRecord = [&](const clang::RecordDecl &record) {
        declarations.checkRecord(record);
        checkTaggedRecord(record, typeReport());
      };
      bounds.owner = [this](const ErrorOwner *each) {
        owner = each == nullptr ? std::nullopt : std::optional(*each);
      };
      bounds.fixes = &fixes();
      nameInternalLibrary(ast, internals, *out);
      out->hardened = compiler.hasPreprocessor() &&
                      libraryHardened(compiler.getPreprocessor());
      checkCxx(
          ast, unitSafe, *out,
          [this](clang::SourceLocation at, llvm::StringRef rule,
                 llvm::StringRef message, clang::SourceLocation noteAt,
                 llvm::StringRef note) {
            report(at, rule, message, note, noteAt);
          },
          bounds);
      out->pointeeSizes = declarations.laterSizes();
      out->steppedIndexes = declarations.laterPositions(*out);
      finishTypes(ast);

      finish();
      return;
    }
    out->pointeeSizes = declarations.laterSizes();
    out->steppedIndexes = declarations.laterPositions(*out);
    findOnlyHeld(ast, *out);
    inferLent(ast);
    inferLifetimes(ast);
    findEndless(ast);
    std::vector<const clang::FunctionDecl *> safe;
    std::vector<const clang::RecordDecl *> records;
    collect(ast.getTranslationUnitDecl(), ast, declarations, safe, records);
    // A struct's bounds matter to safe code only: a guarded unit keeps
    // compiling whatever its structs say (Clang checks its own counted_by).
    if (!safe.empty())
      for (const clang::RecordDecl *record : records) {
        declarations.checkRecord(*record);
        checkTaggedRecord(*record, typeReport());
      }
    for (const clang::FunctionDecl *function : safe) {
      out->functions[function->getName()].safe = true;
      out->definedSafe.insert(function->getName());
      if (function->getReturnType()->isRecordType())
        pointersAt(function->getReturnType(), 0, ast,
                   out->resultPointers[function->getName()]);
    }
    // (Done where the unit's code is made too, `markTypes`; a check of the
    // syntax makes none.)
    if (!ast.getLangOpts().CPlusPlus) {
      for (const clang::FunctionDecl *function : safe)
        findElementOwners(*function);
      if (out->survey)
        for (const auto &[function, index] : guarded)
          findElementOwners(*function);
    }
    if (!safe.empty() || (out->survey && !guarded.empty()))
      checkGlobalInits(ast.getTranslationUnitDecl(), ast,
                       /*surveyed=*/safe.empty());
    if (!safe.empty())
      listFields(records, ast);
    OwnerSummaries summaries;
    summaries.hints = &hints;
    // RFC 0067: the calls first, for what they say of the parameters.
    ThreadKinds threads(ast);
    ThreadFacts facts;
    const RuleReport threadReport =
        [this](clang::SourceLocation at, llvm::StringRef rule,
               llvm::StringRef message, clang::SourceLocation noteAt,
               llvm::StringRef note) {
          report(at, rule, message, note, noteAt);
        };
    std::vector<const clang::FunctionDecl *> checked = safe;
    if (out->survey)
      for (const auto &[function, index] : guarded)
        checked.push_back(function);
    findThreadReach(ast, checked, threads, facts, *out);
    findThreadNumbers(ast, facts, *out);
    if (out->startsThreads)
      facts.indexed = findIndexed(checked, ast);
    // (Again as long as they find more of one another.)
    for (std::size_t loose = 0, round = 0; round < 8; ++round) {
      facts.changed.clear();
      facts.given.clear();
      for (auto &[variable, global] : facts.globals)
        global.uses.clear();
      for (const clang::FunctionDecl *function : safe)
        checkThreads(ast, *function, threads, facts, nullptr, nullptr);
      if (out->survey)
        for (const auto &[function, index] : guarded)
          checkThreads(ast, *function, threads, facts, nullptr, nullptr);
      const bool more = facts.advance();
      if (!more && threads.looseCount() == loose)
        break;
      loose = threads.looseCount();
    }
    summaries.joins = facts.giving;
    summaries.givesUp = facts.givesUp;
    settleGlobals(ast, threads, facts, *out);
    recordThreadReach(ast, facts, *out);
    out->divided = std::make_shared<DividedMemory>(ast);
    for (const clang::FunctionDecl *function : safe) {
      owner = ownerOf(*function, false);
      const unsigned before = unsettled;
      summaries.escapes = false;
      FunctionCheck check(
          ast, *function, *out,
          [this, &summaries](clang::SourceLocation at, llvm::StringRef rule,
                             llvm::StringRef message, llvm::StringRef fix) {
            summaries.escapes = summaries.escapes || rule == rule::Escape;
            report(at, rule, message, fix);
          },
          &fixes());
      check.run();
      summaries.gone = check.takeGone();
      // RFC 0043: ownership's rules.
      checkOwnership(
          ast, *function, *out,
          [this](clang::SourceLocation at, llvm::StringRef rule,
                 llvm::StringRef message, clang::SourceLocation noteAt,
                 llvm::StringRef note) {
            report(at, rule, message, note, noteAt);
          },
          summaries, &fixes());
      checkThreads(ast, *function, threads, facts, &threadReport, &fixes(),
                   out.get());
      checkThreadGlobals(*function, facts, threadReport, &fixes());
      // RFC 0054 §3.2: tagged unions' rules.
      checkTaggedUnions(ast, *function, typeReport(), &fixes());
      reportChecked(*function, before);
    }
    if (!safe.empty()) {
      recordThreadMembers(ast, threads, facts, *out);
      recordErased(ast, threads, facts, safe, *out);
    }
    // RFC 0047 §7: the guarded functions, as if they were safe; what the
    // ownership rules record of a function goes to a copy of the unit.
    if (out->survey) {
      // (Their callers read them as they read a safe one.)
      SafeUnit scratch;
      scratch.functions = out->functions;
      scratch.definedSafe = out->definedSafe;
      for (const auto &[function, index] : guarded)
        if (function->getIdentifier() != nullptr)
          scratch.definedSafe.insert(function->getName());
      for (const auto &[function, index] : guarded) {
        owner = ownerOf(*function, true);
        const unsigned before = unsettled;
        summaries.escapes = false;
        FunctionCheck check(
            ast, *function, *out,
            [this, &summaries](clang::SourceLocation at, llvm::StringRef rule,
                               llvm::StringRef message, llvm::StringRef fix) {
              summaries.escapes = summaries.escapes || rule == rule::Escape;
              report(at, rule, message, fix);
            },
            &fixes());
        check.run();
        summaries.gone = check.takeGone();
        checkOwnership(
            ast, *function, scratch,
            [this](clang::SourceLocation at, llvm::StringRef rule,
                   llvm::StringRef message, clang::SourceLocation noteAt,
                   llvm::StringRef note) {
              report(at, rule, message, note, noteAt);
            },
            summaries, &fixes());
        checkThreads(ast, *function, threads, facts, &threadReport, &fixes(),
                     out.get());
        checkThreadGlobals(*function, facts, threadReport, &fixes());
        checkTaggedUnions(ast, *function, typeReport(), &fixes());
        reportChecked(*function, before);
      }
    }
    owner.reset();
    reportObjects(ast, fixes());

    finishTypes(ast);
    finish();
  }

private:
  /// RFC 0054 §2.3: the marks of the unit's safe functions.
  std::unique_ptr<TypeMarks> typeMarks;
  /// The unit has been parsed, and every template instantiated.
  bool finishing = false;
  std::unique_ptr<UnfollowedChanges> changes;
  /// RFC 0058 §4.1: the library's structure, as its classes are defined.
  std::unique_ptr<LibraryStructure> structure;

  /// RFC 0041 amendment 29: the functions that take a format and do not say
  /// so, before the rules, which then read them as if they did. A format is
  /// compared with its arguments in the whole of a unit compiled as safe, its
  /// guarded functions too (RFC 0051 §4.4).
  /// RFC 0043, amendment 184: the functions that never return because of one
  /// that is defined after them, and those that other files may call.
  void findEndless(clang::ASTContext &ast) {
    std::vector<clang::FunctionDecl *> bodies;
    for (clang::Decl *each : ast.getTranslationUnitDecl()->decls())
      if (auto *function = llvm::dyn_cast<clang::FunctionDecl>(each);
          function != nullptr && function->doesThisDeclarationHaveABody() &&
          !ast.getSourceManager().isInSystemHeader(function->getLocation()))
        bodies.push_back(function);
    while (llvm::any_of(
        bodies, [](clang::FunctionDecl *each) { return inferNoReturn(*each); }))
      ;
    for (const clang::FunctionDecl *each : bodies)
      if (neverReturns(*each) && !saysNoReturn(*each) &&
          each->isExternallyVisible())
        fixes().neverReturns(*each);
  }

  void missingFormats(clang::ASTContext &ast) {
    llvm::erase_if(out->missingFormats, [&](const auto &each) {
      return !unitSafe && !safeToMark(*each.function) &&
             (!out->survey || exempt(*each.function));
    });
    for (const SafeUnit::MissingFormat &each : out->missingFormats) {
      owner = ownerOf(*each.function, !unitSafe && !safeToMark(*each.function));
      reportMissingFormat(
          ast, each,
          [this](clang::SourceLocation at, llvm::StringRef rule,
                 llvm::StringRef message,
                 llvm::StringRef fix) { report(at, rule, message, fix); },
          fixes());
    }
    owner.reset();
  }

  /// Whether `function`, or what it is in, says it is not safe.
  static bool exempt(const clang::FunctionDecl &function) {
    for (const clang::DeclContext *context = &function; context != nullptr;
         context = context->getParent())
      if (const auto *declaration = llvm::dyn_cast<clang::Decl>(context);
          declaration != nullptr &&
          (hasAnnotateAttr(*declaration, UnsafeAnnotation) ||
           hasAnnotateAttr(*declaration, GuardedAnnotation)))
        return true;
    return false;
  }

  [[nodiscard]] TypeRuleReport typeReport() {
    return [this](clang::SourceLocation at, llvm::StringRef rule,
                  const std::string &message,
                  const std::string &note) { report(at, rule, message, note); };
  }

  /// Whether a function the unit makes code for is safe (as `markPlaced`
  /// finds it in C++).
  [[nodiscard]] bool safeToMark(const clang::FunctionDecl &function) const {
    const clang::ASTContext &ast = function.getASTContext();
    const clang::SourceManager &sources = ast.getSourceManager();
    if (!function.doesThisDeclarationHaveABody() ||
        function.isDependentContext() ||
        sources.isInSystemHeader(function.getLocation()))
      return false;
    if (!ast.getLangOpts().CPlusPlus)
      return isSafe(function, sources);
    if (hasAnnotateAttr(function, UnsafeAnnotation) ||
        hasAnnotateAttr(function, GuardedAnnotation))
      return false;
    bool safe = unitSafe || inSafeFile(*out, sources, function.getLocation());
    for (const clang::DeclContext *context = &function; context != nullptr;
         context = context->getParent())
      if (const auto *declaration = llvm::dyn_cast<clang::Decl>(context);
          declaration != nullptr &&
          llvm::isa<clang::FunctionDecl, clang::CXXRecordDecl>(declaration) &&
          (hasAnnotateAttr(*declaration, SafeAnnotation) ||
           hasAnnotateAttr(*declaration, GuardedAnnotation)))
        return hasAnnotateAttr(*declaration, SafeAnnotation);
    return safe;
  }

  /// RFC 0054 §2.3: a safe function's checked forms are marked before its
  /// code is made.
  void markTypes(clang::FunctionDecl &function) {
    const clang::ASTContext &ast = function.getASTContext();
    if (!out->annotates ||
        ast.getSourceManager().isInSystemHeader(function.getLocation()))
      return;
    // (One that a template was instantiated to shares with the template what
    // does not depend on its arguments, and another may be made of it: a mark
    // there would be in that one's source. Its code is made at the end.)
    if (!finishing && function.getTemplateSpecializationKind() ==
                          clang::TSK_ImplicitInstantiation)
      return;
    const bool safe = safeToMark(function);
    if (safe && !ast.getLangOpts().CPlusPlus)
      findElementOwners(function);
    if (!typeMarks) {
      typeMarks = std::make_unique<TypeMarks>(function.getASTContext(), *out);
      if (compiler.hasSema())
        typeMarks->instantiate = [this](clang::CXXMethodDecl &method,
                                        clang::SourceLocation at) {
          clang::Sema &sema = compiler.getSema();
          sema.MarkFunctionReferenced(at, &method, /*MightBeOdrUse=*/true);
          // (What is pending may be done already, at the end of the unit.)
          if (!method.isDefined())
            sema.InstantiateFunctionDefinition(at, &method, /*Recursive=*/true);
        };
      if (compiler.hasSema())
        typeMarks->markVTable = [this](const clang::CXXRecordDecl &record,
                                       clang::SourceLocation at) {
          // (Sema takes the class by a pointer that is not `const`.)
          compiler.getSema().MarkVTableUsed(
              // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
              at, const_cast<clang::CXXRecordDecl *>(&record),
              /*DefinitionRequired=*/true);
        };
    }
    // RFC 0062: found in the code as it was written, marked after the rest.
    const bool follows = safe && out->fast && !ast.getLangOpts().CPlusPlus;
    if (follows) {
      if (!changes)
        changes = std::make_unique<UnfollowedChanges>(function.getASTContext(),
                                                      *out, *typeMarks);
      changes->find(function);
    }
    if (safe)
      typeMarks->mark(function);
    typeMarks->limitCalls(function, safe);
    if (follows)
      changes->mark(function);
  }

  /// Calls `then` with each function that a generic lambda became, which no
  /// walk over the program's text comes to, while it returns true.
  static bool forEachInstance(const clang::LambdaExpr &lambda,
                              llvm::function_ref<bool(clang::Decl *)> then) {
    const clang::FunctionTemplateDecl *made = lambda.getDependentCallOperator();
    if (made == nullptr)
      return true;
    const llvm::SmallVector<clang::FunctionDecl *, 4> instances(
        made->specializations());
    return llvm::all_of(instances, then);
  }

  /// After the rules: the marks again, those of the functions whose code is
  /// made at the unit's end, and the layouts of the unit's types.
  void finishTypes(clang::ASTContext &ast) {
    if (!out->annotates)
      return;
    finishing = true;
    if (!typeMarks)
      typeMarks = std::make_unique<TypeMarks>(ast, *out);
    if (changes)
      changes->decide();
    else if (ast.getLangOpts().CPlusPlus && out->fast)
      addCxxLeads(ast, *out);
    typeMarks->redo();
    for (const clang::Expr *member : out->starts)
      typeMarks->compare(*member);
    out->starts.clear();
    for (const clang::Expr *condition : out->drained)
      typeMarks->compare(*condition);
    out->drained.clear();
    for (const auto &[call, field] : out->dropped)
      typeMarks->compare(*call, *field);
    out->dropped.clear();
    for (const SafeUnit::EitherLink &pair : out->either)
      typeMarks->compare(pair);
    out->either.clear();
    for (const clang::BinaryOperator *assign : out->unlinks)
      typeMarks->compare(*assign);
    out->unlinks.clear();
    for (const clang::BinaryOperator *assign : out->gives)
      typeMarks->given(*assign);
    out->gives.clear();
    for (const clang::CallExpr *copy : out->closes)
      typeMarks->closes(*copy);
    out->closes.clear();
    for (const SafeUnit::Takes &each : out->takes)
      typeMarks->taken(each);
    out->takes.clear();
    for (const auto &[name, text] : out->alone)
      typeMarks->asks(*name, text);
    out->alone.clear();
    for (const SafeUnit::Lent &each : out->lent)
      typeMarks->apart(each);
    out->lent.clear();
    // (C++: the walk before the rules found the functions and the sites.)
    if (typeMarks->walked) {
      for (clang::FunctionDecl *function : typeMarks->found)
        markTypes(*function);
      typeMarks->findInside();
      return;
    }
    struct Functions final : CodeVisitor<Functions> {
      SafeChecker *checker = nullptr;
      // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
      [[nodiscard]] static bool shouldVisitTemplateInstantiations() {
        return true;
      }
      bool VisitFunctionDecl(clang::FunctionDecl *function) {
        checker->markTypes(*function);
        return true;
      }
      bool VisitLambdaExpr(clang::LambdaExpr *lambda) {
        return forEachInstance(
            *lambda, [this](clang::Decl *each) { return TraverseDecl(each); });
      }
      // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method,readability-make-member-function-const)
    } functions;
    functions.checker = this;
    functions.TraverseDecl(ast.getTranslationUnitDecl());
    typeMarks->collect();
    typeMarks->findInside();
  }

  clang::CompilerInstance &compiler;
  std::shared_ptr<SafeUnit> out;
  BranchHints hints;
  /// The statements that are read as several.
  std::vector<clang::SourceRange> joined;
  bool unitSafe;
  /// RFC 0047, amendment 25: the number of the lambda met last.
  unsigned lastLambda = 0;
  /// The library's functions that only this unit has.
  std::vector<const clang::FunctionDecl *> internals;
  std::set<std::pair<clang::SourceLocation::UIntTy, std::string>> reported;
  std::unique_ptr<Declarations> unitDeclarations;

  /// RFC 0042 §2: a safe unit's globals are initialized by constants
  /// whose counts the checker compares with their pointers' objects.
  /// (Surveyed, where no function is safe yet: each is in the file's way.)
  void checkGlobalInits(const clang::DeclContext *context,
                        clang::ASTContext &ast, bool surveyed) {
    auto reportTo = [this](clang::SourceLocation at, llvm::StringRef rule,
                           llvm::StringRef message, llvm::StringRef fix) {
      report(at, rule, message, fix);
    };
    std::function<void(const clang::Stmt *)> walk =
        [&](const clang::Stmt *statement) {
          if (statement == nullptr)
            return;
          if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(statement))
            if (const clang::RecordDecl *record =
                    list->getType()->getAsRecordDecl())
              checkCountedInit(ast, *list, *record, reportTo);
          // RFC 0054 §2: a global's initializer runs no check.
          if (const auto *cast = llvm::dyn_cast<clang::CastExpr>(statement);
              cast != nullptr && checkedConversion(*cast, ast))
            report(cast->getExprLoc(), rule::PointerCast,
                   "a conversion in a global's initializer is not checked",
                   "initialize the global with a pointer of its own type, or "
                   "convert where the pointer is used");
          for (const clang::Stmt *child : statement->children())
            walk(child);
        };
    for (const clang::Decl *declaration : context->decls()) {
      if (const auto *inner =
              llvm::dyn_cast<clang::LinkageSpecDecl>(declaration))
        checkGlobalInits(inner, ast, surveyed);
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(declaration);
      if (variable != nullptr && variable->hasGlobalStorage() &&
          variable->hasInit() &&
          !ast.getSourceManager().isInSystemHeader(variable->getLocation())) {
        const clang::PresumedLoc at =
            ast.getSourceManager().getPresumedLoc(variable->getLocation());
        if (surveyed)
          owner = {.name = variable->getName().str(),
                   .file = at.isValid() ? at.getFilename() : "",
                   .line = at.isValid() ? at.getLine() : 0,
                   .global = true,
                   .surveyed = true,
                   .function = nullptr};
        walk(variable->getInit());
        // RFC 0054 §3.2: the tag a global's initializer gives its union.
        checkTaggedExpression(ast, *variable->getInit(), typeReport());
        // RFC 0043 amendment 23: what takes and returns owners says so.
        checkGlobalOwners(
            ast, *variable,
            [this](clang::SourceLocation at, llvm::StringRef rule,
                   llvm::StringRef message, clang::SourceLocation noteAt,
                   llvm::StringRef note) {
              report(at, rule, message, note, noteAt);
            },
            &fixes());
        owner.reset();
      }
    }
  }

  /// RFC 0043 §11: each pointer field of the unit's structs, and its kind.
  void listFields(llvm::ArrayRef<const clang::RecordDecl *> records,
                  clang::ASTContext &ast) {
    const clang::SourceManager &sources = ast.getSourceManager();
    for (const clang::RecordDecl *record : records)
      for (const clang::FieldDecl *field : record->fields()) {
        clang::QualType type = field->getType();
        if (const auto *array = ast.getAsConstantArrayType(type))
          type = array->getElementType();
        if (!type->isPointerType() || type->isFunctionPointerType())
          continue;
        const auto annotations = annotationsOf(type, ast);
        const char *kind = "reference";
        if (hasAnnotation(annotations, OwnedAnnotation))
          kind = "owner";
        else if (hasAnnotation(annotations, BorrowedAnnotation))
          kind = "borrowed";
        const clang::PresumedLoc at =
            sources.getPresumedLoc(field->getLocation());
        std::string name = record->getName().str();
        if (name.empty())
          if (const clang::TypedefNameDecl *alias =
                  record->getTypedefNameForAnonDecl())
            name = alias->getName().str();
        out->fields.push_back({.record = name,
                               .field = field->getName().str(),
                               .kind = kind,
                               .file = at.isValid() ? at.getFilename() : "",
                               .line = at.isValid() ? at.getLine() : 0,
                               .sendable = false,
                               .shareable = false});
      }
  }

  /// An error that names its rule, with the note that says what to write
  /// (at `noteAt` when given: where the error's cause is). The first error
  /// of a compile says how to read the rule's explanation (RFC 0043 §12).
  /// RFC 0061 amendment 22: for the fixes of other files: no rule asks
  /// `function` for what its declaration does not say; a leak alone does not.
  void reportChecked(const clang::FunctionDecl &function, unsigned before) {
    if (unsettled == before && function.isExternallyVisible())
      fixes().report(fixes().factOf("checked", function));
  }

  void report(clang::SourceLocation at, llvm::StringRef rule,
              llvm::StringRef message, llvm::StringRef fix,
              clang::SourceLocation noteAt = {}) {
    // A macro may expand an argument twice (a fortified memcpy): once per
    // place in the file.
    const clang::SourceLocation file =
        at.isValid() ? compiler.getSourceManager().getFileLoc(at) : at;
    // RFC 0049 §1: the error as data, with its fixes.
    RuleError error;
    error.rule = rule.str();
    error.message = message.str();
    if (owner) {
      error.owner = owner->name;
      error.ownerFile = owner->file;
      error.ownerLine = owner->line;
      error.global = owner->global;
      error.surveyed = owner->surveyed;
    }
    const std::optional<FixPlanner::Note> fixed =
        fixes().attach(at, error, owner ? owner->function : nullptr);
    if (rule != "owner-leak" && !rule.starts_with(rule::Found))
      ++unsettled;
    // RFC 0056 §8: a found bound is listed, once for each place, with the
    // rule that `-fweavec-safe-bounds=declared` reports there.
    if (rule.consume_front(rule::Found)) {
      if (foundAt.emplace(file.getRawEncoding(), rule.str()).second)
        listFound(error, rule, fixes().boundTarget());
      return;
    }
    // Ownership's different errors at one place (two owners leaked at one
    // return) are each reported.
    const bool ownership =
        rule.starts_with("owner") || rule == "stale-borrow" ||
        rule == "call-alias" ||
        (rule == "escape" && compiler.getLangOpts().CPlusPlus);
    const std::pair<clang::SourceLocation::UIntTy, std::string> place(
        file.getRawEncoding(), rule.str() + (ownership ? message.str() : ""));
    // RFC 0047 §7: a surveyed function's errors are recorded, once each.
    if (owner && owner->surveyed) {
      if (surveyedAt.insert(place).second)
        out->errors.push_back(std::move(error));
      return;
    }
    if (!reported.insert(place).second)
      return;
    clang::DiagnosticsEngine &diagnostics = compiler.getDiagnostics();
    diagnostics.Report(
        at, diagnostics.getCustomDiagID(clang::DiagnosticsEngine::Error,
                                        "%0 [weavec-safe:%1]"))
        << message << rule;
    note(fixed, noteAt.isValid() ? noteAt : at, fix);
    if (owner)
      noteInstance(owner->function);
    ++printed;
    if (applies(error))
      ++printedFixes;
    out->errors.push_back(std::move(error));
    if (!explained && !out->check) {
      explained = true;
      diagnostics.Report(at, diagnostics.getCustomDiagID(
                                 clang::DiagnosticsEngine::Note,
                                 "'weavec explain %0' explains this rule"))
          << rule.str() + (compiler.getLangOpts().CPlusPlus ? " c++" : "");
    }
  }
  bool explained = false;
  /// RFC 0056 §8: one more place that needs a bound no declaration states:
  /// added to its declaration's entry of the unit's list (a local's whose
  /// value comes from no one declaration: its function's and its text's).
  void listFound(const RuleError &error, llvm::StringRef rule,
                 const std::optional<FixPlanner::Target> &target) {
    // What the message quotes: the pointer's text.
    const llvm::StringRef quoted =
        llvm::StringRef(error.message).split('\'').second.split('\'').first;
    FoundBound entry;
    if (target) {
      entry = {.declaration = target->declaration,
               .name = target->name,
               .of = target->of,
               .kind = target->kind,
               .file = target->file,
               .line = target->line,
               .column = target->column,
               .functions = {},
               .places = 0,
               .rules = {},
               .fixes = {}};
    } else {
      entry = {.declaration = "",
               .name = quoted.str(),
               .of = error.owner,
               .kind = "local",
               .file = error.file,
               .line = error.line,
               .column = error.column,
               .functions = {},
               .places = 0,
               .rules = {},
               .fixes = {}};
    }
    const std::string key =
        target ? entry.declaration
               : "\n" + error.ownerFile + "\n" + entry.of + "\n" + entry.name;
    const auto [at, added] =
        foundIndex.try_emplace(key, out->boundsFound.size());
    if (added)
      out->boundsFound.push_back(std::move(entry));
    FoundBound &listed = out->boundsFound[at->second];
    ++listed.places;
    if (!error.owner.empty() &&
        !llvm::is_contained(listed.functions, error.owner))
      listed.functions.push_back(error.owner);
    if (!llvm::is_contained(listed.rules, rule.str()))
      listed.rules.push_back(rule.str());
    for (const RuleFix &fix : error.fixes)
      if (llvm::none_of(listed.fixes, [&](const RuleFix &have) {
            return have.declaration == fix.declaration &&
                   have.aspect == fix.aspect && have.fact == fix.fact;
          }))
        listed.fixes.push_back(fix);
  }
  std::map<std::string, std::size_t> foundIndex;

  /// RFC 0049 §1: whose code the errors are in; the surveyed errors'
  /// places, each recorded once; the errors printed, and those with a fix.
  std::optional<ErrorOwner> owner;
  std::set<std::pair<clang::SourceLocation::UIntTy, std::string>> surveyedAt;
  /// The errors so far that ask a declaration for something (`reportChecked`).
  unsigned unsettled = 0;
  std::set<std::pair<clang::SourceLocation::UIntTy, std::string>> foundAt;
  unsigned printed = 0;
  unsigned printedFixes = 0;
  std::unique_ptr<FixPlanner> planner;

  FixPlanner &fixes() {
    if (!planner)
      planner = std::make_unique<FixPlanner>(
          compiler.getASTContext(),
          compiler.hasPreprocessor() ? &compiler.getPreprocessor() : nullptr);
    return *planner;
  }

  /// RFC 0049 §2: the note under an error: its fix, with its fix-its, or
  /// what the rule says to write.
  void note(const std::optional<FixPlanner::Note> &fixed,
            clang::SourceLocation at, llvm::StringRef text) {
    clang::DiagnosticsEngine &diagnostics = compiler.getDiagnostics();
    const unsigned id =
        diagnostics.getCustomDiagID(clang::DiagnosticsEngine::Note, "%0");
    if (!fixed) {
      diagnostics.Report(at, id) << text;
      return;
    }
    clang::DiagnosticBuilder builder = diagnostics.Report(fixed->at, id);
    builder << fixed->text;
    for (const auto &[place, inserted] : fixed->insertions)
      builder << clang::FixItHint::CreateInsertion(place, inserted);
    for (const clang::CharSourceRange &removed : fixed->removals)
      builder << clang::FixItHint::CreateRemoval(removed);
  }

  std::optional<InstanceMakers::Makers> instanceMakers;

  /// An error in an instance of a template may be the arguments' (a lambda
  /// that captures by reference, given to a pool): the note says which
  /// instance, and where it is made.
  void noteInstance(const clang::FunctionDecl *function) {
    while (function != nullptr && !function->isTemplateInstantiation())
      function = llvm::dyn_cast_or_null<clang::FunctionDecl>(
          function->getParentFunctionOrMethod());
    if (function == nullptr || function->getPrimaryTemplate() == nullptr ||
        function->getPointOfInstantiation().isInvalid())
      return;
    // (The instance that the program asks for, not one that this is made by.)
    for (unsigned depth = 0; depth < 8; ++depth) {
      if (!instanceMakers) {
        instanceMakers.emplace();
        InstanceMakers(*instanceMakers)
            .TraverseDecl(compiler.getASTContext().getTranslationUnitDecl());
      }
      const clang::FunctionDecl *maker =
          instanceMakers->lookup(function->getCanonicalDecl());
      if (maker == nullptr)
        break;
      function = maker;
    }
    std::string name;
    llvm::raw_string_ostream stream(name);
    function->getNameForDiagnostic(stream,
                                   compiler.getASTContext().getPrintingPolicy(),
                                   /*Qualified=*/true);
    clang::DiagnosticsEngine &diagnostics = compiler.getDiagnostics();
    diagnostics.Report(
        function->getPointOfInstantiation(),
        diagnostics.getCustomDiagID(clang::DiagnosticsEngine::Note,
                                    "in '%0', which this makes"))
        << name;
  }

  /// Whether 'weavec fix' writes a fix of `error` by itself: not a choice.
  static bool applies(const RuleError &error) {
    return llvm::any_of(
        error.fixes, [](const RuleFix &fix) { return fix.level != "choice"; });
  }

  /// RFC 0049 §1: a function as the owner of the errors in its code.
  ErrorOwner ownerOf(const clang::FunctionDecl &function, bool surveyed) {
    const clang::PresumedLoc at =
        compiler.getSourceManager().getPresumedLoc(function.getLocation());
    // (An operator or a lambda's call has no identifier.)
    return {.name = function.getQualifiedNameAsString(),
            .file = at.isValid() ? at.getFilename() : "",
            .line = at.isValid() ? at.getLine() : 0,
            .global = false,
            .surveyed = surveyed,
            .function = &function};
  }

  /// RFC 0049 §2, §5, §6: the closing note, what the unit says of the
  /// declarations other units want, and the files it read.
  void finish() {
    if (printedFixes != 0 && !out->check) {
      clang::DiagnosticsEngine &diagnostics = compiler.getDiagnostics();
      diagnostics.Report(diagnostics.getCustomDiagID(
          clang::DiagnosticsEngine::Note,
          "%0 of %1 errors carry a fix; 'weavec fix' applies them"))
          << printedFixes << printed;
    }
    // RFC 0057: the unit's contracts, as rows for the passes, and what its
    // code calls that it does not define.
    if (compiler.hasASTContext()) {
      ForeignRules foreign;
      foreign.tableOf = [this](const clang::FunctionDecl &function) {
        return declarationsFor(compiler.getASTContext()).tableOf(function);
      };
      foreign.report = [this](clang::SourceLocation at, llvm::StringRef rule,
                              llvm::StringRef message, llvm::StringRef fix) {
        report(at, rule, message, fix);
      };
      foreign.owner = [this](const clang::FunctionDecl *function,
                             bool surveyed) {
        owner = function == nullptr
                    ? std::nullopt
                    : std::optional(ownerOf(*function, surveyed));
      };
      foreign.fixes = &fixes();
      checkForeign(compiler.getASTContext(), *out, foreign);
      owner.reset();
    }
    fixes().evidence(out->wants, out->evidence);
    if (out->survey)
      fixes().places(out->evidence);
    if (out->survey || out->check) {
      fixes().files(out->files);
      fixes().looked(out->evidence);
    }
    // RFC 0051 §5: what the unit's safe code believes of the names it
    // shares, for the link to compare.
    if ((out->annotates || out->check) && compiler.hasASTContext())
      out->definitionRecord = recordDefinitions(compiler.getASTContext(), *out);
  }
  /// The definitions that are guarded, for the survey: with their index in
  /// the unit's definitions.
  std::vector<std::pair<const clang::FunctionDecl *, std::size_t>> guarded;

  Declarations &declarationsFor(clang::ASTContext &ast) {
    if (!unitDeclarations)
      unitDeclarations = std::make_unique<Declarations>(
          ast, compiler.getDiagnostics(),
          compiler.hasPreprocessor() ? &compiler.getPreprocessor() : nullptr,
          [this](clang::SourceLocation at, llvm::StringRef rule,
                 llvm::StringRef message,
                 llvm::StringRef fix) { report(at, rule, message, fix); });
    out->constantNamed = [this](llvm::StringRef name) {
      return unitDeclarations->constantNamed(name);
    };
    return *unitDeclarations;
  }

  /// RFC 0058 amendment 25: whether `function` is a constructor, with an
  /// argument, of an owner of the library that is one pointer wide and no
  /// container (which may store its elements too).
  [[nodiscard]] static bool
  makesOwnerOfOne(const clang::FunctionDecl &function) {
    const auto *made = llvm::dyn_cast<clang::CXXConstructorDecl>(&function);
    if (made == nullptr || made->getNumParams() == 0)
      return false;
    const clang::CXXRecordDecl *owner = made->getParent();
    clang::ASTContext &ast = function.getASTContext();
    return owner->hasAttr<clang::OwnerAttr>() &&
           owner->isCompleteDefinition() &&
           owner->lookup(&ast.Idents.get("value_type")).empty() &&
           ast.getTypeSize(ast.getCanonicalTagType(owner)) ==
               ast.getTypeSize(ast.VoidPtrTy);
  }

  /// RFC 0058 amendment 3: in a fast unit, the parameters of a library
  /// function that point to an object of the library: a pointer or a
  /// reference to a class of the library, which the function's template
  /// does not write as one of its type parameters (`vector &` in a member
  /// of `vector`, a node's pointer; not `const _Tp &` or `_Args &&...`).
  void markLibraryParameters(clang::FunctionDecl &function) {
    clang::ASTContext &ast = function.getASTContext();
    if (!ast.getLangOpts().CPlusPlus || !out->annotates || !out->fast ||
        ast.getTargetInfo().getPointerWidth(clang::LangAS::Default) != 64 ||
        !function.doesThisDeclarationHaveABody() ||
        function.isDependentContext() || !isLibrary(function))
      return;
    if (makesOwnerOfOne(function) &&
        !hasAnnotate(*function.getParamDecl(0), OwnerMadeAnnotation))
      function.getParamDecl(0)->addAttr(clang::AnnotateAttr::CreateImplicit(
          ast, OwnerMadeAnnotation, nullptr, 0));
    const clang::FunctionDecl *pattern =
        function.getTemplateInstantiationPattern();
    if (pattern != nullptr &&
        (pattern->getNumParams() != function.getNumParams() ||
         llvm::any_of(pattern->parameters(),
                      [](const clang::ParmVarDecl *each) {
                        return each->isParameterPack();
                      })))
      return;
    for (unsigned index = 0; index < function.getNumParams(); ++index) {
      clang::ParmVarDecl *parameter = function.getParamDecl(index);
      const clang::QualType type = parameter->getType().getCanonicalType();
      if ((!type->isPointerType() && !type->isReferenceType()) ||
          hasAnnotate(*parameter, LibraryObjectAnnotation))
        continue;
      const clang::CXXRecordDecl *record =
          type->getPointeeType()->getAsCXXRecordDecl();
      if (record == nullptr || !isLibrary(*record))
        continue;
      if (pattern != nullptr) {
        clang::QualType written =
            pattern->getParamDecl(index)->getType().getCanonicalType();
        if (written->isPointerType() || written->isReferenceType())
          written = written->getPointeeType().getCanonicalType();
        if (llvm::isa<clang::TemplateTypeParmType>(
                written.getUnqualifiedType().getTypePtr()))
          continue;
      }
      parameter->addAttr(clang::AnnotateAttr::CreateImplicit(
          ast, LibraryObjectAnnotation, nullptr, 0));
    }
  }

  /// RFC 0048 §5.1: the placed locals of a C++ function the unit makes
  /// code for (keptAddresses).
  void markPlaced(clang::FunctionDecl &function) {
    markLibraryParameters(function);
    clang::ASTContext &ast = function.getASTContext();
    const clang::SourceManager &sources = ast.getSourceManager();
    if (!ast.getLangOpts().CPlusPlus || !out->annotates ||
        !function.doesThisDeclarationHaveABody() ||
        function.isDependentContext() ||
        sources.isInSystemHeader(function.getLocation()))
      return;
    bool safe = unitSafe || inSafeFile(*out, sources, function.getLocation());
    for (const clang::DeclContext *context = &function; context != nullptr;
         context = context->getParent())
      if (const auto *declaration = llvm::dyn_cast<clang::Decl>(context);
          declaration != nullptr &&
          llvm::isa<clang::FunctionDecl, clang::CXXRecordDecl>(declaration) &&
          (hasAnnotateAttr(*declaration, SafeAnnotation) ||
           hasAnnotateAttr(*declaration, GuardedAnnotation))) {
        safe = hasAnnotateAttr(*declaration, SafeAnnotation);
        break;
      }
    keptAddresses(ast, function,
                  safe && !hasAnnotateAttr(function, UnsafeAnnotation),
                  nullptr);
  }

  bool isSafe(const clang::FunctionDecl &function,
              const clang::SourceManager &sources) const {
    if (hasAnnotateAttr(function, SafeAnnotation))
      return true;
    if (hasAnnotateAttr(function, GuardedAnnotation) ||
        hasAnnotateAttr(function, UnsafeAnnotation) ||
        function.hasAttr<clang::NoSanitizeAttr>() ||
        function.hasAttr<clang::DisableSanitizerInstrumentationAttr>() ||
        (!unitSafe && !inSafeFile(*out, sources, function.getLocation())))
      return false;
    return !sources.isInSystemHeader(function.getLocation());
  }

  /// RFC 0069 §3: a parameter that a function of `functions`, whose callers all
  /// see its body, keeps in the struct of another one is WEAVEC_KEPT_BY that
  /// one, as if it said so.
  void inferKeepers(clang::ASTContext &ast,
                    llvm::ArrayRef<const clang::FunctionDecl *> functions) {
    // (One that a parameter's declaration says is all: another is an error.)
    llvm::DenseSet<const clang::ParmVarDecl *> written;
    for (const clang::FunctionDecl *function : functions)
      for (unsigned i = 0; i < function->getNumParams(); ++i)
        if (keeperOf(*function, i, ast))
          written.insert(function->getParamDecl(i));
    for (bool changed = true; changed;) {
      changed = false;
      for (const clang::FunctionDecl *function : functions)
        for (const auto &[given, keeper] :
             FunctionCheck(
                 ast, *function, *out,
                 [](clang::SourceLocation, llvm::StringRef, llvm::StringRef,
                    llvm::StringRef) {},
                 nullptr)
                 .kept()) {
          const unsigned index = given->getFunctionScopeIndex();
          if (const std::optional<Keepers> says =
                  keeperOf(*function, index, ast);
              written.contains(function->getParamDecl(index)) ||
              (says &&
               (!says->known() || says->says(keeper->getFunctionScopeIndex()))))
            continue;
          changed = true;
          for (const clang::FunctionDecl *each : function->redecls())
            if (index < each->getNumParams())
              saysKept(
                  ast,
                  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
                  *const_cast<clang::ParmVarDecl *>(each->getParamDecl(index)),
                  // (A declaration may have other names.)
                  nameFor(*each, *keeper));
        }
    }
  }

  /// What `declaration` calls the parameter `of`, of the definition.
  static llvm::StringRef nameFor(const clang::FunctionDecl &declaration,
                                 const clang::ParmVarDecl &of) {
    const unsigned index = of.getFunctionScopeIndex();
    const llvm::StringRef own = index < declaration.getNumParams()
                                    ? parameterName(declaration, index)
                                    : llvm::StringRef();
    return own.empty() ? of.getName() : own;
  }

  /// Gives the type of `parameter` WEAVEC_KEPT_BY(`keeper`).
  static void saysKept(clang::ASTContext &ast, clang::ParmVarDecl &parameter,
                       llvm::StringRef keeper) {
    const clang::QualType type = parameter.getType();
    clang::Expr *argument = clang::StringLiteral::Create(
        ast, keeper, clang::StringLiteralKind::Ordinary, false,
        ast.getStringLiteralArrayType(ast.CharTy,
                                      static_cast<unsigned>(keeper.size())),
        parameter.getLocation());
    const auto *made = clang::AnnotateTypeAttr::Create(
        ast, KeptByAnnotation, &argument, 1,
        clang::SourceRange(parameter.getLocation()));
    parameter.setType(ast.getQualifiedType(
        ast.getAttributedType(clang::attr::AnnotateType,
                              type.getUnqualifiedType(),
                              type.getUnqualifiedType(), made),
        type.getLocalQualifiers()));
  }

  /// Gives what `parameter` points to WEAVEC_BORROWED, or takes it away: gives
  /// it the type `type`.
  static clang::QualType saysLent(clang::ASTContext &ast,
                                  const clang::ParmVarDecl &parameter) {
    const clang::QualType type = parameter.getType();
    const clang::QualType held = type->getPointeeType();
    const auto *made = clang::AnnotateTypeAttr::Create(
        ast, BorrowedAnnotation, nullptr, 0,
        clang::SourceRange(parameter.getLocation()));
    const clang::QualType lent = ast.getQualifiedType(
        ast.getAttributedType(clang::attr::AnnotateType,
                              held.getUnqualifiedType(),
                              held.getUnqualifiedType(), made),
        held.getLocalQualifiers());
    return ast.getQualifiedType(ast.getPointerType(lent),
                                type.getLocalQualifiers());
  }

  /// RFC 0072 §4: a parameter of a function whose callers all see its body says
  /// that it only borrows the pointers it points to, if the body keeps none of
  /// them: as if WEAVEC_BORROWED were written. For one that others call,
  /// `lends` has it, for the fix where one of them is called without.
  void inferLent(clang::ASTContext &ast) {
    const clang::SourceManager &sources = ast.getSourceManager();
    struct Candidate {
      const clang::FunctionDecl *function = nullptr;
      const clang::ParmVarDecl *parameter = nullptr;
      std::vector<clang::QualType> types;
      bool own = false;
      bool lent = true;
    };
    std::vector<Candidate> candidates;
    for (const clang::Decl *declaration :
         ast.getTranslationUnitDecl()->decls()) {
      const auto *function = llvm::dyn_cast<clang::FunctionDecl>(declaration);
      if (function == nullptr || !function->doesThisDeclarationHaveABody() ||
          sources.isInSystemHeader(function->getLocation()))
        continue;
      const bool surveyed = out->survey && !exempt(*function) &&
                            !hasAnnotateAttr(*function, UnsafeAnnotation);
      if (!surveyed && !isSafe(*function, sources))
        continue;
      const bool own = function->getStorageClass() == clang::SC_Static ||
                       llvm::all_of(function->redecls(), [&](const auto *each) {
                         return inSourceFile(sources, each->getLocation());
                       });
      for (const clang::ParmVarDecl *parameter : function->parameters()) {
        const clang::QualType type = parameter->getType();
        const clang::QualType held =
            type->isPointerType() ? type->getPointeeType() : clang::QualType();
        if (held.isNull() || !held->isPointerType() ||
            held->isFunctionPointerType() ||
            hasAnnotation(annotationsOf(held, ast), BorrowedAnnotation) ||
            hasAnnotation(annotationsOf(held, ast), OwnedAnnotation) ||
            hasAnnotation(annotationsOf(held, ast), EscapesAnnotation) ||
            hasAnnotation(annotationsOf(type, ast), EscapesAnnotation) ||
            hasAnnotation(annotationsOf(type, ast), OwnedAnnotation))
          continue;
        Candidate &made = candidates.emplace_back();
        made.function = function;
        made.parameter = parameter;
        made.own = own;
        for (const clang::FunctionDecl *each : function->redecls())
          made.types.push_back(
              each->getParamDecl(parameter->getFunctionScopeIndex())
                  ->getType());
      }
    }
    if (candidates.empty())
      return;
    const auto gives = [&](Candidate &candidate, bool lent) {
      candidate.lent = lent;
      std::size_t at = 0;
      for (const clang::FunctionDecl *each : candidate.function->redecls()) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        auto *parameter = const_cast<clang::ParmVarDecl *>(
            each->getParamDecl(candidate.parameter->getFunctionScopeIndex()));
        const clang::QualType type = candidate.types[at++];
        parameter->setType(type);
        if (lent)
          parameter->setType(saysLent(ast, *parameter));
      }
    };
    const auto settle = [&] {
      for (bool changed = true; changed;) {
        changed = false;
        const clang::FunctionDecl *last = nullptr;
        Origins kept;
        for (Candidate &candidate : candidates) {
          if (!candidate.lent)
            continue;
          if (candidate.function != last) {
            last = candidate.function;
            kept = FunctionCheck(
                       ast, *last, *out,
                       [](clang::SourceLocation, llvm::StringRef,
                          llvm::StringRef, llvm::StringRef) {},
                       nullptr)
                       .leaked();
          }
          if (kept.contains(candidate.parameter)) {
            gives(candidate, false);
            changed = true;
          }
        }
      }
    };
    for (Candidate &candidate : candidates)
      gives(candidate, true);
    settle();
    // (What only a header can say is not taken as said.)
    for (Candidate &candidate : candidates)
      if (candidate.lent && !candidate.own) {
        out->lends.insert(lentKey(*candidate.parameter));
        fixes().report(fixes().factOf("lends", *candidate.parameter));
        gives(candidate, false);
      }
    settle();
  }

  /// RFC 0041, amendment 24: a safe function declared nowhere but in this
  /// file, whose callers all see its body, needs no annotation to return
  /// what it borrows: its parameter is `lifetimebound`, as if it said so.
  /// (A unit that declares it by hand without it does not link: RFC 0051.) So
  /// is a `static` one of a file that this one includes.
  void inferLifetimes(clang::ASTContext &ast) {
    const clang::SourceManager &sources = ast.getSourceManager();
    std::vector<const clang::FunctionDecl *> open;
    std::vector<const clang::FunctionDecl *> keepers;
    for (const clang::Decl *declaration : ast.getTranslationUnitDecl()->decls())
      if (const auto *function =
              llvm::dyn_cast<clang::FunctionDecl>(declaration);
          function != nullptr && function->doesThisDeclarationHaveABody() &&
          (isSafe(*function, sources) ||
           // (Surveyed, as if it were safe.)
           (out->survey && !exempt(*function) &&
            !hasAnnotateAttr(*function, UnsafeAnnotation) &&
            !sources.isInSystemHeader(function->getLocation()))) &&
          (function->getStorageClass() == clang::SC_Static ||
           llvm::all_of(function->redecls(), [&](const auto *each) {
             return inSourceFile(sources, each->getLocation());
           }))) {
        const clang::QualType result = function->getReturnType();
        if (result->isPointerType() || result->isRecordType())
          open.push_back(function);
        if (function->getNumParams() > 1 &&
            llvm::any_of(function->parameters(), [&](const auto *each) {
              return each->getType()->isPointerType() &&
                     (holdsBorrowed(each->getType()->getPointeeType(), ast) ||
                      lendsElements(each->getType(), ast) ||
                      ownsBorrowed(each->getType()->getPointeeType(), ast));
            }))
          keepers.push_back(function);
      }
    inferKeepers(ast, keepers);
    // (A function may return what another one it calls does.)
    for (bool changed = true; changed;) {
      changed = false;
      for (const clang::FunctionDecl *function : open)
        for (const clang::ParmVarDecl *parameter :
             FunctionCheck(
                 ast, *function, *out,
                 [](clang::SourceLocation, llvm::StringRef, llvm::StringRef,
                    llvm::StringRef) {},
                 nullptr)
                 .returned()) {
          if (parameter->hasAttr<clang::LifetimeBoundAttr>())
            continue;
          changed = true;
          const unsigned index = parameter->getFunctionScopeIndex();
          for (const clang::FunctionDecl *each : function->redecls())
            if (index < each->getNumParams())
              // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
              const_cast<clang::ParmVarDecl *>(each->getParamDecl(index))
                  ->addAttr(clang::LifetimeBoundAttr::CreateImplicit(ast));
        }
    }
    // Amendment 45: what says so, by its body, of no more than the blocks that
    // an object owns: `take(struct pool *p WEAVEC_LIFETIMEBOUND, …)`.
    for (bool changed = true; changed;) {
      changed = false;
      for (const clang::FunctionDecl *function : open) {
        if (!function->getReturnType()->isPointerType())
          continue;
        const auto within = FunctionCheck(
                                ast, *function, *out,
                                [](clang::SourceLocation, llvm::StringRef,
                                   llvm::StringRef, llvm::StringRef) {},
                                nullptr)
                                .returned();
        for (const clang::ParmVarDecl *parameter : function->parameters())
          if (parameter->hasAttr<clang::LifetimeBoundAttr>() &&
              parameter->getType()->isPointerType() &&
              !llvm::is_contained(within, parameter))
            changed = out->intoBlocks
                          .insert(function->getCanonicalDecl()->getParamDecl(
                              parameter->getFunctionScopeIndex()))
                          .second ||
                      changed;
      }
    }
  }

  void collect(const clang::DeclContext *context, clang::ASTContext &ast,
               Declarations &declarations,
               std::vector<const clang::FunctionDecl *> &safe,
               std::vector<const clang::RecordDecl *> &records) {
    for (const clang::Decl *declaration : context->decls()) {
      if (const auto *inner =
              llvm::dyn_cast<clang::LinkageSpecDecl>(declaration)) {
        collect(inner, ast, declarations, safe, records);
        continue;
      }
      if (const auto *record = llvm::dyn_cast<clang::RecordDecl>(declaration);
          record != nullptr && record->isThisDeclarationADefinition() &&
          !ast.getSourceManager().isInSystemHeader(record->getLocation()))
        records.push_back(record);
      if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(declaration);
          variable != nullptr && !ast.getLangOpts().CPlusPlus &&
          !ast.getSourceManager().isInSystemHeader(variable->getLocation()))
        checkConditions(variable->getType(), variable->getLocation(), ast,
                        [this](clang::SourceLocation at, llvm::StringRef rule,
                               llvm::StringRef message, llvm::StringRef fix) {
                          report(at, rule, message, fix);
                        });
      const auto *function = llvm::dyn_cast<clang::FunctionDecl>(declaration);
      if (function == nullptr || function->getName().empty())
        continue;
      // RFC 0057 §3.1: a function with a contract is what its contract
      // says, read once, where the contract is.
      if (const clang::FunctionDecl *contract = contractDeclaration(*function);
          contract != nullptr && contract != function)
        continue;
      const FunctionBounds table = declarations.tableOf(*function);
      const bool annotated =
          table.result.bounded() ||
          llvm::any_of(table.parameters, [](const PointerBounds &p) {
            return p.bounded() || p.escapes || p.lifetimeBound ||
                   p.ownedIf != 0;
          });
      const bool definesSafe = function->doesThisDeclarationHaveABody() &&
                               isSafe(*function, ast.getSourceManager());
      // RFC 0042 §6, §5: the table knows every function the unit
      // declares (single results' sizes), and which are safe elsewhere.
      if (!annotated && !definesSafe &&
          !out->functions.contains(function->getName()))
        out->functions[function->getName()] = table;

      const auto earlier = annotatedAt.find(function->getName());
      if (earlier != annotatedAt.end()) {
        // Every declaration with bounds, and a safe definition, says what
        // the first said: the table, the entry's checks and the body's
        // rules would otherwise each read a different one.
        if ((annotated || definesSafe) &&
            !out->functions[function->getName()].sameBounds(table))
          reportMismatch(*function, *earlier->second);
      } else if (annotated) {
        FunctionBounds &entry = out->functions[function->getName()];
        const bool wasSafe = entry.safe;
        entry = table;
        entry.safe = wasSafe;
        annotatedAt[function->getName()] = function;
      } else if (definesSafe) {
        out->functions[function->getName()] = table;
      }
      if (definesSafe)
        safe.push_back(function);
      if (function->doesThisDeclarationHaveABody() &&
          !ast.getSourceManager().isInSystemHeader(function->getLocation())) {
        define(*function, definesSafe, ast.getSourceManager());
        if (!definesSafe && out->definitions.back().tier == "guarded")
          guarded.emplace_back(function, out->definitions.size() - 1);
      }
      if (!function->doesThisDeclarationHaveABody() &&
          hasAnnotateAttr(*function, SafeAnnotation))
        out->functions[function->getName()].declaredTyped = true;
    }
  }

  /// RFC 0042 §10: the function's tier, for the ledger.
  void define(const clang::FunctionDecl &function, bool safeFunction,
              const clang::SourceManager &sources) {
    const char *tier = "guarded";
    if (safeFunction)
      tier = "safe";
    else if (hasAnnotateAttr(function, UnsafeAnnotation) ||
             function.hasAttr<clang::NoSanitizeAttr>() ||
             function.hasAttr<clang::DisableSanitizerInstrumentationAttr>())
      tier = "unsafe";
    const clang::PresumedLoc at =
        sources.getPresumedLoc(function.getLocation());
    const auto owned = [&](clang::QualType type) {
      return type->isPointerType() &&
             hasAnnotation(annotationsOf(type, function.getASTContext()),
                           OwnedAnnotation);
    };
    out->definitions.push_back(
        {.name = function.getName().str(),
         .tier = tier,
         .file = at.isValid() ? at.getFilename() : "",
         .line = at.isValid() ? at.getLine() : 0,
         .owns = owned(function.getReturnType()) ||
                 llvm::any_of(function.parameters(),
                              [&](const clang::ParmVarDecl *parameter) {
                                return owned(parameter->getType());
                              }),
         .starts = 0,
         .locks = false,
         .sends = false,
         .handlers = safeFunction ? 0 : countHandlers(function),
         .adapter = !safeFunction && convertsAndCalls(function)});
  }

  void reportMismatch(const clang::FunctionDecl &function,
                      const clang::FunctionDecl &earlier) {
    clang::DiagnosticsEngine &diagnostics = compiler.getDiagnostics();
    const std::string name = function.getName().str();
    RuleError error;
    error.rule = rule::BadAnnotation.str();
    error.message = "this declaration of '" + name +
                    "' gives its pointers other bounds than an earlier one";
    // RFC 0049 (C2): what one declaration says, written on the other.
    const std::optional<FixPlanner::Note> fixed =
        fixes().attach(function.getLocation(), error, nullptr);
    const std::optional<FixPlanner::Note> agreed =
        fixes().agree(earlier, function, error);
    diagnostics.Report(
        function.getLocation(),
        diagnostics.getCustomDiagID(clang::DiagnosticsEngine::Error,
                                    "%0 [weavec-safe:%1]"))
        << error.message << rule::BadAnnotation;
    note(agreed ? agreed : fixed, earlier.getLocation(),
         "write the same bounds (WEAVEC_COUNTED_BY, WEAVEC_ESCAPES, "
         "WEAVEC_LIFETIMEBOUND and the rest) on every declaration of '" +
             name + "', as here");
    ++printed;
    if (applies(error))
      ++printedFixes;
    out->errors.push_back(std::move(error));
  }

  /// Each function's first declaration with bounds.
  llvm::StringMap<const clang::FunctionDecl *> annotatedAt;
};

} // namespace

std::unique_ptr<clang::ASTConsumer>
createSafeChecker(clang::CompilerInstance &compiler,
                  std::shared_ptr<SafeUnit> out, bool unitSafe) {
  return std::make_unique<SafeChecker>(compiler, std::move(out), unitSafe);
}

} // namespace weavec::frontend
