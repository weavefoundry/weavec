//===- SafeVariadic.cpp - Variadic arguments passed on --------------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0041 amendment 26: what a safe function, in C and C++, may do with
// variadic arguments. It reads none of them (`variadic`), since nothing says
// how many there are or of which types. It may pass them on, all together, to
// a function that reads them by a printf format (`vsnprintf`), when the format
// is the function's own: the function says so with
// `__attribute__((format(printf, …)))`, by which Clang checks the arguments of
// each of its calls (an error in safe code), and the runtime checks the
// strings among them where the library reads them.
//
// So a `va_list` is started, copied, passed once and ended, on every path:
// the library leaves a list it read without a value (C23 7.16p3). That is a
// small dataflow over Clang's CFG.
//
// Where the attribute is missing, Clang knows which one it is
// (`-Wmissing-format-attribute`), and says it as advice. Amendment 29 takes
// that diagnostic and reports it as the rule's error, with its fix.
//
//===----------------------------------------------------------------------===//

#include "SafeCheckImpl.h"
#include "weavec/Core/LibrarySpec.h"

#include "clang/AST/ASTContext.h"
#include "clang/AST/Attr.h"
#include "clang/AST/Decl.h"
#include "clang/AST/DeclCXX.h"
#include "clang/AST/Expr.h"
#include "clang/AST/RecursiveASTVisitor.h"
#include "clang/AST/Stmt.h"
#include "clang/Analysis/CFG.h"
#include "clang/Basic/Builtins.h"
#include "clang/Basic/Diagnostic.h"
#include "clang/Basic/DiagnosticSema.h"
#include "clang/Basic/SourceManager.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace weavec::frontend {

namespace rule {
constexpr llvm::StringLiteral Variadic = "variadic";
} // namespace rule

namespace {

using Report = std::function<void(clang::SourceLocation, llvm::StringRef,
                                  llvm::StringRef, llvm::StringRef)>;

/// What a list may be at a point: a set of these.
/// No value: declared, or ended.
constexpr std::uint8_t Closed = 1;
/// Every argument is still to be read.
constexpr std::uint8_t Ready = 2;
/// A call read it.
constexpr std::uint8_t Spent = 4;
/// Started, and not ended.
constexpr unsigned Open = Ready | Spent;

/// One use of a list, where the CFG evaluates it.
struct Use {
  enum class Kind : std::uint8_t { Start, End, CopyTo, CopyFrom, Pass };
  Kind kind = Kind::Pass;
  const clang::VarDecl *list = nullptr;
  std::string callee;
};

} // namespace

/// Whether `type` was written `va_list` (which is an array, a pointer or a
/// struct, by the target).
static bool isList(clang::QualType type, const clang::ASTContext &ast) {
  while (true) {
    if (const auto *decayed = type->getAs<clang::DecayedType>())
      type = decayed->getOriginalType();
    const auto *alias = type->getAs<clang::TypedefType>();
    if (alias == nullptr)
      return false;
    if (alias->getDecl() == ast.getBuiltinVaListDecl())
      return true;
    type = alias->desugar();
  }
}

namespace {

/// The function's own printf format, as its attribute says it: the format's
/// parameter, and whether the arguments are the function's `...`
/// (`format(printf, 1, 2)`) or a list it is given (`format(printf, 1, 0)`).
struct OwnFormat {
  const clang::ParmVarDecl *format = nullptr;
  bool ellipsis = false;
};

/// How a function reads arguments by a printf format it is given: the
/// attribute's numbers.
struct Reads {
  unsigned format = 0;
  unsigned first = 0;
};

} // namespace

/// What `function`'s attribute says, or the one that an error of the unit
/// already asks for (amendment 29), so that a missing attribute is one error.
static std::optional<Reads> readsFormat(const clang::FunctionDecl &function,
                                        const SafeUnit &unit) {
  // (The attribute's own words for how a format is read, no function's name.)
  constexpr std::array<llvm::StringLiteral, 2> Kinds{"printf", "gnu_printf"};
  for (const auto *attribute : function.specific_attrs<clang::FormatAttr>())
    if (llvm::is_contained(Kinds, attribute->getType()->getName()))
      return Reads{.format = static_cast<unsigned>(attribute->getFormatIdx()),
                   .first = static_cast<unsigned>(attribute->getFirstArg())};
  for (const SafeUnit::MissingFormat &each : unit.missingFormats)
    if (each.function->getCanonicalDecl() == function.getCanonicalDecl() &&
        llvm::any_of(Kinds, [&](llvm::StringRef kind) {
          return llvm::StringRef(each.attribute).contains("(" + kind.str());
        }))
      return Reads{.format = each.format, .first = each.first};
  return std::nullopt;
}

