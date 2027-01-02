//===- SafeFix.cpp - The fixes of the rules' errors -----------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0049 §1–§5. A rule that reports an error says what it wants of a
// declaration (a bound, that a parameter is kept, that a global is
// `const`); the planner turns the want into fixes. A certain fix states
// what the function with the error already does. A likely fix states a
// fact the uses of the declaration agree on, each use read inside the one
// function it is in (§3.2): a library call that pairs the pointer with a
// count (E1), a comparison that bounds its index (E2) or the pointer
// itself (E3), a byte tested against zero (E4), constant indices (E5), a
// bound that flows in or out (E6), a result that is always one parameter
// (E7). Uses that disagree make a choice, which is printed and never
// written. A fix is source text and nothing else: what it inserts is an
// annotation the rules then check as one a person wrote.
//
//===----------------------------------------------------------------------===//

#include "CodeVisitor.h"
#include "SafeCheckImpl.h"
#include "SafeCxxKinds.h"
#include "SafeTypes.h"
#include "SafeValues.h"
#include "weavec/Core/LibrarySpec.h"
#include "weavec/Frontend/Collector.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "clang/AST/ExprCXX.h"
#include "clang/AST/ParentMap.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Stmt.h"
#include "clang/AST/TypeLoc.h"
#include "clang/Analysis/CFG.h"
#include "clang/Basic/CharInfo.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Lex/Lexer.h"
#include "clang/Lex/Preprocessor.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/FormatVariadic.h"
#include "llvm/Support/Path.h"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace weavec::frontend {

namespace {

/// A fact a fix states (§3.2): a bound and what counts or ends it, or one
/// of the other annotations.
struct Fact {
  /// `counted_by`, `sized_by`, `ended_by`, `null_terminated`,
  /// `null_terminated_or_null`, `escapes`, `borrowed`, `const`,
  /// `lifetimebound`, `owned`, `drops`.
  std::string kind;
  /// What counts or ends it: a name or a constant.
  std::string name;
  /// The name is the function's parameter of this index (renamed in each
  /// declaration of the function).
  int parameter = -1;
  /// `owned`: of the pointers behind this many others or arrays.
  unsigned depth = 0;
  /// `owned`: of this parameter (-1: the result) of the functions that the
  /// declaration points to.
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::optional<int> signature = {};

  [[nodiscard]] std::string str() const {
    return (name.empty() ? kind : kind + "(" + name + ")") +
           std::string(depth, '*') +
           (signature ? "#" + std::to_string(*signature) : "");
  }
  bool operator<(const Fact &other) const { return str() < other.str(); }
};

} // namespace

/// The macro of a fact, with its argument.
static std::string macroOf(const Fact &fact, const std::string &name) {
  std::string macro = "WEAVEC_" + llvm::StringRef(fact.kind).upper();
  if (fact.kind == "const")
    return "const";
  return fact.name.empty() ? macro : macro + "(" + name + ")";
}

namespace {

/// What one use of a declaration says, and where.
struct Clue {
  Fact fact;
  std::string why;
  /// Weak evidence (set from a literal) counts only without strong.
  bool weak = false;
  /// What the allocation behind it has: a comparison or a call bounds what
  /// is read, which may be less, so this alone counts when there is any.
  bool exact = false;
};

/// A fix as planned: the data, and the note's place and insertions.
struct Planned {
  RuleFix fix;
  clang::SourceLocation at;
  std::vector<std::pair<clang::SourceLocation, std::string>> insertions;
  /// RFC 0051 §4.1: the characters a removal takes out.
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::vector<clang::CharSourceRange> removals = {};
  /// What the note says to write.
  std::string what;
};

} // namespace

struct FixPlanner::Impl {
  clang::ASTContext &ast;
  const clang::SourceManager &sources;
  const clang::Preprocessor *preprocessor;
  /// What the unit reports for the fixes of others.
  std::set<std::string> reported;
  /// The functions found never to return, which other files may call.
  std::vector<const clang::FunctionDecl *> endless;
  /// What the unit says of the objects of a collected heap.
  std::vector<RuleFix> collected;
  struct Pending {
    clang::SourceLocation at;
    Want want;
  };
  std::optional<Pending> pending;
  /// RFC 0056 §8: the declaration the want taken last asked a bound of.
  std::optional<FixPlanner::Target> boundWanted;

  Impl(clang::ASTContext &ast, const clang::Preprocessor *preprocessor)
      : ast(ast), sources(ast.getSourceManager()), preprocessor(preprocessor) {}

  //===--------------------------------------------------------------------===//
  // Declarations, their keys and their uses
  //===--------------------------------------------------------------------===//