/// A format attribute counts `this`, which has no parameter.
static unsigned hiddenParameters(const clang::FunctionDecl &function) {
  const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
  return method != nullptr && method->isImplicitObjectMemberFunction() ? 1 : 0;
}

static std::optional<OwnFormat> ownFormat(const clang::FunctionDecl &function,
                                          const SafeUnit &unit) {
  const std::optional<Reads> reads = readsFormat(function, unit);
  if (!reads)
    return std::nullopt;
  const unsigned index = reads->format - 1 - hiddenParameters(function);
  if (index >= function.getNumParams())
    return std::nullopt;
  return OwnFormat{.format = function.getParamDecl(index),
                   .ellipsis = reads->first != 0};
}

namespace {

class Variadic : public clang::RecursiveASTVisitor<Variadic> {
public:
  Variadic(clang::ASTContext &ast, const clang::FunctionDecl &function,
           const SafeUnit &unit, const Report &report)
      : ast(ast), function(function), unit(unit), report(report),
        own(ownFormat(function, unit)) {}

  void run() {
    // The visitor takes what it walks as changeable; it changes nothing.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    auto *body = const_cast<clang::Stmt *>(function.getBody());
    TraverseStmt(body);
    if (!reported)
      checkOthers();
    if (uses.empty() || reported)
      return;
    clang::CFG::BuildOptions options;
    options.setAllAlwaysAdd();
    const std::unique_ptr<clang::CFG> graph =
        clang::CFG::buildCFG(&function, body, &ast, options);
    if (graph != nullptr)
      solve(*graph);
  }

  // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
  bool VisitCallExpr(clang::CallExpr *call) {
    const clang::FunctionDecl *callee = call->getDirectCallee();
    const unsigned builtin = callee != nullptr ? callee->getBuiltinID() : 0;
    switch (builtin) {
    case clang::Builtin::BI__builtin_va_start:
    case clang::Builtin::BI__builtin_c23_va_start:
      if (!own || !own->ellipsis || own->format == nullptr) {
        error(call->getExprLoc(),
              "a safe function cannot read its variadic arguments",
              ast.getLangOpts().CPlusPlus
                  ? "take a parameter pack, a 'std::initializer_list' or a "
                    "'std::span', or only pass them on to 'vsnprintf' or "
                    "'vfprintf' with a format parameter that "
                    "'__attribute__((format(printf, N, N + 1)))' names"
                  : "take the arguments by type (an array with its count), "
                    "or only pass them on to 'vsnprintf' or 'vfprintf' with a "
                    "format parameter that '__attribute__((format(printf, N, "
                    "N + 1)))' names");
        return true;
      }
      use(*call, 0, Use::Kind::Start);
      return true;
    case clang::Builtin::BI__builtin_va_end:
      use(*call, 0, Use::Kind::End);
      return true;
    case clang::Builtin::BI__builtin_va_copy:
      use(*call, 1, Use::Kind::CopyFrom);
      use(*call, 0, Use::Kind::CopyTo);
      return true;
    default:
      break;
    }
    if (callee != nullptr)
      passes(*call, *callee);
    return true;
  }

  bool VisitVAArgExpr(clang::VAArgExpr *argument) {
    const clang::VarDecl *list = listIn(argument->getSubExpr());
    if (list != nullptr && !llvm::isa<clang::ParmVarDecl>(list))
      error(argument->getExprLoc(),
            "a safe function cannot read its variadic arguments",
            "take the arguments by type, or pass the list on");
    return true;
  }

  bool VisitDeclRefExpr(clang::DeclRefExpr *expression) {
    const auto *list = llvm::dyn_cast<clang::VarDecl>(expression->getDecl());
    if (list != nullptr && isList(list->getType(), ast) &&
        !known.contains(expression))
      others.push_back(expression);
    return true;
  }

  /// A lambda's body is a function of its own; a list of this one that it
  /// names is out of sight here.
  bool TraverseLambdaExpr(clang::LambdaExpr *lambda) {
    struct Finder : clang::RecursiveASTVisitor<Finder> {
      std::vector<const clang::DeclRefExpr *> found;
      // NOLINTNEXTLINE(readability-identifier-naming)
      bool VisitDeclRefExpr(clang::DeclRefExpr *expression) {
        found.push_back(expression);
        return true;
      }
    } finder;
    finder.TraverseStmt(lambda->getBody());
    for (const clang::DeclRefExpr *expression : finder.found)
      if (const auto *list =
              llvm::dyn_cast<clang::VarDecl>(expression->getDecl());
          list != nullptr && list->getDeclContext() == &function &&
          isList(list->getType(), ast))
        others.push_back(expression);
    return true;
  }
  // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)

private:
  clang::ASTContext &ast;
  const clang::FunctionDecl &function;
  const SafeUnit &unit;
  const Report &report;
  std::optional<OwnFormat> own;
  bool reported = false;
  llvm::DenseMap<const clang::Stmt *, std::vector<Use>> uses;
  /// The references to a list that a use above accounts for.
  llvm::DenseSet<const clang::DeclRefExpr *> known;
  llvm::DenseMap<const clang::VarDecl *, clang::SourceLocation> started;

  /// The other references: a list's address, a copy, a call that does not say
  /// how it reads it.
  std::vector<const clang::DeclRefExpr *> others;

  /// Lists the function started are only passed on. One that code that is not
  /// safe gives it may be read (SafeCheck's `va_arg` rule), but not both.
  void checkOthers() {
    llvm::DenseSet<const clang::VarDecl *> passed;
    for (const auto &[call, list] : uses)
      for (const Use &each : list)
        passed.insert(each.list);
    for (const clang::DeclRefExpr *expression : others) {
      const auto *list = llvm::cast<clang::VarDecl>(expression->getDecl());
      if (llvm::isa<clang::ParmVarDecl>(list) && !passed.contains(list))
        continue;
      error(expression->getExprLoc(),
            "'" + list->getName().str() +
                "' is used, and nothing says that it is read by this "
                "function's format",
            "pass it to 'vsnprintf' or 'vfprintf', or to a function whose "
            "'__attribute__((format(printf, N, 0)))' names its format");
      return;
    }
  }

  using State = llvm::DenseMap<const clang::VarDecl *, std::uint8_t>;

  void error(clang::SourceLocation at, llvm::StringRef message,
             llvm::StringRef note) {
    reported = true;
    report(ast.getSourceManager().getExpansionLoc(at), rule::Variadic, message,
           note);
  }

  static const clang::DeclRefExpr *reference(const clang::Expr *expression) {
    expression = expression->IgnoreParenImpCasts();
    // (Arm's `va_list` is a class: C++ passes a copy.)
    if (const auto *copy = llvm::dyn_cast<clang::CXXConstructExpr>(expression);
        copy != nullptr && copy->getNumArgs() == 1 &&
        copy->getConstructor()->isCopyOrMoveConstructor())
      expression = copy->getArg(0)->IgnoreParenImpCasts();
    return llvm::dyn_cast<clang::DeclRefExpr>(expression);
  }

  const clang::VarDecl *listIn(const clang::Expr *expression) const {
    const clang::DeclRefExpr *named = reference(expression);
    const auto *list = named == nullptr
                           ? nullptr
                           : llvm::dyn_cast<clang::VarDecl>(named->getDecl());
    return list != nullptr && isList(list->getType(), ast) ? list : nullptr;
  }

  void use(const clang::CallExpr &call, unsigned argument, Use::Kind kind,
           llvm::StringRef callee = {}) {
    if (argument >= call.getNumArgs())
      return;
    const clang::Expr *expression = call.getArg(argument);
    const clang::VarDecl *list = listIn(expression);
    if (list == nullptr || !list->hasLocalStorage()) {
      error(expression->getExprLoc(),
            "a list of variadic arguments is not a local variable",
            "keep it in a local 'va_list'");
      return;
    }
    known.insert(reference(expression));
    uses[&call].push_back({.kind = kind, .list = list, .callee = callee.str()});
    if (kind == Use::Kind::Start || kind == Use::Kind::CopyTo)
      started.try_emplace(list, call.getExprLoc());
  }