  /// The declaration a fix is written on: a template's for an
  /// instantiation's, the first of a function's.
  static const clang::Decl *pattern(const clang::Decl *declaration) {
    if (declaration == nullptr)
      return nullptr;
    if (const auto *field = llvm::dyn_cast<clang::FieldDecl>(declaration)) {
      const auto *record =
          llvm::dyn_cast<clang::CXXRecordDecl>(field->getParent());
      const clang::CXXRecordDecl *from =
          record == nullptr ? nullptr
                            : record->getTemplateInstantiationPattern();
      if (from != nullptr && from != record)
        for (const clang::FieldDecl *each : from->fields())
          if (each->getName() == field->getName())
            return each;
      return field;
    }
    if (const auto *parameter =
            llvm::dyn_cast<clang::ParmVarDecl>(declaration)) {
      const auto *function =
          llvm::dyn_cast<clang::FunctionDecl>(parameter->getDeclContext());
      if (function == nullptr)
        return parameter;
      const auto *first = llvm::cast<clang::FunctionDecl>(pattern(function));
      const unsigned index = parameter->getFunctionScopeIndex();
      // (`A &&...args`: each of them is written there.)
      if (first != function->getFirstDecl())
        for (const clang::ParmVarDecl *each : first->parameters())
          if (each->isParameterPack() &&
              each->getName() == parameter->getName())
            return each;
      return index < first->getNumParams() ? first->getParamDecl(index)
                                           : parameter;
    }
    if (const auto *function =
            llvm::dyn_cast<clang::FunctionDecl>(declaration)) {
      const clang::FunctionDecl *from =
          function->getTemplateInstantiationPattern();
      return (from != nullptr ? from : function)->getFirstDecl();
    }
    if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(declaration)) {
      const clang::VarDecl *from = variable->getTemplateInstantiationPattern();
      return (from != nullptr ? from : variable)->getFirstDecl();
    }
    if (const auto *record = llvm::dyn_cast<clang::CXXRecordDecl>(declaration))
      if (const clang::CXXRecordDecl *from =
              record->getTemplateInstantiationPattern())
        return from;
    return declaration;
  }

  /// The absolute path of a location's file.
  std::string path(clang::SourceLocation at) const {
    return absolutePath(sources, at);
  }

  std::string where(clang::SourceLocation at) const {
    at = sources.getExpansionLoc(at);
    return path(at) + ":" + std::to_string(sources.getSpellingLineNumber(at)) +
           ":" + std::to_string(sources.getSpellingColumnNumber(at));
  }

  /// A declaration's key, which edits do not move: its file and its
  /// qualified name; a function's with its type (overloads), a
  /// parameter's with its position, a static local's with its function's.
  std::string key(const clang::Decl *declaration) const {
    declaration = pattern(declaration);
    const auto named = [&](const clang::NamedDecl *each) {
      std::string name = each->getQualifiedNameAsString();
      if (const auto *function = llvm::dyn_cast<clang::FunctionDecl>(each))
        name += "|" + function->getType().getCanonicalType().getAsString(
                          ast.getPrintingPolicy());
      return name;
    };
    std::string name;
    if (const auto *parameter =
            llvm::dyn_cast<clang::ParmVarDecl>(declaration)) {
      const auto *function =
          llvm::dyn_cast<clang::FunctionDecl>(parameter->getDeclContext());
      name = (function == nullptr ? std::string() : named(function)) + "#" +
             std::to_string(parameter->getFunctionScopeIndex());
    } else if (const auto *variable =
                   llvm::dyn_cast<clang::VarDecl>(declaration);
               variable != nullptr && variable->isStaticLocal()) {
      const auto *function = llvm::dyn_cast<clang::FunctionDecl>(
          variable->getParentFunctionOrMethod());
      name = (function == nullptr ? std::string() : named(function)) +
             "::" + variable->getName().str();
    } else if (variable != nullptr && variable->isLocalVarDecl()) {
      // Which of the function's variables of that name.
      const auto *function = llvm::dyn_cast<clang::FunctionDecl>(
          variable->getParentFunctionOrMethod());
      unsigned index = 0;
      if (function != nullptr)
        for (const clang::Decl *each : function->decls()) {
          if (each == variable)
            break;
          const auto *other = llvm::dyn_cast<clang::VarDecl>(each);
          index += other != nullptr &&
                           other->getDeclName() == variable->getDeclName()
                       ? 1
                       : 0;
        }
      name = (function == nullptr ? std::string() : named(function)) +
             "::" + variable->getName().str() + "@" + std::to_string(index);
    } else if (const auto *each =
                   llvm::dyn_cast<clang::NamedDecl>(declaration)) {
      name = named(each);
    }
    return (shared(declaration) ? std::string()
                                : path(declaration->getLocation())) +
           "|" + name;
  }

  /// A C function or global (or its parameter) that other units may declare
  /// too, each in a file of its own: the same one in all of them.
  bool shared(const clang::Decl *declaration) const {
    if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(declaration))
      declaration =
          llvm::dyn_cast<clang::FunctionDecl>(parameter->getDeclContext());
    if (const auto *function =
            llvm::dyn_cast_or_null<clang::FunctionDecl>(declaration))
      return function->isExternallyVisible() &&
             (!ast.getLangOpts().CPlusPlus || function->isExternC());
    const auto *variable = llvm::dyn_cast_or_null<clang::VarDecl>(declaration);
    return variable != nullptr && variable->hasGlobalStorage() &&
           variable->isExternallyVisible() &&
           (!ast.getLangOpts().CPlusPlus || variable->isExternC());
  }

  /// RFC 0061 §2: where an annotation goes in each of the unit's declarations
  /// of what other units may declare too (`@`, in the text to insert):
  /// `place`, behind as many pointers as there are `*`.
  /// RFC 0043, amendment 184: what says of `function` that it never returns, on
  /// each of its declarations. An error of another file asks for it.
  void sayEndless(const clang::FunctionDecl &function,
                  std::vector<RuleFix> &out) const {
    const std::string written = "__attribute__((noreturn))";
    RuleFix fix;
    fix.level = "certain";
    fix.declaration = key(&function);
    fix.name = function.getNameAsString();
    fix.aspect = "noreturn";
    fix.fact = "noreturn";
    fix.text = "declare '" + fix.name + "' with '" + written + "'";
    // (A definition after a declaration has it from there.)
    for (const clang::FunctionDecl *each : function.redecls()) {
      const clang::SourceLocation at = each->getBeginLoc();
      if (sources.isInSystemHeader(at) || at.isMacroID())
        return;
      if (each->getPreviousDecl() == nullptr ||
          sources.getFileID(at) != sources.getFileID(function.getLocation()))
        fix.edits.push_back({.file = path(at),
                             .offset = sources.getFileOffset(at),
                             .text = written + " "});
    }
    out.push_back(std::move(fix));
  }

  void places(std::vector<RuleFix> &out) {
    const auto put = [&](const clang::Decl *declared, clang::TypeLoc type) {
      for (unsigned depth = 0; depth < 3; ++depth) {
        const auto at = sigil(type, *declared, depth);
        Insertions insertions;
        if (!at || !after(*at, "@", insertions))
          break;
        RuleFix place;
        place.declaration = key(declared);
        place.aspect = "place" + std::string(depth, '*');
        for (const auto &[where, text] : insertions)
          place.edits.push_back({.file = path(where),
                                 .offset = sources.getFileOffset(where),
                                 .text = text,
                                 .needsInclude = !defined(where)});
        out.push_back(std::move(place));
      }
    };
    const std::function<void(const clang::DeclContext *)> visit =
        [&](const clang::DeclContext *context) {
          for (const clang::Decl *each : context->decls()) {
            if (const auto *linkage =
                    llvm::dyn_cast<clang::LinkageSpecDecl>(each)) {
              visit(linkage);
              continue;
            }
            if (!shared(each) || each->isImplicit() ||
                !each->getLocation().isFileID() ||
                sources.isInSystemHeader(each->getLocation()))
              continue;
            if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each)) {
              if (variable->getTypeSourceInfo() != nullptr)
                put(each, variable->getTypeSourceInfo()->getTypeLoc());
              continue;
            }
            const auto *function = llvm::cast<clang::FunctionDecl>(each);
            const clang::FunctionTypeLoc type = function->getFunctionTypeLoc();
            if (type.isNull())
              continue;
            put(function, type.getReturnLoc());
            for (const clang::ParmVarDecl *parameter : function->parameters())
              if (parameter->getTypeSourceInfo() != nullptr)
                put(parameter, parameter->getTypeSourceInfo()->getTypeLoc());
          }
        };
    visit(ast.getTranslationUnitDecl());
  }

  /// A name a note gives a declaration: `Class::member`, `f`'s `p`.
  static std::string nameOf(const clang::Decl *declaration) {
    const auto *named = llvm::dyn_cast<clang::NamedDecl>(declaration);
    if (named == nullptr)
      return "";
    if (const auto *field = llvm::dyn_cast<clang::FieldDecl>(named)) {
      // (`typedef struct { … } Parser;`: by the name it has.)
      const clang::RecordDecl *record = field->getParent();
      const clang::TypedefNameDecl *alias =
          record->getName().empty() ? record->getTypedefNameForAnonDecl()
                                    : nullptr;
      return (alias != nullptr ? alias->getName() : record->getName()).str() +
             "::" + field->getName().str();
    }
    return named->getNameAsString();
  }

  struct Use {
    const clang::FunctionDecl *function;
    const clang::Expr *expression;
  };
  bool indexed = false;
  llvm::DenseMap<const clang::Decl *, std::vector<Use>> uses;
  std::vector<const clang::FunctionDecl *> definitions;
  llvm::DenseMap<const clang::FunctionDecl *, std::unique_ptr<clang::ParentMap>>
      parentMaps;
  /// A constructor's initializers, by their expression.
  /// The arguments that calls have the value of (RFC 0043 amendment 326).
  mutable llvm::DenseMap<const clang::CallExpr *, const clang::Expr *>
      handedBack;
  llvm::DenseMap<const clang::Expr *, const clang::CXXCtorInitializer *>
      initializers;

  /// Every use of a parameter, a member or a global in the unit's
  /// functions (instantiations included), by the declaration a fix names.
  void index() {
    if (indexed)
      return;
    indexed = true;
    struct Visitor final : CodeVisitor<Visitor> {
      Impl *impl = nullptr;
      // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
      [[nodiscard]] static bool shouldVisitTemplateInstantiations() {
        return true;
      }
      // Nothing a system header declares is the program's to annotate.
      bool TraverseDecl(clang::Decl *declaration) {
        if (declaration != nullptr &&
            !llvm::isa<clang::TranslationUnitDecl>(declaration) &&
            isLibrary(*declaration))
          return true;
        return clang::RecursiveASTVisitor<Visitor>::TraverseDecl(declaration);
      }
      // The uses are collected from each body below; the walk goes no
      // further into it.
      static bool TraverseStmt(clang::Stmt * /*statement*/) { return true; }
      bool VisitFunctionDecl(clang::FunctionDecl *function) {
        if (!function->doesThisDeclarationHaveABody() ||
            function->isDependentContext() || isLibrary(*function))
          return true;
        impl->definitions.push_back(function);
        const auto add = [&](const clang::Stmt *statement, const auto &self) {
          if (statement == nullptr)
            return;
          const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(statement);
          if (named != nullptr && llvm::isa<clang::VarDecl>(named->getDecl()))
            impl->uses[pattern(named->getDecl())].push_back(
                {.function = function, .expression = named});
          const auto *member = llvm::dyn_cast<clang::MemberExpr>(statement);
          if (member != nullptr &&
              llvm::isa<clang::FieldDecl>(member->getMemberDecl()))
            impl->uses[pattern(member->getMemberDecl())].push_back(
                {.function = function, .expression = member});
          for (const clang::Stmt *child : statement->children())
            self(child, self);
        };
        if (const auto *constructor =
                llvm::dyn_cast<clang::CXXConstructorDecl>(function))
          for (const clang::CXXCtorInitializer *each : constructor->inits())
            if (each->isWritten()) {
              impl->initializers[each->getInit()] = each;
              add(each->getInit(), add);
            }
        add(function->getBody(), add);
        return true;
      }
      // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
    } visitor;
    visitor.impl = this;
    visitor.TraverseDecl(ast.getTranslationUnitDecl());
  }

  clang::ParentMap &parents(const clang::FunctionDecl *function) {
    std::unique_ptr<clang::ParentMap> &map = parentMaps[function];
    if (!map) {
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      map = std::make_unique<clang::ParentMap>(
          const_cast<clang::Stmt *>(function->getBody()));
      if (const auto *constructor =
              llvm::dyn_cast<clang::CXXConstructorDecl>(function))
        for (const clang::CXXCtorInitializer *each : constructor->inits())
          if (each->isWritten())
            map->addStmt(each->getInit());
    }
    return *map;
  }

  /// The expression around `expression` that is not a cast or parentheses,
  /// and whether a cast on the way tests the pointer against null.
  const clang::Stmt *climb(const clang::FunctionDecl *function,
                           const clang::Expr *&expression, bool *tested) {
    const clang::ParentMap &map = parents(function);
    const clang::Stmt *up = map.getParent(expression);
    while (up != nullptr && (llvm::isa<clang::ParenExpr>(up) ||
                             llvm::isa<clang::ImplicitCastExpr>(up))) {
      if (const auto *cast = llvm::dyn_cast<clang::ImplicitCastExpr>(up);
          cast != nullptr && tested != nullptr &&
          cast->getCastKind() == clang::CK_PointerToBoolean)
        *tested = true;
      expression = llvm::cast<clang::Expr>(up);
      up = map.getParent(up);
    }
    return up;
  }

  //===--------------------------------------------------------------------===//
  // What a declaration is wanted of, from an expression
  //===--------------------------------------------------------------------===//

  /// The declaration a pointer's value comes from: a parameter, a member, a
  /// global, a function's result; a local's, through what it is given.
  const clang::Decl *origin(const clang::Expr *expression,
                            const clang::FunctionDecl *function,
                            unsigned depth = 0) {
    if (expression == nullptr || depth > 6)
      return nullptr;
    const clang::Expr *e = expression->IgnoreParenImpCasts();
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
        op != nullptr && op->isIncrementDecrementOp())
      return origin(op->getSubExpr(), function, depth + 1);
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (op->isAdditiveOp() || op->isCompoundAssignmentOp())
        return origin(op->getLHS()->getType()->isPointerType() ? op->getLHS()
                                                               : op->getRHS(),
                      function, depth + 1);
      if (op->getOpcode() == clang::BO_Assign)
        return origin(op->getLHS(), function, depth + 1);
    }
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
      return llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      return callee != nullptr && !isLibrary(*callee) ? callee : nullptr;
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    if (variable == nullptr)
      return nullptr;
    if (llvm::isa<clang::ParmVarDecl>(variable) || !variable->hasLocalStorage())
      return variable;
    if (function == nullptr)
      return nullptr;
    LocalValues values;
    localValues(function->getBody(), values);
    const clang::Decl *found = nullptr;
    for (const clang::Expr *value : values[variable]) {
      const clang::Decl *each = origin(value, function, depth + 1);
      if (each == nullptr || (found != nullptr && found != each))
        return nullptr;
      found = each;
    }
    return found;
  }

  //===--------------------------------------------------------------------===//
  // Evidence (§3.2)
  //===--------------------------------------------------------------------===//

  /// Whether `count` can be written in `target`'s declaration (a name or a
  /// constant): beside a member, a member of the same object as `use`;
  /// beside a parameter or a result, a parameter of the function (or, for
  /// a member function's result, a member of its object).
  std::optional<Fact> admissible(const clang::Expr *count,
                                 const clang::Expr *use,
                                 const clang::Decl *target,
                                 const clang::FunctionDecl *function,
                                 llvm::StringRef kind) const {
    if (count == nullptr)
      return std::nullopt;
    const clang::Expr *e = count->IgnoreParenImpCasts();
    if (const auto *cast = llvm::dyn_cast<clang::ExplicitCastExpr>(e))
      e = cast->getSubExpr()->IgnoreParenImpCasts();
    const bool pointer = kind == "ended_by";
    if (!pointer && !e->isValueDependent() &&
        llvm::isa<clang::IntegerLiteral>(e)) {
      clang::Expr::EvalResult result;
      // (`if (i < 0) p[-i]`: a test of a sign.)
      if (e->EvaluateAsInt(result, ast) &&
          result.Val.getInt().isStrictlyPositive() && !global(target))
        return Fact{.kind = kind.str(),
                    .name = std::to_string(wordOf(result.Val.getInt())),
                    .parameter = -1};
      return std::nullopt;
    }
    if (pointer != e->getType()->isPointerType())
      return std::nullopt;
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      const auto *parameter =
          llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
      const auto *used =
          llvm::dyn_cast<clang::DeclRefExpr>(use->IgnoreParenImpCasts());
      if (parameter == nullptr || parameter->getDeclContext() != function ||
          (used != nullptr && used->getDecl() == parameter) ||
          pattern(parameter) == target || parameter->getName().empty())
        return std::nullopt;
      const bool besideParameter = llvm::isa<clang::ParmVarDecl>(target);
      const bool besideResult = llvm::isa<clang::FunctionDecl>(target);
      if (!besideParameter && !besideResult)
        return std::nullopt;
      return Fact{.kind = kind.str(),
                  .name = parameter->getName().str(),
                  .parameter =
                      static_cast<int>(parameter->getFunctionScopeIndex())};
    }
    const auto *member = llvm::dyn_cast<clang::MemberExpr>(e);
    const auto *field =
        member == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::FieldDecl>(member->getMemberDecl());
    if (field == nullptr)
      return std::nullopt;
    if (const auto *targetField = llvm::dyn_cast<clang::FieldDecl>(target)) {
      const auto *used =
          llvm::dyn_cast<clang::MemberExpr>(use->IgnoreParenImpCasts());
      if (used == nullptr || pattern(field) == target ||
          pattern(field)->getDeclContext() !=
              pattern(targetField)->getDeclContext() ||
          !sameObject(used->getBase(), member->getBase()))
        return std::nullopt;
      return Fact{
          .kind = kind.str(), .name = field->getName().str(), .parameter = -1};
    }
    // A member function's result counted by a member of its object.
    if (llvm::isa<clang::FunctionDecl>(target) &&
        llvm::isa<clang::CXXThisExpr>(member->getBase()->IgnoreParenImpCasts()))
      return Fact{
          .kind = kind.str(), .name = field->getName().str(), .parameter = -1};
    return std::nullopt;
  }

  /// A global (or static) variable: what counts it is a constant alone.
  static bool global(const clang::Decl *target) {
    return llvm::isa<clang::VarDecl>(target) &&
           !llvm::isa<clang::ParmVarDecl>(target);
  }

  /// Whether two member accesses' bases are one object: `this`, or one
  /// variable.
  static bool sameObject(const clang::Expr *a, const clang::Expr *b) {
    a = a->IgnoreParenImpCasts();
    b = b->IgnoreParenImpCasts();
    if (llvm::isa<clang::CXXThisExpr>(a) && llvm::isa<clang::CXXThisExpr>(b))
      return true;
    // (`parts[i].out[k]` under `k < parts[i].n`.)
    if (const auto *one = llvm::dyn_cast<clang::ArraySubscriptExpr>(a),
        *other = llvm::dyn_cast<clang::ArraySubscriptExpr>(b);
        one != nullptr && other != nullptr) {
      const auto *left =
          llvm::dyn_cast<clang::DeclRefExpr>(one->getIdx()->IgnoreParenCasts());
      const auto *right = llvm::dyn_cast<clang::DeclRefExpr>(
          other->getIdx()->IgnoreParenCasts());
      return left != nullptr && right != nullptr &&
             left->getDecl() == right->getDecl() &&
             sameObject(one->getBase(), other->getBase());
    }
    const auto *left = llvm::dyn_cast<clang::DeclRefExpr>(a);
    const auto *right = llvm::dyn_cast<clang::DeclRefExpr>(b);
    return left != nullptr && right != nullptr &&
           left->getDecl() == right->getDecl();
  }

  /// The bound a declaration states, as a fact.
  std::optional<Fact> stated(const clang::QualType type) const {
    for (const TypeAnnotation &annotation : annotationsOf(type, ast)) {
      llvm::StringRef kind = annotation.name;
      if (!kind.consume_front("weavec."))
        continue;
      if (kind == "counted_by" || kind == "sized_by" || kind == "ended_by" ||
          kind == "null_terminated" || kind == "null_terminated_or_null" ||
          kind == "counted_by_or_null")
        return Fact{
            .kind = kind.str(), .name = annotation.argument, .parameter = -1};
    }
    return std::nullopt;
  }

  /// The argument of a call for a callee's parameter named `name`.
  static const clang::Expr *
  argumentNamed(const clang::FunctionDecl &callee,
                llvm::ArrayRef<const clang::Expr *> arguments,
                llvm::StringRef name) {
    for (unsigned i = 0; i < callee.getNumParams() && i < arguments.size(); ++i)
      if (callee.getParamDecl(i)->getName() == name)
        return arguments[i];
    return nullptr;
  }

  /// The `n` of `n * sizeof(T)`, for elements of the type `T`.
  static const clang::Expr *countOfElements(const clang::Expr &size,
                                            clang::QualType pointee) {
    const auto *times =
        llvm::dyn_cast<clang::BinaryOperator>(size.IgnoreParenImpCasts());
    if (times == nullptr || times->getOpcode() != clang::BO_Mul ||
        pointee.isNull() || pointee->isIncompleteType())
      return nullptr;
    for (const auto &[one, other] :
         {std::pair(times->getLHS(), times->getRHS()),
          std::pair(times->getRHS(), times->getLHS())}) {
      const auto *trait = llvm::dyn_cast<clang::UnaryExprOrTypeTraitExpr>(
          one->IgnoreParenImpCasts());
      if (trait != nullptr && trait->getKind() == clang::UETT_SizeOf &&
          clang::ASTContext::hasSameUnqualifiedType(trait->getTypeOfArgument(),
                                                    pointee))
        return other;
    }
    return nullptr;
  }

  /// The bound that a parameter which states none needs, as its function uses
  /// it: a count that is another parameter.
  llvm::DenseMap<const clang::Decl *, std::optional<Fact>> needs;
  std::optional<Fact> needed(const clang::FunctionDecl &callee,
                             unsigned index) {
    const clang::FunctionDecl *definition = callee.getDefinition();
    if (definition == nullptr || index >= definition->getNumParams() ||
        ast.getLangOpts().CPlusPlus)
      return std::nullopt;
    const clang::ParmVarDecl *parameter = definition->getParamDecl(index);
    // (None while it is being found: functions that call each other.)
    const auto [at, added] = needs.try_emplace(parameter);
    if (!added)
      return at->second;
    const Evidence found = gather(parameter);
    const std::vector<Clue> decided = decide(found, parameter);
    if (decided.size() != 1 || decided.front().fact.kind != "counted_by" ||
        uncovered(decided.front(), found) != 0 ||
        llvm::none_of(definition->parameters(),
                      [&](const clang::ParmVarDecl *each) {
                        return each->getName() == decided.front().fact.name;
                      }))
      return std::nullopt;
    return needs[parameter] = decided.front().fact;
  }

  /// E1, E4, E6: a use that is argument `index` of a call.
  void argument(const clang::FunctionDecl &callee,
                llvm::ArrayRef<const clang::Expr *> arguments, unsigned index,
                const clang::Expr *use, const clang::Decl *target,
                const clang::FunctionDecl *function, clang::SourceLocation at,
                std::vector<Clue> &clues) {
    const std::string line =
        " at line " + std::to_string(sources.getExpansionLineNumber(at));
    const std::string calls = "'" + callee.getNameAsString() + "'";
    const clang::QualType pointee = use->getType()->isPointerType()
                                        ? use->getType()->getPointeeType()
                                        : clang::QualType();
    const bool bytes = !pointee.isNull() && !pointee->isIncompleteType() &&
                       ast.getTypeSizeInChars(pointee).getQuantity() == 1;
    const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&callee);
    if (isLibrary(callee) && method != nullptr) {
      // RFC 0047 §1.3: a library class's counted arguments.
      const std::string member = llvm::isa<clang::CXXConstructorDecl>(method)
                                     ? method->getParent()->getNameAsString()
                                     : method->getNameAsString();
      for (const core::ArgumentBound &bound :
           core::LibrarySpec::shipped().argumentBounds(
               CxxKinds::qualifiedName(*method->getParent()), member))
        if (bound.pointer == index && bound.count < arguments.size())
          if (auto fact =
                  admissible(arguments[bound.count], use, target, function,
                             bound.ended ? "ended_by" : "counted_by"))
            clues.push_back(
                {.fact = *fact,
                 .why = llvm::formatv("'{0}' is its {1} in the call to {2}{3}",
                                      fact->name, bound.ended ? "end" : "count",
                                      calls, line)
                            .str(),
                 .weak = false});
      return;
    }
    if (isLibrary(callee) || callee.isExternC()) {
      const auto match =
          libraryRowOf(callee, static_cast<unsigned>(arguments.size()));
      if (!match || match->entry == nullptr ||
          index >= match->entry->params.size())
        return;
      const core::LibraryParam &param = match->entry->params[index];
      // A fortified call by the name the program wrote.
      const std::string row = "'" + match->entry->name + "'";
      if (param.string && !pointee.isNull() && pointee->isAnyCharacterType())
        clues.push_back(
            {.fact = {.kind = "null_terminated", .name = "", .parameter = -1},
             .why = "it is passed to " + row + line,
             .weak = false});
      if (!param.bytes || param.bytes->kind != core::LibTerm::Kind::Argument ||
          param.bytes->arg >= arguments.size())
        return;
      const clang::Expr *size = arguments[param.bytes->arg];
      // (`memcpy(to, from, n * sizeof *to)`)
      const clang::Expr *elements = countOfElements(*size, pointee);
      const auto fact = admissible(
          elements == nullptr ? size : elements, use, target, function,
          bytes || elements != nullptr ? "counted_by" : "sized_by");
      if (fact)
        clues.push_back({.fact = *fact,
                         .why = "'" + fact->name +
                                "' is its count in the call to " + row + line,
                         .weak = false});
      return;
    }
    // A project function's parameter that states a bound.
    if (index >= callee.getNumParams())
      return;
    std::optional<Fact> given = stated(callee.getParamDecl(index)->getType());
    // (Or that its own uses show it to need.)
    if (!given)
      given = needed(callee, index);
    if (!given)
      return;
    if (given->name.empty()) {
      clues.push_back(
          {.fact = {.kind = given->kind, .name = "", .parameter = -1},
           .why = "it is passed for '" +
                  callee.getParamDecl(index)->getName().str() + "' of " +
                  calls + line,
           .weak = false});
      return;
    }
    const clang::FunctionDecl *defined = callee.getDefinition();
    if (auto fact =
            admissible(argumentNamed(defined == nullptr ? callee : *defined,
                                     arguments, given->name),
                       use, target, function, given->kind))
      clues.push_back({.fact = *fact,
                       .why = "'" + fact->name +
                              "' is its count in the call "
                              "to " +
                              calls + line,
                       .weak = false});
  }

  /// E2: the comparisons that guard `inside` (an index of the pointer,
  /// the variable `index`) in its function.
  void guarded(const clang::Stmt *inside, const clang::VarDecl *index,
               const clang::Expr *use, const clang::Decl *target,
               const clang::FunctionDecl *function, std::vector<Clue> &clues) {
    const clang::ParentMap &map = parents(function);
    const auto compare = [&](const clang::Expr *condition, const auto &self) {
      if (condition == nullptr)
        return;
      const auto *op = llvm::dyn_cast<clang::BinaryOperator>(
          condition->IgnoreParenImpCasts());
      if (op == nullptr)
        return;
      if (op->getOpcode() == clang::BO_LAnd) {
        self(op->getLHS(), self);
        self(op->getRHS(), self);
        return;
      }
      const auto names = [&](const clang::Expr *side) {
        const auto *named =
            llvm::dyn_cast<clang::DeclRefExpr>(side->IgnoreParenImpCasts());
        return named != nullptr && named->getDecl() == index;
      };
      const clang::Expr *bound = nullptr;
      if ((op->getOpcode() == clang::BO_LT ||
           op->getOpcode() == clang::BO_NE) &&
          names(op->getLHS()))
        bound = op->getRHS();
      else if ((op->getOpcode() == clang::BO_GT ||
                op->getOpcode() == clang::BO_NE) &&
               names(op->getRHS()))
        bound = op->getLHS();
      if (bound != nullptr)
        if (auto fact = admissible(bound, use, target, function, "counted_by"))
          clues.push_back(
              {.fact = *fact,
               .why = "'" + fact->name + "' bounds its index at line " +
                      std::to_string(
                          sources.getExpansionLineNumber(op->getExprLoc())),
               .weak = false});
    };
    for (const clang::Stmt *child = inside, *up = map.getParent(inside);
         up != nullptr; child = up, up = map.getParent(up)) {
      if (const auto *loop = llvm::dyn_cast<clang::ForStmt>(up);
          loop != nullptr && child == loop->getBody())
        compare(loop->getCond(), compare);
      else if (const auto *whileLoop = llvm::dyn_cast<clang::WhileStmt>(up);
               whileLoop != nullptr && child == whileLoop->getBody())
        compare(whileLoop->getCond(), compare);
      else if (const auto *branch = llvm::dyn_cast<clang::IfStmt>(up);
               branch != nullptr && child == branch->getThen())
        compare(branch->getCond(), compare);
      else if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(up);
               op != nullptr && op->getOpcode() == clang::BO_LAnd &&
               child == op->getRHS())
        compare(op->getLHS(), compare);
      else if (const auto *choice =
                   llvm::dyn_cast<clang::ConditionalOperator>(up);
               choice != nullptr && child == choice->getTrueExpr())
        compare(choice->getCond(), compare);
    }
  }

  /// Whether `function` steps `variable` forward (`++`, `+=`) and never
  /// back.
  static bool forward(const clang::FunctionDecl *function,
                      const clang::ValueDecl *variable) {
    bool ahead = false;
    bool back = false;
    const auto visit = [&](const clang::Stmt *statement, const auto &self) {
      if (statement == nullptr)
        return;
      const clang::Expr *stepped = nullptr;
      bool up = false;
      if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(statement);
          op != nullptr && op->isIncrementDecrementOp()) {
        stepped = op->getSubExpr();
        up = op->isIncrementOp();
      } else if (const auto *assign =
                     llvm::dyn_cast<clang::BinaryOperator>(statement);
                 assign != nullptr &&
                 (assign->getOpcode() == clang::BO_AddAssign ||
                  assign->getOpcode() == clang::BO_SubAssign)) {
        stepped = assign->getLHS();
        up = assign->getOpcode() == clang::BO_AddAssign;
      }
      if (const auto *named = stepped == nullptr
                                  ? nullptr
                                  : llvm::dyn_cast<clang::DeclRefExpr>(
                                        stepped->IgnoreParenImpCasts());
          named != nullptr && named->getDecl() == variable)
        (up ? ahead : back) = true;
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    visit(function->getBody(), visit);
    return ahead && !back;
  }

  /// Whether `condition` is (a conjunct of) a loop's condition.
  bool loops(const clang::FunctionDecl *function,
             const clang::Stmt *condition) {
    const clang::ParentMap &map = parents(function);
    const clang::Stmt *child = condition;
    for (const clang::Stmt *up = map.getParent(child); up != nullptr;
         child = up, up = map.getParent(up)) {
      if (const auto *loop = llvm::dyn_cast<clang::ForStmt>(up))
        return child == loop->getCond();
      if (const auto *loop = llvm::dyn_cast<clang::WhileStmt>(up))
        return child == loop->getCond();
      if (const auto *loop = llvm::dyn_cast<clang::DoStmt>(up))
        return child == loop->getCond();
      const auto *op = llvm::dyn_cast<clang::BinaryOperator>(up);
      if (!llvm::isa<clang::ParenExpr, clang::ImplicitCastExpr>(up) &&
          (op == nullptr || op->getOpcode() != clang::BO_LAnd))
        return false;
    }
    return false;
  }

  /// E4: whether a byte read through the pointer is tested against zero.
  bool testsZero(const clang::FunctionDecl *function, const clang::Expr *read) {
    if (!read->getType()->isAnyCharacterType())
      return false;
    const clang::Stmt *up = climb(function, read, nullptr);
    if (const auto *op = llvm::dyn_cast_or_null<clang::BinaryOperator>(up);
        op != nullptr && op->isEqualityOp()) {
      const clang::Expr *other =
          op->getLHS()->IgnoreParenImpCasts() == read->IgnoreParenImpCasts()
              ? op->getRHS()
              : op->getLHS();
      clang::Expr::EvalResult result;
      return !other->isValueDependent() && other->EvaluateAsInt(result, ast) &&
             result.Val.getInt() == 0;
    }
    if (const auto *op = llvm::dyn_cast_or_null<clang::UnaryOperator>(up))
      return op->getOpcode() == clang::UO_LNot;
    // `while (*p)`: read as a condition.
    return llvm::isa_and_nonnull<clang::WhileStmt, clang::IfStmt,
                                 clang::ForStmt, clang::DoStmt>(up) ||
           (llvm::isa_and_nonnull<clang::BinaryOperator>(up) &&
            llvm::cast<clang::BinaryOperator>(up)->isLogicalOp());
  }

  /// Whether that test ends a loop, as one for the end of a string does.
  bool loopsToZero(const clang::FunctionDecl *function,
                   const clang::Expr *read) {
    const clang::Stmt *up = climb(function, read, nullptr);
    return llvm::isa_and_nonnull<clang::WhileStmt, clang::ForStmt,
                                 clang::DoStmt>(up) ||
           (up != nullptr && loops(function, up));
  }

  /// The value given to member `count` of `object`'s object in `function`
  /// (its initializer, or an assignment).
  static const clang::Expr *givenTo(const clang::FunctionDecl *function,
                                    llvm::StringRef count,
                                    const clang::Expr *object) {
    // (Null: the function's own object.)
    const bool own = object == nullptr || llvm::isa<clang::CXXThisExpr>(
                                              object->IgnoreParenImpCasts());
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(function))
      for (const clang::CXXCtorInitializer *each : constructor->inits())
        if (each->isWritten() && each->getMember() != nullptr &&
            each->getMember()->getName() == count && own)
          return each->getInit();
    const clang::Expr *found = nullptr;
    const auto visit = [&](const clang::Stmt *statement, const auto &self) {
      if (statement == nullptr || found != nullptr)
        return;
      if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(statement);
          op != nullptr && op->getOpcode() == clang::BO_Assign)
        if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(
                op->getLHS()->IgnoreParenImpCasts());
            member != nullptr && member->getMemberDecl()->getName() == count &&
            (own ? llvm::isa<clang::CXXThisExpr>(
                       member->getBase()->IgnoreParenImpCasts())
                 : sameObject(member->getBase(), object)))
          found = op->getRHS();
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    visit(function->getBody(), visit);
    return found;
  }

  /// E6: a use stored where a bound is declared (`place`), whose count is
  /// given beside it in the same function.
  void storedInto(const clang::ValueDecl *place, const clang::Expr *object,
                  const clang::Expr *use, const clang::Decl *target,
                  const clang::FunctionDecl *function, clang::SourceLocation at,
                  std::vector<Clue> &clues) {
    const std::optional<Fact> given = stated(place->getType());
    if (!given)
      return;
    const std::string line =
        " at line " + std::to_string(sources.getExpansionLineNumber(at));
    if (given->name.empty()) {
      clues.push_back(
          {.fact = *given,
           .why = "it is stored in '" + place->getName().str() + "'" + line,
           .weak = false});
      return;
    }
    if (const clang::Expr *count = object == nullptr
                                       ? nullptr
                                       : givenTo(function, given->name, object))
      if (auto fact = admissible(count, use, target, function, given->kind))
        clues.push_back({.fact = *fact,
                         .why = "'" + given->name + "' is set from '" +
                                fact->name + "' beside it" + line,
                         .weak = false});
  }

  /// E6: a member set from a value that states a bound: the member of the
  /// same object set from what counts that value.
  void setFrom(const clang::Expr *value, const clang::Expr *use,
               const clang::Decl *target, const clang::FunctionDecl *function,
               clang::SourceLocation at, std::vector<Clue> &clues) {
    const clang::Expr *e = value->IgnoreParenImpCasts();
    const std::string line =
        " at line " + std::to_string(sources.getExpansionLineNumber(at));
    if (llvm::isa<clang::StringLiteral>(e)) {
      clues.push_back(
          {.fact = {.kind = "null_terminated", .name = "", .parameter = -1},
           .why = "it is set from a string" + line,
           .weak = true});
      return;
    }
    const auto *used =
        llvm::dyn_cast<clang::MemberExpr>(use->IgnoreParenImpCasts());
    // `new T[n]` beside a member set from `n`.
    if (const auto *made = llvm::dyn_cast<clang::CXXNewExpr>(e);
        made != nullptr && made->isArray() && made->getArraySize() &&
        used != nullptr && llvm::isa<clang::FieldDecl>(target)) {
      const auto *size = llvm::dyn_cast<clang::DeclRefExpr>(
          (*made->getArraySize())->IgnoreParenImpCasts());
      for (const clang::FieldDecl *field :
           llvm::cast<clang::FieldDecl>(target)->getParent()->fields()) {
        const clang::Expr *count =
            size == nullptr
                ? nullptr
                : givenTo(function, field->getName(), used->getBase());
        const auto *counted = count == nullptr
                                  ? nullptr
                                  : llvm::dyn_cast<clang::DeclRefExpr>(
                                        count->IgnoreParenImpCasts());
        if (counted != nullptr && counted->getDecl() == size->getDecl())
          clues.push_back({.fact = {.kind = "counted_by",
                                    .name = field->getName().str(),
                                    .parameter = -1},
                           .why = "it is allocated with '" +
                                  size->getDecl()->getName().str() +
                                  "' elements and '" + field->getName().str() +
                                  "' set from it" + line,
                           .weak = false});
      }
      return;
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const auto *parameter =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
    if (parameter == nullptr || used == nullptr ||
        !llvm::isa<clang::FieldDecl>(target))
      return;
    const std::optional<Fact> given = stated(parameter->getType());
    if (!given)
      return;
    if (given->name.empty()) {
      clues.push_back(
          {.fact = *given,
           .why = "it is set from '" + parameter->getName().str() + "'" + line,
           .weak = false});
      return;
    }
    // The member set from the parameter that counts the value.
    const auto *record = llvm::cast<clang::FieldDecl>(target)->getParent();
    for (const clang::FieldDecl *field : record->fields()) {
      const clang::Expr *count =
          givenTo(function, field->getName(), used->getBase());
      const auto *counted = count == nullptr
                                ? nullptr
                                : llvm::dyn_cast<clang::DeclRefExpr>(
                                      count->IgnoreParenImpCasts());
      if (counted != nullptr && counted->getDecl()->getName() == given->name)
        clues.push_back({.fact = {.kind = given->kind,
                                  .name = field->getName().str(),
                                  .parameter = -1},
                         .why = "it is set from '" +
                                parameter->getName().str() + "' and '" +
                                field->getName().str() + "' from '" +
                                given->name + "'" + line,
                         .weak = false});
    }
  }

  /// What the uses of `target` say of its bound (§3.2), and whether one
  /// tests it against null.
  struct Evidence {
    std::vector<Clue> clues;
    bool null = false;
    /// E5: the highest constant index, and whether anything else indexes
    /// or steps it.
    std::int64_t highest = -1;
    bool other = false;
    /// RFC 0056 amendment 68: the line of a use that goes on from it by what
    /// no comparison bounds (`row + 2 * i`), which a count would have to cover.
    /// By what it goes on, and where.
    std::vector<std::pair<std::string, unsigned>> strays;
    /// A use writes through it, or hands it where it may be written: it is
    /// no string (safe code only reads one).
    bool written = false;
  };

  /// Whether `read` (a byte through the pointer) is written: assigned,
  /// stepped, or its address taken.
  bool writes(const clang::FunctionDecl *function, const clang::Expr *read) {
    const clang::Stmt *up = parents(function).getParentIgnoreParens(read);
    if (const auto *op = llvm::dyn_cast_or_null<clang::BinaryOperator>(up))
      return op->isAssignmentOp() && op->getLHS()->IgnoreParens() == read;
    if (const auto *op = llvm::dyn_cast_or_null<clang::UnaryOperator>(up))
      return op->isIncrementDecrementOp() ||
             op->getOpcode() == clang::UO_AddrOf;
    return false;
  }

  /// Whether `found` says of an index or an offset more than it did when it had
  /// `before` clues: that it is bounded, or that nothing here bounds it.
  void stray(const clang::Expr *index, std::size_t before,
             clang::SourceLocation at, Evidence &found) const {
    clang::Expr::EvalResult result;
    if (found.clues.size() != before || index->isValueDependent() ||
        index->EvaluateAsInt(result, ast))
      return;
    index = partOf(index);
    std::string name;
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(index))
      name = named->getNameInfo().getAsString();
    else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(index))
      name = member->getMemberNameInfo().getAsString();
    found.strays.emplace_back(name, sources.getExpansionLineNumber(at));
  }
  /// The value that `index` is no more than: `n` for `n / 2`, `n - 1`, and for
  /// a local that is made so.
  const clang::Expr *partOf(const clang::Expr *index) const {
    for (unsigned steps = 0; steps < 8; ++steps) {
      index = index->IgnoreParenCasts();
      if (const auto *part = llvm::dyn_cast<clang::BinaryOperator>(index);
          part != nullptr &&
          (part->getOpcode() == clang::BO_Sub ||
           part->getOpcode() == clang::BO_Div ||
           part->getOpcode() == clang::BO_Shr) &&
          part->getRHS()->isIntegerConstantExpr(ast)) {
        index = part->getLHS();
        continue;
      }
      // (`data[length++] = copy;`, after which `length` covers it.)
      if (const auto *step = llvm::dyn_cast<clang::UnaryOperator>(index);
          step != nullptr && step->isIncrementDecrementOp()) {
        index = step->getSubExpr();
        continue;
      }
      const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(index);
      const auto *local =
          named == nullptr ? nullptr
                           : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      if (local == nullptr || !local->isLocalVarDecl() ||
          local->getInit() == nullptr ||
          llvm::isa<clang::IntegerLiteral>(
              local->getInit()->IgnoreParenImpCasts()))
        return index;
      index = local->getInit();
    }
    return index;
  }
  /// `i` of `i` and of `i - 1`, which is below what `i` is.
  const clang::DeclRefExpr *indexOf(const clang::Expr *index) const {
    index = index->IgnoreParenImpCasts();
    if (const auto *less = llvm::dyn_cast<clang::BinaryOperator>(index);
        less != nullptr && less->getOpcode() == clang::BO_Sub &&
        less->getRHS()->isIntegerConstantExpr(ast))
      index = less->getLHS()->IgnoreParenImpCasts();
    return llvm::dyn_cast<clang::DeclRefExpr>(index);
  }

  void use(const clang::Expr *expression, const clang::Decl *target,
           const clang::FunctionDecl *function, bool pure, Evidence &found) {
    const clang::Expr *top = expression;
    bool tested = false;
    const clang::Stmt *up = climb(function, top, &tested);
    found.null = found.null || tested;
    const clang::SourceLocation at = expression->getExprLoc();
    if (up == nullptr) {
      // A constructor's initializer: what is set beside it counts it.
      const auto initializer = initializers.find(top);
      if (initializer != initializers.end() &&
          initializer->second->getMember() != nullptr)
        if (auto given = stated(initializer->second->getMember()->getType());
            given && !given->name.empty())
          if (const auto *constructor =
                  llvm::dyn_cast<clang::CXXConstructorDecl>(function))
            for (const clang::CXXCtorInitializer *each : constructor->inits())
              if (each->isWritten() && each->getMember() != nullptr &&
                  each->getMember()->getName() == given->name)
                if (auto fact = admissible(each->getInit(), expression, target,
                                           function, given->kind))
                  found.clues.push_back({.fact = *fact,
                                         .why = "'" + given->name +
                                                "' is set from '" + fact->name +
                                                "' beside it",
                                         .weak = false});
      return;
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(up)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();

      llvm::SmallVector<const clang::Expr *, 6> arguments;
      for (unsigned i = objectArguments(*call); i < call->getNumArgs(); ++i)
        arguments.push_back(call->getArg(i));
      for (unsigned i = 0; callee != nullptr && i < arguments.size(); ++i)
        if (arguments[i] == top)
          argument(*callee, arguments, i, expression, target, function, at,
                   found.clues);
      // (E5: what the callee reads is not known here.)
      found.other = true;
      return;
    }
    if (const auto *construct = llvm::dyn_cast<clang::CXXConstructExpr>(up)) {
      llvm::SmallVector<const clang::Expr *, 6> arguments(
          construct->arguments());
      for (unsigned i = 0; i < arguments.size(); ++i)
        if (arguments[i] == top && construct->getConstructor() != nullptr)
          argument(*construct->getConstructor(), arguments, i, expression,
                   target, function, at, found.clues);
      found.other = true;
      return;
    }
    if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(up);
        subscript != nullptr && subscript->getBase() == top) {
      clang::Expr::EvalResult result;
      const clang::Expr *index = subscript->getIdx();
      if (!index->isValueDependent() && index->EvaluateAsInt(result, ast)) {
        found.highest = std::max(found.highest, wordOf(result.Val.getInt()));
      } else {
        found.other = true;
        const std::size_t before = found.clues.size();
        if (const auto *named = indexOf(index); pure && named != nullptr)
          if (const auto *variable =
                  llvm::dyn_cast<clang::VarDecl>(named->getDecl()))
            guarded(subscript, variable, expression, target, function,
                    found.clues);
        stray(index, before, at, found);
      }
      found.written = found.written || writes(function, subscript);
      // (`data[4] != 0` looks at a byte of a record, and `colors[x] != 0` at a
      // number.)
      if (pure && !subscript->getIdx()->isIntegerConstantExpr(ast) &&
          testsZero(function, subscript) &&
          (clang::ASTContext::hasSameUnqualifiedType(subscript->getType(),
                                                     ast.CharTy) ||
           loopsToZero(function, subscript)))
        found.clues.push_back(
            {.fact = {.kind = "null_terminated", .name = "", .parameter = -1},
             .why = "a byte of it is tested against zero at line " +
                    std::to_string(sources.getExpansionLineNumber(at)),
             .weak = false});
      return;
    }
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(up)) {
      if (op->getOpcode() == clang::UO_Deref) {
        found.highest = std::max<std::int64_t>(found.highest, 0);
        found.written = found.written || writes(function, op);
        if (testsZero(function, op) &&
            (clang::ASTContext::hasSameUnqualifiedType(op->getType(),
                                                       ast.CharTy) ||
             loopsToZero(function, op)))
          found.clues.push_back(
              {.fact = {.kind = "null_terminated", .name = "", .parameter = -1},
               .why = "its byte is tested against zero at line " +
                      std::to_string(sources.getExpansionLineNumber(at)),
               .weak = false});
      } else if (op->isIncrementDecrementOp()) {
        found.other = true;
      } else if (op->getOpcode() == clang::UO_LNot) {
        found.null = true;
      }
      return;
    }
    const auto *op = llvm::dyn_cast<clang::BinaryOperator>(up);
    if (op == nullptr) {
      if (llvm::isa<clang::ReturnStmt>(up) &&
          function->getReturnType()->isPointerType())
        if (auto given = stated(function->getReturnType());
            given && given->name.empty())
          found.clues.push_back({.fact = *given,
                                 .why = "it is returned as '" +
                                        function->getNameAsString() +
                                        "''s result",
                                 .weak = false});
      return;
    }
    const clang::Expr *other =
        op->getLHS() == top ? op->getRHS() : op->getLHS();
    if (op->isAdditiveOp() || op->isCompoundAssignmentOp()) {
      found.other = true;
      const std::size_t before = found.clues.size();
      if (const auto *named = indexOf(other);
          pure && named != nullptr && op->getOpcode() == clang::BO_Add)
        if (const auto *variable =
                llvm::dyn_cast<clang::VarDecl>(named->getDecl()))
          guarded(op, variable, expression, target, function, found.clues);
      if (op->getOpcode() == clang::BO_Add)
        stray(other, before, at, found);
      return;
    }
    if (op->isComparisonOp()) {
      if (other->isNullPointerConstant(
              ast, clang::Expr::NPC_ValueDependentIsNotNull)) {
        found.null = true;
        return;
      }
      // E3: `p < e`, or `p != e` as a loop's condition; `p == q` is an
      // identity, not an end.
      const bool before = op->getLHS() == top;
      // Only a loop's condition: `if (end < begin) return` checks the
      // arguments, and `while (end != begin) *--end` walks backward.
      const auto *named =
          llvm::dyn_cast<clang::DeclRefExpr>(top->IgnoreParenImpCasts());
      // (A cursor kept in a struct is tested by one function and moved by
      // another, in no loop: its declaration says only that it may stand at
      // the end, which is no bound that a use could break.)
      const bool until =
          op->getOpcode() == (before ? clang::BO_LT : clang::BO_GT);
      const bool cursor =
          llvm::isa<clang::FieldDecl>(target) &&
          !isPositionType(expression->getType()->getPointeeType());
      if ((until && cursor) ||
          (loops(function, op) &&
           (until || (op->getOpcode() == clang::BO_NE && named != nullptr &&
                      forward(function, named->getDecl())))))
        if (auto fact =
                admissible(other, expression, target, function, "ended_by"))
          found.clues.push_back(
              {.fact = *fact,
               .why = "it is compared with '" + fact->name + "' at line " +
                      std::to_string(sources.getExpansionLineNumber(at)),
               .weak = false});
      return;
    }
    if (op->getOpcode() != clang::BO_Assign)
      return;
    if (op->getRHS() == top) {
      const clang::Expr *left = op->getLHS()->IgnoreParenImpCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(left))
        storedInto(member->getMemberDecl(), member->getBase(), expression,
                   target, function, at, found.clues);
      return;
    }
    if (other->isNullPointerConstant(ast,
                                     clang::Expr::NPC_ValueDependentIsNotNull))
      found.null = true;
    else
      setFrom(other, expression, target, function, at, found.clues);
  }

  /// The locals of `function` that copy (`pure`) or step a use of `target`.
  static llvm::DenseMap<const clang::VarDecl *, bool>
  aliases(const clang::FunctionDecl *function, const clang::Decl *target) {
    LocalValues values;
    llvm::DenseSet<const clang::VarDecl *> stepped;
    localValues(function->getBody(), values, &stepped);
    llvm::DenseMap<const clang::VarDecl *, bool> found;
    for (bool changed = true; changed;) {
      changed = false;
      for (const auto &[variable, given] : values) {
        if (found.contains(variable) || given.empty())
          continue;
        bool all = true;
        bool pure = !stepped.contains(variable);
        for (const clang::Expr *value : given) {
          const clang::Expr *e = value->IgnoreParenImpCasts();
          while (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e)) {
            if (!op->isAdditiveOp())
              break;
            pure = false;
            e = (op->getLHS()->getType()->isPointerType() ? op->getLHS()
                                                          : op->getRHS())
                    ->IgnoreParenImpCasts();
          }
          const clang::Decl *named = nullptr;
          if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(e))
            named = reference->getDecl();
          else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
            named = member->getMemberDecl();
          const auto *local = llvm::dyn_cast_or_null<clang::VarDecl>(named);
          if (named != nullptr && pattern(named) == target)
            continue;
          if (local != nullptr && found.contains(local)) {
            pure = pure && found[local];
            continue;
          }
          all = false;
        }
        if (all) {
          found[variable] = pure;
          changed = true;
        }
      }
    }
    return found;
  }

  /// Whether `function` changes the parameter or local named `name`, or steps
  /// it.
  static bool changes(const clang::FunctionDecl *function, llvm::StringRef name,
                      bool steps = false) {
    bool found = false;
    const auto visit = [&](const clang::Stmt *statement, const auto &self) {
      if (statement == nullptr || found)
        return;
      const clang::Expr *changed = nullptr;
      if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(statement);
          op != nullptr && op->isIncrementDecrementOp())
        changed = op->getSubExpr();
      else if (const auto *assign =
                   llvm::dyn_cast<clang::BinaryOperator>(statement);
               assign != nullptr && (steps ? assign->isCompoundAssignmentOp()
                                           : assign->isAssignmentOp()))
        changed = assign->getLHS();
      const auto *named = changed == nullptr
                              ? nullptr
                              : llvm::dyn_cast<clang::DeclRefExpr>(
                                    changed->IgnoreParenImpCasts());
      found = named != nullptr && named->getDecl()->getDeclName().isIdentifier()
                  ? named->getDecl()->getName() == name
                  : false;
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    visit(function->getBody(), visit);
    return found;
  }

  /// What a cursor into `target` says (a local that steps, or starts beyond
  /// its first element, or a parameter that steps): what a call reads there is
  /// a part, unless its count goes down as the cursor goes on. And a count of
  /// bytes, seen through a pointer to them, is the size of a `void *`.
  void useOf(const clang::Expr *expression, const clang::Decl *target,
             const clang::FunctionDecl *function, bool pure, bool cursor,
             Evidence &found) {
    const std::size_t before = found.clues.size();
    use(expression, target, function, pure, found);
    const auto counted = [](const Clue &clue) {
      return clue.fact.kind == "counted_by" || clue.fact.kind == "sized_by";
    };
    if (cursor) {
      found.other = true;
      const auto isPart = [&](const Clue &clue) {
        return counted(clue) && !changes(function, clue.fact.name);
      };
      found.clues.erase(std::remove_if(found.clues.begin() +
                                           static_cast<std::ptrdiff_t>(before),
                                       found.clues.end(), isPart),
                        found.clues.end());
    }
    const auto *value = llvm::dyn_cast<clang::ValueDecl>(target);
    if (value == nullptr || !value->getType()->isVoidPointerType() ||
        !expression->getType()->isPointerType() ||
        expression->getType()->isVoidPointerType())
      return;
    const clang::QualType element = expression->getType()->getPointeeType();
    const bool bytes =
        !element->isIncompleteType() && ast.getTypeSizeInChars(element).isOne();
    for (std::size_t i = before; i < found.clues.size();) {
      Clue &clue = found.clues[i];
      if (bytes && clue.fact.kind == "counted_by")
        clue.fact.kind = "sized_by";
      if (clue.fact.kind == "counted_by")
        found.clues.erase(found.clues.begin() + static_cast<std::ptrdiff_t>(i));
      else
        ++i;
    }
  }

  Evidence gather(const clang::Decl *target) {
    index();
    Evidence found;
    const auto each = [&](const clang::FunctionDecl *function,
                          const clang::Expr *expression) {
      const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(target);
      useOf(expression, target, function, true,
            parameter != nullptr &&
                changes(function, parameter->getName(), true),
            found);
    };
    if (llvm::isa<clang::FunctionDecl>(target)) {
      // A result: what each definition returns (E6).
      for (const clang::FunctionDecl *definition : definitions)
        if (pattern(definition) == target)
          returns(definition, found);
      return found;
    }
    if (const auto *field = llvm::dyn_cast<clang::FieldDecl>(target))
      allocated(field, found);
    llvm::DenseSet<const clang::FunctionDecl *> seen;
    for (const Use &each2 : uses.lookup(target)) {
      each(each2.function, each2.expression);
      if (!seen.insert(each2.function).second)
        continue;
      // Locals that copy or step it.
      for (const auto &[local, pure] : aliases(each2.function, target))
        for (const Use &aliased : uses.lookup(pattern(local)))
          if (aliased.function == each2.function)
            useOf(aliased.expression, target, each2.function, pure, !pure,
                  found);
    }
    return found;
  }

  /// E6, exact: a member of the class set from `new T[n]` (directly, or
  /// through a local) or from an array of `N`, in a function that sets a
  /// member of the same object from `n` or `N`: that member counts it.
  void allocated(const clang::FieldDecl *target, Evidence &found) {
    const auto *record =
        llvm::dyn_cast<clang::CXXRecordDecl>(pattern(target)->getDeclContext());
    if (record == nullptr)
      return;
    for (const clang::FunctionDecl *function : definitions) {
      const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(function);
      if (method == nullptr || method->getParent() == nullptr ||
          pattern(method->getParent()) != pattern(record))
        continue;
      // What the member is set from in this function.
      std::vector<const clang::Expr *> values;
      if (const clang::Expr *value =
              givenTo(function, target->getName(), nullptr))
        values.push_back(value);
      LocalValues locals;
      localValues(function->getBody(), locals);
      for (std::size_t i = 0; i < values.size() && i < 8; ++i)
        if (const clang::VarDecl *local = localPointer(values[i]))
          for (const clang::Expr *each : locals[local])
            values.push_back(each);
      for (const clang::Expr *value : values) {
        const clang::Expr *e = value->IgnoreParenImpCasts();
        const clang::Expr *size = nullptr;
        std::optional<llvm::APInt> length;
        if (const auto *made = llvm::dyn_cast<clang::CXXNewExpr>(e);
            made != nullptr && made->isArray() && made->getArraySize())
          size = (*made->getArraySize())->IgnoreParenImpCasts();
        else if (const auto *array = ast.getAsConstantArrayType(e->getType()))
          length = array->getSize();
        if (size == nullptr && !length)
          continue;
        for (const clang::FieldDecl *field : record->fields()) {
          if (field == target || !field->getType()->isIntegerType())
            continue;
          const clang::Expr *count =
              givenTo(function, field->getName(), nullptr);
          if (count == nullptr)
            continue;
          count = count->IgnoreParenImpCasts();
          clang::Expr::EvalResult result;
          const auto *sized = size == nullptr
                                  ? nullptr
                                  : llvm::dyn_cast<clang::DeclRefExpr>(size);
          const auto *counted = llvm::dyn_cast<clang::DeclRefExpr>(count);
          const bool same =
              (sized != nullptr && counted != nullptr &&
               sized->getDecl() == counted->getDecl()) ||
              (length && !count->isValueDependent() &&
               count->EvaluateAsInt(result, ast) &&
               wordOf(result.Val.getInt()) ==
                   static_cast<std::int64_t>(length->getZExtValue()));
          if (same)
            found.clues.push_back(
                {.fact = {.kind = "counted_by",
                          .name = field->getName().str(),
                          .parameter = -1},
                 .why = "it is allocated with as many elements as '" +
                        field->getName().str() + "' is set to in '" +
                        function->getNameAsString() + "'",
                 .weak = false,
                 .exact = true});
        }
      }
    }
  }

  /// The member or variable an expression names.
  static const clang::ValueDecl *named(const clang::Expr *value) {
    if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(value))
      return member->getMemberDecl();
    if (const auto *reference = llvm::dyn_cast<clang::DeclRefExpr>(value))
      return reference->getDecl();
    return nullptr;
  }

  /// E6: a result is what every return gives: a member or parameter with a
  /// bound, a string, null.
  void returns(const clang::FunctionDecl *definition, Evidence &found) {
    const auto visit = [&](const clang::Stmt *statement, const auto &self) {
      if (statement == nullptr || llvm::isa<clang::LambdaExpr>(statement))
        return;
      if (const auto *made = llvm::dyn_cast<clang::ReturnStmt>(statement);
          made != nullptr && made->getRetValue() != nullptr) {
        const clang::Expr *value = made->getRetValue()->IgnoreParenImpCasts();
        const std::string line =
            " at line " +
            std::to_string(sources.getExpansionLineNumber(made->getBeginLoc()));
        if (value->isNullPointerConstant(
                ast, clang::Expr::NPC_ValueDependentIsNotNull)) {
          found.null = true;
        } else if (llvm::isa<clang::StringLiteral>(value)) {
          found.clues.push_back(
              {.fact = {.kind = "null_terminated", .name = "", .parameter = -1},
               .why = "it returns a string" + line,
               .weak = false});
        } else if (const clang::ValueDecl *given = named(value)) {
          std::optional<Fact> fact = stated(given->getType());
          if (fact && !fact->name.empty()) {
            // The count, named where the result is declared.
            const auto *member = llvm::dyn_cast<clang::MemberExpr>(value);
            if (member != nullptr &&
                !llvm::isa<clang::CXXThisExpr>(
                    member->getBase()->IgnoreParenImpCasts()))
              fact.reset();
            else if (llvm::isa<clang::ParmVarDecl>(given))
              for (const clang::ParmVarDecl *each : definition->parameters())
                if (each->getName() == fact->name)
                  fact->parameter =
                      static_cast<int>(each->getFunctionScopeIndex());
          }
          if (fact)
            found.clues.push_back(
                {.fact = *fact,
                 .why = "it returns '" + given->getNameAsString() + "'" + line,
                 .weak = false});
          else
            found.other = true;
        } else {
          found.other = true;
        }
      }
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    visit(definition->getBody(), visit);
  }

  /// The use that a count which `clue` states would have to cover, and that
  /// nothing shows it does: its line, or 0.
  static unsigned uncovered(const Clue &clue, const Evidence &found) {
    if (clue.exact ||
        (clue.fact.kind != "counted_by" && clue.fact.kind != "sized_by"))
      return 0;
    const auto stray = llvm::find_if(found.strays, [&](const auto &each) {
      return each.first != clue.fact.name;
    });
    return stray == found.strays.end() ? 0 : stray->second;
  }

  /// The integer parameter after `pointer` that the function's body compares
  /// with a constant; or the one before it, if that comes after no other
  /// pointer: `int argc, char **argv`.
  static const clang::ParmVarDecl *
  lengthBeside(const clang::ParmVarDecl &pointer) {
    const auto *function =
        llvm::dyn_cast<clang::FunctionDecl>(pointer.getDeclContext());
    function = function == nullptr ? nullptr : function->getDefinition();
    const unsigned at = pointer.getFunctionScopeIndex();
    if (function == nullptr || at >= function->getNumParams())
      return nullptr;
    if (at + 1 < function->getNumParams())
      if (const clang::ParmVarDecl *length = comparedLength(*function, at + 1))
        return length;
    return at == 0 ||
                   (at > 1 &&
                    function->getParamDecl(at - 2)->getType()->isPointerType())
               ? nullptr
               : comparedLength(*function, at - 1);
  }
  static const clang::ParmVarDecl *
  comparedLength(const clang::FunctionDecl &function, unsigned index) {
    const clang::ParmVarDecl *length = function.getParamDecl(index);
    if (!length->getType()->isIntegerType() ||
        length->getType()->isBooleanType() || length->getName().empty())
      return nullptr;
    bool compared = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *each) {
      const auto *op = llvm::dyn_cast<clang::BinaryOperator>(each);
      if (op == nullptr || !op->isComparisonOp())
        return;
      const auto is = [&](const clang::Expr *a, const clang::Expr *b) {
        return variableOf(a->IgnoreParenImpCasts()) == length &&
               !b->isValueDependent() &&
               b->isIntegerConstantExpr(length->getASTContext()) &&
               b->EvaluateKnownConstInt(length->getASTContext()) != 0;
      };
      compared = compared || is(op->getLHS(), op->getRHS()) ||
                 is(op->getRHS(), op->getLHS());
    });
    return compared ? length : nullptr;
  }

  /// §3.2: the facts the evidence agrees on: one is likely, several a
  /// choice.
  static std::vector<Clue> decide(const Evidence &found,
                                  const clang::Decl *target) {
    std::map<std::string, Clue> strong;
    std::map<std::string, Clue> weak;
    const bool exact =
        llvm::any_of(found.clues, [](const Clue &clue) { return clue.exact; });
    for (const Clue &clue : found.clues)
      if (clue.exact || !exact)
        (clue.weak ? weak : strong).emplace(clue.fact.str(), clue);
    std::map<std::string, Clue> &facts = strong.empty() ? weak : strong;
    std::vector<Clue> decided;
    for (auto &[name, clue] : facts) {
      if (found.written &&
          llvm::StringRef(clue.fact.kind).starts_with("null_terminated"))
        continue;
      if (found.null && clue.fact.kind == "null_terminated")
        clue.fact.kind = "null_terminated_or_null";
      if (llvm::none_of(decided, [&](const Clue &each) {
            return each.fact.str() == clue.fact.str();
          }))
        decided.push_back(clue);
    }
    // Amendment 68: `if (len < 3) return; p[2]`: what is compared with a
    // constant is the count, not the constant.
    const auto *pointer = llvm::dyn_cast<clang::ParmVarDecl>(target);
    if (const clang::ParmVarDecl *length =
            pointer == nullptr || found.highest < 0 ? nullptr
                                                    : lengthBeside(*pointer);
        length != nullptr && decided.empty() && !found.other) {
      decided.push_back({.fact = {.kind = "counted_by",
                                  .name = length->getName().str(),
                                  .parameter = static_cast<int>(
                                      length->getFunctionScopeIndex())},
                         .why = "'" + length->getName().str() +
                                "' is compared with a constant before its "
                                "elements are read",
                         .weak = false});
      return decided;
    }
    // E5: constant indices only.
    if (decided.empty() && found.highest >= 0 && !found.other &&
        !global(target))
      decided.push_back({.fact = {.kind = "counted_by",
                                  .name = std::to_string(found.highest + 1),
                                  .parameter = -1},
                         .why = "only its elements 0 to " +
                                std::to_string(found.highest) + " are read",
                         .weak = false});
    return decided;
  }

  //===--------------------------------------------------------------------===//
  // Edits
  //===--------------------------------------------------------------------===//

  using Insertions = std::vector<std::pair<clang::SourceLocation, std::string>>;

  /// The last token of a pointer as the type of `of` writes it: its `*` (or a
  /// reference's `&`), or the name of a typedef or a macro that has that:
  /// `NodeRef` (amendment 88). An annotation of the pointer goes after it.
  /// `behind`: of the pointer behind this many others or arrays.
  std::optional<clang::SourceLocation>
  sigil(clang::TypeLoc type, const clang::Decl &of, unsigned behind = 0) const {
    const std::optional<clang::SourceLocation> at = pointerIn(type, of, behind);
    if (!at || !inTypeMacro(*at, of))
      return at;
    // (`PATTERN *out`, for `#define PATTERN struct pattern *`.)
    clang::SourceLocation last;
    return clang::Lexer::isAtEndOfMacroExpansion(*at, sources,
                                                 ast.getLangOpts(), &last) &&
                   last.isFileID()
               ? std::optional(last)
               : std::nullopt;
  }

  /// Whether `declaration` is the only one that its type is written for.
  static bool isAlone(const clang::Decl &declaration) {
    if (llvm::isa<clang::ParmVarDecl, clang::FunctionDecl>(declaration))
      return true;
    return llvm::none_of(
        declaration.getDeclContext()->decls(), [&](const clang::Decl *other) {
          return other != &declaration &&
                 llvm::isa<clang::DeclaratorDecl>(other) &&
                 other->getBeginLoc() == declaration.getBeginLoc();
        });
  }

  /// That token, where it is written.
  static std::optional<clang::SourceLocation>
  pointerIn(clang::TypeLoc type, const clang::Decl &of, unsigned behind) {
    for (unsigned depth = 0; !type.isNull() && depth < 16; ++depth) {
      if (auto qualified = type.getAs<clang::QualifiedTypeLoc>()) {
        type = qualified.getUnqualifiedLoc();
      } else if (auto attributed = type.getAs<clang::AttributedTypeLoc>()) {
        type = attributed.getModifiedLoc();
      } else if (auto macro = type.getAs<clang::MacroQualifiedTypeLoc>()) {
        type = macro.getInnerLoc();
      } else if (auto parens = type.getAs<clang::ParenTypeLoc>()) {
        type = parens.getInnerLoc();
      } else if (auto pack = type.getAs<clang::PackExpansionTypeLoc>()) {
        type = pack.getPatternLoc();
      } else if (auto array = type.getAs<clang::ArrayTypeLoc>()) {
        type = array.getElementLoc();
        behind -= behind != 0 ? 1 : 0;
      } else if (auto pointer = type.getAs<clang::PointerTypeLoc>()) {
        if (behind == 0)
          return pointer.getStarLoc();
        type = pointer.getPointeeLoc();
        --behind;
      } else if (auto reference = type.getAs<clang::LValueReferenceTypeLoc>()) {
        return reference.getAmpLoc();
      } else if (auto moved = type.getAs<clang::RValueReferenceTypeLoc>()) {
        return moved.getAmpAmpLoc();
      } else if (auto named = type.getAs<clang::TypedefTypeLoc>()) {
        const clang::QualType meant = named.getDecl()->getUnderlyingType();
        return behind == 0 && meant->isPointerType() &&
                       !meant->isFunctionPointerType() &&
                       !meant->isDependentType() && isAlone(of)
                   ? std::optional(named.getNameLoc())
                   : std::nullopt;
      } else {
        return std::nullopt;
      }
    }
    return std::nullopt;
  }

  /// The function type that a pointer's type as written ends in; null if it is
  /// written elsewhere, in the typedef `alias`.
  static clang::FunctionProtoTypeLoc
  signatureOf(clang::TypeLoc type,
              const clang::TypedefNameDecl **alias = nullptr) {
    while (!type.isNull()) {
      if (auto function = type.getAs<clang::FunctionProtoTypeLoc>())
        return function;
      if (auto named = type.getAs<clang::TypedefTypeLoc>()) {
        if (alias != nullptr)
          *alias = named.getDecl();
        return {};
      }
      if (auto pointer = type.getAs<clang::PointerTypeLoc>())
        type = pointer.getPointeeLoc();
      else if (auto array = type.getAs<clang::ArrayTypeLoc>())
        type = array.getElementLoc();
      else
        type = type.getNextTypeLoc();
    }
    return {};
  }

  /// Parameter `index` of `function`, which a typedef declares, where that one
  /// writes it; null if it is not written.
  static const clang::ParmVarDecl *
  inTypedef(const clang::FunctionDecl &function, unsigned index) {
    if (function.getTypeSourceInfo() == nullptr)
      return nullptr;
    clang::TypeLoc type = function.getTypeSourceInfo()->getTypeLoc();
    for (unsigned depth = 0; !type.isNull() && depth < 8; ++depth) {
      const clang::TypedefNameDecl *alias = nullptr;
      if (const clang::FunctionProtoTypeLoc written = signatureOf(type, &alias);
          !written.isNull())
        return index < written.getNumParams() ? written.getParam(index)
                                              : nullptr;
      if (alias == nullptr || alias->getTypeSourceInfo() == nullptr)
        return nullptr;
      type = alias->getTypeSourceInfo()->getTypeLoc();
    }
    return nullptr;
  }

  /// Where the type of the functions that a declaration points to is written:
  /// in the declaration, or in a typedef. Null if it is not.
  static const clang::Decl *signatureTarget(const clang::Decl *target) {
    for (unsigned depth = 0; target != nullptr && depth < 8; ++depth) {
      clang::TypeLoc type;
      if (const auto *alias = llvm::dyn_cast<clang::TypedefNameDecl>(target);
          alias != nullptr && alias->getTypeSourceInfo() != nullptr)
        type = alias->getTypeSourceInfo()->getTypeLoc();
      else if (const auto *function =
                   llvm::dyn_cast<clang::FunctionDecl>(target);
               function != nullptr && !function->getFunctionTypeLoc().isNull())
        type = function->getFunctionTypeLoc().getReturnLoc();
      else if (const auto *value =
                   llvm::dyn_cast<clang::DeclaratorDecl>(target);
               value != nullptr && value->getTypeSourceInfo() != nullptr)
        type = value->getTypeSourceInfo()->getTypeLoc();
      const clang::TypedefNameDecl *alias = nullptr;
      if (!signatureOf(type, &alias).isNull())
        break;
      target = alias;
    }
    return target;
  }

  /// RFC 0061 §2: what the functions that a declaration points to take over or
  /// return is said where their type is written: in the declaration, or in a
  /// typedef.
  std::vector<Planned> ownedSignature(const Want &want,
                                      std::vector<std::string> &subjects) {
    const clang::Decl *target = signatureTarget(want.declaration);
    std::vector<Planned> planned;
    if (target == nullptr || isLibrary(*pattern(target)))
      return planned;
    subjects.push_back(key(target));
    // RFC 0069 §4: what a function that it is given does with a parameter.
    if (!want.annotation.empty()) {
      const bool within = want.annotation == "kept_by";
      const Fact said{.kind = want.annotation,
                      .name = within ? std::to_string(want.depth) : "",
                      .parameter = within ? static_cast<int>(want.depth) : -1,
                      .signature = want.signature};
      const char *why = "a function it is given says so";
      if (want.annotation == "lifetimebound")
        why = "a function it is given returns a pointer into it";
      else if (within || want.annotation == "escapes")
        why = "a function it is given keeps it";
      // (Amendment 90: once each function that it is given is known to.)
      const bool rests = !want.rests.empty();
      if (auto each = plan(target, said, rests ? "choice" : "likely",
                           said.str(), rests ? "" : why)) {
        if (rests) {
          each->what = declares(each->what) + want.description;
          each->fix.text = each->what;
          each->fix.rests = want.rests;
        }
        planned.push_back(std::move(*each));
      }
      return planned;
    }
    // (RFC 0063 §5: `realloc` leaves the block where it fails.)
    const Fact fact{.kind = want.fact.empty() ? "owned" : "owned_if",
                    .name = want.fact,
                    .parameter = -1,
                    .depth = want.depth,
                    .signature = want.signature};
    const char *why = "a function it is given takes the block over";
    if (*want.signature < 0)
      why = "a function it is given returns an owner";
    else if (!want.fact.empty())
      why = "a function it is given takes the block over, unless it fails";
    if (auto each = plan(target, fact, "likely", fact.str(), why))
      planned.push_back(std::move(*each));
    return planned;
  }

  /// An insertion after the token at `at`: ` text` before a space or after
  /// a name (`leading`), `text ` otherwise.
  bool after(clang::SourceLocation at, const std::string &text, Insertions &out,
             bool leading = false) const {
    // (A declaration a macro of the program writes is annotated in the
    // macro: `#define VEC(T) struct { T *data; ... }`. A token `##` made is
    // written nowhere.)
    if (at.isMacroID()) {
      if (sources.isWrittenInScratchSpace(sources.getSpellingLoc(at)))
        return false;
      at = sources.getSpellingLoc(at);
    }
    if (at.isInvalid() || !at.isFileID() || sources.isInSystemHeader(at))
      return false;
    const clang::SourceLocation end =
        clang::Lexer::getLocForEndOfToken(at, 0, sources, ast.getLangOpts());
    if (end.isInvalid())
      return false;
    bool invalid = false;
    const char *next = sources.getCharacterData(end, &invalid);
    const bool space = !invalid && (*next == ' ' || *next == '\t');
    // (`void f(struct node *);`, `char *q, *p;` and `T *f(void)` as written.)
    if (space || leading)
      out.emplace_back(end, " " + text);
    else if (!invalid && (*next == ')' || *next == ','))
      out.emplace_back(end, text);
    else
      out.emplace_back(end, text + " ");
    return true;
  }

  /// Whether `at`, the `*` of `declaration`'s type, is written in a macro that
  /// does not write the declaration too: `#define PATTERN regex_t *`, which
  /// says the type of others, as a typedef does (amendment 87).
  bool inTypeMacro(clang::SourceLocation at,
                   const clang::Decl &declaration) const {
    // (`void f PARAMS((char *name));`: an argument is written where it is.)
    const auto written = [&](clang::SourceLocation place) {
      while (sources.isMacroArgExpansion(place))
        place = sources.getImmediateSpellingLoc(place);
      return place;
    };
    at = written(at);
    if (!at.isMacroID())
      return false;
    const clang::SourceLocation name = written(declaration.getLocation());
    return !name.isMacroID() ||
           sources.getExpansionLoc(name) != sources.getExpansionLoc(at);
  }

  /// `text` on a declaration's pointer, or on each declaration's of a
  /// parameter or a result of a function; `arguments`, a fact's name in each.
  bool annotate(const clang::Decl *target, const Fact &fact, Insertions &out) {
    const auto name = [&](const clang::FunctionDecl *function) {
      if (fact.parameter < 0 || fact.signature)
        return fact.name;
      if (static_cast<unsigned>(fact.parameter) >= function->getNumParams())
        return std::string();
      return function->getParamDecl(static_cast<unsigned>(fact.parameter))
          ->getName()
          .str();
    };
    const auto put = [&](const clang::Decl &of, clang::TypeLoc type,
                         std::string argument) {
      if (!fact.name.empty() && argument.empty())
        return false;
      if (fact.signature) {
        const clang::FunctionProtoTypeLoc function = signatureOf(type);
        if (function.isNull())
          return false;
        if (*fact.signature < 0) {
          type = function.getReturnLoc();
        } else {
          const clang::ParmVarDecl *own =
              function.getParam(static_cast<unsigned>(*fact.signature));
          if (own == nullptr || own->getTypeSourceInfo() == nullptr)
            return false;
          type = own->getTypeSourceInfo()->getTypeLoc();
          // (`int (*)(struct value)`: there is no '*' to write it after.)
          if (fact.kind == "borrowed" && own->getType()->isRecordType())
            return after(type.getEndLoc(), "WEAVEC_BORROWED", out,
                         /*leading=*/true);
          if (fact.kind == "lifetimebound")
            return own->getName().empty()
                       ? after(type.getEndLoc(), "p WEAVEC_LIFETIMEBOUND", out)
                       : after(own->getLocation(), "WEAVEC_LIFETIMEBOUND", out,
                               /*leading=*/true);
          // (`void (*)(struct lexer *, const char *)`: the first gets a name.)
          if (fact.kind == "kept_by") {
            const clang::ParmVarDecl *keeper =
                function.getParam(static_cast<unsigned>(fact.parameter));
            if (keeper == nullptr || keeper->getTypeSourceInfo() == nullptr)
              return false;
            argument = keeper->getName().str();
            if (argument.empty()) {
              argument = "to";
              if (!after(keeper->getTypeSourceInfo()->getTypeLoc().getEndLoc(),
                         argument, out))
                return false;
            }
          }
        }
      }
      const auto at = sigil(type, of, fact.depth);
      // (A name need not mean in a macro what it does where it is used.)
      return at &&
             (!at->isMacroID() || argument.empty() ||
              llvm::isDigit(argument.front())) &&
             after(*at, macroOf(fact, argument), out);
    };
    if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(target)) {
      const auto *function =
          llvm::cast<clang::FunctionDecl>(parameter->getDeclContext());
      // (WEAVEC_ESCAPES in the place of WEAVEC_KEPT_BY is a person's to write.)
      if (fact.kind == "escapes" && !fact.signature &&
          llvm::any_of(function->redecls(), [&](const auto *each) {
            const clang::TypeSourceInfo *written =
                each->getParamDecl(parameter->getFunctionScopeIndex())
                    ->getTypeSourceInfo();
            return written != nullptr &&
                   hasAnnotation(annotationsOf(written->getType(), ast),
                                 KeptByAnnotation);
          }))
        return false;
      bool any = false;
      DeclSet<const clang::ParmVarDecl *> typedefs;
      for (const clang::FunctionDecl *each : function->redecls()) {
        const clang::ParmVarDecl *own =
            each->getParamDecl(parameter->getFunctionScopeIndex());
        // `static Handler start;`: its parameters are the typedef's, which
        // other functions have too. What a function that only its file
        // declares says in its definition is enough.
        if (each->getFunctionTypeLoc().isNull()) {
          if (!each->isExternallyVisible() && each->getDefinition() != nullptr)
            continue;
          own = inTypedef(*each, parameter->getFunctionScopeIndex());
          if (own == nullptr || isLibrary(*own))
            return false;
          if (!typedefs.insert(own).second)
            continue;
        }
        if (own->getTypeSourceInfo() == nullptr)
          continue;
        if (fact.kind == "lifetimebound" && !fact.signature) {
          // The attribute follows a parameter's name, and an array's
          // bound after it (`buf[N]`).
          clang::SourceLocation last = own->getLocation();
          if (own->getTypeSourceInfo() != nullptr) {
            const clang::SourceLocation typeEnd =
                own->getTypeSourceInfo()->getTypeLoc().getEndLoc();
            if (typeEnd.isFileID() &&
                sources.isBeforeInTranslationUnit(last, typeEnd))
              last = typeEnd;
          }
          if (own->getName().empty() ||
              !after(last, "WEAVEC_LIFETIMEBOUND", out, /*leading=*/true))
            return false;
          any = true;
          continue;
        }
        if ((fact.kind == "borrowed" || fact.kind == "kept_by") &&
            !fact.signature && own->getType()->isRecordType()) {
          // `value WEAVEC_BORROWED v`, and `void show(value);`.
          const std::string argument = name(each);
          if (fact.kind == "kept_by" && argument.empty())
            return false;
          const std::string says = macroOf(fact, argument);
          if (own->getName().empty()) {
            if (!after(own->getTypeSourceInfo()->getTypeLoc().getEndLoc(), says,
                       out, /*leading=*/true))
              return false;
          } else if (own->getLocation().isFileID()) {
            out.emplace_back(own->getLocation(), says + " ");
          } else {
            return false;
          }
          any = true;
          continue;
        }
        // (One declaration may say it where the other does not.)
        if (!fact.signature &&
            (fact.kind == "kept_by" || fact.kind == "escapes") &&
            llvm::any_of(
                annotationsOf(own->getTypeSourceInfo()->getType(), ast),
                [&](const TypeAnnotation &says) {
                  return says.name == EscapesAnnotation ||
                         (says.name == KeptByAnnotation &&
                          (fact.kind == "escapes" ||
                           llvm::StringRef(says.argument).trim() ==
                               name(each)));
                }))
          continue;
        if (!put(*own, own->getTypeSourceInfo()->getTypeLoc(), name(each)))
          return false;
        any = true;
      }
      return any;
    }
    if (const auto *function = llvm::dyn_cast<clang::FunctionDecl>(target)) {
      for (const clang::FunctionDecl *each : function->redecls()) {
        if (fact.kind == "escapes") {
          if (!afterQualifiers(*each, out))
            return false;
          continue;
        }
        if (!put(*each, each->getFunctionTypeLoc().getReturnLoc(), name(each)))
          return false;
      }
      return true;
    }
    if (const auto *alias = llvm::dyn_cast<clang::TypedefNameDecl>(target))
      return fact.signature && alias->getTypeSourceInfo() != nullptr &&
             put(*alias, alias->getTypeSourceInfo()->getTypeLoc(), fact.name);
    const auto *declarator = llvm::dyn_cast<clang::DeclaratorDecl>(target);
    if (declarator == nullptr || declarator->getTypeSourceInfo() == nullptr)
      return false;
    if (fact.kind == "refcount") {
      // `int refs, size;`: an attribute before the names is of each.
      const clang::SourceLocation named = declarator->getLocation();
      const std::optional<clang::Token> next =
          clang::Lexer::findNextToken(named, sources, ast.getLangOpts());
      if (next && next->is(clang::tok::comma))
        return after(named, "WEAVEC_REFCOUNT", out, /*leading=*/true);
      bool alone = true;
      for (const clang::Decl *other : declarator->getDeclContext()->decls())
        alone = alone && (other == declarator ||
                          other->getBeginLoc() != declarator->getBeginLoc());
      if (!alone)
        return after(named, "WEAVEC_REFCOUNT", out, /*leading=*/true);
      if (!named.isFileID())
        return false;
      out.emplace_back(named, "WEAVEC_REFCOUNT ");
      return true;
    }
    if (fact.kind == "const" && !declarator->getType()->isPointerType() &&
        !declarator->getType()->isArrayType()) {
      const clang::SourceLocation at = declarator->getTypeSpecStartLoc();
      if (!at.isFileID())
        return false;
      out.emplace_back(at, "const ");
      return true;
    }
    // (A global says it wherever it is declared.)
    if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(target);
        variable != nullptr && fact.kind == "owned")
      return llvm::all_of(variable->redecls(), [&](const clang::VarDecl *each) {
        return each->getTypeSourceInfo() != nullptr &&
               put(*each, each->getTypeSourceInfo()->getTypeLoc(), fact.name);
      });
    return put(*declarator, declarator->getTypeSourceInfo()->getTypeLoc(),
               fact.name);
  }

  /// `WEAVEC_ESCAPES` for `this`: after the parameter list and its
  /// qualifiers (`const`, `&`, `noexcept`).
  bool afterQualifiers(const clang::FunctionDecl &function, Insertions &out) {
    const clang::FunctionTypeLoc type = function.getFunctionTypeLoc();
    if (type.isNull() || !type.getRParenLoc().isFileID())
      return false;
    clang::SourceLocation last = type.getRParenLoc();
    for (clang::SourceLocation at = last;;) {
      const std::optional<clang::Token> next =
          clang::Lexer::findNextToken(at, sources, ast.getLangOpts());
      if (!next || next->getLocation().isMacroID())
        break;
      // (The raw lexer gives keywords as identifiers.)
      const llvm::StringRef word = next->is(clang::tok::raw_identifier)
                                       ? next->getRawIdentifier()
                                       : llvm::StringRef();
      const bool qualifier =
          next->isOneOf(clang::tok::amp, clang::tok::ampamp) ||
          word == "const" || word == "volatile" || word == "noexcept";
      if (!qualifier)
        break;
      last = next->getLocation();
      at = last;
    }
    // An exception specification, a macro's included, comes before it.
    if (const clang::SourceRange except = type.getExceptionSpecRange();
        except.isValid()) {
      const clang::SourceLocation end =
          sources.getExpansionRange(except.getEnd()).getEnd();
      if (sources.isBeforeInTranslationUnit(last, end))
        last = end;
    }
    return after(last, "WEAVEC_ESCAPES", out, /*leading=*/true);
  }

  /// What a declaration reads as with the insertions at it: the note's
  /// text.
  std::string textOf(const clang::Expr *expression) const {
    return sourceText(clang::CharSourceRange::getTokenRange(
                          expression->getSourceRange()),
                      sources, ast.getLangOpts())
        .str();
  }

  std::string spelled(const clang::Decl *target, const Insertions &insertions,
                      bool whole = false) {
    if (insertions.empty())
      return "";
    const clang::SourceLocation begin =
        sources.getFileLoc(target->getBeginLoc());
    clang::SourceLocation end =
        sources.getFileLoc(whole ? target->getEndLoc() : target->getLocation());
    // (`void (*on)(struct s *s) = start;`, without what it begins with.)
    if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(target);
        whole && variable != nullptr)
      end = sources.getFileLoc(
          variable->clang::DeclaratorDecl::getSourceRange().getEnd());
    end = clang::Lexer::getLocForEndOfToken(end, 0, sources, ast.getLangOpts());
    const clang::SourceLocation inserted = insertions.front().first;
    // (A parameter is written in each declaration of its function: the note is
    // about the one that the first insertion is in.)
    // (Or in the typedef that declares it.)
    const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(target);
    const auto *function =
        parameter == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::FunctionDecl>(parameter->getDeclContext());
    if (function != nullptr &&
        (function->getFunctionTypeLoc().isNull() ||
         sources.getFileID(begin) != sources.getFileID(inserted)))
      for (const clang::FunctionDecl *each : function->redecls()) {
        const unsigned index = parameter->getFunctionScopeIndex();
        const clang::ParmVarDecl *own = each->getFunctionTypeLoc().isNull()
                                            ? inTypedef(*each, index)
                                            : each->getParamDecl(index);
        if (own == nullptr || own == target || own->getBeginLoc().isMacroID() ||
            sources.getFileID(own->getBeginLoc()) !=
                sources.getFileID(inserted))
          continue;
        const clang::SourceLocation last = clang::Lexer::getLocForEndOfToken(
            sources.getExpansionLoc(own->getEndLoc()), 0, sources,
            ast.getLangOpts());
        if (!sources.isBeforeInTranslationUnit(inserted, own->getBeginLoc()) &&
            !sources.isBeforeInTranslationUnit(last, inserted))
          return spelled(own, insertions, whole);
      }
    // An unnamed parameter's location is what follows its type.
    if (const auto *named = llvm::dyn_cast<clang::NamedDecl>(target);
        named != nullptr && named->getDeclName().isEmpty())
      end = inserted;
    if (sources.getFileID(begin) != sources.getFileID(inserted))
      return "";
    if (sources.isBeforeInTranslationUnit(end, inserted))
      end = inserted;
    const unsigned from = sources.getFileOffset(begin);
    const unsigned to = sources.getFileOffset(end);
    const unsigned at = sources.getFileOffset(inserted);
    bool invalid = false;
    const llvm::StringRef buffer =
        sources.getBufferData(sources.getFileID(begin), &invalid);
    if (invalid || to < from || at < from || to > buffer.size() ||
        to - from > 160)
      return "";
    std::string text = buffer.substr(from, at - from).str() +
                       insertions.front().second +
                       buffer.substr(at, to - at).str();
    std::string collapsed;
    for (char c : llvm::StringRef(text).trim()) {
      const bool space = c == ' ' || c == '\t' || c == '\n' || c == '\r';
      if (space && (collapsed.empty() || collapsed.back() == ' '))
        continue;
      collapsed += space ? ' ' : c;
    }
    return collapsed;
  }

  /// Whether WeaveC's macros are defined where `at` is in this unit, and are to
  /// be in the others that include its file: a header does not count on what
  /// the source that includes it included before.
  bool defined(clang::SourceLocation at) const {
    if (preprocessor == nullptr)
      return true;
    const clang::IdentifierInfo *name =
        preprocessor->getIdentifierInfo("WEAVEC_ESCAPES");
    const clang::MacroDirective *directive =
        name == nullptr ? nullptr
                        : preprocessor->getLocalMacroDirectiveHistory(name);
    if (directive == nullptr)
      return false;
    while (directive->getPrevious() != nullptr)
      directive = directive->getPrevious();
    const clang::FileID file = sources.getFileID(sources.getExpansionLoc(at));
    if (file != sources.getMainFileID()) {
      clang::FileID by = sources.getFileID(directive->getLocation());
      while (by.isValid() && by != file)
        by = sources.getFileID(sources.getIncludeLoc(by));
      if (by != file)
        return false;
    }
    return sources.isBeforeInTranslationUnit(directive->getLocation(), at);
  }

  /// RFC 0064 §5: the member of a struct that counts its owners, by what the
  /// unit does with it: a function gives its struct's block back under a test
  /// of the count that it made one less (`if (--o->refs == 0) free(o);`), and
  /// a new one starts with one, where the unit makes one.
  void findCounts() const {
    countsKnown = true;
    if (ast.getLangOpts().CPlusPlus)
      return;
    struct Uses : CodeVisitor<Uses> {
      const clang::ASTContext &ast;
      std::vector<std::pair<std::string, CountStep>> less;
      /// The counts that a condition reads, and where; no place for a test that
      /// makes the count one less, or asks whether one owner is left.
      std::vector<std::pair<const clang::FieldDecl *, clang::SourceLocation>>
          tested;
      std::vector<const clang::CallExpr *> calls;
      DeclSet<const clang::FieldDecl *> ones;
      DeclSet<const clang::FieldDecl *> others;
      DeclSet<const clang::TagDecl *> made;
      explicit Uses(const clang::ASTContext &unit) : ast(unit) {}
      // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
      bool VisitExpr(clang::Expr *e) {
        if (const auto step = countStep(*e, ast, /*declared=*/false)) {
          if (const auto name = spelledPlace(step->object);
              name && step->by == -1)
            less.emplace_back(*name, *step);
        } else if (const auto set = countSet(*e, /*declared=*/false)) {
          starts(set->field, *set->value);
        }
        return true;
      }
      // (`{.refs = 1}`.)
      bool VisitInitListExpr(clang::InitListExpr *list) {
        if (const clang::InitListExpr *whole = list->getSemanticForm())
          list = const_cast<clang::InitListExpr *>(whole); // NOLINT
        const clang::RecordDecl *record = list->getType()->getAsRecordDecl();
        if (record == nullptr || record->isUnion())
          return true;
        unsigned at = 0;
        for (const clang::FieldDecl *field : record->fields())
          if (!field->isUnnamedBitField() && at < list->getNumInits()) {
            const clang::Expr *value = list->getInit(at++);
            if (value != nullptr && field->getType()->isIntegerType() &&
                !llvm::isa<clang::ImplicitValueInitExpr>(value))
              starts(field, *value);
          }
        return true;
      }
      void starts(const clang::FieldDecl *field, const clang::Expr &with) {
        clang::Expr::EvalResult value;
        const bool known = with.EvaluateAsInt(value, ast);
        if (known && value.Val.getInt() == 1)
          ones.insert(field);
        else if (!known || !onlyImmortal(clang::BO_EQ, value.Val.getInt()))
          others.insert(field);
      }
      bool VisitCallExpr(clang::CallExpr *call) {
        calls.push_back(call);
        // (`if (drop_ref(o)) free(o);`: amendment 15.)
        if (const auto told =
                countTold(call->getDirectCallee(), ast, /*declared=*/false))
          if (const unsigned at = told->parameter->getFunctionScopeIndex();
              at < call->getNumArgs()) {
            // (`if (kref_put(&c->ref)) free(c);`.)
            CountStep step = told->step;
            const clang::Expr *whole = countedObject(call->getArg(at));
            if (whole != call->getArg(at))
              step.object = whole;
            if (const auto name = spelledPlace(whole))
              less.emplace_back(*name, step);
          }
        return true;
      }
      // (`struct obj *o = malloc(…);`: this unit makes them.)
      bool VisitCastExpr(clang::CastExpr *cast) {
        const auto *call =
            llvm::dyn_cast<clang::CallExpr>(cast->getSubExpr()->IgnoreParens());
        const core::LibraryMatch row =
            call == nullptr ? core::LibraryMatch() : rowOf(*call);
        if (row.entry != nullptr && row.entry->owned &&
            cast->getType()->isPointerType())
          if (const auto *record =
                  cast->getType()->getPointeeType()->getAsRecordDecl())
            made.insert(record->getCanonicalDecl());
        return true;
      }
      void test(const clang::Expr *condition) {
        if (condition == nullptr)
          return;
        std::vector<const clang::Stmt *> left{condition};
        while (!left.empty()) {
          const clang::Stmt *each = left.back();
          left.pop_back();
          if (each == nullptr)
            continue;
          if (const auto *e = llvm::dyn_cast<clang::Expr>(each)) {
            if (const auto step = countStep(*e, ast, false)) {
              tested.emplace_back(step->field, clang::SourceLocation());
            } else if (const auto place = countPlace(e, false)) {
              tested.emplace_back(place->field, e->getExprLoc());
            } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
              if (const auto told =
                      countTold(call->getDirectCallee(), ast, false))
                tested.emplace_back(told->step.field, clang::SourceLocation());
            } else if (const auto *compare =
                           llvm::dyn_cast<clang::BinaryOperator>(e);
                       compare != nullptr && compare->isComparisonOp()) {
              // (`if (o->refs > 1) { o->refs--; return; }`)
              const auto count =
                  countPlace(compare->getLHS()->IgnoreParenImpCasts(), false);
              clang::Expr::EvalResult with;
              if (count && compare->getRHS()->EvaluateAsInt(with, ast) &&
                  (with.Val.getInt() == 1 || with.Val.getInt() == 2))
                tested.emplace_back(count->field, clang::SourceLocation());
            }
          }
          left.insert(left.end(), each->child_begin(), each->child_end());
        }
      }
      bool VisitIfStmt(clang::IfStmt *branch) {
        test(branch->getCond());
        return true;
      }
      // (`while (c && --c->refs == 0)`, which releases a list.)
      bool VisitWhileStmt(clang::WhileStmt *loop) {
        test(loop->getCond());
        return true;
      }
      // (`bool last = --o->refs == 0;`, tested once a lock was given back.)
      bool VisitVarDecl(clang::VarDecl *variable) {
        if (variable->hasLocalStorage() && variable->getType()->isIntegerType())
          test(variable->getInit());
        return true;
      }
      // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
      /// Whether a condition asks what `step` left. (`if (j->left > 0) {
      /// j->left--; … }` counts what is still to do.)
      [[nodiscard]] bool asks(const CountStep &step) const {
        return llvm::any_of(tested, [&](const auto &each) {
          return each.first == step.field &&
                 (each.second.isInvalid() || step.at == nullptr ||
                  ast.getSourceManager().isBeforeInTranslationUnit(
                      step.at->getExprLoc(), each.second));
        });
      }
    };
    DeclSet<const clang::FieldDecl *> ones;
    DeclSet<const clang::FieldDecl *> otherwise;
    DeclSet<const clang::TagDecl *> allocated;
    for (const clang::Decl *each : ast.getTranslationUnitDecl()->decls()) {
      const auto *function = llvm::dyn_cast<clang::FunctionDecl>(each);
      if (function == nullptr || !function->doesThisDeclarationHaveABody() ||
          sources.isInSystemHeader(function->getLocation()))
        continue;
      Uses body(ast);
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      body.TraverseStmt(const_cast<clang::Stmt *>(function->getBody()));
      ones.insert(body.ones.begin(), body.ones.end());
      otherwise.insert(body.others.begin(), body.others.end());
      allocated.insert(body.made.begin(), body.made.end());
      for (const auto &[name, step] : body.less) {
        const clang::RecordDecl *record =
            step.object->getType()->getPointeeType()->getAsRecordDecl();
        if (record == nullptr || !body.asks(step) ||
            refcountOf(step.object->getType()->getPointeeType()) != nullptr ||
            hasAnnotateAttr(*step.field, RefcountAnnotation))
          continue;
        if (llvm::any_of(body.calls,
                         [&, &object = name](const clang::CallExpr *call) {
                           return givesBack(*call, object);
                         }))
          foundCounts.try_emplace(record->getCanonicalDecl(), step.field);
      }
    }
    // (One that starts otherwise counts something else: a trie's children, a
    // task's steps.)
    std::erase_if(foundCounts, [&](const auto &each) {
      return otherwise.contains(each.second) ||
             (allocated.contains(each.first) && !ones.contains(each.second));
    });
  }

  /// The function that a global pointer to one points to first.
  static const clang::FunctionDecl *startsAs(const clang::Expr &callee) {
    const clang::Expr *at = callee.IgnoreParenImpCasts();
    if (const auto *star = llvm::dyn_cast<clang::UnaryOperator>(at);
        star != nullptr && star->getOpcode() == clang::UO_Deref)
      at = star->getSubExpr()->IgnoreParenImpCasts();
    const auto *name = llvm::dyn_cast<clang::DeclRefExpr>(at);
    const auto *pointer = name == nullptr
                              ? nullptr
                              : llvm::dyn_cast<clang::VarDecl>(name->getDecl());
    const clang::Expr *first =
        pointer == nullptr || !pointer->hasGlobalStorage()
            ? nullptr
            : pointer->getAnyInitializer();
    if (first == nullptr)
      return nullptr;
    first = first->IgnoreParenCasts();
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(first);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf)
      first = address->getSubExpr()->IgnoreParenCasts();
    const auto *function = llvm::dyn_cast<clang::DeclRefExpr>(first);
    return function == nullptr
               ? nullptr
               : llvm::dyn_cast<clang::FunctionDecl>(function->getDecl());
  }

  /// Whether `call` releases the block of what is written `place`.
  bool givesBack(const clang::CallExpr &call, const std::string &place,
                 unsigned depth = 0) const {
    if (depth == 3)
      return false;
    const clang::FunctionDecl *callee = call.getDirectCallee();
    // (`static void (*do_free)(void *) = free;`)
    if (callee == nullptr)
      callee = startsAs(*call.getCallee());
    const core::LibraryMatch row =
        callee == nullptr ? core::LibraryMatch()
                          : libraryRowOf(*callee, call.getNumArgs())
                                .value_or(core::LibraryMatch());
    const clang::QualType called = call.getCallee()->getType();
    const auto *type =
        called->isPointerType()
            ? called->getPointeeType()->getAs<clang::FunctionProtoType>()
            : nullptr;
    for (unsigned i = 0; i < call.getNumArgs(); ++i) {
      if (spelledPlace(call.getArg(i)) != place)
        continue;
      if (type != nullptr && i < type->getNumParams() &&
          hasAnnotation(annotationsOf(type->getParamType(i), ast),
                        OwnedAnnotation))
        return true;
      if (callee == nullptr)
        continue;
      const int at = row.entry == nullptr ? -1 : row.rowArgument(i);
      const core::LibraryParam *param =
          at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
      if (param != nullptr &&
          param->effect == core::LibraryParam::Effect::Release)
        return true;
      const clang::FunctionDecl *definition = callee->getDefinition();
      if (definition == nullptr || definition->getBody() == nullptr ||
          i >= definition->getNumParams())
        continue;
      // (A function that destroys the object.)
      const clang::ParmVarDecl *own = definition->getParamDecl(i);
      const std::string inside =
          own->getName().str() + "@" +
          std::to_string(
              own->getCanonicalDecl()->getLocation().getRawEncoding());
      struct Calls : CodeVisitor<Calls> {
        std::vector<const clang::CallExpr *> all;
        // NOLINTNEXTLINE(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
        bool VisitCallExpr(clang::CallExpr *each) {
          all.push_back(each);
          return true;
        }
      } calls;
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
      calls.TraverseStmt(const_cast<clang::Stmt *>(definition->getBody()));
      if (llvm::any_of(calls.all, [&](const clang::CallExpr *each) {
            return givesBack(*each, inside, depth + 1);
          }))
        return true;
    }
    return false;
  }
  mutable bool countsKnown = false;
  mutable DeclMap<const clang::TagDecl *, const clang::FieldDecl *> foundCounts;

  /// The count of what a pointer of `type` points to, said or not.
  const clang::FieldDecl *countOf(clang::QualType type) const {
    if (type.isNull() || !type->isPointerType() || ast.getLangOpts().CPlusPlus)
      return nullptr;
    const clang::FieldDecl *said = refcountOf(type->getPointeeType());
    return said != nullptr ? said : unsaidCount(type);
  }
  /// The functions whose results the unit takes a share of.
  DeclSet<const clang::FunctionDecl *> takenResults;

  /// The count of what a pointer of `type` points to, if no declaration says
  /// that it is one.
  const clang::FieldDecl *unsaidCount(clang::QualType type) const {
    while (!type.isNull() && type->isPointerType())
      type = type->getPointeeType();
    const clang::RecordDecl *record =
        type.isNull() ? nullptr : type->getAsRecordDecl();
    if (record == nullptr)
      return nullptr;
    if (!countsKnown)
      findCounts();
    const auto found = foundCounts.find(record->getCanonicalDecl());
    return found == foundCounts.end() ? nullptr : found->second;
  }

  /// A fix of `target` stating `fact`, at `level`.
  std::optional<Planned> plan(const clang::Decl *target, const Fact &fact,
                              llvm::StringRef level, llvm::StringRef aspect,
                              const std::string &why) {
    target = pattern(target);
    if (target == nullptr || isLibrary(*target))
      return std::nullopt;
    // RFC 0064 §5: what owns, keeps or lends a block with several owners is
    // known once its count is.
    if (fact.kind != "refcount") {
      const auto *function = llvm::dyn_cast<clang::FunctionDecl>(target);
      const auto *value = llvm::dyn_cast<clang::ValueDecl>(target);
      clang::QualType type;
      if (function != nullptr)
        type = function->getReturnType();
      else if (value != nullptr)
        type = value->getType();
      const clang::FieldDecl *count = unsaidCount(type);
      if (count != nullptr)
        return plan(count, {.kind = "refcount", .name = "", .parameter = -1},
                    "certain", "refcount", "");
    }
    Planned planned;
    if (!annotate(target, fact, planned.insertions) ||
        planned.insertions.empty())
      return std::nullopt;
    planned.at = planned.insertions.front().first;
    planned.what =
        spelled(target, planned.insertions, fact.signature.has_value());
    if (planned.what.empty())
      planned.what = macroOf(fact, fact.name) + " on '" + nameOf(target) + "'";
    planned.fix.level = level.str();
    planned.fix.declaration = key(target);
    planned.fix.name = nameOf(target);
    planned.fix.aspect = aspect.str();
    planned.fix.fact = fact.str();
    planned.fix.text = planned.what;
    planned.fix.evidence = why;
    for (const auto &[at, text] : planned.insertions) {
      FixEdit edit{.file = path(at),
                   .offset = sources.getFileOffset(at),
                   .text = text,
                   .needsInclude = !defined(at)};
      // An owner is taken over, which says more than that it is kept.
      if (fact.kind == "owned" && !fact.signature)
        if (const llvm::StringRef kept = keptAt(at); !kept.empty()) {
          edit.removed = kept.str();
          edit.text =
              (kept.starts_with(" ") ? " " : "") + macroOf(fact, fact.name);
          planned.removals.push_back(clang::CharSourceRange::getCharRange(
              at, at.getLocWithOffset(static_cast<int>(kept.size()))));
        }
      planned.fix.edits.push_back(std::move(edit));
    }
    // Nor is what is returned borrowed from an owner that was taken over.
    if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(target);
        parameter != nullptr && fact.str() == "owned")
      for (const clang::FunctionDecl *each :
           llvm::cast<clang::FunctionDecl>(parameter->getDeclContext())
               ->redecls()) {
        const clang::SourceLocation name =
            each->getParamDecl(parameter->getFunctionScopeIndex())
                ->getLocation();
        const clang::SourceLocation end =
            name.isFileID() ? clang::Lexer::getLocForEndOfToken(
                                  name, 0, sources, ast.getLangOpts())
                            : clang::SourceLocation();
        const std::string borrowed = " WEAVEC_LIFETIMEBOUND";
        bool invalid = end.isInvalid();
        if (invalid ||
            !llvm::StringRef(sources.getCharacterData(end, &invalid))
                 .starts_with(borrowed) ||
            invalid)
          continue;
        planned.removals.push_back(clang::CharSourceRange::getCharRange(
            end, end.getLocWithOffset(static_cast<int>(borrowed.size()))));
        planned.fix.edits.push_back({.file = path(end),
                                     .offset = sources.getFileOffset(end),
                                     .text = "",
                                     .removed = borrowed,
                                     .needsInclude = false});
      }
    if (!planned.removals.empty()) {
      const std::string both = "WEAVEC_OWNED WEAVEC_ESCAPES";
      if (const auto found = planned.what.find(both);
          found != std::string::npos)
        planned.what.replace(found, both.size(), "WEAVEC_OWNED");
      planned.fix.text = planned.what;
      for (auto &[at, text] : planned.insertions)
        if (!keptAt(at).empty())
          text = keptAt(at).starts_with(" ") ? " WEAVEC_OWNED" : "WEAVEC_OWNED";
    }
    return planned;
  }

  /// `WEAVEC_ESCAPES`, and the space before it, where it is written at `at`; or
  /// one or more of `WEAVEC_KEPT_BY(…)`.
  llvm::StringRef keptAt(clang::SourceLocation at) const {
    bool invalid = false;
    const llvm::StringRef buffer =
        sources.getBufferData(sources.getFileID(at), &invalid);
    if (invalid)
      return {};
    const llvm::StringRef rest = buffer.drop_front(sources.getFileOffset(at));
    llvm::StringRef after = rest;
    after.consume_front(" ");
    constexpr llvm::StringLiteral KeptBy = "WEAVEC_KEPT_BY(";
    if (after.starts_with(KeptBy)) {
      llvm::StringRef next = after;
      while (next.starts_with(KeptBy) && next.contains(')')) {
        after = next.drop_front(next.find(')') + 1);
        next = after.ltrim();
      }
      return rest.drop_back(after.size());
    }
    if (!after.consume_front("WEAVEC_ESCAPES") ||
        (!after.empty() && clang::isAsciiIdentifierContinue(
                               static_cast<unsigned char>(after.front()))))
      return {};
    return rest.drop_back(after.size());
  }

  /// "declare it '…'", around what a declaration is to say (`WEAVEC_OWNED on
  /// 'name'` where its text cannot be shown, and a text that says it itself).
  static std::string declares(const std::string &what) {
    if (llvm::StringRef(what).starts_with("declare it '") ||
        llvm::StringRef(what).starts_with("say with which results '"))
      return what;
    return llvm::StringRef(what).starts_with("WEAVEC_") &&
                   llvm::StringRef(what).contains(" on '")
               ? "write " + what
               : "declare it '" + what + "'";
  }

  /// A choice (never written): what it says, on what.
  Planned choice(const clang::Decl *target, llvm::StringRef aspect,
                 const std::string &fact, const std::string &what) const {
    Planned planned;
    planned.at = pattern(target)->getLocation();
    planned.what = what;
    planned.fix.level = "choice";
    planned.fix.declaration = key(target);
    planned.fix.name = nameOf(target);
    planned.fix.aspect = aspect.str();
    planned.fix.fact = fact;
    planned.fix.text = what;
    return planned;
  }

  //===--------------------------------------------------------------------===//
  // Wants
  //===--------------------------------------------------------------------===//

  /// Whether a pointer already states a bound.
  bool bounded(const clang::Decl *target) const {
    if (const auto *function = llvm::dyn_cast<clang::FunctionDecl>(target))
      return stated(function->getReturnType()).has_value();
    const auto *value = llvm::dyn_cast<clang::ValueDecl>(target);
    return value == nullptr || stated(value->getType()).has_value();
  }

  /// A bound for `target`, from its evidence: once for each declaration,
  /// which many errors may want.
  llvm::DenseMap<const clang::Decl *, std::vector<Planned>> bounds;
  std::vector<Planned> bound(const clang::Decl *target) {
    if (target == nullptr)
      return {};
    const auto found = bounds.find(target);
    if (found != bounds.end())
      return found->second;
    std::vector<Planned> planned = boundOnce(target);
    bounds[target] = planned;
    return planned;
  }
  std::vector<Planned> boundOnce(const clang::Decl *target) {
    if (bounded(target))
      return {};
    const clang::QualType type =
        llvm::isa<clang::FunctionDecl>(target)
            ? llvm::cast<clang::FunctionDecl>(target)->getReturnType()
            : llvm::cast<clang::ValueDecl>(target)->getType();
    if (!type->isPointerType() || type->isFunctionPointerType())
      return {};
    const Evidence found = gather(target);
    std::vector<Clue> decided = decide(found, target);
    // A string is a character type's.
    llvm::erase_if(decided, [&](const Clue &clue) {
      return llvm::StringRef(clue.fact.kind).starts_with("null_terminated") &&
             !type->getPointeeType()->isAnyCharacterType();
    });
    std::vector<Planned> planned;
    if (const unsigned line =
            decided.size() == 1 ? uncovered(decided.front(), found) : 0;
        line != 0) {
      const Clue &clue = decided.front();
      planned.push_back(choice(target, "bound", clue.fact.str(),
                               "'" + nameOf(target) + "' is " +
                                   macroOf(clue.fact, clue.fact.name) + " (" +
                                   clue.why + "), if that covers what line " +
                                   std::to_string(line) + " reaches"));
      return planned;
    }
    if (decided.size() == 1) {
      // (RFC 0056 amendment 49: a cursor over structs that declares nothing
      // stops where its end is made, so that nothing else can be meant.)
      const bool certain = decided.front().fact.kind == "ended_by" &&
                           !isPositionType(type->getPointeeType());
      if (auto each =
              plan(target, decided.front().fact, certain ? "certain" : "likely",
                   "bound", certain ? "" : decided.front().why))
        planned.push_back(std::move(*each));
      return planned;
    }
    if (decided.size() > 1) {
      std::string what;
      std::string facts;
      for (const Clue &clue : decided) {
        what += (what.empty() ? "" : ", or ") +
                macroOf(clue.fact, clue.fact.name) + " (" + clue.why + ")";
        facts += (facts.empty() ? "" : "|") + clue.fact.str();
      }
      planned.push_back(choice(target, "bound", facts,
                               "'" + nameOf(target) + "' is " + what));
    }
    return planned;
  }

  /// The classes whose objects this file makes as locals (a function may make
  /// one and return it: `[[nodiscard]] Subscription watch(…)`), and those it
  /// makes in any other way: on the heap, as a member, a base, a temporary, by
  /// a template of the library.
  struct Made : CodeVisitor<Made> {
    llvm::DenseMap<const clang::CXXRecordDecl *, unsigned> locals;
    llvm::DenseMap<const clang::CXXRecordDecl *, unsigned> returned;
    llvm::DenseMap<const clang::CXXRecordDecl *, unsigned> all;
    llvm::DenseSet<const clang::CXXRecordDecl *> parts;

    /// The class that a value of `type` is of.
    static const clang::CXXRecordDecl *classOf(clang::QualType type) {
      const clang::CXXRecordDecl *record = type->getAsCXXRecordDecl();
      return record == nullptr ? nullptr : record->getCanonicalDecl();
    }
    void within(llvm::ArrayRef<clang::TemplateArgument> arguments) {
      for (const clang::TemplateArgument &each : arguments)
        if (each.getKind() == clang::TemplateArgument::Pack)
          within(each.pack_elements());
        else if (each.getKind() == clang::TemplateArgument::Type)
          if (const auto *record = classOf(each.getAsType()))
            parts.insert(record);
    }

    // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
    static bool shouldVisitTemplateInstantiations() { return true; }
    bool TraverseDecl(clang::Decl *declaration) {
      if (declaration != nullptr &&
          !llvm::isa<clang::TranslationUnitDecl>(declaration) &&
          isLibrary(*declaration))
        return true;
      return clang::RecursiveASTVisitor<Made>::TraverseDecl(declaration);
    }
    bool VisitVarDecl(clang::VarDecl *variable) {
      if (variable->hasLocalStorage() &&
          !llvm::isa<clang::ParmVarDecl>(variable))
        if (const auto *record = classOf(variable->getType())) {
          ++locals[record];
          if (const clang::Expr *init = variable->getInit();
              init == nullptr ||
              !llvm::isa<clang::CXXConstructExpr>(init->IgnoreImplicit()))
            ++all[record];
        }
      return true;
    }
    bool VisitCXXConstructExpr(clang::CXXConstructExpr *made) {
      ++all[made->getConstructor()->getParent()->getCanonicalDecl()];
      return true;
    }
    bool VisitReturnStmt(clang::ReturnStmt *statement) {
      const clang::Expr *value = statement->getRetValue();
      if (value != nullptr &&
          llvm::isa<clang::CXXConstructExpr>(value->IgnoreImplicit()))
        if (const auto *record = classOf(value->getType()))
          ++returned[record];
      return true;
    }
    /// (`subscriptions.push_back(config.watch(…))`.)
    bool
    VisitMaterializeTemporaryExpr(clang::MaterializeTemporaryExpr *temporary) {
      if (const auto *record = classOf(temporary->getType());
          record != nullptr && !llvm::isa<clang::CXXConstructExpr>(
                                   temporary->getSubExpr()->IgnoreImplicit()))
        ++all[record];
      return true;
    }
    bool VisitDeclRefExpr(clang::DeclRefExpr *named) {
      const auto *function =
          llvm::dyn_cast<clang::FunctionDecl>(named->getDecl());
      if (function != nullptr && isLibrary(*function))
        if (const auto *arguments = function->getTemplateSpecializationArgs())
          within(arguments->asArray());
      return true;
    }
    bool VisitFieldDecl(clang::FieldDecl *field) {
      const auto *record = classOf(field->getType());
      if (record == nullptr)
        return true;
      parts.insert(record);
      if (const auto *made =
              llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(record))
        within(made->getTemplateArgs().asArray());
      return true;
    }
    // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  };
  std::optional<Made> unitMakes;
  bool onlyLocals(const clang::CXXRecordDecl &record) {
    if (!unitMakes)
      unitMakes.emplace().TraverseDecl(ast.getTranslationUnitDecl());
    const clang::CXXRecordDecl *canonical = record.getCanonicalDecl();
    const unsigned locals = unitMakes->locals.lookup(canonical);
    return locals != 0 &&
           unitMakes->all.lookup(canonical) ==
               locals + unitMakes->returned.lookup(canonical) &&
           !unitMakes->parts.contains(canonical);
  }

  /// `type` is made of `record`, or of a template with an argument that is.
  static bool mentions(clang::QualType type, const clang::CXXRecordDecl &record,
                       unsigned depth) {
    const clang::CXXRecordDecl *of = type->getAsCXXRecordDecl();
    if (of == nullptr || depth > 8)
      return false;
    if (of->getCanonicalDecl() == record.getCanonicalDecl())
      return true;
    const auto *made =
        llvm::dyn_cast<clang::ClassTemplateSpecializationDecl>(of);
    return made != nullptr &&
           llvm::any_of(
               made->getTemplateArgs().asArray(),
               [&](const clang::TemplateArgument &argument) {
                 return argument.getKind() == clang::TemplateArgument::Type &&
                        mentions(argument.getAsType(), record, depth + 1);
               });
  }

  /// The body or the initializers of `function` name `member`.
  static bool usesMember(const clang::FunctionDecl *function,
                         const clang::FieldDecl &member) {
    const auto names = [&](const clang::Stmt *statement,
                           const auto &self) -> bool {
      if (statement == nullptr)
        return false;
      const auto *named = llvm::dyn_cast<clang::MemberExpr>(statement);
      return (named != nullptr &&
              declaresSameEntity(named->getMemberDecl(), &member)) ||
             llvm::any_of(statement->children(), [&](const clang::Stmt *child) {
               return self(child, self);
             });
    };
    const clang::FunctionDecl *definition = nullptr;
    if (!function->isDefined(definition))
      return false;
    if (const auto *constructor =
            llvm::dyn_cast<clang::CXXConstructorDecl>(definition);
        constructor != nullptr &&
        llvm::any_of(constructor->inits(),
                     [&](const clang::CXXCtorInitializer *each) {
                       return names(each->getInit(), names);
                     }))
      return true;
    return names(definition->getBody(), names);
  }

  /// The structs that a function of the file keeps in a member of an object
  /// that it has a pointer to (`lexer->ahead = next(lexer);`): what their
  /// pointers borrow, that object may own (RFC 0049, amendment 38).
  std::optional<llvm::DenseSet<const clang::RecordDecl *>> inOthers;
  bool keptInOthers(const clang::RecordDecl &record) {
    if (!inOthers) {
      inOthers.emplace();
      for (const clang::FunctionDecl *function : definitions)
        forEachStatement(function->getBody(), [&](const clang::Stmt *each) {
          const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
          const auto *kept =
              assign == nullptr || assign->getOpcode() != clang::BO_Assign
                  ? nullptr
                  : llvm::dyn_cast<clang::MemberExpr>(
                        assign->getLHS()->IgnoreParens());
          const clang::RecordDecl *stored =
              kept == nullptr ? nullptr : kept->getType()->getAsRecordDecl();
          if (stored != nullptr && kept->isArrow())
            inOthers->insert(stored->getDefinition());
        });
    }
    return inOthers->contains(record.getDefinition());
  }

  /// Whether the unit releases the block of `member` from there.
  bool gaveUp(const clang::FieldDecl *member) {
    const std::map<Slot, Holder> &all = holding();
    const auto found = all.find(Slot{pattern(member), 0});
    return found != all.end() && found->second.taken;
  }

  /// D5: why a member's class is one of views, or nothing. It has no base and
  /// no virtual function, and either its objects are plain values (its members
  /// are scalars, pointers, references, views and structs of scalars, and it
  /// writes no destructor, copy or move), or each one that this file makes is a
  /// local (a guard, whose destructor uses what it points to; the names of a
  /// block, `Scope inner(&outer)`, whatever else they hold), or it is a guard
  /// that can be moved: its destructor and its move constructor use the
  /// member.
  std::string viewing(const clang::FieldDecl *member) {
    // (A pointer to a WEAVEC_ALIASED object is a reference already: RFC 0068.)
    if (refersToAliased(member->getType(), ast))
      return {};
    // In C, a field of a local struct. (One whose block the unit releases from
    // there is an owner: RFC 0061, amendment 65.)
    if (!ast.getLangOpts().CPlusPlus)
      return member->getType()->isPointerType() &&
                     !keptInOthers(*member->getParent()) && !gaveUp(member)
                 ? "a struct keeps a borrowed pointer in '" + nameOf(member) +
                       "'"
                 : "";
    const auto *record =
        llvm::dyn_cast<clang::CXXRecordDecl>(pattern(member)->getDeclContext());
    if (record == nullptr || !record->hasDefinition())
      return {};
    record = record->getDefinition();
    if (record->isPolymorphic() || record->getNumBases() != 0)
      return {};
    const bool plain =
        llvm::all_of(record->fields(), [](const clang::FieldDecl *field) {
          const clang::QualType type = field->getType();
          if (type->isScalarType() || type->isReferenceType())
            return true;
          const auto *view = type->getAsCXXRecordDecl();
          if (view == nullptr || !view->hasDefinition())
            return false;
          // (A range of cells, a color.)
          if (!isLibrary(*view))
            return view->isTriviallyCopyable();
          const std::string name = CxxKinds::qualifiedName(*view);
          return name == "std::basic_string_view" || name == "std::span";
        });
    const auto written = [](const clang::CXXMethodDecl *method) {
      const auto *constructor =
          llvm::dyn_cast<clang::CXXConstructorDecl>(method);
      const bool special =
          llvm::isa<clang::CXXDestructorDecl>(method) ||
          method->isCopyAssignmentOperator() ||
          method->isMoveAssignmentOperator() ||
          (constructor != nullptr && constructor->isCopyOrMoveConstructor());
      return special && !method->isImplicit() && !method->isDefaulted();
    };
    if (plain && llvm::none_of(record->methods(), written))
      return "'" + nameOf(member) + "' is a member of a class of plain values";
    // (`State *current_` beside `std::map<std::string, std::unique_ptr<State>>
    // states_`: what it points to is the object's own.)
    const clang::CXXRecordDecl *pointee =
        member->getType()->getPointeeCXXRecordDecl();
    const bool own =
        pointee != nullptr &&
        llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
          return !field->getType()->isAnyPointerType() &&
                 !field->getType()->isReferenceType() &&
                 mentions(field->getType(), *pointee, 0);
        });
    if (own)
      return {};
    if (onlyLocals(*record))
      return "every '" + record->getNameAsString() +
             "' that this file makes is a local";
    // (`Lock(Lock &&other) : pool_(std::exchange(other.pool_, nullptr)) {}`
    // beside `~Lock() { if (pool_) pool_->give(…); }`.)
    if (const clang::CXXDestructorDecl *ends = record->getDestructor();
        ends != nullptr && written(ends) && usesMember(ends, *member) &&
        llvm::any_of(record->ctors(),
                     [&](const clang::CXXConstructorDecl *each) {
                       return each->isMoveConstructor() && written(each) &&
                              usesMember(each, *member);
                     }))
      return "a '" + record->getNameAsString() + "' that was moved holds none";
    return {};
  }

  /// RFC 0056 §8: `declaration` as the list of found bounds names it.
  void describe(const clang::Decl *declaration) {
    const DeclarationPlace place = FixPlanner::placeOf(*declaration, sources);
    FixPlanner::Target described{.declaration = key(declaration),
                                 .name = nameOf(declaration),
                                 .of = "",
                                 .kind = "global",
                                 .file = place.file,
                                 .line = place.line,
                                 .column = place.column};
    if (const auto *parameter =
            llvm::dyn_cast<clang::ParmVarDecl>(declaration)) {
      described.kind = "parameter";
      if (const auto *function =
              llvm::dyn_cast<clang::FunctionDecl>(parameter->getDeclContext()))
        described.of = function->getQualifiedNameAsString();
    } else if (llvm::isa<clang::FieldDecl>(declaration)) {
      described.kind = "member";
    } else if (llvm::isa<clang::FunctionDecl>(declaration)) {
      described.kind = "result";
    }
    boundWanted = std::move(described);
  }

  //===--------------------------------------------------------------------===//
  // Owners (RFC 0061)
  //===--------------------------------------------------------------------===//

  /// A declaration whose pointer behind `depth` others owns a block.
  struct Owner {
    const clang::Decl *declaration = nullptr;
    unsigned depth = 0;
    bool operator==(const Owner &) const = default;
  };

  struct Owners {
    llvm::SmallVector<Owner, 4> declared;
    /// The locals between, in the order they are reached.
    llvm::SmallVector<const clang::VarDecl *, 4> locals;
    /// One of them is given a new block too.
    bool fresh = false;
    /// It may point into what a function was given, which says so: it is no
    /// owner.
    bool inside = false;
    DeclSet<std::pair<const clang::VarDecl *, unsigned>> seen;
    llvm::SmallPtrSet<const clang::DeclRefExpr *, 8> uses;
  };

  //===--------------------------------------------------------------------===//
  // Rivals: several places that hold one block (RFC 0061 §2)
  //===--------------------------------------------------------------------===//

  using Slot = std::pair<const clang::Decl *, unsigned>;
  /// The links to a node of its own kind that a node has, `next` and `prev`;
  /// none for a list that is linked one way.
  [[nodiscard]] llvm::SmallVector<const clang::FieldDecl *, 4>
  linksOf(clang::QualType node) const {
    llvm::SmallVector<const clang::FieldDecl *, 4> links;
    const clang::RecordDecl *record =
        node.isNull() ? nullptr : node->getAsRecordDecl();
    record = record == nullptr ? nullptr : record->getDefinition();
    if (record != nullptr)
      for (const clang::FieldDecl *field : record->fields())
        if (field->getType()->isPointerType() &&
            clang::ASTContext::hasSameUnqualifiedType(
                field->getType()->getPointeeType(),
                ast.getCanonicalTagType(record)))
          links.push_back(field);
    if (links.size() < 2)
      links.clear();
    return links;
  }

  /// Whether the name of a link says that it leads back.
  [[nodiscard]] static bool leadsBack(const clang::FieldDecl &link) {
    const llvm::StringRef name = link.getName();
    return name.contains_insensitive("prev") ||
           name.contains_insensitive("parent") ||
           name.contains_insensitive("back") ||
           name.contains_insensitive("blink") || name.equals_insensitive("up");
  }

  /// Of those, the one that owns the next node: the only one that does not lead
  /// back; null where the program says another, and for a tree.
  [[nodiscard]] const clang::FieldDecl *ownerLinkOf(clang::QualType node) {
    const clang::FieldDecl *found = nullptr;
    for (const clang::FieldDecl *link : linksOf(node)) {
      // (`struct inst *bound_by;`, beside `next` and `prev`.)
      if (onlyNames(Slot{pattern(link), 0}))
        continue;
      const bool said =
          hasAnnotation(annotationsOf(link->getType(), ast), OwnedAnnotation);
      if (leadsBack(*link) ? said : found != nullptr)
        return nullptr;
      if (!leadsBack(*link))
        found = link;
    }
    return found;
  }

  /// What the pointers at `slot` point to; null for what is no pointer.
  [[nodiscard]] static clang::QualType nodeAt(const Slot &slot) {
    const clang::QualType type = behind(slot.first, slot.second);
    return type.isNull() || !type->isPointerType() ? clang::QualType()
                                                   : type->getPointeeType();
  }

  /// What the unit shows of a place that holds a block.
  struct Holder {
    /// Its block is released, given to an owner or returned.
    bool taken = false;
    /// A loop goes along it (`p = p->next`), or starts from it.
    bool walked = false;
    /// A loop releases every block that it finds along it.
    bool emptied = false;
    /// Every block is put there where it is made, and is taken out of there
    /// where it is released.
    bool registered = false;
    /// A function that returns no block stores one there that it got from a
    /// call.
    bool filled = false;
    /// It is given what a function only finds: `w->focus = next(w->focus);`.
    bool looks = false;
    /// The functions that return the block they store here, those of them that
    /// got it from a call, and the places it was in before.
    DeclSet<const clang::FunctionDecl *> returned;
    DeclSet<const clang::FunctionDecl *> made;
    DeclSet<Slot> before;
    /// The places that are given the same block, both at once.
    DeclSet<Slot> rivals;
    /// Of an end of a list that is linked both ways: the links by which nodes
    /// come to it and go (`n->next = l->head;`, `l->tail = n->prev;`).
    DeclSet<const clang::FieldDecl *> by;
  };
  std::optional<std::map<Slot, Holder>> holders;
  /// RFC 0061 amendment 64: the variables whose block a function takes out of
  /// the places where all are registered, and releases then.
  DeclMap<const clang::VarDecl *, DeclSet<Slot>> registered;
  /// The places where the unit stores what a function returns.
  DeclMap<const clang::FunctionDecl *, DeclSet<Slot>> resultsIn;

  /// The member, the global or the local (or the elements of one) that
  /// `lvalue` is; with `given`, a parameter too.
  static std::optional<Slot> slotOf(const clang::Expr *lvalue,
                                    bool given = false) {
    for (unsigned depth = 0;;) {
      const clang::Expr *e = lvalue->IgnoreParenCasts();
      if (const auto *subscript =
              llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
        lvalue = subscript->getBase();
        ++depth;
      } else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e);
                 unary != nullptr && unary->getOpcode() == clang::UO_Deref) {
        lvalue = unary->getSubExpr();
        ++depth;
      } else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
        return Slot{pattern(member->getMemberDecl()), depth};
      } else {
        const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
        const auto *variable =
            named == nullptr ? nullptr
                             : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
        if (variable == nullptr ||
            (!given && llvm::isa<clang::ParmVarDecl>(variable)))
          return std::nullopt;
        return Slot{pattern(variable), depth};
      }
    }
  }

  /// The local or the parameter that `value` is, through `a = b`.
  static const clang::VarDecl *variableOf(const clang::Expr *value) {
    const clang::Expr *e = value->IgnoreParenCasts();
    while (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      if (assign->getOpcode() != clang::BO_Assign)
        return nullptr;
      e = assign->getRHS()->IgnoreParenCasts();
    }
    const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e);
    const auto *variable =
        named == nullptr ? nullptr
                         : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return variable != nullptr && variable->hasLocalStorage() ? variable
                                                              : nullptr;
  }

  /// The places that are `depth` pointers behind what `value` points to, where
  /// the unit shows them: `*p`, of `p = &t->buckets[i]` and of `p = find(t)`.
  void placesBehind(const clang::Expr *value, unsigned depth,
                    const clang::FunctionDecl *function,
                    DeclSet<const clang::Decl *> &seen, DeclSet<Slot> &found) {
    const clang::Expr *e = value->IgnoreParenCasts();
    if (const auto *branch =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e)) {
      placesBehind(branch->getTrueExpr(), depth, function, seen, found);
      placesBehind(branch->getFalseExpr(), depth, function, seen, found);
      return;
    }
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      callee = callee == nullptr ? nullptr : callee->getDefinition();
      if (callee != nullptr)
        placesReturned(*callee, depth, seen, found);
      return;
    }
    const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e);
    const bool below =
        address != nullptr && address->getOpcode() == clang::UO_AddrOf;
    const std::optional<Slot> slot =
        slotOf(below ? address->getSubExpr() : value, /*given=*/true);
    if (!slot || slot->second + depth < (below ? 1U : 0U))
      return;
    const unsigned at = slot->second + depth - (below ? 1 : 0);
    const auto *local = llvm::dyn_cast<clang::VarDecl>(slot->first);
    if (local == nullptr || !local->hasLocalStorage()) {
      found.insert({slot->first, at});
      return;
    }
    if (at == 0 || local->getType()->isArrayType() || function == nullptr ||
        !seen.insert(local).second)
      return;
    LocalValues values;
    localValues(function->getBody(), values);
    for (const clang::Expr *given : values[local])
      placesBehind(given, at, function, seen, found);
    if (const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(local))
      placesGiven(*parameter, at, seen, found);
  }
  /// `visit`, for each statement in `body`.
  static void each(const clang::Stmt *body,
                   llvm::function_ref<void(const clang::Stmt *)> visit) {
    if (body == nullptr)
      return;
    visit(body);
    for (const clang::Stmt *child : body->children())
      each(child, visit);
  }
  /// Those that the calls of a function of this file alone give `parameter`.
  void placesGiven(const clang::ParmVarDecl &parameter, unsigned depth,
                   DeclSet<const clang::Decl *> &seen, DeclSet<Slot> &found) {
    const auto *of =
        llvm::dyn_cast<clang::FunctionDecl>(parameter.getDeclContext());
    if (of == nullptr || of->isExternallyVisible())
      return;
    const unsigned index = parameter.getFunctionScopeIndex();
    for (const clang::FunctionDecl *caller : definitions)
      each(caller->getBody(), [&](const clang::Stmt *at) {
        const auto *call = llvm::dyn_cast<clang::CallExpr>(at);
        const clang::FunctionDecl *callee =
            call == nullptr ? nullptr : call->getDirectCallee();
        if (callee != nullptr && index < call->getNumArgs() &&
            declaresSameEntity(callee, of))
          placesBehind(call->getArg(index), depth, caller, seen, found);
      });
  }

  void placesReturned(const clang::FunctionDecl &function, unsigned depth,
                      DeclSet<const clang::Decl *> &seen,
                      DeclSet<Slot> &found) {
    const clang::FunctionDecl *definition = function.getDefinition();
    if (definition == nullptr || !seen.insert(definition).second)
      return;
    const std::function<void(const clang::Stmt *)> walk =
        [&](const clang::Stmt *at) {
          if (at == nullptr)
            return;
          if (const auto *leaving = llvm::dyn_cast<clang::ReturnStmt>(at);
              leaving != nullptr && leaving->getRetValue() != nullptr)
            placesBehind(leaving->getRetValue(), depth, definition, seen,
                         found);
          for (const clang::Stmt *child : at->children())
            walk(child);
        };
    walk(definition->getBody());
  }

  /// The places that `lvalue` may be: `slotOf`, and what a local that it goes
  /// through points to.
  DeclSet<Slot> slotsOf(const clang::Expr *lvalue,
                        const clang::FunctionDecl *function) {
    const std::optional<Slot> slot = slotOf(lvalue, /*given=*/true);
    if (!slot)
      return {};
    // (`*at = node_new(t);`, where the callers give `&t->root`.)
    DeclSet<Slot> found;
    const auto *local = llvm::dyn_cast<clang::VarDecl>(slot->first);
    if (const auto *parameter =
            llvm::dyn_cast<clang::ParmVarDecl>(slot->first)) {
      DeclSet<const clang::Decl *> seen = {parameter};
      if (slot->second != 0)
        placesGiven(*parameter, slot->second, seen, found);
    } else {
      found.insert(*slot);
    }
    if (slot->second == 0 || local == nullptr || !local->hasLocalStorage() ||
        local->getType()->isArrayType())
      return found;
    DeclSet<const clang::Decl *> seen = {local};
    LocalValues values;
    localValues(function->getBody(), values);
    for (const clang::Expr *given : values[local])
      placesBehind(given, slot->second, function, seen, found);
    return found;
  }

  /// Whether no run does both statements: they are in different branches, or
  /// the first one's branch leaves before the second.
  static bool exclusive(const clang::Stmt *first, const clang::Stmt *second,
                        const clang::ParentMap &map) {
    llvm::SmallVector<const clang::Stmt *, 16> above;
    for (const clang::Stmt *at = second; at != nullptr; at = map.getParent(at))
      above.push_back(at);
    const clang::Stmt *under = first;
    bool leaves = false;
    for (const clang::Stmt *at = map.getParent(first); at != nullptr;
         under = at, at = map.getParent(at)) {
      const auto *const found = llvm::find(above, at);
      if (found == above.end()) {
        if (const auto *block = llvm::dyn_cast<clang::CompoundStmt>(at))
          leaves = leaves || (!block->body_empty() &&
                              llvm::isa<clang::ReturnStmt, clang::BreakStmt,
                                        clang::ContinueStmt, clang::GotoStmt>(
                                  block->body_back()));
        continue;
      }
      if (leaves)
        return true;
      const clang::Stmt *other = found == above.begin() ? at : *(found - 1);
      const auto *branch = llvm::dyn_cast<clang::IfStmt>(at);
      return branch != nullptr && under != other &&
             under != branch->getCond() && other != branch->getCond();
    }
    return false;
  }

  /// Whether `value`, which `variable` is given, is a member of what it
  /// points to: `p = p->next`, or `next = p->next; … p = next`.
  static bool goesAlong(const clang::Expr *value,
                        const clang::VarDecl *variable,
                        const LocalValues &values) {
    const auto link = [&](const clang::Expr *each) {
      const auto *member =
          llvm::dyn_cast<clang::MemberExpr>(each->IgnoreParenCasts());
      const clang::MemberExpr *node =
          member == nullptr ? nullptr : nodeMember(*member);
      return node != nullptr && variableOf(node->getBase()) == variable;
    };
    if (link(value))
      return true;
    const clang::VarDecl *next = variableOf(value);
    const auto given = next == variable ? values.end() : values.find(next);
    return given != values.end() && llvm::any_of(given->second, link);
  }

  /// The place whose block `variable` is found to be: `function` compares the
  /// two, and then empties the place (`if (a[i] == n) { a[i] = a[--count]; …`);
  /// null if there is none (RFC 0043 amendment 130).
  const clang::Expr *foundPlace(const clang::VarDecl *variable,
                                const clang::FunctionDecl *function) {
    if (variable == nullptr || function == nullptr ||
        !llvm::isa<clang::ParmVarDecl>(variable) || !function->hasBody())
      return nullptr;
    const auto [known, added] = foundPlaces.try_emplace(variable, nullptr);
    if (!added)
      return known->second;
    const auto same = [&](const clang::Expr *a, const clang::Expr *b) {
      llvm::FoldingSetNodeID one;
      llvm::FoldingSetNodeID other;
      a->IgnoreParenCasts()->Profile(one, ast, /*Canonical=*/true);
      b->IgnoreParenCasts()->Profile(other, ast, /*Canonical=*/true);
      return one == other;
    };
    struct Parts : CodeVisitor<Parts> {
      std::vector<const clang::BinaryOperator *> equalities;
      std::vector<const clang::Expr *> emptied;
      DeclSet<const clang::VarDecl *> stepped;
      // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
      // (`if (--a->users > 0) return;`: it is given a share, and is an owner.)
      bool VisitUnaryOperator(clang::UnaryOperator *op) {
        const auto *member = llvm::dyn_cast<clang::MemberExpr>(
            op->getSubExpr()->IgnoreParenCasts());
        if (op->isDecrementOp() && member != nullptr)
          stepped.insert(variableOf(member->getBase()));
        return true;
      }
      bool VisitBinaryOperator(clang::BinaryOperator *op) {
        if (op->isEqualityOp())
          equalities.push_back(op);
        else if (op->getOpcode() == clang::BO_Assign)
          emptied.push_back(op->getLHS());
        return true;
      }
      // (`memmove(&a[i], &a[i + 1], …)`, or the checked form that a header
      // of macOS makes of it, which takes the size of `a[i]` too.)
      bool VisitCallExpr(clang::CallExpr *call) {
        if (call->getNumArgs() >= 3 && rowOf(*call).entry != nullptr)
          if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(
                  call->getArg(0)->IgnoreParenCasts());
              address != nullptr && address->getOpcode() == clang::UO_AddrOf)
            emptied.push_back(address->getSubExpr());
        return true;
      }
      // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
    } parts;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    parts.TraverseStmt(const_cast<clang::Stmt *>(function->getBody()));
    if (parts.stepped.contains(variable))
      return nullptr;
    for (const clang::BinaryOperator *equality : parts.equalities)
      for (const auto &[side, place] :
           {std::pair(equality->getLHS(), equality->getRHS()),
            std::pair(equality->getRHS(), equality->getLHS())}) {
        const clang::Expr *at = place->IgnoreParenCasts();
        const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(at);
        if (variableOf(side) == variable &&
            (llvm::isa<clang::ArraySubscriptExpr>(at) ||
             (unary != nullptr && unary->getOpcode() == clang::UO_Deref)) &&
            llvm::any_of(parts.emptied, [&](const clang::Expr *each) {
              return same(each, at);
            }))
          return known->second = at;
      }
    return nullptr;
  }
  DeclMap<const clang::VarDecl *, const clang::Expr *> foundPlaces;

  /// The pointers among the members that `list` initializes in a struct of C,
  /// with what each is given.
  [[nodiscard]] llvm::SmallVector<
      std::pair<const clang::FieldDecl *, const clang::Expr *>, 2>
  membersGiven(const clang::InitListExpr &list) const {
    llvm::SmallVector<std::pair<const clang::FieldDecl *, const clang::Expr *>,
                      2>
        out;
    const clang::InitListExpr &all =
        list.getSemanticForm() != nullptr ? *list.getSemanticForm() : list;
    const auto *record = ast.getLangOpts().CPlusPlus
                             ? nullptr
                             : all.getType()->getAsRecordDecl();
    if (record == nullptr || isLibrary(*record))
      return out;
    const auto add = [&](const clang::FieldDecl *field,
                         const clang::Expr *value) {
      if (field->getType()->isPointerType() &&
          !llvm::isa<clang::ImplicitValueInitExpr>(value))
        out.emplace_back(field, value);
    };
    if (record->isUnion()) {
      if (const clang::FieldDecl *chosen = all.getInitializedFieldInUnion();
          chosen != nullptr && all.getNumInits() != 0)
        add(chosen, all.getInit(0));
      return out;
    }
    unsigned i = 0;
    for (const clang::FieldDecl *field : record->fields())
      if (!field->isUnnamedBitField() && i < all.getNumInits())
        add(field, all.getInit(i++));
    return out;
  }

  /// Amendment 70: `function` returns a struct of `member`'s type, in which
  /// `member` owns what it points to, or is the other end of a list from the
  /// member that does: `static block block_of(struct inst *i) { block b = {i,
  /// i}; return b; }`.
  bool returnsOwnerIn(const clang::FieldDecl &member,
                      const clang::FunctionDecl *function) {
    const auto *record = function == nullptr || ast.getLangOpts().CPlusPlus
                             ? nullptr
                             : function->getReturnType()->getAsRecordDecl();
    if (record == nullptr || record->getDefinition() == nullptr ||
        member.getType()->getPointeeType().isConstQualified())
      return false;
    const std::function<bool(const clang::RecordDecl &, unsigned)> has =
        [&](const clang::RecordDecl &in, unsigned depth) {
          return declaresSameEntity(&in, member.getParent()) ||
                 (depth < 4 &&
                  llvm::any_of(
                      in.fields(),
                      [&](const clang::FieldDecl *each) {
                        const auto *part = each->getType()->getAsRecordDecl();
                        return part != nullptr &&
                               part->getDefinition() != nullptr &&
                               has(*part->getDefinition(), depth + 1);
                      }));
        };
    if (!has(*record->getDefinition(), 0))
      return false;
    if (gaveUp(&member))
      return true;
    const Slot slot{pattern(&member), 0};
    const clang::FieldDecl *link = ownerLinkOf(nodeAt(slot));
    return link != nullptr && ownerEnd(slot, *link).has_value();
  }

  /// What the last of `a = b = value` gives.
  static const clang::Expr *valueOf(const clang::Expr *given) {
    const auto *assign =
        llvm::dyn_cast<clang::BinaryOperator>(given->IgnoreParenImpCasts());
    return assign == nullptr || assign->getOpcode() != clang::BO_Assign
               ? given
               : valueOf(assign->getRHS());
  }

  const std::map<Slot, Holder> &holding() {
    if (holders)
      return *holders;
    index();
    auto &all = holders.emplace();
    struct Store {
      Slot to;
      /// The assignment, or the call of a function that stores its argument.
      const clang::Expr *at;
      const clang::Expr *value;
    };
    // The unit's functions that release a parameter, and which.
    DeclSet<std::pair<const clang::FunctionDecl *, unsigned>> releasing;
    const auto takes = [&](const clang::CallExpr &call, unsigned i) {
      const core::LibraryMatch row = rowOf(call);
      const int at = row.entry == nullptr ? -1 : row.rowArgument(i);
      const core::LibraryParam *param =
          at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
      if (param != nullptr)
        return param->effect == core::LibraryParam::Effect::Release ||
               param->effect == core::LibraryParam::Effect::Realloc;
      const clang::FunctionDecl *callee = call.getDirectCallee();
      return callee != nullptr && i < callee->getNumParams() &&
             (releasing.contains({callee->getCanonicalDecl(), i}) ||
              hasAnnotation(
                  annotationsOf(callee->getParamDecl(i)->getType(), ast),
                  OwnedAnnotation));
    };
    for (bool changed = true; changed;) {
      changed = false;
      for (const clang::FunctionDecl *function : definitions)
        each(function->getBody(), [&](const clang::Stmt *at) {
          const auto *call = llvm::dyn_cast<clang::CallExpr>(at);
          // (RFC 0064: a share of its block is given up.)
          if (const auto step = countStep(*at, ast, /*declared=*/false);
              step && step->by < 0 && countOf(step->object->getType()))
            if (const auto *parameter =
                    llvm::dyn_cast_or_null<clang::ParmVarDecl>(
                        variableOf(step->object)))
              changed = releasing
                            .insert({function->getCanonicalDecl(),
                                     parameter->getFunctionScopeIndex()})
                            .second ||
                        changed;
          for (unsigned i = 0; call != nullptr && i < call->getNumArgs(); ++i)
            if (const auto *parameter =
                    llvm::dyn_cast_or_null<clang::ParmVarDecl>(
                        variableOf(call->getArg(i)));
                parameter != nullptr && takes(*call, i) &&
                foundPlace(parameter, function) == nullptr)
              changed = releasing
                            .insert({function->getCanonicalDecl(),
                                     parameter->getFunctionScopeIndex()})
                            .second ||
                        changed;
        });
    }
    // The members and globals where they store a parameter.
    DeclMap<std::pair<const clang::FunctionDecl *, unsigned>, DeclSet<Slot>>
        storing;
    const auto storedBy = [&](const clang::CallExpr &call, unsigned i) {
      const clang::FunctionDecl *callee = call.getDirectCallee();
      const auto found = callee == nullptr
                             ? storing.end()
                             : storing.find({callee->getCanonicalDecl(), i});
      return found == storing.end() ? DeclSet<Slot>() : found->second;
    };
    for (bool changed = true; changed;) {
      changed = false;
      for (const clang::FunctionDecl *function : definitions)
        each(function->getBody(), [&](const clang::Stmt *at) {
          const auto note = [&](const clang::Expr *value,
                                const DeclSet<Slot> &slots) {
            const auto *parameter =
                llvm::dyn_cast_or_null<clang::ParmVarDecl>(variableOf(value));
            if (parameter == nullptr || slots.empty())
              return;
            DeclSet<Slot> &known =
                storing[{function->getCanonicalDecl(),
                         parameter->getFunctionScopeIndex()}];
            for (const Slot &slot : slots)
              changed = known.insert(slot).second || changed;
          };
          if (const auto *call = llvm::dyn_cast<clang::CallExpr>(at)) {
            for (unsigned i = 0; i < call->getNumArgs(); ++i)
              note(call->getArg(i), storedBy(*call, i));
          } else if (const auto *list =
                         llvm::dyn_cast<clang::InitListExpr>(at)) {
            for (const auto &[field, value] : membersGiven(*list))
              note(value, {Slot{field, 0}});
          } else if (const auto *assign =
                         llvm::dyn_cast<clang::BinaryOperator>(at);
                     assign != nullptr &&
                     assign->getOpcode() == clang::BO_Assign &&
                     assign->getType()->isPointerType()) {
            const auto slot = slotOf(assign->getLHS());
            const auto *variable =
                slot ? llvm::dyn_cast<clang::VarDecl>(slot->first) : nullptr;
            if (slot &&
                (variable == nullptr || !variable->isLocalVarDeclOrParm()))
              note(valueOf(assign->getRHS()), {*slot});
          }
        });
    }
    // The members and globals that they, and what they call, assign.
    DeclMap<const clang::FunctionDecl *, DeclSet<Slot>> assigning;
    for (bool changed = true; changed;) {
      changed = false;
      for (const clang::FunctionDecl *function : definitions)
        each(function->getBody(), [&](const clang::Stmt *at) {
          DeclSet<Slot> slots;
          if (const auto *call = llvm::dyn_cast<clang::CallExpr>(at);
              call != nullptr && call->getDirectCallee() != nullptr)
            slots = assigning[call->getDirectCallee()->getCanonicalDecl()];
          else if (const auto *assign =
                       llvm::dyn_cast<clang::BinaryOperator>(at);
                   assign != nullptr &&
                   assign->getOpcode() == clang::BO_Assign &&
                   assign->getType()->isPointerType())
            slots = slotsOf(assign->getLHS(), function);
          DeclSet<Slot> &known = assigning[function->getCanonicalDecl()];
          for (const Slot &slot : slots)
            changed = known.insert(slot).second || changed;
        });
    }
    // Whether `at` calls a function that puts something else in `slot`: what
    // was there it moves (`parent->left = z; balance(t, z);`).
    const auto movesOut = [&](const clang::Expr *at, const Slot &slot) {
      const auto *call = llvm::dyn_cast<clang::CallExpr>(at);
      return call != nullptr && call->getDirectCallee() != nullptr &&
             assigning[call->getDirectCallee()->getCanonicalDecl()].contains(
                 slot);
    };
    // The functions that take a parameter out of a list, and of which places.
    DeclMap<const clang::FunctionDecl *,
            std::vector<std::pair<unsigned, DeclSet<Slot>>>>
        unlinkers;
    for (const clang::FunctionDecl *function : definitions) {
      LocalValues values;
      localValues(function->getBody(), values);
      // Every place that a value comes from.
      const auto from = [&](const clang::Expr *value, const auto &then) {
        DeclSet<const clang::VarDecl *> seen;
        const std::function<void(const clang::Expr *)> follow =
            [&](const clang::Expr *at) {
              for (const Slot &slot : slotsOf(at, function))
                then(slot);
              const clang::VarDecl *variable = variableOf(at);
              if (variable != nullptr && seen.insert(variable).second) {
                for (const clang::Expr *given : values[variable])
                  follow(given);
                if (const clang::Expr *place = foundPlace(variable, function))
                  follow(place);
              }
            };
        follow(value);
      };
      std::vector<Store> stores;
      DeclSet<const clang::VarDecl *> returned;
      const clang::ParentMap &map = parents(function);
      // The locals whose block each turn of a loop releases.
      DeclSet<const clang::VarDecl *> releasedInTurn;
      const auto inEachTurn = [&](const clang::Stmt *at) {
        for (const clang::Stmt *up = map.getParent(at); up != nullptr;
             at = std::exchange(up, map.getParent(up))) {
          // (`free(page); return true;`: it releases one, and is done.)
          if (llvm::isa<clang::CompoundStmt>(up) &&
              std::any_of(
                  std::find(up->child_begin(), up->child_end(), at),
                  up->child_end(), [](const clang::Stmt *after) {
                    return llvm::isa_and_nonnull<
                        clang::ReturnStmt, clang::BreakStmt, clang::GotoStmt>(
                        after);
                  }))
            return false;
          if (llvm::isa<clang::ForStmt, clang::WhileStmt, clang::DoStmt>(up))
            return true;
          if (!llvm::isa<clang::CompoundStmt, clang::Expr, clang::DeclStmt>(up))
            return false;
        }
        return false;
      };
      // Every function whose result `value` is; `seen`: the locals between.
      const auto made = [&](const clang::Expr *value,
                            DeclSet<const clang::VarDecl *> &seen,
                            const auto &then) {
        const std::function<void(const clang::Expr *)> follow =
            [&](const clang::Expr *at) {
              if (const auto *call =
                      llvm::dyn_cast<clang::CallExpr>(at->IgnoreParenCasts());
                  call != nullptr && call->getDirectCallee() != nullptr)
                then(call->getDirectCallee()->getCanonicalDecl());
              const clang::VarDecl *variable = variableOf(at);
              if (variable != nullptr && seen.insert(variable).second)
                for (const clang::Expr *each : values[variable])
                  follow(each);
            };
        follow(value);
      };
      const auto taken = [&](const clang::Expr *value, const clang::Stmt *by) {
        from(value, [&](const Slot &slot) { all[slot].taken = true; });
        DeclSet<const clang::VarDecl *> seen;
        made(value, seen, [&](const clang::FunctionDecl *callee) {
          takenResults.insert(callee);
        });
        if (inEachTurn(by))
          releasedInTurn.insert(seen.begin(), seen.end());
      };
      each(function->getBody(), [&](const clang::Stmt *at) {
        if (const auto step = countStep(*at, ast, /*declared=*/false);
            step && step->by < 0 && countOf(step->object->getType()))
          taken(step->object, at);
        if (const auto *call = llvm::dyn_cast<clang::CallExpr>(at)) {
          for (unsigned i = 0; i < call->getNumArgs(); ++i) {
            if (takes(*call, i))
              taken(call->getArg(i), call);
            for (const Slot &slot : storedBy(*call, i))
              stores.push_back(
                  {.to = slot, .at = call, .value = call->getArg(i)});
          }
        } else if (const auto *leaving =
                       llvm::dyn_cast<clang::ReturnStmt>(at)) {
          // (A member that is returned is often only looked at.)
          if (leaving->getRetValue() != nullptr)
            if (const clang::VarDecl *variable =
                    variableOf(leaving->getRetValue())) {
              all[Slot{variable, 0}].taken = true;
              returned.insert(variable);
            }
        } else if (const auto *assign =
                       llvm::dyn_cast<clang::BinaryOperator>(at);
                   assign != nullptr &&
                   assign->getOpcode() == clang::BO_Assign &&
                   assign->getType()->isPointerType()) {
          for (const Slot &slot : slotsOf(assign->getLHS(), function))
            stores.push_back(
                {.to = slot, .at = assign, .value = valueOf(assign->getRHS())});
        } else if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(at)) {
          // (Amendment 70: `struct list l = {n, n};`.)
          for (const auto &[field, value] : membersGiven(*list))
            stores.push_back(
                {.to = Slot{field, 0}, .at = value, .value = value});
        }
      });
      for (const Store &store : stores) {
        if (const clang::VarDecl *variable = variableOf(store.value);
            variable != nullptr && !returned.contains(variable) &&
            llvm::any_of(values[variable], [&](const clang::Expr *value) {
              return givesOwner(value);
            }))
          all[store.to].filled = true;
        if (const clang::VarDecl *variable = variableOf(store.value);
            variable != nullptr && returned.contains(variable)) {
          all[store.to].returned.insert(function->getCanonicalDecl());
          if (llvm::any_of(values[variable], [](const clang::Expr *value) {
                return llvm::isa<clang::CallExpr>(value->IgnoreParenCasts());
              }))
            all[store.to].made.insert(function->getCanonicalDecl());
        }
        DeclSet<const clang::VarDecl *> seen;
        made(store.value, seen, [&](const clang::FunctionDecl *callee) {
          resultsIn[callee].insert(store.to);
          if (onlyFinds(*callee))
            all[store.to].looks = true;
        });
        // (`for (i = b.last; i; i = i->prev) use(block_of(i));`: that says
        // nothing of the ends.)
        const clang::VarDecl *walker = variableOf(store.value);
        const auto steps =
            walker == nullptr ? values.end() : values.find(walker);
        const bool walks =
            steps != values.end() &&
            llvm::any_of(steps->second, [&](const clang::Expr *value) {
              return goesAlong(value, walker, values);
            });
        from(store.value, [&](const Slot &slot) {
          const auto *local = llvm::dyn_cast<clang::VarDecl>(slot.first);
          if (local != nullptr && local->isLocalVarDeclOrParm())
            return;
          all[store.to].before.insert(slot);
          if (walks)
            return;
          for (const auto &[end, link] :
               {std::pair(store.to, slot), std::pair(slot, store.to)})
            if (const auto *field =
                    llvm::dyn_cast<clang::FieldDecl>(link.first);
                field != nullptr && link.second == 0) {
              const auto links = linksOf(nodeAt(end));
              if (llvm::is_contained(links, field) &&
                  !llvm::is_contained(links, end.first))
                all[end].by.insert(field);
            }
        });
      }
      // A local that goes along a member goes along what it starts from too.
      for (const auto &[variable, given] : values)
        for (const clang::Expr *value : given) {
          if (!goesAlong(value, variable, values))
            continue;
          const auto along = [&](const clang::Expr *start) {
            if (const auto slot = slotOf(start)) {
              Holder &holder = all[*slot];
              holder.walked = true;
              if (releasedInTurn.contains(variable))
                holder.emptied = true;
            }
          };
          for (const clang::Expr *start : given)
            along(start);
          // (`next = n->next; free(n); n = next;`: it goes along the link.)
          if (const auto saved = values.find(variableOf(value));
              saved != values.end())
            for (const clang::Expr *link : saved->second)
              if (goesAlong(link, variable, values))
                along(link);
        }
      // So does what takes its first element off: `h = l->head; l->head =
      // h->next;`.
      for (const Store &store : stores) {
        const auto *member =
            llvm::dyn_cast<clang::MemberExpr>(store.value->IgnoreParenCasts());
        const clang::MemberExpr *node =
            member == nullptr ? nullptr : nodeMember(*member);
        const clang::VarDecl *first =
            node == nullptr ? nullptr : variableOf(node->getBase());
        if (first == nullptr ||
            llvm::none_of(values[first], [&](const clang::Expr *given) {
              return slotOf(given) == store.to;
            }))
          continue;
        all[store.to].walked = true;
        if (const auto link = slotOf(member))
          all[*link].walked = true;
      }
      for (const clang::ParmVarDecl *parameter : function->parameters()) {
        DeclSet<Slot> places;
        for (const Store &store : stores)
          if (const auto link = unlinks(store.value, *parameter, *function)) {
            places.insert(store.to);
            places.insert(*link);
          }
        if (places.size() > 1)
          unlinkers[function->getCanonicalDecl()].emplace_back(
              parameter->getFunctionScopeIndex(), std::move(places));
      }
      const auto text = [&](const clang::Expr *e) {
        return sourceText(clang::CharSourceRange::getTokenRange(
                              e->IgnoreParenCasts()->getSourceRange()),
                          sources, ast.getLangOpts())
            .str();
      };
      const auto baseOf = [&](const clang::Expr *at) {
        const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(at);
        const clang::Expr *to =
            assign == nullptr ? nullptr : assign->getLHS()->IgnoreParenCasts();
        // (`dir->children[dir->count++] = child;`.)
        while (const auto *element =
                   llvm::dyn_cast_or_null<clang::ArraySubscriptExpr>(to))
          to = element->getBase()->IgnoreParenCasts();
        const auto *member = llvm::dyn_cast_or_null<clang::MemberExpr>(to);
        return member == nullptr ? std::string() : text(member->getBase());
      };
      // (`low->left->up = low;`: a link back owns nothing.)
      const auto back = [&](const Store &store) {
        const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(store.at);
        return assign != nullptr && storesReference(*assign, *function);
      };
      llvm::erase_if(stores, back);
      for (auto first = stores.begin(); first != stores.end(); ++first)
        for (auto second = std::next(first); second != stores.end(); ++second) {
          // (Where one call stores it in two, the callee's body says how.)
          if (first->to == second->to || first->at == second->at ||
              llvm::isa<clang::FieldDecl>(first->to.first) !=
                  llvm::isa<clang::FieldDecl>(second->to.first) ||
              movesOut(second->at, first->to) ||
              exclusive(first->at, second->at, map) ||
              exclusive(second->at, first->at, map))
            continue;
          const clang::VarDecl *variable = variableOf(first->value);
          // One block, stored in both. (`w->root = w->focus = make();`)
          const bool same =
              (first->value == second->value &&
               llvm::isa<clang::CallExpr>(first->value->IgnoreParenCasts())) ||
              (variable != nullptr && variable == variableOf(second->value) &&
               llvm::none_of(values[variable], [&](const clang::Expr *given) {
                 const clang::SourceLocation at = given->getBeginLoc();
                 // (`right = take_min(right, &min); min->right = right;` too.)
                 return !sources.isBeforeInTranslationUnit(
                            at, first->at->getBeginLoc()) &&
                        sources.isBeforeInTranslationUnit(
                            at, second->at->getBeginLoc());
               }));
          // `a->next = b; b->prev = a;`: two ways through one list.
          const auto paired = [&](const Store &one, const Store &two) {
            const std::string base = baseOf(one.at);
            const std::string other = baseOf(two.at);
            return !base.empty() && !other.empty() && base == text(two.value) &&
                   other == text(one.value);
          };
          if (same || paired(*first, *second)) {
            all[first->to].rivals.insert(second->to);
            all[second->to].rivals.insert(first->to);
          }
        }
    }
    for (const clang::FunctionDecl *function : definitions) {
      // (One that is in two lists, `unlink(room, m); unlink(user, m);
      // free(m);`, has a group for each, of which one owns it: amendment 91.)
      DeclMap<const clang::VarDecl *, std::vector<DeclSet<Slot>>> out;
      DeclSet<const clang::VarDecl *> released;
      const auto takesOut = [&](const clang::FunctionDecl *callee,
                                const auto &given) {
        if (const auto known = unlinkers.find(callee->getCanonicalDecl());
            known != unlinkers.end())
          for (const auto &[index, places] : known->second)
            if (const clang::VarDecl *variable = given(index);
                variable != nullptr &&
                llvm::any_of(places, [&](const Slot &place) {
                  return !all[place].made.empty() || all[place].filled;
                })) {
              std::vector<DeclSet<Slot>> &groups = out[variable];
              const auto same =
                  std::ranges::find_if(groups, [&](const DeclSet<Slot> &group) {
                    return llvm::any_of(places, [&](const Slot &place) {
                      return group.contains(place);
                    });
                  });
              if (same == groups.end())
                groups.emplace_back(places.begin(), places.end());
              else
                same->insert(places.begin(), places.end());
            }
      };
      takesOut(function,
               [&](unsigned index) { return function->getParamDecl(index); });
      each(function->getBody(), [&](const clang::Stmt *at) {
        const auto *call = llvm::dyn_cast<clang::CallExpr>(at);
        if (call == nullptr)
          return;
        for (unsigned i = 0; i < call->getNumArgs(); ++i)
          if (const clang::VarDecl *given = variableOf(call->getArg(i));
              given != nullptr && takes(*call, i))
            released.insert(given);
        if (const clang::FunctionDecl *callee = call->getDirectCallee())
          takesOut(callee, [&](unsigned index) {
            return index < call->getNumArgs() ? variableOf(call->getArg(index))
                                              : nullptr;
          });
      });
      for (const auto &[variable, groups] : out)
        if (released.contains(variable)) {
          const auto chosen =
              std::ranges::find_if(groups, [&](const DeclSet<Slot> &group) {
                return llvm::any_of(group, [&](const Slot &place) {
                  return all[place].registered;
                });
              });
          const DeclSet<Slot> &places =
              chosen == groups.end() ? groups.front() : *chosen;
          registered[variable] = places;
          for (const Slot &place : places)
            all[place].registered = true;
        }
    }
    return all;
  }

  /// Amendment 94: the places that have the block of `owner`, a parameter that
  /// its function takes out of a list through the node's link back: the link,
  /// and the other places that the same value goes to (`if (n->prev)
  /// n->prev->next = n->next; else l->head = n->next;`, and so with the node
  /// that takes its place). None for any other. Amendment 103: or that
  /// another function takes out for it (`leave(u); free(u);`).
  /// (`locals`: or a local that a function which only looks found: amendment
  /// 105.)
  // NOLINTNEXTLINE(misc-no-recursion)
  DeclSet<Slot> listsOf(const Owner &owner, unsigned depth = 0,
                        bool locals = false) {
    DeclSet<Slot> places;
    const auto *parameter = llvm::dyn_cast<clang::VarDecl>(owner.declaration);
    const auto *given = llvm::dyn_cast<clang::ParmVarDecl>(owner.declaration);
    const auto *function =
        parameter == nullptr || owner.depth != 0 ||
                (given == nullptr &&
                 (!locals || !parameter->hasLocalStorage() ||
                  !parameter->getType()->isPointerType()))
            ? nullptr
            : llvm::dyn_cast<clang::FunctionDecl>(parameter->getDeclContext());
    function = function == nullptr ? nullptr : function->getDefinition();
    if (function == nullptr || ast.getLangOpts().CPlusPlus)
      return places;
    if (given != nullptr)
      parameter = function->getParamDecl(given->getFunctionScopeIndex());
    // `f`, of `n->prev->f`, where `prev` is another link of the node.
    const auto before = [&](const clang::Expr *to) -> const clang::FieldDecl * {
      const auto *link = llvm::dyn_cast<clang::MemberExpr>(to->IgnoreParens());
      const auto *back = link == nullptr || !link->isArrow()
                             ? nullptr
                             : llvm::dyn_cast<clang::MemberExpr>(
                                   link->getBase()->IgnoreParenImpCasts());
      const auto *field =
          link == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::FieldDecl>(link->getMemberDecl());
      return back != nullptr && back->isArrow() && field != nullptr &&
                     variableOf(back->getBase()) == parameter &&
                     back->getMemberDecl() != field &&
                     clang::ASTContext::hasSameUnqualifiedType(
                         link->getType(), parameter->getType())
                 ? field
                 : nullptr;
    };
    llvm::SmallVector<const clang::BinaryOperator *, 8> assigns;
    llvm::MapVector<const clang::FieldDecl *, const clang::Expr *> links;
    forEachStatement(function->getBody(), [&](const clang::Stmt *each) {
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      if (assign == nullptr || assign->getOpcode() != clang::BO_Assign)
        return;
      assigns.push_back(assign);
      if (const clang::FieldDecl *next = before(assign->getLHS()))
        links[next] = assign->getRHS();
    });
    if (links.empty()) {
      // (Not one that only some nodes are in, `if (c->listed) remove(t, c);`,
      // nor where a node has an array of others: a tree, whose nodes are in a
      // list too.)
      const clang::RecordDecl *node =
          parameter->getType()->getPointeeType()->getAsRecordDecl();
      const auto *block =
          llvm::dyn_cast<clang::CompoundStmt>(function->getBody());
      if (depth > 2 || node == nullptr || block == nullptr ||
          node->getDefinition() == nullptr ||
          llvm::any_of(node->getDefinition()->fields(),
                       [&](const clang::FieldDecl *field) {
                         return field->getType()->isArrayType() &&
                                clang::ASTContext::hasSameUnqualifiedType(
                                    ast.getBaseElementType(field->getType()),
                                    parameter->getType());
                       }))
        return places;
      for (const clang::Stmt *each : block->body()) {
        const auto *call = llvm::dyn_cast<clang::CallExpr>(each);
        const clang::FunctionDecl *callee =
            call == nullptr ? nullptr : call->getDirectCallee();
        if (callee == nullptr)
          continue;
        for (unsigned i = 0;
             i < std::min(call->getNumArgs(), callee->getNumParams()); ++i)
          if (places.empty() && variableOf(call->getArg(i)) == parameter)
            places =
                listsOf({.declaration = callee->getParamDecl(i), .depth = 0U},
                        depth + 1);
      }
      return places;
    }
    const auto placesOf = [&](const clang::FieldDecl *link,
                              const clang::Expr *value) {
      DeclSet<Slot> all;
      const auto isLink = [&](const clang::Expr *e) {
        const auto *member =
            llvm::dyn_cast<clang::MemberExpr>(e->IgnoreParenImpCasts());
        return member != nullptr && member->isArrow() &&
               member->getMemberDecl() == link &&
               variableOf(member->getBase()) == parameter;
      };
      // What goes there has the rest of the list: the link, or a node that has.
      const clang::VarDecl *with = variableOf(value);
      const bool passes =
          isLink(value) ||
          (with != nullptr &&
           llvm::any_of(assigns, [&](const clang::BinaryOperator *assign) {
             const auto *to = llvm::dyn_cast<clang::MemberExpr>(
                 assign->getLHS()->IgnoreParens());
             return to != nullptr && to->isArrow() &&
                    to->getMemberDecl() == link &&
                    variableOf(to->getBase()) == with &&
                    isLink(assign->getRHS());
           }));
      if (!passes)
        return all;
      all.insert(Slot{link->getCanonicalDecl(), 0U});
      for (const clang::BinaryOperator *assign : assigns)
        if (with != nullptr ? variableOf(assign->getRHS()) == with
                            : isLink(assign->getRHS()))
          if (const auto slot = slotOf(assign->getLHS());
              slot && llvm::isa<clang::FieldDecl>(slot->first) &&
              clang::ASTContext::hasSameUnqualifiedType(
                  behind(slot->first, slot->second), parameter->getType()))
            all.insert(*slot);
      return all;
    };
    // (Amendment 103: `n->next->prev = n->prev;` looks the same. The link that
    // owns leads from the list's first node, which something else points to.)
    const clang::FieldDecl *owns =
        ownerLinkOf(parameter->getType()->getPointeeType());
    for (const auto &[link, value] : links) {
      DeclSet<Slot> all = placesOf(link, value);
      if (link->getCanonicalDecl() == owns ||
          (owns == nullptr && all.size() > places.size()))
        places = std::move(all);
    }
    return places;
  }

  /// The link of a node that `value` reads to put it where `parameter` is in a
  /// list: `*at = (*at)->next;` or `*at = p->next;`, where `function` compares
  /// what it finds with `p`.
  static std::optional<Slot> unlinks(const clang::Expr *value,
                                     const clang::ParmVarDecl &parameter,
                                     const clang::FunctionDecl &function) {
    const auto *member =
        llvm::dyn_cast<clang::MemberExpr>(value->IgnoreParenCasts());
    const clang::MemberExpr *node =
        member == nullptr ? nullptr : nodeMember(*member);
    if (node == nullptr ||
        !llvm::isa<clang::FieldDecl>(member->getMemberDecl()) ||
        !clang::ASTContext::hasSameUnqualifiedType(
            member->getType().getCanonicalType(),
            parameter.getType().getCanonicalType()))
      return std::nullopt;
    const clang::VarDecl *named = variableOf(node->getBase());
    if (named != &parameter && llvm::isa_and_nonnull<clang::ParmVarDecl>(named))
      return std::nullopt;
    bool compared = false;
    forEachStatement(function.getBody(), [&](const clang::Stmt *at) {
      const auto *test = llvm::dyn_cast<clang::BinaryOperator>(at);
      if (test == nullptr || !test->isEqualityOp() ||
          !test->getLHS()->getType()->isPointerType())
        return;
      const bool left = variableOf(test->getLHS()) == &parameter;
      const bool right = variableOf(test->getRHS()) == &parameter;
      const clang::Expr *other = left ? test->getRHS() : test->getLHS();
      compared = compared ||
                 (left != right &&
                  !llvm::isa<clang::IntegerLiteral>(other->IgnoreParenCasts()));
    });
    return compared ? slotOf(member) : std::nullopt;
  }

  /// What `owner` is among the places that hold the same block, of which one
  /// owns it: the one its block is taken from, or, of several, the one that a
  /// loop goes along. The others are references.
  enum class Standing : std::uint8_t { Owner, Reference, Unknown };
  /// RFC 0064 §5: of the pointers to a struct that counts its owners, those
  /// whose share the unit gives up are owners, as many as there are; what holds
  /// a block that a function makes and returns to an owner, and gives up none,
  /// is a reference (`table[h] = a; return a;`).
  std::optional<Standing> standingOfShare(const Owner &owner) {
    if (countOf(behind(owner.declaration, owner.depth)) == nullptr)
      return std::nullopt;
    if (const auto *function =
            llvm::dyn_cast<clang::FunctionDecl>(owner.declaration))
      return takenResults.contains(function->getCanonicalDecl())
                 ? std::optional(Standing::Owner)
                 : std::nullopt;
    const std::map<Slot, Holder> &all = holding();
    DeclSet<Slot> seen;
    const std::function<bool(const Slot &)> refers = [&](const Slot &slot) {
      const auto found = all.find(slot);
      if (found == all.end() || found->second.taken ||
          !seen.insert(slot).second)
        return false;
      return llvm::any_of(found->second.returned,
                          [&](const clang::FunctionDecl *each) {
                            return takenResults.contains(each);
                          }) ||
             llvm::any_of(found->second.before, refers);
    };
    const Slot slot{pattern(owner.declaration), owner.depth};
    if (const auto found = all.find(slot);
        found != all.end() && found->second.taken)
      return Standing::Owner;
    return refers(slot) ? std::optional(Standing::Reference) : std::nullopt;
  }

  /// Whether `slot` only refers to blocks: a function stores one there that it
  /// made and returns, and the unit releases it from where the callers put
  /// what they are given, and never from here (`n->next = pool->nodes;
  /// pool->nodes = n; return n;`, RFC 0061 amendment 61).
  bool besideResult(const Slot &slot) {
    const std::map<Slot, Holder> &all = holding();
    DeclSet<Slot> seen;
    const std::function<bool(const Slot &)> refers = [&](const Slot &each) {
      const auto found = all.find(each);
      if (found == all.end() || found->second.taken ||
          found->second.registered || !seen.insert(each).second)
        return false;
      return llvm::any_of(
                 found->second.made,
                 [&](const clang::FunctionDecl *function) {
                   const auto places = resultsIn.find(function);
                   return places != resultsIn.end() &&
                          llvm::any_of(places->second, [&](const Slot &place) {
                            const auto holder = all.find(place);
                            return place != slot && holder != all.end() &&
                                   holder->second.taken;
                          });
                 }) ||
             llvm::any_of(found->second.before, refers);
    };
    return refers(slot);
  }

  /// Amendment 70: whether `slot`, a member of a struct that only this file
  /// knows, is given what another place holds and the unit releases from there,
  /// and never releases it or goes along it: `i->bound_by = b.first;`.
  bool onlyNames(const Slot &slot) {
    const auto *field = llvm::dyn_cast<clang::FieldDecl>(slot.first);
    const std::map<Slot, Holder> &all = holding();
    const auto found = all.find(slot);
    return field != nullptr && found != all.end() && !found->second.taken &&
           !found->second.walked && !found->second.registered &&
           found->second.made.empty() &&
           sources.isInMainFile(
               sources.getExpansionLoc(field->getLocation())) &&
           // (`*list = e->next;`: what it holds goes on.)
           llvm::none_of(all,
                         [&](const auto &each) {
                           return each.first != slot &&
                                  each.second.before.contains(slot);
                         }) &&
           llvm::any_of(found->second.before, [&](const Slot &place) {
             const auto holder = all.find(place);
             return holder != all.end() && place.first != field &&
                    (holder->second.taken || holder->second.emptied ||
                     !holder->second.by.empty());
           });
  }

  /// Of the ends of a list that is linked both ways, of which `slot` is one,
  /// the one that the link `link`, which owns, leads from; none if the unit
  /// does not show which it is.
  std::optional<Slot> ownerEnd(const Slot &slot, const clang::FieldDecl &link) {
    const std::map<Slot, Holder> &all = holding();
    const auto links = linksOf(nodeAt(slot));
    const auto found = all.find(slot);
    if (found == all.end() || llvm::is_contained(links, slot.first))
      return std::nullopt;
    // (`by` may show nothing of the first, where none is taken from it.)
    const auto refers = [&](const Holder &end) {
      return !end.by.empty() && !end.by.contains(&link);
    };
    if (!refers(found->second) && !found->second.by.empty())
      return slot;
    std::optional<Slot> other;
    bool any = false;
    for (const Slot &rival : found->second.rivals) {
      if (llvm::is_contained(links, rival.first))
        continue;
      any = true;
      if (!refers(all.at(rival)))
        other = rival;
    }
    if (refers(found->second))
      return other;
    return any && !other ? std::optional(slot) : std::nullopt;
  }

  /// The places that own the block of `owner`, a variable whose block its
  /// function takes out of there.
  const DeclSet<Slot> *registeredIn(const Owner &owner) {
    const auto *variable = llvm::dyn_cast<clang::VarDecl>(owner.declaration);
    // (RFC 0064: each place that holds an object with a count may own it.)
    if (variable == nullptr || owner.depth != 0 ||
        countOf(variable->getType()) != nullptr)
      return nullptr;
    (void)holding();
    const auto known = registered.find(variable);
    return known == registered.end() ? nullptr : &known->second;
  }

  Standing standing(const Owner &owner, std::string &others) {
    const std::map<Slot, Holder> &all = holding();
    if (const std::optional<Standing> shares = standingOfShare(owner))
      return *shares;
    // (What a function returns a pointer to is what that is; so is what one is
    // given a pointer to.)
    const auto *finder = llvm::dyn_cast<clang::FunctionDecl>(owner.declaration);
    const auto *parameter =
        llvm::dyn_cast<clang::ParmVarDecl>(owner.declaration);
    if (finder != nullptr || parameter != nullptr) {
      DeclSet<const clang::Decl *> seen;
      DeclSet<Slot> places;
      if (finder != nullptr)
        placesReturned(*finder, owner.depth, seen, places);
      else
        placesGiven(*parameter, owner.depth, seen, places);
      const bool refers =
          !places.empty() && llvm::all_of(places, [&](const Slot &place) {
            return standing({.declaration = place.first, .depth = place.second},
                            others) == Standing::Reference;
          });
      others.clear();
      return refers ? Standing::Reference : Standing::Owner;
    }
    const auto found = all.find({pattern(owner.declaration), owner.depth});
    if (found == all.end())
      return Standing::Owner;
    if (besideResult(found->first) || onlyNames(found->first))
      return Standing::Reference;
    const auto rank = [&](const Slot &slot, const Holder &holder) {
      const Owner each{.declaration = slot.first, .depth = slot.second};
      return std::tuple(says(each, OwnedAnnotation), holder.registered,
                        holder.taken, holder.walked, holder.emptied,
                        // (What another place still owns.)
                        !holder.looks);
    };
    // A list that is linked both ways: the end that its owner link leads to
    // owns the nodes, whichever end they are taken from.
    if (const clang::FieldDecl *link = ownerLinkOf(nodeAt(found->first))) {
      if (found->first.first == link)
        return Standing::Owner;
      if (llvm::is_contained(linksOf(nodeAt(found->first)), found->first.first))
        return Standing::Reference;
      if (const std::optional<Slot> end = ownerEnd(found->first, *link))
        return *end == found->first ? Standing::Owner : Standing::Reference;
    }
    const auto own = rank(found->first, found->second);
    Standing result = Standing::Owner;
    std::set<std::string> names;
    for (const Slot &slot : found->second.rivals) {
      const clang::QualType type = behind(slot.first, slot.second);
      // (What borrows or only reads is none.)
      if (type.isNull() || !type->isPointerType() ||
          type->getPointeeType().isConstQualified() ||
          hasAnnotation(annotationsOf(type, ast), BorrowedAnnotation))
        continue;
      const auto other = rank(slot, all.at(slot));
      if (other > own)
        return Standing::Reference;
      if (other == own) {
        result = Standing::Unknown;
        names.insert("'" + nameOf(slot.first) + "'");
      }
    }
    others = llvm::join(names, ", ");
    return result;
  }

  /// Whether all that `callee`, whose body is seen, returns is null: `p =
  /// release(p);`.
  [[nodiscard]] bool givesNull(const clang::FunctionDecl &callee) const {
    const clang::FunctionDecl *definition = nullptr;
    if (!callee.getReturnType()->isPointerType() || !callee.hasBody(definition))
      return false;
    bool any = false;
    bool others = false;
    forEachStatement(definition->getBody(), [&](const clang::Stmt *each) {
      const auto *ret = llvm::dyn_cast<clang::ReturnStmt>(each);
      const clang::Expr *value = ret == nullptr ? nullptr : ret->getRetValue();
      if (value == nullptr)
        return;
      any = true;
      others = others || value->isNullPointerConstant(
                             ast, clang::Expr::NPC_ValueDependentIsNotNull) ==
                             clang::Expr::NPCK_NotNull;
    });
    return any && !others;
  }

  /// The values that `use`, of a local of `function`, may have: `p = quote(s);
  /// … free(p); … p = skip(line);` releases what `quote` returned (amendment
  /// 89). None if that is not known. (What is stored through the address of the
  /// local is no value that the source shows.)
  static std::optional<ValueSet> valuesOf(const clang::DeclRefExpr &use,
                                          const clang::FunctionDecl *function) {
    const auto *local = llvm::dyn_cast<clang::VarDecl>(use.getDecl());
    if (local == nullptr || function == nullptr || !function->hasBody() ||
        !local->hasLocalStorage() || llvm::isa<clang::ParmVarDecl>(local) ||
        local->getType()->isArrayType())
      return std::nullopt;
    bool inside = false;
    forEachStatement(function->getBody(), [&](const clang::Stmt *each) {
      inside = inside || each == &use;
    });
    if (!inside)
      return std::nullopt;
    return valuesAt(*local, use, *function->getBody());
  }

  /// Whether the result of `call` may point into what it is given, and not to
  /// where a block starts: `char *skip(char *s WEAVEC_LIFETIMEBOUND);`. Not
  /// `check(strdup(s))`, which gives back what it was given (amendment 89).
  bool pointsInside(const clang::CallExpr &call,
                    const clang::FunctionDecl &callee) {
    const clang::FunctionDecl *definition = callee.getDefinition();
    for (unsigned i = 0; i < callee.getNumParams() && i < call.getNumArgs();
         ++i) {
      if (!callee.getParamDecl(i)->hasAttr<clang::LifetimeBoundAttr>())
        continue;
      if (definition != nullptr
              ? isStepped(*definition->getParamDecl(i))
              : !givesOwner(call.getArg(i)) &&
                    !hasAnnotation(
                        annotationsOf(call.getArg(i)->getType(), ast),
                        OwnedAnnotation))
        return true;
    }
    return false;
  }

  /// The declarations `expression`'s value comes from; through a local, from
  /// each value it is given.
  void owners(const clang::Expr *expression,
              const clang::FunctionDecl *function, unsigned depth,
              Owners &found) {
    if (expression == nullptr)
      return;
    const clang::Expr *e = expression->IgnoreParenCasts();
    const auto add = [&](const clang::Decl *declaration) {
      if (const Owner owner{.declaration = declaration, .depth = depth};
          !llvm::is_contained(found.declared, owner))
        found.declared.push_back(owner);
    };
    if (const auto *branch =
            llvm::dyn_cast<clang::AbstractConditionalOperator>(e)) {
      owners(branch->getTrueExpr(), function, depth, found);
      owners(branch->getFalseExpr(), function, depth, found);
    } else if (const auto *subscript =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(e)) {
      owners(subscript->getBase(), function, depth + 1, found);
    } else if (const auto *unary = llvm::dyn_cast<clang::UnaryOperator>(e)) {
      if (unary->getOpcode() == clang::UO_Deref)
        owners(unary->getSubExpr(), function, depth + 1, found);
      else if (unary->getOpcode() == clang::UO_AddrOf && depth != 0)
        owners(unary->getSubExpr(), function, depth - 1, found);
      else if (unary->isIncrementDecrementOp() && depth != 0)
        owners(unary->getSubExpr(), function, depth, found);
    } else if (const auto *binary = llvm::dyn_cast<clang::BinaryOperator>(e)) {
      // (`head = tail = n`: the value goes on, whatever local it is in too.)
      if (binary->getOpcode() == clang::BO_Assign)
        owners(variableOf(binary->getLHS()) != nullptr ? binary->getRHS()
                                                       : binary->getLHS(),
               function, depth, found);
      else if (binary->isAdditiveOp() && depth != 0)
        owners(binary->getLHS()->getType()->isPointerType() ? binary->getLHS()
                                                            : binary->getRHS(),
               function, depth, found);
    } else if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e)) {
      add(member->getMemberDecl());
    } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e)) {
      if (const clang::Expr *given = resultOf(*call)) {
        owners(given, function, depth, found);
      } else if (const clang::FunctionDecl *callee = call->getDirectCallee();
                 callee != nullptr && !givesNull(*callee)) {
        if (depth == 0 && pointsInside(*call, *callee))
          found.inside = true;
        else
          add(callee);
      }
    } else if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e)) {
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
      if (variable == nullptr)
        return;
      const std::optional<ValueSet> here =
          depth == 0 ? valuesOf(*named, function) : std::nullopt;
      if (!(here ? found.uses.insert(named).second
                 : found.seen.insert({variable, depth}).second))
        return;
      if (const clang::Expr *place = foundPlace(variable, function);
          place != nullptr && depth == 0) {
        owners(place, function, depth, found);
        return;
      }
      if (llvm::isa<clang::ParmVarDecl>(variable) ||
          !variable->hasLocalStorage() || variable->getType()->isArrayType()) {
        add(variable);
        return;
      }
      // (`m = membership(r, u); unlink(r, m); free(m);`: amendment 91.)
      if (registeredIn({.declaration = variable, .depth = depth}) != nullptr) {
        add(variable);
        return;
      }
      LocalValues values;
      if (function != nullptr)
        localValues(function->getBody(), values);
      if (here)
        values[variable].assign(here->begin(), here->end());
      // (Given a block of its own somewhere, it is not what the others are.)
      if (llvm::any_of(values[variable], [&](const clang::Expr *value) {
            return givesOwner(value);
          })) {
        // The elements of an array it allocates are what it says they are.
        if (depth != 0)
          add(variable);
        found.fresh = depth == 0;
        if (found.fresh)
          return;
      }
      if (depth == 0)
        found.locals.push_back(variable);
      const bool fresh = found.fresh;
      for (const clang::Expr *value : values[variable])
        owners(value, function, depth, found);
      // `head = n`, where `n` has a new block: `head` takes it from there.
      if (depth == 0 && found.fresh && !fresh) {
        found.fresh = false;
        add(variable);
      }
    }
  }

  /// Whether `local` is given what it points to: `p = p->next`.
  static bool walks(const clang::VarDecl &local,
                    const clang::FunctionDecl *function) {
    LocalValues values;
    if (function != nullptr)
      localValues(function->getBody(), values);
    return llvm::any_of(values[&local], [&](const clang::Expr *value) {
      return goesAlong(value, &local, values);
    });
  }

  bool says(const Owner &owner, llvm::StringRef annotation) const {
    const clang::QualType type = behind(owner.declaration, owner.depth);
    return !type.isNull() &&
           hasAnnotation(annotationsOf(type, ast), annotation);
  }

  /// Whether `function` returns a pointer that it also stores somewhere: the
  /// block has its owner there, and what is returned is a reference to it.
  static bool storesResult(const clang::FunctionDecl &function) {
    struct Results : CodeVisitor<Results> {
      const clang::ASTContext *context = nullptr;
      const clang::FunctionDecl *in = nullptr;
      DeclSet<const clang::ValueDecl *> returned;
      DeclSet<const clang::ValueDecl *> stored;
      static const clang::ValueDecl *named(const clang::Expr *value) {
        const auto *reference = llvm::dyn_cast_or_null<clang::DeclRefExpr>(
            value == nullptr ? nullptr : value->IgnoreParenCasts());
        return reference == nullptr ? nullptr : reference->getDecl();
      }
      // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
      bool VisitReturnStmt(clang::ReturnStmt *statement) {
        returned.insert(named(statement->getRetValue()));
        return true;
      }
      bool VisitBinaryOperator(clang::BinaryOperator *binary) {
        const auto *target =
            llvm::dyn_cast_or_null<clang::VarDecl>(named(binary->getLHS()));
        // (Not in a place that says it is a reference.)
        if (binary->getOpcode() == clang::BO_Assign &&
            (target == nullptr || !target->hasLocalStorage()) &&
            !hasAnnotation(annotationsOf(binary->getLHS()->getType(), *context),
                           BorrowedAnnotation) &&
            !storesReference(*binary, *in))
          stored.insert(named(binary->getRHS()));
        return true;
      }
      // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
    } results;
    results.context = &function.getASTContext();
    results.in = &function;
    // A visitor takes a mutable body, and does not change it.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    results.TraverseStmt(const_cast<clang::Stmt *>(function.getBody()));
    results.returned.erase(nullptr);
    return llvm::any_of(results.returned, [&](const clang::ValueDecl *each) {
      return results.stored.contains(each);
    });
  }

  /// Whether `function` gives the block of `parameter` to something: releases
  /// it, stores it or returns it.
  bool leavesWith(const clang::ParmVarDecl &parameter,
                  const clang::FunctionDecl &function) {
    const std::map<Slot, Holder> &all = holding();
    if (const auto found = all.find({pattern(&parameter), 0});
        found != all.end() && found->second.taken)
      return true;
    bool leaves = false;
    each(function.getBody(), [&](const clang::Stmt *at) {
      const clang::Expr *given = nullptr;
      if (const auto *leaving = llvm::dyn_cast<clang::ReturnStmt>(at))
        given = leaving->getRetValue();
      else if (const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(at);
               assign != nullptr && assign->getOpcode() == clang::BO_Assign)
        given = assign->getRHS();
      leaves |= given != nullptr && variableOf(given) == &parameter;
    });
    return leaves;
  }

  /// Whether `function` only finds what it returns: it follows pointers from
  /// its parameters or a global and changes nothing in memory, so that the
  /// block still has the owner it was found through; or returns the pointer to
  /// `const` it was given.
  bool onlyFinds(const clang::FunctionDecl &function,
                 unsigned depth = 0) const {
    const clang::FunctionDecl *definition = function.getDefinition();
    if (definition == nullptr || definition->getBody() == nullptr || depth == 4)
      return false;
    struct Values : CodeVisitor<Values> {
      llvm::DenseMap<const clang::ValueDecl *,
                     llvm::SmallVector<const clang::Expr *, 4>>
          given;
      llvm::SmallVector<const clang::Expr *, 4> returned;
      llvm::SmallVector<const clang::CallExpr *, 4> calls;
      bool changes = false;
      // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
      bool VisitReturnStmt(clang::ReturnStmt *statement) {
        if (statement->getRetValue() != nullptr)
          returned.push_back(statement->getRetValue());
        return true;
      }
      bool VisitVarDecl(clang::VarDecl *variable) {
        if (variable->getInit() != nullptr)
          given[variable].push_back(variable->getInit());
        return true;
      }
      static const clang::VarDecl *local(const clang::Expr *target) {
        const auto *named =
            llvm::dyn_cast<clang::DeclRefExpr>(target->IgnoreParenImpCasts());
        const auto *variable =
            named == nullptr ? nullptr
                             : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
        return variable != nullptr && variable->hasLocalStorage() ? variable
                                                                  : nullptr;
      }
      bool VisitUnaryOperator(clang::UnaryOperator *unary) {
        // (`return s->item[--s->count];` takes it out. What is stored through
        // `&local` is not seen.)
        changes = changes ||
                  (unary->isIncrementDecrementOp() &&
                   local(unary->getSubExpr()) == nullptr) ||
                  (unary->getOpcode() == clang::UO_AddrOf &&
                   unary->getSubExpr()->getType()->isPointerType());
        return true;
      }
      bool VisitBinaryOperator(clang::BinaryOperator *binary) {
        if (!binary->isAssignmentOp())
          return true;
        const clang::VarDecl *variable = local(binary->getLHS());
        if (variable == nullptr)
          changes = true;
        else if (binary->getOpcode() == clang::BO_Assign)
          given[variable].push_back(binary->getRHS());
        return true;
      }
      bool VisitCallExpr(clang::CallExpr *call) {
        calls.push_back(call);
        return true;
      }
      // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
    } values;
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    values.TraverseStmt(const_cast<clang::Stmt *>(definition->getBody()));
    if (values.changes || values.returned.empty())
      return false;
    for (const clang::CallExpr *call : values.calls) {
      const clang::FunctionDecl *callee = call->getDirectCallee();
      if (callee == nullptr || callee->isVariadic() ||
          (llvm::any_of(callee->parameters(),
                        [](const clang::ParmVarDecl *parameter) {
                          const clang::QualType type = parameter->getType();
                          return type->isPointerType() &&
                                 !type->getPointeeType().isConstQualified();
                        }) &&
           !onlyFinds(*callee, depth + 1)))
        return false;
    }
    for (const clang::Expr *value : values.returned)
      if (const auto *named =
              llvm::dyn_cast<clang::DeclRefExpr>(value->IgnoreParenCasts());
          named != nullptr && llvm::isa<clang::ParmVarDecl>(named->getDecl()) &&
          !values.given.contains(named->getDecl()) &&
          named->getType()->isPointerType() &&
          named->getType()->getPointeeType().isConstQualified())
        return true;
    llvm::SmallPtrSet<const clang::ValueDecl *, 8> seen;
    llvm::SmallVector<const clang::Expr *, 8> work(values.returned.begin(),
                                                   values.returned.end());
    bool found = false;
    while (!work.empty()) {
      const clang::Expr *value = work.pop_back_val()->IgnoreParenCasts();
      if (value->isNullPointerConstant(
              ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
          clang::Expr::NPCK_NotNull)
        continue;
      if (const auto *either =
              llvm::dyn_cast<clang::ConditionalOperator>(value)) {
        work.push_back(either->getTrueExpr());
        work.push_back(either->getFalseExpr());
      } else if (const auto *call = llvm::dyn_cast<clang::CallExpr>(value)) {
        const clang::FunctionDecl *callee = call->getDirectCallee();
        if (callee == nullptr || !onlyFinds(*callee, depth + 1))
          return false;
        found = true;
      } else if (const auto *named =
                     llvm::dyn_cast<clang::DeclRefExpr>(value)) {
        const auto *variable = llvm::dyn_cast<clang::VarDecl>(named->getDecl());
        if (variable == nullptr)
          return false;
        if (!variable->hasLocalStorage()) {
          found = true;
        } else if (llvm::isa<clang::ParmVarDecl>(variable) &&
                   !values.given.contains(variable)) {
          // (A parameter that is returned may be given back.)
          return false;
        } else if (seen.insert(variable).second) {
          const auto given = values.given.find(variable);
          if (given == values.given.end())
            return false;
          work.append(given->second.begin(), given->second.end());
        }
      } else if (llvm::isa<clang::MemberExpr, clang::ArraySubscriptExpr>(
                     value)) {
        found = true;
      } else {
        return false;
      }
    }
    return found;
  }

  /// Whether the function that `call` calls counts an owner more of what its
  /// result points to, by a count that nothing may say yet.
  bool countsAnother(const clang::CallExpr &call) const {
    const clang::FunctionDecl *callee = call.getDirectCallee();
    callee = callee == nullptr ? nullptr : callee->getDefinition();
    const clang::FieldDecl *count =
        callee == nullptr ? nullptr : countOf(callee->getReturnType());
    bool more = false;
    if (count != nullptr)
      forEachStatement(callee->getBody(), [&](const clang::Stmt *each) {
        const auto step = countStep(*each, ast, /*declared=*/false);
        more = more || (step && step->by > 0 && step->field == count);
      });
    return more;
  }

  /// The argument whose value `call` has, or null.
  const clang::Expr *resultOf(const clang::CallExpr &call) const {
    const auto [known, first] = handedBack.try_emplace(&call, nullptr);
    if (!first)
      return known->second;
    const clang::Expr *given = resultArgument(call);
    if (given == nullptr && !countsAnother(call)) {
      given = returnedArgument(call);
      // (Not `s = detach(list, s);`, of one that was found there.)
      if (const clang::VarDecl *local =
              given == nullptr ? nullptr : variableOf(given);
          local != nullptr &&
          (local->getInit() == nullptr || !givesOwner(local->getInit())))
        given = nullptr;
    }
    handedBack[&call] = given;
    return given;
  }

  /// Whether `value` is a call that gives its caller a block.
  bool givesOwner(const clang::Expr *value) const {
    const auto *call =
        llvm::dyn_cast<clang::CallExpr>(value->IgnoreParenCasts());
    const clang::FunctionDecl *callee =
        call == nullptr ? nullptr : call->getDirectCallee();
    if (callee == nullptr)
      return false;
    if (const clang::Expr *given = resultOf(*call))
      return givesOwner(given);
    if (hasAnnotation(annotationsOf(callee->getReturnType(), ast),
                      OwnedAnnotation))
      return true;
    return givesBlock(*call, rowOf(*call));
  }

  /// Whether `parameter`'s block is released on every way to a return of
  /// `function`, but where the parameter was found null.
  bool releasedAlways(const clang::ParmVarDecl &parameter,
                      const clang::FunctionDecl &function) const {
    const auto names = [&](const clang::Expr *value) {
      const auto *reference =
          llvm::dyn_cast<clang::DeclRefExpr>(value->IgnoreParenCasts());
      return reference != nullptr && reference->getDecl() == &parameter;
    };
    const auto releases = [&](const clang::Stmt *statement) {
      const auto *call = llvm::dyn_cast<clang::CallExpr>(statement);
      const clang::FunctionDecl *callee =
          call == nullptr ? nullptr : call->getDirectCallee();
      if (callee == nullptr)
        return false;
      const core::LibraryMatch row = rowOf(*call);
      for (unsigned i = 0; i < call->getNumArgs(); ++i) {
        if (!names(call->getArg(i)))
          continue;
        const int at = row.entry == nullptr ? -1 : row.rowArgument(i);
        const core::LibraryParam *param =
            at < 0 ? nullptr : row.entry->param(static_cast<unsigned>(at));
        if (param != nullptr &&
            param->effect == core::LibraryParam::Effect::Release)
          return true;
        if (i < callee->getNumParams() &&
            hasAnnotation(
                annotationsOf(callee->getParamDecl(i)->getType(), ast),
                OwnedAnnotation))
          return true;
      }
      return false;
    };
    // The successor taken when the parameter is null, or -1.
    const auto whenNull = [&](const clang::CFGBlock &block) {
      const auto *condition =
          llvm::dyn_cast_or_null<clang::Expr>(block.getTerminatorCondition());
      if (condition == nullptr || block.succ_size() != 2)
        return -1;
      int taken = 1;
      condition = condition->IgnoreParenImpCasts();
      while (const auto *negated =
                 llvm::dyn_cast<clang::UnaryOperator>(condition)) {
        if (negated->getOpcode() != clang::UO_LNot)
          return -1;
        taken = 1 - taken;
        condition = negated->getSubExpr()->IgnoreParenImpCasts();
      }
      if (names(condition))
        return taken;
      const auto *compared = llvm::dyn_cast<clang::BinaryOperator>(condition);
      if (compared == nullptr || !compared->isEqualityOp())
        return -1;
      const auto null = [&](const clang::Expr *value) {
        return value->isNullPointerConstant(
                   ast, clang::Expr::NPC_ValueDependentIsNotNull) !=
               clang::Expr::NPCK_NotNull;
      };
      if (!(names(compared->getLHS()) && null(compared->getRHS())) &&
          !(names(compared->getRHS()) && null(compared->getLHS())))
        return -1;
      return compared->getOpcode() == clang::BO_EQ ? 1 - taken : taken;
    };
    clang::CFG::BuildOptions options;
    options.setAllAlwaysAdd();
    const std::unique_ptr<clang::CFG> graph = clang::CFG::buildCFG(
        // The CFG takes a mutable body, and does not change it.
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
        &function, const_cast<clang::Stmt *>(function.getBody()), &ast,
        options);
    if (graph == nullptr)
      return false;
    llvm::SmallPtrSet<const clang::CFGBlock *, 32> seen;
    llvm::SmallVector<const clang::CFGBlock *, 16> work{&graph->getEntry()};
    while (!work.empty()) {
      const clang::CFGBlock *block = work.pop_back_val();
      if (!seen.insert(block).second || block->hasNoReturnElement())
        continue;
      if (block == &graph->getExit())
        return false;
      if (llvm::any_of(*block, [&](const clang::CFGElement &element) {
            const auto statement = element.getAs<clang::CFGStmt>();
            return statement && releases(statement->getStmt());
          }))
        continue;
      const int skipped = whenNull(*block);
      int index = 0;
      for (const clang::CFGBlock::AdjacentBlock &next : block->succs()) {
        if (index++ != skipped && next.getReachableBlock() != nullptr)
          work.push_back(next.getReachableBlock());
      }
    }
    return true;
  }

  /// The type of a declaration's pointer behind `depth` others, as written.
  static clang::QualType behind(const clang::Decl *declaration,
                                unsigned depth) {
    const auto *function = llvm::dyn_cast<clang::FunctionDecl>(declaration);
    const auto *value = llvm::dyn_cast<clang::ValueDecl>(declaration);
    if (value == nullptr)
      return {};
    clang::QualType type =
        function != nullptr ? function->getReturnType() : value->getType();
    for (; depth != 0; --depth) {
      if (const auto *array = type->getAsArrayTypeUnsafe())
        type = array->getElementType();
      else if (type->isPointerType())
        type = type->getPointeeType();
      else
        return {};
    }
    return type;
  }

  /// The members and variables this unit gives a string literal, which nothing
  /// can release: they own nothing always.
  struct Literals : CodeVisitor<Literals> {
    llvm::DenseSet<const clang::Decl *> given;

    static bool literal(const clang::Expr *value) {
      return value != nullptr &&
             llvm::isa<clang::StringLiteral>(value->IgnoreParenCasts());
    }
    void give(const clang::Expr *target) {
      const clang::Expr *e = target->IgnoreParenImpCasts();
      while (const auto *subscript =
                 llvm::dyn_cast<clang::ArraySubscriptExpr>(e))
        e = subscript->getBase()->IgnoreParenImpCasts();
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(e))
        given.insert(member->getMemberDecl()->getCanonicalDecl());
      else if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e))
        given.insert(named->getDecl()->getCanonicalDecl());
    }
    // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
    bool VisitBinaryOperator(clang::BinaryOperator *binary) {
      if (binary->getOpcode() == clang::BO_Assign && literal(binary->getRHS()))
        give(binary->getLHS());
      return true;
    }
    bool VisitVarDecl(clang::VarDecl *variable) {
      if (literal(variable->getInit()))
        given.insert(variable->getCanonicalDecl());
      return true;
    }
    // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  };
  /// The functions that the unit gives to pointers, by the typedef that the
  /// pointers' type is written with, or by the pointer (RFC 0061 amendment 53).
  struct GivenFunctions : CodeVisitor<GivenFunctions> {
    llvm::DenseMap<const clang::Decl *,
                   llvm::SmallSetVector<const clang::FunctionDecl *, 4>>
        given;

    static const clang::Decl *keyOf(const clang::ValueDecl &pointer) {
      const auto *alias = pointer.getType()->getAs<clang::TypedefType>();
      return alias != nullptr ? static_cast<const clang::Decl *>(
                                    alias->getDecl()->getCanonicalDecl())
                              : pointer.getCanonicalDecl();
    }
    void give(const clang::ValueDecl *pointer, const clang::Expr *value) {
      const auto *named =
          value == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::DeclRefExpr>(value->IgnoreParenCasts());
      const auto *function =
          named == nullptr
              ? nullptr
              : llvm::dyn_cast<clang::FunctionDecl>(named->getDecl());
      if (pointer != nullptr && function != nullptr &&
          pointer->getType()->isFunctionPointerType())
        given[keyOf(*pointer)].insert(function->getCanonicalDecl());
    }
    // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
    static bool shouldVisitImplicitCode() { return true; }
    bool VisitBinaryOperator(clang::BinaryOperator *binary) {
      const clang::Expr *target = binary->getLHS()->IgnoreParenImpCasts();
      if (binary->getOpcode() != clang::BO_Assign)
        return true;
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(target))
        give(member->getMemberDecl(), binary->getRHS());
      else if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(target))
        give(named->getDecl(), binary->getRHS());
      return true;
    }
    bool VisitVarDecl(clang::VarDecl *variable) {
      give(variable, variable->getInit());
      return true;
    }
    bool VisitInitListExpr(clang::InitListExpr *list) {
      const clang::RecordDecl *record = list->getType()->getAsRecordDecl();
      if (record == nullptr || !list->isSemanticForm() || record->isUnion())
        return true;
      unsigned at = 0;
      for (const clang::FieldDecl *field : record->fields())
        if (!field->isUnnamedBitField() && at < list->getNumInits())
          give(field, list->getInit(at++));
      return true;
    }
    bool VisitCallExpr(clang::CallExpr *call) {
      if (const clang::FunctionDecl *callee = call->getDirectCallee())
        for (unsigned i = 0; i < call->getNumArgs() && i < callee->param_size();
             ++i)
          give(callee->getParamDecl(i), call->getArg(i));
      return true;
    }
    // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  };
  std::optional<GivenFunctions> givenFunctions;

  /// Whether `function` hands its parameter `index`, or a local that is given
  /// it, to a call, stores it, or returns it (RFC 0061, amendment 59: `char
  /// *upper(char *line)` beside one that makes a new line of the one it
  /// releases).
  static bool handsOn(const clang::FunctionDecl &function, unsigned index) {
    struct Visitor : CodeVisitor<Visitor> {
      llvm::SmallPtrSet<const clang::Decl *, 4> names;
      bool found = false;

      bool isOne(const clang::Expr *value) const {
        const auto *named =
            value == nullptr
                ? nullptr
                : llvm::dyn_cast<clang::DeclRefExpr>(value->IgnoreParenCasts());
        return named != nullptr && names.contains(named->getDecl());
      }
      // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
      bool VisitVarDecl(clang::VarDecl *variable) {
        if (isOne(variable->getInit()))
          names.insert(variable);
        return true;
      }
      bool VisitBinaryOperator(clang::BinaryOperator *binary) {
        found = found || (binary->getOpcode() == clang::BO_Assign &&
                          isOne(binary->getRHS()));
        return true;
      }
      bool VisitCallExpr(clang::CallExpr *call) {
        found = found || llvm::any_of(call->arguments(),
                                      [&](const clang::Expr *argument) {
                                        return isOne(argument);
                                      });
        return true;
      }
      bool VisitReturnStmt(clang::ReturnStmt *leave) {
        found = found || isOne(leave->getRetValue());
        return true;
      }
      // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
    } visitor;
    visitor.names.insert(function.getParamDecl(index));
    visitor.TraverseStmt(function.getBody());
    return visitor.found;
  }

  /// A function that only reads its parameter `index` where `function` releases
  /// it, and that is given to the same pointers: an owner in their type would
  /// take the block at each call. Null if there is none.
  const clang::FunctionDecl *besideReader(const clang::FunctionDecl &function,
                                          unsigned index) {
    if (!givenFunctions)
      givenFunctions.emplace().TraverseDecl(ast.getTranslationUnitDecl());
    for (const auto &[pointer, functions] : givenFunctions->given) {
      if (!functions.contains(function.getCanonicalDecl()))
        continue;
      for (const clang::FunctionDecl *each : functions) {
        const clang::FunctionDecl *body = nullptr;
        if (each != function.getCanonicalDecl() && each->hasBody(body) &&
            index < body->getNumParams() && !handsOn(*body, index))
          return body;
      }
    }
    return nullptr;
  }

  /// Amendment 86: the functions of other files whose result a function of the
  /// unit only looks at.
  std::optional<DeclSet<const clang::FunctionDecl *>> lookedResults;
  const DeclSet<const clang::FunctionDecl *> &looked() {
    if (!lookedResults) {
      index();
      lookedResults = ast.getLangOpts().CPlusPlus
                          ? DeclSet<const clang::FunctionDecl *>()
                          : lookedAt(definitions);
    }
    return *lookedResults;
  }

  /// Amendment 49: the members that the unit steps, and the variables that
  /// stay when a function returns (amendment 84).
  std::optional<llvm::DenseSet<const clang::Decl *>> steppedMembers;
  bool isStepped(const clang::Decl &declaration) {
    if (!steppedMembers) {
      steppedMembers.emplace();
      for (const clang::FunctionDecl *function : definitions)
        forEachStatement(function->getBody(), [&](const clang::Stmt *at) {
          if (const clang::ValueDecl *stepped = steppedVariable(*at))
            steppedMembers->insert(stepped->getCanonicalDecl());
        });
    }
    return steppedMembers->contains(declaration.getCanonicalDecl());
  }

  /// Amendment 49: the parameters that are given `argv` of `main`, and the
  /// members and variables that are given a string of it.
  struct FromSystem {
    llvm::DenseSet<const clang::Decl *> arrays;
    llvm::DenseSet<const clang::Decl *> strings;
  };
  std::optional<FromSystem> fromSystem;
  const FromSystem &systemStrings() {
    if (fromSystem)
      return *fromSystem;
    fromSystem.emplace();
    FromSystem &found = *fromSystem;
    // Whether `value` is one of the strings, or, with `array`, the array.
    const auto is = [&](const clang::Expr *value, bool array) {
      value = value->IgnoreParenCasts();
      if (!array) {
        if (const auto *element =
                llvm::dyn_cast<clang::ArraySubscriptExpr>(value))
          value = element->getBase()->IgnoreParenCasts();
        else if (const auto *load = llvm::dyn_cast<clang::UnaryOperator>(value);
                 load != nullptr && load->getOpcode() == clang::UO_Deref)
          value = load->getSubExpr()->IgnoreParenCasts();
        else
          return variableOf(value) != nullptr &&
                 found.strings.contains(variableOf(value)->getCanonicalDecl());
      }
      const clang::VarDecl *variable = variableOf(value);
      return variable != nullptr &&
             (systemOwns(*variable) ||
              found.arrays.contains(variable->getCanonicalDecl()));
    };
    const auto give = [&](const clang::Decl *to, const clang::Expr *value) {
      if (to == nullptr || value == nullptr ||
          !value->getType()->isPointerType())
        return false;
      const bool array = value->getType()->getPointeeType()->isPointerType();
      return is(value, array) && (array ? found.arrays : found.strings)
                                     .insert(to->getCanonicalDecl())
                                     .second;
    };
    for (bool changed = true; changed;) {
      changed = false;
      for (const clang::FunctionDecl *function : definitions)
        forEachStatement(function->getBody(), [&](const clang::Stmt *at) {
          if (const auto *call = llvm::dyn_cast<clang::CallExpr>(at)) {
            const clang::FunctionDecl *callee = call->getDirectCallee();
            callee = callee == nullptr ? nullptr : callee->getDefinition();
            for (unsigned i = 0; callee != nullptr && i < call->getNumArgs() &&
                                 i < callee->getNumParams();
                 ++i)
              changed =
                  give(callee->getParamDecl(i), call->getArg(i)) || changed;
          } else if (const auto *declared =
                         llvm::dyn_cast<clang::DeclStmt>(at)) {
            for (const clang::Decl *one : declared->decls())
              if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(one))
                changed = give(variable, variable->getInit()) || changed;
          } else if (const auto *assign =
                         llvm::dyn_cast<clang::BinaryOperator>(at);
                     assign != nullptr &&
                     assign->getOpcode() == clang::BO_Assign) {
            const clang::Expr *to = assign->getLHS()->IgnoreParens();
            const auto *member = llvm::dyn_cast<clang::MemberExpr>(to);
            changed = give(member != nullptr ? static_cast<const clang::Decl *>(
                                                   member->getMemberDecl())
                                             : variableOf(to),
                           assign->getRHS()) ||
                      changed;
          }
        });
    }
    return found;
  }

  std::optional<Literals> literals;
  bool givenLiteral(const clang::Decl &declaration) {
    if (!literals)
      literals.emplace().TraverseDecl(ast.getTranslationUnitDecl());
    return literals->given.contains(declaration.getCanonicalDecl());
  }

  /// Amendment 39: `released` is a pointer to `const` in a struct that the
  /// function was given by value: such a struct is as well a view.
  static bool viewReleased(const clang::Expr *released,
                           const clang::Decl &declaration,
                           clang::QualType type) {
    const auto *member =
        released == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::MemberExpr>(released->IgnoreParenCasts());
    return member != nullptr && !member->isArrow() &&
           type->getPointeeType().isConstQualified() &&
           member->getMemberDecl()->getCanonicalDecl() ==
               declaration.getCanonicalDecl() &&
           llvm::isa_and_nonnull<clang::ParmVarDecl>(
               variableOf(member->getBase()));
  }

  /// Amendment 45: whether `declaration` is `argv` of `main`: what is there is
  /// the system's, whatever the program stores in it.
  static bool systemOwns(const clang::Decl &declaration) {
    const auto *parameter = llvm::dyn_cast<clang::ParmVarDecl>(&declaration);
    const auto *function =
        parameter == nullptr
            ? nullptr
            : llvm::dyn_cast<clang::FunctionDecl>(parameter->getDeclContext());
    return function != nullptr && function->isMain();
  }

  /// §2: WEAVEC_OWNED on what a block that is released, returned or stored
  /// in an owner comes from.
  std::vector<Planned> owned(const Want &want,
                             const clang::FunctionDecl *function,
                             std::vector<std::string> &subjects) {
    if (want.signature)
      return ownedSignature(want, subjects);
    Owners reached;
    if (const auto *result =
            llvm::dyn_cast_or_null<clang::FunctionDecl>(want.declaration);
        result != nullptr && want.depth == 0 && result->hasBody() &&
        (storesResult(*result) || onlyFinds(*result)))
      return {};
    if (want.declaration != nullptr)
      reached.declared.push_back(
          {.declaration = want.declaration, .depth = want.depth});
    else
      owners(want.expression, function, want.depth, reached);
    if (reached.fresh || reached.inside)
      return {};
    llvm::SmallVectorImpl<Owner> &found = reached.declared;
    // (Amendment 58: it is an owner for as long as they are.)
    std::vector<std::string> givers;
    // A local that is given only what owners have takes it from them.
    // (One that walks a list, `p = p->next`, only looks.)
    if (llvm::all_of(
            found,
            [&](const Owner &owner) { return says(owner, OwnedAnnotation); }) &&
        !llvm::any_of(reached.locals, [&](const clang::VarDecl *local) {
          return want.into && walks(*local, function);
        })) {
      for (const Owner &owner : found)
        givers.push_back(key(owner.declaration));
      for (const clang::VarDecl *local : reached.locals)
        found.push_back({.declaration = local});
    }
    std::vector<Planned> planned;
    for (std::size_t i = 0; i < found.size(); ++i) {
      const Owner owner = found[i];
      // (`unhash(t, p); free(p);`: the table owned it.)
      if (const DeclSet<Slot> *places = registeredIn(owner)) {
        for (const Slot &place : *places)
          if (const Owner each{.declaration = place.first,
                               .depth = place.second};
              !llvm::is_contained(found, each))
            found.push_back(each);
        continue;
      }
      // (`n->prev->next = n->next; … free(n);`: so did the list.)
      if (const DeclSet<Slot> places = listsOf(owner); !places.empty()) {
        for (const Slot &place : places)
          if (const Owner each{.declaration = place.first,
                               .depth = place.second};
              !llvm::is_contained(found, each))
            found.push_back(each);
        continue;
      }
      const clang::QualType type = behind(owner.declaration, owner.depth);
      if (isLibrary(*pattern(owner.declaration)) || type.isNull() ||
          !type->isPointerType() || type->isFunctionPointerType() ||
          hasAnnotation(annotationsOf(type, ast), OwnedAnnotation) ||
          givenLiteral(*owner.declaration) || systemOwns(*owner.declaration))
        continue;
      if (const FromSystem &system = systemStrings();
          (owner.depth == 0 ? system.strings : system.arrays)
              .contains(owner.declaration->getCanonicalDecl())) {
        if (llvm::isa<clang::FieldDecl>(owner.declaration))
          planned.push_back(choice(
              owner.declaration, "owned", "owned",
              "'" + nameOf(owner.declaration) +
                  "' is given a string of 'argv' too, which nothing can "
                  "release: declare it 'WEAVEC_OWNED' and give it a copy "
                  "('strdup')"));
        continue;
      }
      if (owner.depth == 0 && isStepped(*owner.declaration)) {
        planned.push_back(choice(
            owner.declaration, "owned", "owned",
            "'" + nameOf(owner.declaration) +
                "' is stepped, so that it does not keep where its block "
                "starts: keep that in another " +
                (llvm::isa<clang::FieldDecl>(owner.declaration)
                     ? "member, 'WEAVEC_OWNED', and declare this one "
                       "'WEAVEC_BORROWED'"
                     : "variable, 'WEAVEC_OWNED', and step an index into it")));
        continue;
      }
      if (const auto *finder =
              llvm::dyn_cast<clang::FunctionDecl>(owner.declaration);
          finder != nullptr && owner.depth == 0 && onlyFinds(*finder)) {
        // (`n = list_at(l, i); n->prev->next = n->next; … return n;`)
        for (const clang::VarDecl *local : reached.locals)
          for (const Slot &place :
               listsOf({.declaration = local, .depth = 0U}, 0, /*locals=*/true))
            if (const Owner each{.declaration = place.first,
                                 .depth = place.second};
                !llvm::is_contained(found, each))
              found.push_back(each);
        continue;
      }
      // (`a->tail = &a->head;`: what it points to is an owner already.)
      const bool pointsToOwner =
          want.declaration == owner.declaration && owner.depth != 0;
      if (std::string others;
          !pointsToOwner &&
          (owner.depth != 0 ||
           !llvm::isa<clang::FunctionDecl, clang::ParmVarDecl>(
               owner.declaration))) {
        const Standing stands = standing(owner, others);
        if (stands == Standing::Reference) {
          // (`free(l->tail)`: what owns it is the other end.)
          const Slot slot{pattern(owner.declaration), owner.depth};
          const clang::FieldDecl *link = ownerLinkOf(nodeAt(slot));
          if (const auto end =
                  link == nullptr ? std::nullopt : ownerEnd(slot, *link);
              end && *end != slot)
            for (const Owner &each :
                 {Owner{.declaration = end->first, .depth = end->second},
                  Owner{.declaration = link}})
              if (!llvm::is_contained(found, each))
                found.push_back(each);
          continue;
        }
        if (stands == Standing::Unknown) {
          planned.push_back(
              choice(owner.declaration, "owned" + std::string(owner.depth, '*'),
                     "owned",
                     "declare 'WEAVEC_OWNED' the one of '" +
                         nameOf(owner.declaration) + "' and " + others +
                         " that the block is released from; the others are "
                         "references"));
          continue;
        }
      }
      const auto *parameter =
          llvm::dyn_cast<clang::ParmVarDecl>(owner.declaration);
      const bool stored = want.into;
      // A text a caller lends is copied, not taken. (What is given to a
      // function that releases it is no such text: amendment 82.)
      const bool given =
          stored && llvm::any_of(want.subjects, [&](const clang::Decl *each) {
            const auto *taker =
                llvm::dyn_cast_or_null<clang::ParmVarDecl>(each);
            const auto *callee = taker == nullptr
                                     ? nullptr
                                     : llvm::dyn_cast<clang::FunctionDecl>(
                                           taker->getDeclContext());
            return callee != nullptr &&
                   callee->doesThisDeclarationHaveABody() &&
                   releasedAlways(*taker, *callee);
          });
      if (stored && !given && type->getPointeeType().isConstQualified())
        continue;
      const auto *variable = llvm::dyn_cast<clang::VarDecl>(owner.declaration);
      std::string why = "its block is released here";
      // One that is released whatever happens is taken: nothing else can be
      // meant.
      const bool certain =
          parameter != nullptr && owner.depth == 0 && !stored &&
          want.declaration == nullptr && function != nullptr &&
          llvm::is_contained(function->parameters(), parameter) &&
          function->doesThisDeclarationHaveABody() &&
          releasedAlways(*parameter, *function);
      const bool takes = parameter == nullptr && variable != nullptr &&
                         variable->hasLocalStorage();
      const bool place =
          llvm::isa<clang::FieldDecl>(owner.declaration) ||
          (want.declaration == nullptr && !stored && !takes &&
           want.expression != nullptr && !want.expression->isPRValue());
      if (want.depth != 0 && want.declaration == nullptr)
        why = "what it points to goes to an owner here";
      else if (parameter != nullptr && want.declaration != nullptr)
        why = owner.depth == 0 ? "it is given a block that nothing else owns"
                               : "it is given the address of an owner here";
      else if (place)
        why = "a block with no other owner is stored in it";
      else if (want.declaration != nullptr)
        why = owner.depth == 0 ? "it returns a block that nothing else owns"
                               : "it returns the address of an owner";
      else if (stored)
        why = "it is given to an owner here";
      else if (takes)
        why = "it takes the block from the owner it is given, and releases it";
      subjects.push_back(key(owner.declaration));
      if (viewReleased(want.expression, *owner.declaration, type)) {
        planned.push_back(choice(
            owner.declaration, "owned", "owned",
            "declare '" + nameOf(owner.declaration) +
                "' 'WEAVEC_OWNED' if each such struct owns its block, or "
                "release the block through its owner, if the struct is a "
                "view of it"));
        continue;
      }
      // Amendment 86: a function of another file, as one caller uses it.
      const auto *elsewhere =
          llvm::dyn_cast<clang::FunctionDecl>(owner.declaration);
      if (elsewhere != nullptr &&
          (owner.depth != 0 || want.declaration != nullptr ||
           elsewhere->hasBody() || ast.getLangOpts().CPlusPlus))
        elsewhere = nullptr;
      if (elsewhere != nullptr && looked().contains(elsewhere)) {
        planned.push_back(choice(
            owner.declaration, "owned", "owned",
            "other callers of '" + nameOf(elsewhere) +
                "' only look at what it returns: if the block is taken out of "
                "where '" +
                nameOf(elsewhere) +
                "' found it here, let a function that returns "
                "'WEAVEC_OWNED' do that"));
        continue;
      }
      // (Amendment 57: it would take the block from its callers.)
      if (parameter != nullptr && owner.depth == 0 && want.depth != 0 &&
          want.declaration == nullptr && function != nullptr &&
          llvm::is_contained(function->parameters(), parameter) &&
          !leavesWith(*parameter, *function)) {
        planned.push_back(choice(
            owner.declaration, "owned", "owned",
            "'" + nameOf(function) + "' only borrows '" + nameOf(parameter) +
                "' from its callers: give it the address of their pointer "
                "('" +
                shownType(type->getPointeeType(), ast) + " **" +
                nameOf(parameter) +
                "') and pass that on, or read the block with a function that "
                "takes no address of a pointer"));
        continue;
      }
      if (parameter != nullptr && owner.depth == 0 && !stored &&
          want.declaration == nullptr && function != nullptr &&
          llvm::is_contained(function->parameters(), parameter))
        if (const clang::FunctionDecl *reader =
                besideReader(*function, parameter->getFunctionScopeIndex())) {
          planned.push_back(choice(
              owner.declaration, "owned", "owned",
              "'" + nameOf(reader) +
                  "' is called through a pointer of the same type and only "
                  "reads what it is given: leave the block to what owns "
                  "it, "
                  "and release it there; or give this one a pointer of its "
                  "own, whose type says '" +
                  shownType(type->getPointeeType(), ast) + " *WEAVEC_OWNED'"));
          continue;
        }
      if (auto each = plan(owner.declaration,
                           {.kind = "owned",
                            .name = "",
                            .parameter = -1,
                            .depth = owner.depth},
                           certain ? "certain" : "likely",
                           "owned" + std::string(owner.depth, '*'),
                           certain ? "" : why)) {
        if (variable != nullptr && parameter == nullptr &&
            variable->hasLocalStorage()) {
          each->fix.because = givers;
          for (const clang::Decl *giver : want.because)
            each->fix.because.push_back(key(giver));
        }
        if (elsewhere != nullptr)
          each->fix.rests.push_back("handed " + key(elsewhere));
        planned.push_back(std::move(*each));
      }
    }
    return planned;
  }

  /// §3: the parameter through which a call of a function whose body is not
  /// in this unit may release what an object owns: the only one that points
  /// to a struct with owners, of a function that returns nothing, or an
  /// owner of the type of one it holds (`char *text_take(struct text *t)`).
  const clang::ParmVarDecl *dropped(const clang::CallExpr &call) const {
    // (Also in a struct or a union that it has: `v->as.text`.)
    const auto hasOwner =
        [&](const clang::RecordDecl &in,
            const llvm::function_ref<bool(const clang::FieldDecl &)> &is) {
          llvm::SmallVector<const clang::RecordDecl *, 4> left = {&in};
          while (!left.empty())
            for (const clang::FieldDecl *field :
                 left.pop_back_val()->fields()) {
              if (hasAnnotation(annotationsOf(field->getType(), ast),
                                OwnedAnnotation) &&
                  is(*field))
                return true;
              const clang::RecordDecl *part =
                  field->getType()->getAsRecordDecl();
              if (part != nullptr && part->getDefinition() != nullptr)
                left.push_back(part->getDefinition());
            }
          return false;
        };
    const clang::FunctionDecl *callee = call.getDirectCallee();
    if (callee == nullptr || isLibrary(*callee))
      return nullptr;
    const clang::QualType result = callee->getReturnType();
    if (!result->isVoidType() &&
        !hasAnnotation(annotationsOf(result, ast), OwnedAnnotation))
      return nullptr;
    const clang::ParmVarDecl *found = nullptr;
    for (const clang::ParmVarDecl *parameter : callee->parameters()) {
      const clang::QualType type = parameter->getType();
      if (!type->isPointerType() || type->getPointeeType().isConstQualified())
        continue;
      const std::vector<TypeAnnotation> stated = annotationsOf(type, ast);
      const clang::RecordDecl *record =
          type->getPointeeType()->getAsRecordDecl();
      if (record == nullptr || !record->isCompleteDefinition() ||
          hasAnnotation(stated, OwnedAnnotation) ||
          hasAnnotation(stated, DropsAnnotation) ||
          !hasOwner(*record, [&](const clang::FieldDecl &field) {
            return result->isVoidType() ||
                   clang::ASTContext::hasSameUnqualifiedType(
                       result->getPointeeType(),
                       field.getType()->getPointeeType());
          }))
        continue;
      if (found != nullptr)
        return nullptr;
      found = parameter;
    }
    return found;
  }

  std::vector<Planned> wanted(const Want &want,
                              const clang::FunctionDecl *function,
                              std::vector<std::string> &subjects) {
    const auto subject = [&](const clang::Decl *declaration) {
      if (declaration != nullptr && !isLibrary(*pattern(declaration)))
        subjects.push_back(key(declaration));
    };
    for (const clang::Decl *each : want.subjects)
      subject(each);
    std::vector<Planned> planned;
    switch (want.kind) {
    case Want::Kind::Bound: {
      const clang::Decl *target = want.declaration != nullptr
                                      ? want.declaration
                                      : origin(want.expression, function);
      subject(target);
      if (target != nullptr && !isLibrary(*pattern(target))) {
        describe(pattern(target));
        return bound(pattern(target));
      }
      return {};
    }
    case Want::Kind::End: {
      subject(want.declaration);
      if (want.declaration != nullptr && ends(want.expression))
        if (auto each =
                plan(want.declaration,
                     {.kind = "counted_by", .name = "0", .parameter = -1},
                     "certain", "bound", ""))
          planned.push_back(std::move(*each));
      return planned;
    }
    case Want::Kind::Escapes: {
      subject(want.declaration);
      // RFC 0069 §3: in a member of the struct of another parameter.
      if (want.into) {
        const auto *keeper = llvm::cast<clang::ParmVarDecl>(want.subjects[0]);
        if (auto each = plan(want.declaration,
                             {.kind = "kept_by",
                              .name = keeper->getName().str(),
                              .parameter = static_cast<int>(
                                  keeper->getFunctionScopeIndex())},
                             "certain", "kept_by", ""))
          planned.push_back(std::move(*each));
        return planned;
      }
      // RFC 0043 amendment 100: an owner that the callee keeps below another
      // argument, which the unit that defines it says.
      if (!want.rests.empty()) {
        if (auto each = plan(want.declaration,
                             {.kind = "escapes", .name = "", .parameter = -1},
                             "choice", "kept", "")) {
          each->what = declares(each->what) + want.description;
          each->fix.text = each->what;
          each->fix.rests = want.rests;
          planned.push_back(std::move(*each));
        }
        return planned;
      }
      subject(want.keeper);
      const auto *parameter =
          llvm::dyn_cast_or_null<clang::ParmVarDecl>(want.declaration);
      if (parameter != nullptr && want.keeper != nullptr &&
          parameter->getType()->isPointerType() &&
          returnsOwnerIn(*want.keeper, function))
        return owned({.kind = Want::Kind::Owned,
                      .declaration = want.keeper,
                      .subjects = {}},
                     function, subjects);
      // (Or by reference, `Rows(const Sheet &sheet) : sheet_(&sheet)`.)
      if (parameter != nullptr && want.keeper != nullptr &&
          (parameter->getType()->isPointerType() ||
           (parameter->getType()->isReferenceType() &&
            want.keeper->getType()->isPointerType())))
        if (const std::string why = viewing(want.keeper); !why.empty())
          if (auto each =
                  plan(want.keeper,
                       {.kind = "borrowed", .name = "", .parameter = -1},
                       "likely", "borrowed", why))
            planned.push_back(std::move(*each));
      // (In C nothing outlives the call: the parameter does not escape.)
      if (!planned.empty() && !ast.getLangOpts().CPlusPlus)
        return planned;
      // (A destructor's object ends with it: nothing it says keeps it.)
      if (want.declaration == nullptr ||
          llvm::isa<clang::CXXDestructorDecl>(want.declaration))
        return planned;
      if (auto each =
              plan(want.declaration,
                   {.kind = "escapes", .name = "", .parameter = -1},
                   want.expression == nullptr ? "certain" : "likely", "escapes",
                   want.expression == nullptr
                       ? want.description
                       : "it may only be kept in '" + textOf(want.expression) +
                             "', a local"))
        planned.push_back(std::move(*each));
      return planned;
    }
    case Want::Kind::Const:
      subject(want.declaration);
      if (const auto *global =
              llvm::dyn_cast_or_null<clang::VarDecl>(want.declaration);
          global != nullptr && unchanged(*global))
        if (auto each =
                plan(global, {.kind = "const", .name = "", .parameter = -1},
                     "certain", "const", ""))
          planned.push_back(std::move(*each));
      return planned;
    case Want::Kind::Aliased:
      subject(want.declaration);
      if (want.declaration != nullptr)
        planned.push_back(
            choice(want.declaration, "aliased", "aliased",
                   "declare '" + nameOf(want.declaration) +
                       "' WEAVEC_ALIASED if its objects are changed through "
                       "pointers other objects keep"));
      return planned;
    case Want::Kind::Lifetime:
      subject(want.declaration);
      // RFC 0053, amendment 237: of a constructor, whose object hides it.
      if (want.level == "certain") {
        if (auto each =
                plan(want.declaration,
                     {.kind = "lifetimebound", .name = "", .parameter = -1},
                     "certain", "lifetimebound", want.description))
          planned.push_back(std::move(*each));
        return planned;
      }
      if (const auto *parameter =
              llvm::dyn_cast_or_null<clang::ParmVarDecl>(want.declaration))
        return lifetime(parameter, /*known=*/want.into, want.description);
      return {};
    case Want::Kind::Owned:
      return owned(want, function, subjects);
    case Want::Kind::Shares:
    case Want::Kind::Lent: {
      subject(want.declaration);
      const bool lent = want.kind == Want::Kind::Lent;
      // RFC 0072 §3: the pointers that it points to.
      if (lent && want.depth != 0) {
        if (auto each = plan(want.declaration,
                             {.kind = "borrowed",
                              .name = "",
                              .parameter = -1,
                              .depth = want.depth},
                             want.level, "lent", "")) {
          // (A choice's text says it all; another's is put around it below.)
          if (want.level == "choice") {
            each->what = declares(each->what) + want.description;
            each->fix.text = each->what;
          } else if (!want.description.empty()) {
            each->fix.evidence =
                llvm::StringRef(want.description).ltrim(", ").str();
          }
          each->fix.rests = want.rests;
          planned.push_back(std::move(*each));
        }
        return planned;
      }
      if (auto each = plan(want.declaration,
                           {.kind = lent ? "borrowed" : "shares",
                            .name = "",
                            .parameter = -1},
                           want.rests.empty() ? "likely" : "choice",
                           lent ? "lent" : "shares",
                           lent ? "the function gives none of its owners away"
                                : "it counts one more owner of it, and keeps "
                                  "no pointer to it")) {
        if (!want.rests.empty()) {
          each->what =
              declares(each->what) + ", if the function only looks at it";
          each->fix.text = each->what;
          each->fix.rests = want.rests;
        }
        planned.push_back(std::move(*each));
      }
      return planned;
    }
    case Want::Kind::Preserves:
      subject(want.declaration);
      if (auto each = plan(want.declaration,
                           {.kind = "preserves", .name = "", .parameter = -1},
                           "choice", "preserves", "")) {
        each->what = declares(each->what) + want.description;
        each->fix.text = each->what;
        each->fix.rests = want.rests;
        planned.push_back(std::move(*each));
      }
      return planned;
    case Want::Kind::Says:
      subject(want.declaration);
      // (It says so already, and that is not enough.)
      if (const bool locked = want.annotation == "WEAVEC_LOCKED";
          !hasAnnotation(
              annotationsOf(
                  llvm::cast<clang::ValueDecl>(want.declaration)->getType(),
                  ast),
              locked ? LockedAnnotation : UnsharedAnnotation))
        if (auto each = plan(want.declaration,
                             {.kind = locked ? "locked" : "unshared",
                              .name = "",
                              .parameter = -1},
                             "likely", "calls", want.description))
          planned.push_back(std::move(*each));
      return planned;
    case Want::Kind::Drops: {
      const auto *call =
          llvm::dyn_cast_or_null<clang::CallExpr>(want.expression);
      const clang::ParmVarDecl *parameter =
          call != nullptr
              ? dropped(*call)
              : llvm::dyn_cast_or_null<clang::ParmVarDecl>(want.declaration);
      subject(parameter);
      if (parameter != nullptr)
        if (auto each =
                plan(parameter, {.kind = "drops", .name = "", .parameter = -1},
                     "likely", "drops",
                     parameter->getType()->getPointeeType()->isPointerType()
                         ? "it releases the block"
                         : "it releases what the struct owns"))
          planned.push_back(std::move(*each));
      return planned;
    }
    case Want::Kind::Subject:
      subject(want.declaration != nullptr ? want.declaration
                                          : origin(want.expression, function));
      return {};
    case Want::Kind::Agree: {
      const auto *first =
          llvm::dyn_cast_or_null<clang::FunctionDecl>(want.declaration);
      const auto *other =
          want.subjects.empty()
              ? nullptr
              : llvm::dyn_cast_or_null<clang::FunctionDecl>(want.subjects[0]);
      if (first != nullptr && other != nullptr)
        if (auto each = agreed(*first, *other))
          planned.push_back(std::move(*each));
      return planned;
    }
    case Want::Kind::Remove:
      if (std::optional<Planned> each = removal(want.removal, want.replacement))
        planned.push_back(std::move(*each));
      return planned;
    case Want::Kind::Write:
      if (std::optional<Planned> each = written(want);
          each &&
          llvm::none_of(
              each->insertions,
              [&](const auto &at) { return staysPut(at.first, want.after); }) &&
          llvm::none_of(each->removals, [&](const auto &range) {
            return staysPut(range.getBegin(), false) ||
                   staysPut(range.getEnd(), false);
          }))
        planned.push_back(std::move(*each));
      return planned;
    }
    return {};
  }

  /// The text that the rules read in another order than the source has
  /// (`BranchHints::Once`): what a fix puts there would not stand where the
  /// rules take it to. What goes `after` a value may go before the statement
  /// that reads the local which has it.
  std::vector<std::pair<clang::SourceRange, clang::SourceRange>> untouched;
  [[nodiscard]] bool staysPut(clang::SourceLocation at, bool after) const {
    at = sources.getFileLoc(at);
    const auto where = [&](clang::SourceLocation other) {
      other = sources.getFileLoc(other);
      return sources.getFileID(at) == sources.getFileID(other)
                 ? std::optional(sources.getFileOffset(other))
                 : std::nullopt;
    };
    const unsigned offset = sources.getFileOffset(at);
    return llvm::any_of(untouched, [&](const auto &pair) {
      const std::optional<unsigned> from = where(pair.first.getBegin());
      const std::optional<unsigned> reads = where(pair.second.getBegin());
      const std::optional<unsigned> to = where(pair.second.getEnd());
      return from && reads && to && offset > *from && offset <= *to &&
             (!after || offset != *reads);
    });
  }

  /// RFC 0051 §4.1: what only asserts, taken out: certain. Its text in the
  /// file, and the place, which names the fix (no declaration does).
  std::optional<Planned> removal(clang::CharSourceRange range,
                                 const std::string &replacement) const {
    range = sources.getExpansionRange(range);
    if (range.isInvalid() || range.getBegin().isMacroID())
      return std::nullopt;
    range = balanced(range, sources, ast.getLangOpts());
    const clang::SourceLocation begin = range.getBegin();
    const clang::SourceLocation end =
        range.isTokenRange()
            ? clang::Lexer::getLocForEndOfToken(range.getEnd(), 0, sources,
                                                ast.getLangOpts())
            : range.getEnd();
    if (end.isInvalid() || sources.getFileID(begin) != sources.getFileID(end))
      return std::nullopt;
    const unsigned from = sources.getFileOffset(begin);
    const unsigned to = range.isTokenRange()
                            ? sources.getFileOffset(end)
                            : sources.getFileOffset(range.getEnd());
    if (to <= from)
      return std::nullopt;
    bool invalid = false;
    const llvm::StringRef buffer =
        sources.getBufferData(sources.getFileID(begin), &invalid);
    if (invalid || to > buffer.size())
      return std::nullopt;
    const std::string text = buffer.substr(from, to - from).str();
    Planned planned;
    planned.at = begin;
    planned.removals.push_back(clang::CharSourceRange::getCharRange(
        begin, sources.getComposedLoc(sources.getFileID(begin), to)));
    planned.what = replacement.empty()
                       ? "remove '" + text + "'"
                       : "write '" + replacement + "' for '" + text + "'";
    if (!replacement.empty())
      planned.insertions.emplace_back(begin, replacement);
    planned.fix.level = "certain";
    planned.fix.declaration =
        path(begin) + ":" +
        std::to_string(sources.getSpellingLineNumber(begin)) + ":" +
        std::to_string(sources.getSpellingColumnNumber(begin));
    planned.fix.name = text;
    planned.fix.aspect = "removal";
    planned.fix.fact = "removal";
    planned.fix.text = planned.what;
    planned.fix.edits.push_back({.file = path(begin),
                                 .offset = from,
                                 .text = replacement,
                                 .removed = text,
                                 .needsInclude = false});
    return planned;
  }

  /// RFC 0054 §4: a fix a rule spells itself (E9's tag, a tag stored
  /// first): its insertions and the text it takes out, in one file.
  std::optional<Planned> written(const Want &want) {
    Planned planned;
    for (const auto &[at, text] : want.insertions) {
      const clang::SourceLocation spelled = sources.getFileLoc(at);
      if (spelled.isInvalid())
        return std::nullopt;
      // (`(free(p));`: a statement goes before the parenthesis.)
      const llvm::StringRef statement = llvm::StringRef(text).trim();
      planned.insertions.emplace_back(statement.ends_with(";") ||
                                              statement.starts_with("if (")
                                          ? beforeParentheses(spelled, sources)
                                          : spelled,
                                      text);
    }
    std::string removed;
    if (want.removal.isValid()) {
      // (In a macro's body it is not what this file says, and an argument may
      // be used more than once.)
      if (want.removal.getBegin().isMacroID() ||
          want.removal.getEnd().isMacroID())
        return std::nullopt;
      clang::CharSourceRange range =
          balanced(want.removal, sources, ast.getLangOpts());
      // (`(void)free(p);`: with what stands before it.)
      if (sourceText(range, sources, ast.getLangOpts()).ends_with(";"))
        range.setBegin(beforeParentheses(range.getBegin(), sources));
      bool invalid = false;
      removed = sourceText(range, sources, ast.getLangOpts(), &invalid).str();
      if (invalid || removed.empty())
        return std::nullopt;
      planned.removals.push_back(clang::CharSourceRange::getCharRange(
          range.getBegin(),
          range.isTokenRange()
              ? clang::Lexer::getLocForEndOfToken(range.getEnd(), 0, sources,
                                                  ast.getLangOpts())
              : range.getEnd()));
    }
    std::vector<FixEdit> renamed;
    for (const auto &[at, name] : want.renames) {
      if (at.isInvalid() || at.isMacroID())
        return std::nullopt;
      const clang::CharSourceRange token = clang::CharSourceRange::getCharRange(
          at,
          clang::Lexer::getLocForEndOfToken(at, 0, sources, ast.getLangOpts()));
      renamed.push_back(
          {.file = path(at),
           .offset = sources.getFileOffset(at),
           .text = name,
           .removed = sourceText(token, sources, ast.getLangOpts()).str(),
           .needsInclude = false});
      planned.removals.push_back(token);
    }
    if (planned.insertions.empty() && planned.removals.empty())
      return std::nullopt;
    planned.at = !planned.insertions.empty()
                     ? planned.insertions.front().first
                     : planned.removals.front().getBegin();
    planned.what = want.description;
    planned.fix.level = want.level;
    planned.fix.declaration =
        want.declaration != nullptr
            ? key(want.declaration)
            : path(planned.at) + ":" +
                  std::to_string(sources.getSpellingLineNumber(planned.at)) +
                  ":" +
                  std::to_string(sources.getSpellingColumnNumber(planned.at));
    planned.fix.name = want.declaration != nullptr ? nameOf(want.declaration)
                                                   : want.description;
    planned.fix.aspect = want.aspect;
    planned.fix.fact = want.fact;
    planned.fix.text = planned.what;
    for (const clang::Decl *each : want.because)
      if (each != nullptr)
        planned.fix.because.push_back(key(each));
    planned.fix.rests = want.rests;
    if (!removed.empty()) {
      const clang::SourceLocation begin = planned.removals.front().getBegin();
      planned.fix.edits.push_back({.file = path(begin),
                                   .offset = sources.getFileOffset(begin),
                                   .text = {},
                                   .removed = removed,
                                   .needsInclude = false});
    }
    for (const auto &[at, text] : planned.insertions) {
      const FixEdit edit{.file = path(at),
                         .offset = sources.getFileOffset(at),
                         .text = text,
                         .needsInclude = want.macros && !defined(at),
                         .header = headerFor(text, want.header)};
      // (What goes where text is taken out replaces it: one edit.)
      if (!removed.empty() && planned.fix.edits.front().text.empty() &&
          planned.fix.edits.front().file == edit.file &&
          planned.fix.edits.front().offset == edit.offset) {
        planned.fix.edits.front().text = text;
        planned.fix.edits.front().needsInclude = edit.needsInclude;
        planned.fix.edits.front().header = edit.header;
        continue;
      }
      planned.fix.edits.push_back(edit);
    }
    for (const auto &[at, name] : want.renames)
      planned.insertions.emplace_back(at, name);
    llvm::append_range(planned.fix.edits, renamed);
    // (Edits in offset order, as the fixer writes them.)
    llvm::stable_sort(
        planned.fix.edits, [](const FixEdit &a, const FixEdit &b) {
          return a.file != b.file ? a.file < b.file : a.offset < b.offset;
        });
    return planned;
  }

  /// The header that `text`, which a fix writes, needs: `wanted`, or that of
  /// `free` where nothing has declared it (`strdup` is of <string.h>).
  [[nodiscard]] std::string headerFor(llvm::StringRef text,
                                      const std::string &wanted) const {
    const std::size_t at = text.find("free(");
    if (!wanted.empty() || at == llvm::StringRef::npos ||
        (at != 0 && (llvm::isAlnum(text[at - 1]) || text[at - 1] == '_')))
      return wanted;
    const auto declared = ast.getTranslationUnitDecl()->lookup(
        clang::DeclarationName(&ast.Idents.get("free")));
    return llvm::any_of(
               declared,
               [](const clang::NamedDecl *each) { return !each->isImplicit(); })
               ? ""
               : "stdlib.h";
  }

  /// C3: a value that is, by its form, the end of its own bound: `p + n`
  /// of a pointer counted by `n`, `&a[N]` or `a + N` of an array of `N`.
  bool ends(const clang::Expr *value) const {
    if (value == nullptr)
      return false;
    const clang::Expr *e = value->IgnoreParenImpCasts();
    const auto counted = [&](const clang::Expr *pointer,
                             const clang::Expr *count) {
      pointer = pointer->IgnoreParenImpCasts();
      count = count->IgnoreParenImpCasts();
      if (const auto *array = ast.getAsConstantArrayType(pointer->getType())) {
        clang::Expr::EvalResult result;
        return !count->isValueDependent() &&
               count->EvaluateAsInt(result, ast) &&
               wordOf(result.Val.getInt()) ==
                   static_cast<std::int64_t>(array->getSize().getZExtValue());
      }
      const clang::ValueDecl *declaration = nullptr;
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(pointer))
        declaration = member->getMemberDecl();
      else if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(pointer))
        declaration = named->getDecl();
      const std::optional<Fact> fact = declaration == nullptr
                                           ? std::nullopt
                                           : stated(declaration->getType());
      if (!fact || fact->kind != "counted_by" || fact->name.empty())
        return false;
      const clang::ValueDecl *counter = nullptr;
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(count))
        counter = member->getMemberDecl();
      else if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(count))
        counter = named->getDecl();
      return counter != nullptr && counter->getName() == fact->name;
    };
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e);
        op != nullptr && op->getOpcode() == clang::BO_Add)
      return op->getLHS()->getType()->isPointerType() ||
                     op->getLHS()
                         ->IgnoreParenImpCasts()
                         ->getType()
                         ->isArrayType()
                 ? counted(op->getLHS(), op->getRHS())
                 : counted(op->getRHS(), op->getLHS());
    if (const auto *op = llvm::dyn_cast<clang::UnaryOperator>(e);
        op != nullptr && op->getOpcode() == clang::UO_AddrOf)
      if (const auto *subscript = llvm::dyn_cast<clang::ArraySubscriptExpr>(
              op->getSubExpr()->IgnoreParens()))
        return counted(subscript->getBase(), subscript->getIdx());
    return false;
  }

  /// C4: a global of the unit with internal linkage (or a static local),
  /// initialized by a constant, that no function assigns or takes the
  /// address of but to read.
  bool unchanged(const clang::VarDecl &global) {
    if (global.isExternallyVisible() && !global.isStaticLocal())
      return false;
    if (global.getType().isConstQualified() &&
        !global.getType()->isPointerType())
      return false;
    if (!global.hasInit() || !global.hasConstantInitialization())
      return false;
    index();
    // Each use is read: an rvalue, or an array element read as one.
    return llvm::all_of(uses.lookup(pattern(&global)), [&](const Use &each) {
      const clang::ParentMap &map = parents(each.function);
      const auto *cast = llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(
          map.getParent(each.expression));
      if (cast != nullptr && cast->getCastKind() == clang::CK_LValueToRValue)
        return true;
      if (cast == nullptr ||
          cast->getCastKind() != clang::CK_ArrayToPointerDecay)
        return false;
      const auto *subscript = llvm::dyn_cast_or_null<clang::ArraySubscriptExpr>(
          map.getParent(cast));
      const auto *read = subscript == nullptr
                             ? nullptr
                             : llvm::dyn_cast_or_null<clang::ImplicitCastExpr>(
                                   map.getParent(subscript));
      return read != nullptr && read->getCastKind() == clang::CK_LValueToRValue;
    });
  }

  /// C2: each bound one declaration of a function states and the other
  /// does not, written on the other.
  std::optional<Planned> agreed(const clang::FunctionDecl &first,
                                const clang::FunctionDecl &other) {
    Insertions insertions;
    std::string facts;
    const auto copy = [&](const clang::FunctionDecl &from,
                          const clang::FunctionDecl &to) {
      if (isLibrary(to))
        return;
      const auto put = [&](clang::QualType has, clang::QualType lacks,
                           clang::TypeLoc written, const clang::Decl *on) {
        std::optional<Fact> fact = stated(has);
        if (!fact || stated(lacks))
          return;
        Fact renamed = *fact;
        for (const clang::ParmVarDecl *each : from.parameters())
          if (!fact->name.empty() && each->getName() == fact->name)
            renamed.parameter = static_cast<int>(each->getFunctionScopeIndex());
        if (renamed.parameter >= 0) {
          const auto index = static_cast<unsigned>(renamed.parameter);
          if (index >= to.getNumParams() ||
              to.getParamDecl(index)->getName().empty())
            return;
          renamed.name = to.getParamDecl(index)->getName().str();
        }
        if (const auto at = sigil(written, *on);
            at && after(*at, macroOf(renamed, renamed.name), insertions))
          facts += (facts.empty() ? "" : ", ") +
                   macroOf(renamed, renamed.name) + " on '" + nameOf(on) + "'";
      };
      for (unsigned i = 0; i < from.getNumParams() && i < to.getNumParams();
           ++i)
        if (to.getParamDecl(i)->getTypeSourceInfo() != nullptr)
          put(from.getParamDecl(i)->getType(), to.getParamDecl(i)->getType(),
              to.getParamDecl(i)->getTypeSourceInfo()->getTypeLoc(),
              to.getParamDecl(i));
      put(from.getReturnType(), to.getReturnType(),
          to.getFunctionTypeLoc().getReturnLoc(), &to);
      // RFC 0048 §4: WEAVEC_ESCAPES on a parameter, or after the list.
      for (unsigned i = 0; i < from.getNumParams() && i < to.getNumParams();
           ++i)
        if (escapesAnywhere(from.getParamDecl(i)->getType(), ast) &&
            !escapesAnywhere(to.getParamDecl(i)->getType(), ast) &&
            to.getParamDecl(i)->getTypeSourceInfo() != nullptr)
          if (const auto at =
                  sigil(to.getParamDecl(i)->getTypeSourceInfo()->getTypeLoc(),
                        *to.getParamDecl(i));
              at && after(*at, "WEAVEC_ESCAPES", insertions))
            facts += (facts.empty() ? "" : ", ") +
                     std::string("WEAVEC_ESCAPES on '") +
                     nameOf(to.getParamDecl(i)) + "'";
    };
    copy(first, other);
    copy(other, first);
    if (insertions.empty())
      return std::nullopt;
    Planned planned;
    planned.at = insertions.front().first;
    planned.what = "write " + facts;
    planned.insertions = insertions;
    planned.fix.level = "certain";
    planned.fix.declaration = key(&first);
    planned.fix.aspect = "copy";
    planned.fix.fact = facts;
    planned.fix.text = planned.what;
    for (const auto &[at, text] : insertions)
      planned.fix.edits.push_back({.file = path(at),
                                   .offset = sources.getFileOffset(at),
                                   .text = text,
                                   .needsInclude = !defined(at)});
    return planned;
  }

  /// Whether `value`, which `function` returns, is a borrow of `own`: true,
  /// false, or nothing for a value that is no parameter's at all (null, a
  /// string literal, a global), which any result may be. Both arms of a
  /// conditional are read, what a local was given, and what a library
  /// function's result points into (`strrchr(p, '.')`).
  std::optional<bool> gives(const clang::Expr *value,
                            const clang::ParmVarDecl *own,
                            const clang::FunctionDecl *function,
                            unsigned depth = 0) {
    if (depth > 6)
      return false;
    const auto both = [](std::optional<bool> a, std::optional<bool> b) {
      if (!a || !b)
        return a ? a : b;
      return std::optional<bool>(*a && *b);
    };
    const clang::Expr *e = value->IgnoreParenImpCasts();
    if (e->isNullPointerConstant(ast, clang::Expr::NPC_ValueDependentIsNotNull))
      return std::nullopt;
    if (const auto *chosen = llvm::dyn_cast<clang::ConditionalOperator>(e))
      return both(gives(chosen->getTrueExpr(), own, function, depth + 1),
                  gives(chosen->getFalseExpr(), own, function, depth + 1));
    if (const clang::RecordDecl *record = e->getType()->getAsRecordDecl();
        record != nullptr && !ast.getLangOpts().CPlusPlus)
      if (const std::optional<bool> held =
              holdsGiven(e, own, function, depth + 1))
        return held;
    if (!e->getType()->isPointerType() && !e->getType()->isArrayType())
      return origin(value, function) == own ||
             (ast.getLangOpts().CPlusPlus && borrowed(value) == own);
    if (llvm::isa<clang::StringLiteral>(e))
      return std::nullopt;
    if (const auto *op = llvm::dyn_cast<clang::BinaryOperator>(e);
        op != nullptr && op->isAdditiveOp())
      return gives(op->getLHS()->getType()->isPointerType() ||
                           op->getLHS()->getType()->isArrayType()
                       ? op->getLHS()
                       : op->getRHS(),
                   own, function, depth + 1);
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e);
        call != nullptr && call->getDirectCallee() != nullptr &&
        call->getDirectCallee()->getDeclName().isIdentifier() &&
        isLibrary(*call->getDirectCallee())) {
      const auto match =
          libraryRowOf(*call->getDirectCallee(), call->getNumArgs());
      if (match && match->entry != nullptr && match->entry->resultOf &&
          *match->entry->resultOf < call->getNumArgs())
        return gives(call->getArg(*match->entry->resultOf), own, function,
                     depth + 1);
    }
    // (Amendment 106: `vec_at(&r->packages, i)`, whose declaration says what
    // its result points into.)
    if (const auto *call = llvm::dyn_cast<clang::CallExpr>(e);
        call != nullptr && call->getDirectCallee() != nullptr &&
        !ast.getLangOpts().CPlusPlus) {
      const clang::FunctionDecl &callee = *call->getDirectCallee();
      std::optional<bool> any;
      for (unsigned i = 0;
           i < std::min(call->getNumArgs(), callee.getNumParams()); ++i)
        if (callee.getParamDecl(i)->hasAttr<clang::LifetimeBoundAttr>())
          if (const std::optional<bool> given =
                  gives(call->getArg(i), own, function, depth + 1))
            any = any.value_or(false) || *given;
      if (any)
        return any;
    }
    if (const auto *address = llvm::dyn_cast<clang::UnaryOperator>(e);
        address != nullptr && address->getOpcode() == clang::UO_AddrOf &&
        !ast.getLangOpts().CPlusPlus) {
      const clang::Expr *part = address->getSubExpr()->IgnoreParens();
      const auto *member = llvm::dyn_cast<clang::MemberExpr>(part);
      while (member != nullptr && !member->isArrow()) {
        part = member->getBase()->IgnoreParens();
        member = llvm::dyn_cast<clang::MemberExpr>(part);
      }
      if (member != nullptr)
        return gives(member->getBase(), own, function, depth + 1);
    }
    if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(e))
      if (const auto *variable =
              llvm::dyn_cast<clang::VarDecl>(named->getDecl());
          variable != nullptr && !llvm::isa<clang::ParmVarDecl>(variable) &&
          variable->getType()->isPointerType() && variable->hasLocalStorage()) {
        LocalValues values;
        localValues(function->getBody(), values);
        std::optional<bool> all;
        for (const clang::Expr *each : values[variable])
          // (A step of the local itself says nothing more.)
          if (each != nullptr && origin(each, nullptr) != variable)
            all = both(all, gives(each, own, function, depth + 1));
        return all.value_or(false);
      }
    return origin(value, function) == own ||
           (ast.getLangOpts().CPlusPlus && borrowed(value) == own);
  }

  /// Whether `value`, a struct that `function` returns, was given a borrow of
  /// `own` in a member: `return (struct iter){.of = h};`, or a local one.
  // NOLINTNEXTLINE(misc-no-recursion): the structs within it
  std::optional<bool> holdsGiven(const clang::Expr *value,
                                 const clang::ParmVarDecl *own,
                                 const clang::FunctionDecl *function,
                                 unsigned depth) {
    const clang::Expr *e = value->IgnoreParenImpCasts();
    if (const auto *literal = llvm::dyn_cast<clang::CompoundLiteralExpr>(e))
      e = literal->getInitializer()->IgnoreParenImpCasts();
    std::optional<bool> held;
    const auto look = [&](const clang::Expr *member) {
      const clang::QualType type = member->getType();
      if (type->isPointerType() || type->getAsRecordDecl() != nullptr)
        if (const std::optional<bool> given =
                gives(member, own, function, depth + 1))
          held = held.value_or(false) || *given;
    };
    if (const auto *list = llvm::dyn_cast<clang::InitListExpr>(e)) {
      for (const clang::Expr *each : list->inits())
        look(each);
      return held;
    }
    const clang::VarDecl *const local = variableOf(e);
    if (local == nullptr || !local->hasLocalStorage() ||
        llvm::isa<clang::ParmVarDecl>(local))
      return std::nullopt;
    if (local->hasInit())
      held = holdsGiven(local->getInit(), own, function, depth + 1);
    forEachStatement(function->getBody(), [&](const clang::Stmt *each) {
      const auto *assign = llvm::dyn_cast<clang::BinaryOperator>(each);
      const auto *member =
          assign != nullptr && assign->getOpcode() == clang::BO_Assign
              ? llvm::dyn_cast<clang::MemberExpr>(
                    assign->getLHS()->IgnoreParens())
              : nullptr;
      if (member != nullptr && !member->isArrow() &&
          variableOf(member->getBase()) == local)
        look(assign->getRHS());
    });
    return held;
  }

  /// E7: a function that returns one parameter (a position in it, or
  /// null) on every return; `parameter` is that one, if it is, or if it is
  /// `known` to be.
  std::vector<Planned> lifetime(const clang::ParmVarDecl *parameter,
                                bool known = false,
                                const std::string &hint = {}) {
    const auto *function =
        llvm::dyn_cast<clang::FunctionDecl>(parameter->getDeclContext());
    const clang::FunctionDecl *definition = nullptr;
    if (function == nullptr || !function->isDefined(definition) ||
        parameter->hasAttr<clang::LifetimeBoundAttr>() ||
        hasAnnotation(annotationsOf(parameter->getType(), ast),
                      OwnedAnnotation) ||
        isLibrary(*function))
      return {};
    const clang::ParmVarDecl *own =
        definition->getParamDecl(parameter->getFunctionScopeIndex());
    bool every = true;
    bool any = false;
    const auto visit = [&](const clang::Stmt *statement, const auto &self) {
      if (statement == nullptr || llvm::isa<clang::LambdaExpr>(statement))
        return;
      if (const auto *made = llvm::dyn_cast<clang::ReturnStmt>(statement)) {
        // RFC 0052 E8: in C++, a borrow of the parameter (`a[0]`,
        // `a.front()`, `a.name`, `*a.p`) is as good.
        const std::optional<bool> given =
            made->getRetValue() == nullptr
                ? std::nullopt
                : gives(made->getRetValue(), own, definition);
        any = any || given.has_value();
        every = every && given.value_or(true);
      }
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    if (!known)
      visit(definition->getBody(), visit);
    if (!known && (!every || !any))
      return {};
    // (`c->refs++; return c;`: what it returns is a share of its own.)
    bool counted = false;
    forEachStatement(definition->getBody(), [&](const clang::Stmt *each) {
      const clang::Expr *object = countedUp(*each, ast, /*declared=*/false);
      counted = counted || (object != nullptr && variableOf(object) == own &&
                            countOf(own->getType()) != nullptr);
    });
    if (counted)
      return {};
    std::vector<Planned> planned;
    if (auto each =
            plan(own, {.kind = "lifetimebound", .name = "", .parameter = -1},
                 "likely", "lifetimebound",
                 (known ? "a return of '" : "every return of '") +
                     function->getNameAsString() +
                     (known ? "' is below '" : "' gives '") +
                     own->getName().str() + "'" + hint))
      planned.push_back(std::move(*each));
    return planned;
  }

  /// RFC 0052 E8: the parameter a returned borrow is taken from, through
  /// members, subscripts, dereferences and member calls.
  static const clang::ParmVarDecl *borrowed(const clang::Expr *expression) {
    for (unsigned step = 0; expression != nullptr && step < 16; ++step) {
      expression = expression->IgnoreImplicit()->IgnoreParens();
      if (const auto *named = llvm::dyn_cast<clang::DeclRefExpr>(expression))
        return llvm::dyn_cast<clang::ParmVarDecl>(named->getDecl());
      if (const auto *member = llvm::dyn_cast<clang::MemberExpr>(expression))
        expression = member->getBase();
      else if (const auto *subscript =
                   llvm::dyn_cast<clang::ArraySubscriptExpr>(expression))
        expression = subscript->getBase();
      else if (const auto *unary =
                   llvm::dyn_cast<clang::UnaryOperator>(expression))
        expression = unary->getSubExpr();
      else if (const auto *call =
                   llvm::dyn_cast<clang::CXXMemberCallExpr>(expression))
        expression = call->getImplicitObjectArgument();
      else if (const auto *operation =
                   llvm::dyn_cast<clang::CXXOperatorCallExpr>(expression);
               operation != nullptr && operation->getNumArgs() >= 1 &&
               llvm::isa_and_nonnull<clang::CXXMethodDecl>(
                   operation->getDirectCallee()))
        expression = operation->getArg(0);
      else
        return nullptr;
    }
    return nullptr;
  }

  /// E7 for an error of the C++ flow, whose message names a local first:
  /// the calls that gave it a value whose callee returns one parameter.
  /// RFC 0043 amendment 151: the lists of <sys/queue.h>, or a project's own
  /// copy of it (`compat/queue.h`), if a file that can be changed includes it:
  /// where its name is written.
  std::optional<std::pair<clang::FileID, clang::SourceLocation>> systemLists;
  bool listsSought = false;
  void seekLists() {
    if (std::exchange(listsSought, true) || ast.getLangOpts().CPlusPlus)
      return;
    for (const auto &[file, content] :
         llvm::make_range(sources.fileinfo_begin(), sources.fileinfo_end())) {
      const llvm::StringRef name = file.getName();
      if (llvm::sys::path::filename(name) != "queue.h" ||
          name.ends_with("weavec/queue.h"))
        continue;
      const clang::FileID id = sources.translateFile(file);
      const clang::SourceLocation at =
          id.isValid() ? sources.getIncludeLoc(id) : clang::SourceLocation();
      if (at.isValid() && at.isFileID() && !sources.isInSystemHeader(at) &&
          !sources.getFilename(at).ends_with("weavec/queue.h"))
        systemLists = {id, at};
    }
  }

  /// Whether `type` is a pointer to a struct that a macro of that file links
  /// (`TAILQ_ENTRY(job) link;`).
  [[nodiscard]] bool isListed(clang::QualType type) const {
    const clang::RecordDecl *record =
        type->isPointerType() ? type->getPointeeType()->getAsRecordDecl()
                              : nullptr;
    record = record == nullptr ? nullptr : record->getDefinition();
    if (record == nullptr || !systemLists)
      return false;
    return llvm::any_of(record->fields(), [&](const clang::FieldDecl *field) {
      const clang::RecordDecl *link = field->getType()->getAsRecordDecl();
      return link != nullptr &&
             sources.getFileID(sources.getSpellingLoc(link->getBeginLoc())) ==
                 systemLists->first;
    });
  }

  /// The fix of an error about the owner of a node of the system's lists,
  /// whose links own nothing: the lists of <weavec/queue.h>.
  std::optional<Planned> ownedLists(const RuleError &error,
                                    const clang::FunctionDecl *function) {
    if (function == nullptr || function->getBody() == nullptr ||
        !llvm::StringRef(error.rule).starts_with("owner-"))
      return std::nullopt;
    seekLists();
    if (!systemLists)
      return std::nullopt;
    const auto [before, rest] = llvm::StringRef(error.message).split('\'');
    const llvm::StringRef name = rest.split('\'').first;
    if (!namesNode(*function->getBody(), name) &&
        llvm::none_of(function->parameters(), [&](const auto *parameter) {
          return parameter->getName() == name && isListed(parameter->getType());
        }))
      return std::nullopt;
    const clang::SourceLocation at = systemLists->second;
    const auto [file, offset] = sources.getDecomposedLoc(at);
    // (`<sys/queue.h>`, `"queue.h"`; a macro may name it too.)
    llvm::StringRef text = sources.getBufferData(file).drop_front(offset);
    const std::size_t end = text.find_first_of(">\"\n", 1);
    if (end == llvm::StringRef::npos || text[end] == '\n' ||
        (text.front() != '<' && text.front() != '"'))
      return std::nullopt;
    text = text.take_front(end + 1);
    Planned planned;
    planned.at = at;
    planned.what = "include <weavec/queue.h> in place of " + text.str();
    planned.insertions.emplace_back(at, "<weavec/queue.h>");
    planned.removals.push_back(clang::CharSourceRange::getCharRange(
        at, at.getLocWithOffset(static_cast<int>(text.size()))));
    planned.fix = {
        .level = "likely",
        .declaration = path(at) + ":" +
                       std::to_string(sources.getSpellingLineNumber(at)) + ":" +
                       std::to_string(sources.getSpellingColumnNumber(at)),
        .name = text.str(),
        .aspect = "header",
        .fact = "header",
        .text = planned.what,
        .evidence =
            "its lists own their nodes, and '" + name.str() + "' is one",
        .edits = {{.file = path(at),
                   .offset = offset,
                   .text = "<weavec/queue.h>",
                   .removed = text.str()}},
    };
    return planned;
  }

  /// Whether a local `name` in `body` points to a node of such a list.
  [[nodiscard]] bool namesNode(const clang::Stmt &body,
                               llvm::StringRef name) const {
    if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(&body))
      for (const clang::Decl *each : declaration->decls())
        if (const auto *local = llvm::dyn_cast<clang::VarDecl>(each);
            local != nullptr && local->getName() == name &&
            isListed(local->getType()))
          return true;
    return llvm::any_of(body.children(), [&](const clang::Stmt *child) {
      return child != nullptr && namesNode(*child, name);
    });
  }

  std::vector<Planned> fromMessage(const RuleError &error,
                                   const clang::FunctionDecl *function,
                                   std::vector<std::string> &subjects) {
    if (function == nullptr || function->getBody() == nullptr ||
        (error.rule != "call-alias" && error.rule != "stale-borrow"))
      return {};
    const std::size_t open = error.message.find('\'');
    const std::size_t close = error.message.find('\'', open + 1);
    if (open == std::string::npos || close == std::string::npos)
      return {};
    const std::string name = error.message.substr(open + 1, close - open - 1);
    LocalValues values;
    localValues(function->getBody(), values);
    // RFC 0052 E8: a reference local's value too.
    const auto references = [&](const clang::Stmt *statement,
                                const auto &self) -> void {
      if (statement == nullptr)
        return;
      if (const auto *declaration = llvm::dyn_cast<clang::DeclStmt>(statement))
        for (const clang::Decl *each : declaration->decls())
          if (const auto *variable = llvm::dyn_cast<clang::VarDecl>(each);
              variable != nullptr && variable->hasInit() &&
              variable->getType()->isReferenceType())
            values[variable].push_back(variable->getInit());
      for (const clang::Stmt *child : statement->children())
        self(child, self);
    };
    references(function->getBody(), references);
    std::vector<Planned> planned;
    for (const auto &[variable, given] : values) {
      if (variable->getName() != name)
        continue;
      for (const clang::Expr *value : given) {
        const auto *call =
            llvm::dyn_cast<clang::CallExpr>(value->IgnoreParenImpCasts());
        const clang::FunctionDecl *callee =
            call == nullptr ? nullptr : call->getDirectCallee();
        if (callee == nullptr || isLibrary(*callee))
          continue;
        for (const clang::ParmVarDecl *parameter : callee->parameters())
          for (Planned &each : lifetime(parameter)) {
            if (llvm::any_of(planned, [&](const Planned &done) {
                  return done.fix.declaration == each.fix.declaration;
                }))
              continue;
            subjects.push_back(each.fix.declaration);
            planned.push_back(std::move(each));
          }
      }
    }
    return planned;
  }
};