  /// A list given to a function that reads it by a format: a `v` function of
  /// the table whose wrapper checks the strings, or one whose attribute says
  /// so (it does the same, or is trusted as code that is not safe is).
  void passes(const clang::CallExpr &call, const clang::FunctionDecl &callee) {
    std::optional<unsigned> format;
    std::optional<unsigned> list;
    bool unchecked = false;
    const auto match = libraryRowOf(callee, call.getNumArgs());
    if (match && match->entry != nullptr) {
      if (match->entry->format && match->entry->format->vaList) {
        const int at = match->callArgument(match->entry->format->format);
        const int from = match->callArgument(match->entry->format->first);
        if (at >= 0 && from >= 0) {
          format = static_cast<unsigned>(at);
          list = static_cast<unsigned>(from);
        }
        unchecked = !match->entry->wrapper.has_value() ||
                    match->entry->format->kind != core::LibFormat::Kind::Printf;
      }
    } else if (const std::optional<Reads> reads = readsFormat(callee, unit);
               reads && reads->first == 0) {
      format = reads->format - 1 - hiddenParameters(callee);
      for (unsigned i = 0; i < callee.getNumParams(); ++i)
        if (isList(callee.getParamDecl(i)->getOriginalType(), ast))
          list = i;
    }
    if (!format || !list || *format >= call.getNumArgs() ||
        *list >= call.getNumArgs())
      return;
    const std::string name = callee.getNameAsString();
    if (unchecked) {
      error(call.getExprLoc(),
            "nothing checks what '" + name + "' reads from its 'va_list'",
            "format into a buffer with 'vsnprintf' first, and pass that");
      return;
    }
    const clang::Expr *expression = call.getArg(*format);
    const clang::DeclRefExpr *named = reference(expression);
    if (!own || own->format == nullptr || named == nullptr ||
        named->getDecl() != own->format || changes(*own->format)) {
      error(expression->getExprLoc(),
            "'" + name +
                "' reads the arguments by a format that is not this "
                "function's own",
            "pass the format parameter as it was given, and name it with "
            "'__attribute__((format(printf, N, " +
                std::string(function.isVariadic() ? "N + 1" : "0") + ")))'");
      return;
    }
    use(call, *list, Use::Kind::Pass, name);
  }

  /// Whether the body may change `parameter`.
  bool changes(const clang::ParmVarDecl &parameter) const {
    struct Finder : clang::RecursiveASTVisitor<Finder> {
      const clang::ParmVarDecl *parameter;
      bool found = false;
      explicit Finder(const clang::ParmVarDecl *parameter)
          : parameter(parameter) {}
      void lvalue(const clang::Expr *expression) {
        const clang::DeclRefExpr *named = reference(expression);
        found = found || (named != nullptr && named->getDecl() == parameter);
      }
      // NOLINTBEGIN(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
      bool VisitBinaryOperator(clang::BinaryOperator *op) {
        if (op->isAssignmentOp())
          lvalue(op->getLHS());
        return true;
      }
      bool VisitUnaryOperator(clang::UnaryOperator *op) {
        if (op->isIncrementDecrementOp() || op->getOpcode() == clang::UO_AddrOf)
          lvalue(op->getSubExpr());
        return true;
      }
      // NOLINTEND(readability-identifier-naming,bugprone-derived-method-shadowing-base-method)
    } finder(&parameter);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-const-cast)
    finder.TraverseStmt(const_cast<clang::Stmt *>(function.getBody()));
    return finder.found ||
           (parameter.getType()->isReferenceType() &&
            !parameter.getType()->getPointeeType().isConstQualified());
  }

  static std::uint8_t at(const State &state, const clang::VarDecl *list) {
    const auto found = state.find(list);
    // A list the function is given is ready at its entry.
    if (found != state.end())
      return found->second;
    return llvm::isa<clang::ParmVarDecl>(list) ? Ready : Closed;
  }

  /// What `use` makes of its list; an error when it may not be as the use
  /// needs, once `check`.
  void apply(const Use &use, clang::SourceLocation where, State &state,
             bool check) {
    const std::uint8_t now = at(state, use.list);
    const std::string name = "'" + use.list->getName().str() + "'";
    std::uint8_t next = now;
    std::string message;
    std::string note;
    switch (use.kind) {
    case Use::Kind::Start:
    case Use::Kind::CopyTo:
      if (now != Closed) {
        message = name + " may be started already";
        note = "end it first: 'va_end(" + use.list->getName().str() + ")'";
      }
      next = Ready;
      break;
    case Use::Kind::End:
      if (llvm::isa<clang::ParmVarDecl>(use.list)) {
        message = name + " is ended by the function that did not start it";
        note = "leave 'va_end' to the caller";
      } else if ((now & Closed) != 0) {
        message = name + " may not be started where it is ended";
        note = "start it with 'va_start' on every path to its 'va_end'";
      }
      next = Closed;
      break;
    case Use::Kind::CopyFrom:
    case Use::Kind::Pass:
      if ((now & Closed) != 0) {
        message = name + " may not be started where it is read";
        note = "start it with 'va_start' first";
      } else if ((now & Spent) != 0) {
        message = name + " may have been read already, which leaves it "
                         "without a value";
        note = "copy it before the first use ('va_copy(again, " +
               use.list->getName().str() + ")'), or end it and start it again";
      }
      if (use.kind == Use::Kind::Pass)
        next = Spent;
      break;
    }
    state[use.list] = next;
    if (check && !message.empty())
      error(where, message, note);
  }

  void walk(const clang::CFGBlock &block, State &state, bool check) {
    for (const clang::CFGElement &element : block)
      if (const auto statement = element.getAs<clang::CFGStmt>())
        if (const auto found = uses.find(statement->getStmt());
            found != uses.end())
          for (const Use &each : found->second)
            apply(each, statement->getStmt()->getBeginLoc(), state, check);
  }

  void solve(const clang::CFG &graph) {
    llvm::SetVector<const clang::VarDecl *> lists;
    for (const auto &[call, list] : uses)
      for (const Use &each : list)
        lists.insert(each.list);
    std::vector<std::optional<State>> entries(graph.getNumBlockIDs());
    std::vector<const clang::CFGBlock *> work{&graph.getEntry()};
    entries[graph.getEntry().getBlockID()] = State();
    while (!work.empty()) {
      const clang::CFGBlock *block = work.back();
      work.pop_back();
      State state = *entries[block->getBlockID()];
      walk(*block, state, /*check=*/false);
      for (const clang::CFGBlock *next : block->succs()) {
        if (next == nullptr)
          continue;
        std::optional<State> &entry = entries[next->getBlockID()];
        bool changed = !entry.has_value();
        if (changed)
          entry = State();
        State merged;
        for (const clang::VarDecl *list : lists) {
          const std::uint8_t before = changed ? 0 : at(*entry, list);
          merged[list] = before | at(state, list);
          changed = changed || merged[list] != before;
        }
        if (changed) {
          entry = std::move(merged);
          work.push_back(next);
        }
      }
    }
    for (const clang::CFGBlock *block : graph) {
      const std::optional<State> &entry = entries[block->getBlockID()];
      if (!entry)
        continue;
      State state = *entry;
      walk(*block, state, /*check=*/true);
      // Every path out of the function ends what it started; one that does
      // not return (`exit`) leaves nothing behind.
      if (block->hasNoReturnElement() ||
          !llvm::is_contained(block->succs(), &graph.getExit()))
        continue;
      for (const clang::VarDecl *list : lists)
        if (!llvm::isa<clang::ParmVarDecl>(list) &&
            (at(state, list) & Open) != 0 && !reported)
          error(started.lookup(list),
                "'" + list->getName().str() +
                    "' may not be ended when the function returns",
                "call 'va_end(" + list->getName().str() + ")' on every path");
    }
  }
};

} // namespace

namespace {

/// Hands every diagnostic on but `-Wmissing-format-attribute`'s, which the
/// unit's list takes.
class FormatInterceptor final : public clang::DiagnosticConsumer {
public:
  FormatInterceptor(std::unique_ptr<clang::DiagnosticConsumer> owned,
                    clang::DiagnosticConsumer &inner, SafeUnit &unit)
      : owned(std::move(owned)), inner(inner), unit(unit) {}