FixPlanner::FixPlanner(clang::ASTContext &ast,
                       const clang::Preprocessor *preprocessor)
    : impl(std::make_unique<Impl>(ast, preprocessor)) {}
FixPlanner::~FixPlanner() = default;

DeclarationPlace FixPlanner::placeOf(const clang::Decl &declaration,
                                     const clang::SourceManager &sources) {
  const clang::SourceLocation at =
      sources.getExpansionLoc(Impl::pattern(&declaration)->getLocation());
  DeclarationPlace place;
  if (at.isInvalid())
    return place;
  if (const clang::OptionalFileEntryRef entry =
          sources.getFileEntryRefForID(sources.getFileID(at))) {
    llvm::StringRef real = entry->getFileEntry().tryGetRealPathName();
    llvm::SmallString<256> name(real.empty() ? entry->getName() : real);
    std::ignore = llvm::sys::fs::make_absolute(name);
    llvm::sys::path::remove_dots(name, /*remove_dot_dot=*/true);
    place.file = name.str().str();
  }
  place.line = sources.getSpellingLineNumber(at);
  place.column = sources.getSpellingColumnNumber(at);
  return place;
}

std::optional<FixPlanner::Target> FixPlanner::boundTarget() const {
  return impl->boundWanted;
}

void FixPlanner::want(clang::SourceLocation at, Want wanted) {
  impl->pending = Impl::Pending{.at = at, .want = std::move(wanted)};
}

void FixPlanner::leave(
    std::vector<std::pair<clang::SourceRange, clang::SourceRange>> ranges) {
  impl->untouched = std::move(ranges);
}

void FixPlanner::leaveAlso(
    llvm::ArrayRef<std::pair<clang::SourceRange, clang::SourceRange>> ranges) {
  impl->untouched.insert(impl->untouched.end(), ranges.begin(), ranges.end());
}

std::optional<FixPlanner::Note>
FixPlanner::attach(clang::SourceLocation at, RuleError &error,
                   const clang::FunctionDecl *function) {
  std::optional<Impl::Pending> taken = std::move(impl->pending);
  impl->pending.reset();
  impl->boundWanted.reset();
  if (at.isValid()) {
    // Where Clang prints it: in a macro's argument, the argument.
    const clang::SourceLocation place = impl->sources.getFileLoc(at);
    error.file = impl->path(place);
    error.line = impl->sources.getSpellingLineNumber(place);
    error.column = impl->sources.getSpellingColumnNumber(place);
  }
  std::vector<Planned> planned;
  if (std::optional<Planned> lists = impl->ownedLists(error, function)) {
    planned.push_back(*std::move(lists));
  } else if (taken && impl->sources.getFileLoc(taken->at) ==
                          impl->sources.getFileLoc(at)) {
    planned = impl->wanted(taken->want, function, error.subjects);
    if (planned.empty() && taken->want.otherwise != nullptr)
      planned = impl->wanted(*taken->want.otherwise, function, error.subjects);
    if (const Want *also = taken->want.also.get()) {
      std::vector<Planned> other =
          impl->wanted(*also, function, error.subjects);
      if (other.empty() && also->otherwise != nullptr)
        other = impl->wanted(*also->otherwise, function, error.subjects);
      llvm::append_range(planned, std::move(other));
    }
  } else {
    planned = impl->fromMessage(error, function, error.subjects);
  }
  if (planned.empty())
    return std::nullopt;
  Note note;
  note.at = planned.front().at;
  for (std::size_t i = 0; i < planned.size(); ++i) {
    const Planned &each = planned[i];
    error.fixes.push_back(each.fix);
    std::string text;
    if (each.fix.level == "choice") {
      text = "choice: " + each.what;
    } else if (each.fix.aspect == "borrowed") {
      text = "fix (likely): declare the member '" + each.what + "'" +
             (impl->ast.getLangOpts().CPlusPlus ? ", a view's"
                                                : ", which borrows") +
             "; " + each.fix.evidence;
    } else if (i != 0 && planned.front().fix.aspect == "borrowed") {
      // D5: the parameter, if the class's objects are kept after all.
      text = "(certain) the parameter '" + each.what + "' if '" +
             llvm::StringRef(planned.front().fix.name).split("::").first.str() +
             "' objects are kept";
    } else {
      text =
          "fix (" + each.fix.level + "): " +
          (each.fix.aspect == "copy" || each.fix.aspect == "removal" ||
                   each.fix.aspect == "tag" || each.fix.aspect == "order" ||
                   each.fix.aspect == "slot" || each.fix.aspect == "format" ||
                   each.fix.aspect == "argument" || each.fix.aspect == "cell" ||
                   each.fix.aspect == "test" || each.fix.aspect == "table" ||
                   each.fix.aspect == "header" || each.fix.aspect == "copies"
               ? each.what
               : Impl::declares(each.what));
      std::set<std::string> elsewhere;
      for (const auto &[place, inserted] : each.insertions)
        if (place != each.at && each.fix.aspect != "copy" &&
            each.fix.aspect != "tag" && each.fix.aspect != "order" &&
            each.fix.aspect != "slot" && each.fix.aspect != "argument" &&
            each.fix.aspect != "cell" && each.fix.aspect != "test") {
          const clang::PresumedLoc there = impl->sources.getPresumedLoc(place);
          if (there.isValid())
            elsewhere.insert(std::string(there.getFilename()) + ":" +
                             std::to_string(there.getLine()) + ":" +
                             std::to_string(there.getColumn()));
        }
      for (const std::string &place : elsewhere)
        text += ", and at " + place;
      if (!each.fix.evidence.empty())
        text += "; " + each.fix.evidence;
    }
    if (note.text.empty()) {
      note.text = text;
      if (each.fix.level != "choice") {
        note.insertions = each.insertions;
        note.removals = each.removals;
      }
    } else {
      // (RFC 0061 §2: each place the block comes from is an owner.)
      note.text +=
          (llvm::StringRef(each.fix.aspect).starts_with("owned") ? "; and "
                                                                 : "; or ") +
          text;
    }
  }
  return note;
}