  void clear() override {
    inner.clear();
    count();
  }
  void BeginSourceFile(const clang::LangOptions &options,
                       const clang::Preprocessor *preprocessor) override {
    inner.BeginSourceFile(options, preprocessor);
  }
  void EndSourceFile() override {
    inner.EndSourceFile();
    count();
  }
  [[nodiscard]] bool IncludeInDiagnosticCounts() const override {
    return inner.IncludeInDiagnosticCounts();
  }
  void HandleDiagnostic(clang::DiagnosticsEngine::Level level,
                        const clang::Diagnostic &info) override {
    // (The notes under one that was taken go with it.)
    if (level == clang::DiagnosticsEngine::Note) {
      if (!taken)
        inner.HandleDiagnostic(level, info);
      return;
    }
    taken = info.getID() == clang::diag::warn_missing_format_attribute &&
            info.getNumArgs() >= 2 &&
            info.getArgKind(0) == clang::DiagnosticsEngine::ak_std_string &&
            info.getArgKind(1) == clang::DiagnosticsEngine::ak_nameddecl;
    if (taken) {
      const auto *named =
          // Clang's encoding.
          // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast,performance-no-int-to-ptr)
          reinterpret_cast<const clang::NamedDecl *>(info.getRawArg(1));
      if (const auto *function =
              llvm::dyn_cast_or_null<clang::FunctionDecl>(named))
        add(*function, info.getLocation(), info.getArgStdStr(0));
      return;
    }
    inner.HandleDiagnostic(level, info);
    count();
  }

private:
  /// `attribute` is `format(printf, 2, 3)`. Once for each function, however
  /// often it reads the format.
  void add(const clang::FunctionDecl &function, clang::SourceLocation at,
           const std::string &attribute) {
    llvm::SmallVector<llvm::StringRef, 3> parts;
    llvm::StringRef(attribute).trim(')').split(parts, ',');
    SafeUnit::MissingFormat missing{.function = &function,
                                    .at = at.getRawEncoding(),
                                    .attribute = attribute};
    if (parts.size() == 3 &&
        !parts[1].trim().getAsInteger(10, missing.format) &&
        !parts[2].trim().getAsInteger(10, missing.first) &&
        llvm::none_of(unit.missingFormats, [&](const auto &each) {
          return each.function == &function && each.attribute == attribute;
        }))
      unit.missingFormats.push_back(std::move(missing));
  }

  void count() {
    NumErrors = inner.getNumErrors();
    NumWarnings = inner.getNumWarnings();
  }

  std::unique_ptr<clang::DiagnosticConsumer> owned;
  clang::DiagnosticConsumer &inner;
  SafeUnit &unit;
  bool taken = false;
};

} // namespace

void collectMissingFormats(clang::DiagnosticsEngine &diagnostics,
                           SafeUnit &unit) {
  constexpr llvm::StringLiteral Group = "missing-format-attribute";
  (void)diagnostics.setSeverityForGroup(clang::diag::Flavor::WarningOrError,
                                        Group, clang::diag::Severity::Warning);
  // (An error here would fail the compile before the rule says why.)
  (void)diagnostics.setDiagnosticGroupWarningAsError(Group, false);
  clang::DiagnosticConsumer *inner = diagnostics.getClient();
  std::unique_ptr<clang::DiagnosticConsumer> owned = diagnostics.takeClient();
  diagnostics.setClient(new FormatInterceptor(std::move(owned), *inner, unit),
                        /*ShouldOwnClient=*/true);
}

/// The fix that writes `attribute`, `format(printf, 2, 3)`, on `function`.
static Want formatWant(const clang::FunctionDecl &function,
                       const std::string &attribute, llvm::StringRef level,
                       const clang::SourceManager &sources) {
  // The first declaration of the program, which every caller sees.
  const clang::FunctionDecl *first = function.getTemplateInstantiationPattern();
  if (first == nullptr)
    first = &function;
  for (const clang::FunctionDecl *other = first->getPreviousDecl();
       other != nullptr; other = other->getPreviousDecl())
    if (!sources.isInSystemHeader(other->getLocation()))
      first = other;
  const std::string written = "__attribute__((" + attribute + "))";
  Want wanted;
  wanted.kind = Want::Kind::Write;
  wanted.declaration = first;
  wanted.level = level.str();
  wanted.aspect = "format";
  wanted.fact = attribute;
  wanted.description =
      "declare '" + function.getNameAsString() + "' with '" + written + "'";
  wanted.insertions.emplace_back(first->getBeginLoc(), written + " ");
  return wanted;
}