std::optional<FixPlanner::Note>
FixPlanner::agree(const clang::FunctionDecl &first,
                  const clang::FunctionDecl &other, RuleError &error) {
  std::optional<Planned> planned = impl->agreed(first, other);
  if (!planned)
    return std::nullopt;
  error.subjects.push_back(planned->fix.declaration);
  error.fixes.push_back(planned->fix);
  return Note{.at = planned->at,
              .text = "fix (certain): " + planned->what,
              .insertions = std::move(planned->insertions)};
}

void FixPlanner::evidence(const std::vector<std::string> &wants,
                          std::vector<RuleFix> &out) {
  if (wants.empty())
    return;
  const std::set<std::string> wanted(wants.begin(), wants.end());
  impl->index();
  DeclSet<const clang::Decl *> seen;
  const auto consider = [&](const clang::Decl *declaration) {
    declaration = Impl::pattern(declaration);
    if (declaration == nullptr || !seen.insert(declaration).second ||
        !wanted.contains(impl->key(declaration)))
      return;
    for (Planned &each : impl->bound(declaration))
      out.push_back(std::move(each.fix));
  };
  for (const auto &[declaration, uses] : impl->uses)
    consider(declaration);
  for (const clang::FunctionDecl *definition : impl->definitions)
    consider(definition);
}