/// How many arguments the printf format `text` takes; none if it is not one.
static std::optional<unsigned> formatArguments(llvm::StringRef text) {
  unsigned count = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (text[i] != '%')
      continue;
    ++i;
    if (i < text.size() && text[i] == '%')
      continue;
    for (; i < text.size() &&
           llvm::StringRef("-+ #0123456789.*hlLqjzt").contains(text[i]);
         ++i)
      count += text[i] == '*' ? 1U : 0U;
    if (i >= text.size() ||
        !llvm::StringRef("diouxXeEfFgGaAcspm").contains(text[i]))
      return std::nullopt;
    count += text[i] == 'm' ? 0U : 1U;
  }
  return count;
}

std::string formatOfCall(const clang::FunctionDecl &callee,
                         const clang::CallExpr &call) {
  const unsigned last = callee.getNumParams();
  if (!callee.isVariadic() || last == 0 || call.getNumArgs() <= last ||
      llvm::isa<clang::CXXOperatorCallExpr>(call))
    return "";
  const clang::QualType type = callee.getParamDecl(last - 1)->getType();
  const auto *literal = llvm::dyn_cast<clang::StringLiteral>(
      call.getArg(last - 1)->IgnoreParenImpCasts());
  if (!type->isPointerType() || !type->getPointeeType()->isCharType() ||
      literal == nullptr || !literal->isOrdinary() ||
      formatArguments(literal->getString()) != call.getNumArgs() - last)
    return "";
  const unsigned index = last + hiddenParameters(callee);
  return "format(printf, " + std::to_string(index) + ", " +
         std::to_string(index + 1) + ")";
}

void wantFormat(const clang::FunctionDecl &callee, const std::string &attribute,
                clang::SourceLocation at, const clang::SourceManager &sources,
                FixPlanner &fixes) {
  if (!sources.isInSystemHeader(callee.getLocation()))
    fixes.want(at, formatWant(callee, attribute, "likely", sources));
}

void reportMissingFormat(clang::ASTContext &ast,
                         const SafeUnit::MissingFormat &missing,
                         const Report &report, FixPlanner &fixes) {
  const clang::SourceManager &sources = ast.getSourceManager();
  const clang::FunctionDecl &function = *missing.function;
  const clang::SourceLocation at = sources.getExpansionLoc(
      clang::SourceLocation::getFromRawEncoding(missing.at));
  const std::string name = function.getNameAsString();
  const std::string written = "__attribute__((" + missing.attribute + "))";
  // GCC takes the attribute on a function without `...` only for a `va_list`
  // (its third number is 0), and a lambda has it elsewhere: the program
  // chooses there.
  const auto *method = llvm::dyn_cast<clang::CXXMethodDecl>(&function);
  const bool lambda = method != nullptr && method->getParent()->isLambda();
  const bool everywhere = missing.first == 0 || function.isVariadic();
  if (everywhere && !lambda) {
    fixes.want(at, formatWant(function, missing.attribute, "certain", sources));
  }
  const unsigned index = missing.format - 1 - hiddenParameters(function);
  const std::string format =
      index < function.getNumParams()
          ? "'" + function.getParamDecl(index)->getName().str() + "'"
          : "a parameter";
  const std::string who = lambda ? "this lambda" : "'" + name + "'";
  report(at, rule::Variadic,
         format +
             " is a format, and nothing compares it with the arguments that "
             "the callers of " +
             who + " give",
         everywhere
             ? "declare " + who + " with '" + written +
                   "', and each call is checked"
             : "pass a string literal here, or declare " + who + " with '" +
                   written + "', which GCC rejects where there is no '...'");
}

bool readsByFormat(const clang::FunctionDecl &function, const SafeUnit &unit) {
  if (llvm::any_of(function.specific_attrs<clang::FormatAttr>(),
                   [](const clang::FormatAttr *attribute) {
                     return attribute->getFirstArg() != 0;
                   }))
    return true;
  const std::optional<Reads> reads = readsFormat(function, unit);
  return reads && reads->first != 0;
}

void checkVariadic(clang::ASTContext &ast, const clang::FunctionDecl &function,
                   const SafeUnit &unit, const Report &report) {
  if (function.getBody() != nullptr)
    Variadic(ast, function, unit, report).run();
}

} // namespace weavec::frontend