std::string FixPlanner::factOf(llvm::StringRef kind,
                               const clang::Decl &declaration) const {
  return kind.str() + " " + impl->key(&declaration);
}

std::string FixPlanner::givenFact(const clang::Decl &pointer,
                                  unsigned parameter) const {
  const clang::Decl *target = Impl::signatureTarget(&pointer);
  return "given " + impl->key(target == nullptr ? &pointer : target) + "#" +
         std::to_string(parameter);
}

void FixPlanner::report(std::string fact) {
  impl->reported.insert(std::move(fact));
}

void FixPlanner::looked(std::vector<RuleFix> &out) {
  for (const clang::FunctionDecl *each : impl->looked()) {
    RuleFix fact;
    fact.level = "fact";
    fact.fact = factOf("looked", *each);
    out.push_back(std::move(fact));
  }
}

void FixPlanner::neverReturns(const clang::FunctionDecl &function) {
  impl->endless.push_back(&function);
}

void FixPlanner::collected(const clang::RecordDecl &record,
                           const clang::FunctionDecl &marks,
                           const clang::FunctionDecl &sweeps) {
  const clang::RecordDecl *definition = record.getDefinition();
  if (definition == nullptr || isLibrary(*definition) ||
      definition->hasAttr<clang::AnnotateAttr>())
    return;
  // Before its name, or its members if it has none.
  const clang::SourceLocation at = definition->getIdentifier() != nullptr
                                       ? definition->getLocation()
                                       : definition->getBraceRange().getBegin();
  if (!at.isFileID())
    return;
  RuleFix fix;
  fix.level = "likely";
  fix.declaration = impl->key(definition);
  fix.name = definition->getNameAsString();
  fix.aspect = "aliased";
  fix.fact = "aliased";
  fix.text = "declare '" + definition->getKindName().str() + " WEAVEC_ALIASED" +
             (fix.name.empty() ? "" : " " + fix.name) + "'";
  fix.evidence = "'" + marks.getNameAsString() + "' marks its objects, and '" +
                 sweeps.getNameAsString() + "' releases those that are not";
  fix.edits.push_back({.file = impl->path(at),
                       .offset = impl->sources.getFileOffset(at),
                       .text = "WEAVEC_ALIASED ",
                       .needsInclude = !impl->defined(at)});
  impl->collected.push_back(std::move(fix));
}

void FixPlanner::places(std::vector<RuleFix> &out) {
  llvm::append_range(out, impl->collected);
  for (const clang::FunctionDecl *function : impl->endless)
    impl->sayEndless(*function, out);
  for (const std::string &fact : impl->reported) {
    RuleFix each;
    each.level = "fact";
    each.fact = fact;
    out.push_back(std::move(each));
  }
  impl->places(out);
}

void FixPlanner::files(std::vector<ReadFile> &out) const {
  listFiles(impl->sources, out);
}

} // namespace weavec::frontend
