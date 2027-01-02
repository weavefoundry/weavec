//===- SafeCheckImpl.h - What Safe C's checkers share ----------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The rules of RFC 0041 and RFC 0042 (SafeCheck.cpp) and ownership's (RFC
// 0043, SafeOwnership.cpp) read the same annotations and report the same
// way.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_SAFECHECKIMPL_H
#define WEAVEC_LIB_FRONTEND_SAFECHECKIMPL_H

#include "DeclOrder.h"
#include "weavec/Core/LibrarySpec.h"
#include "weavec/Frontend/SafeCheck.h"

#include "clang/AST/Type.h"
#include "clang/Basic/SourceLocation.h"

#include "llvm/ADT/APSInt.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/Twine.h"

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace clang {
class ASTContext;
class ASTNameGenerator;
class CallExpr;
class CXXRecordDecl;
class Decl;
class FieldDecl;
class FunctionDecl;
class CFG;
class ParentMap;
class Preprocessor;
class RecordDecl;
class SourceManager;
class Stmt;
class VarDecl;
class Sema;
} // namespace clang

namespace weavec::frontend {

/// How many arguments of `call` stand before those that its function's
/// parameters name: the object of a member operator (`object(a, b)`), which
/// the call has as its first, for a `static` one too (C++23). An explicit
/// object is a parameter.
[[nodiscard]] unsigned objectArguments(const clang::CallExpr &call);

/// One annotation of a pointer type.
struct TypeAnnotation {
  llvm::StringRef name;
  std::string argument;
};

/// The annotations on `type`'s own pointer level, through its sugar
/// (typedefs, attributes), and Clang's `counted_by` family on a field.
[[nodiscard]] std::vector<TypeAnnotation>
annotationsOf(clang::QualType type, const clang::ASTContext &ast);

/// Takes the parentheses out of a C function's body, before its rules read it
/// and its code is made: Clang has used what they say by then.
/// `joined`: gets the statements that were split, `a = b, c = d;`.
void dropParentheses(clang::FunctionDecl &function,
                     std::vector<clang::SourceRange> &joined);
/// Whether `a` and `b` name one place, with nothing that runs in between.
[[nodiscard]] bool isSamePlace(const clang::Expr *a, const clang::Expr *b);
/// RFC 0042 amendment 51: in a safe C function, a pointer and the count that
/// bounds it are set side by side, where what stands between them cannot tell.
void joinPairs(clang::FunctionDecl &function);
/// The conditions of a unit's functions in one form (RFC 0041 amendment 49),
/// and what the program says of which of their ways is likely: `likely(p)`.
class BranchHints {
public:
  /// What says it of a condition: `!expect(!condition, 0)`.
  struct Said {
    /// The inner `!`, whose operand the condition is.
    clang::UnaryOperator *inner = nullptr;
    clang::Expr *whole = nullptr;
  };
  /// One condition, where it stands.
  struct Hint {
    clang::Stmt **slot = nullptr;
    Said negated;
  };
  /// A local that is made for the statement right after it, which reads it
  /// once and first: `bool empty = l->n == 0; if (empty)`. The rules read its
  /// value there.
  struct Once {
    /// Where it is read, and what stands there.
    clang::Stmt **used = nullptr;
    clang::Stmt *read = nullptr;
    const clang::VarDecl *local = nullptr;
    /// What has its value where it is declared, or the opposite of it.
    clang::ParenExpr *value = nullptr;
    bool opposite = false;
    /// The declaration, and what reads it, from the statement's start.
    clang::SourceRange range;
    clang::SourceRange reader;
  };
  /// A local that gets its value further down, before anything reads it:
  /// `T *p; …; p = e;` is read as `T *p = e;` (SafeLateValues.cpp).
  struct Late {
    clang::VarDecl *local = nullptr;
    clang::BinaryOperator *assign = nullptr;
    /// What it was declared with.
    clang::Expr *init = nullptr;
  };
  /// Brings the conditions of `function` to their form. (While the hints are
  /// hidden.)
  void take(const clang::FunctionDecl &function);
  /// Takes what was said out of the code, for the rules, and puts it back,
  /// for the code that is made. They nest.
  void hide();
  void show();
  /// The text that the rules read in another order than it stands in: each
  /// declaration, and what reads the local.
  [[nodiscard]] std::vector<std::pair<clang::SourceRange, clang::SourceRange>>
  moved() const;

  /// The local that the program tests where the rules read `e`, and whether it
  /// is true where `e` is not; null for what the program says itself.
  [[nodiscard]] std::pair<const clang::VarDecl *, bool>
  localOf(const clang::Expr &e) const;

  /// A block that declares some of them, and the one that the rules read,
  /// without their declarations.
  struct Block {
    /// Where the block stands; null for a function's body.
    clang::Stmt **slot = nullptr;
    clang::FunctionDecl *function = nullptr;
    clang::CompoundStmt *whole = nullptr;
    clang::CompoundStmt *rest = nullptr;
    /// Which statement of the whole each of the rest is, or that it is made
    /// for the rules.
    std::vector<unsigned> kept;
    static constexpr unsigned Made = ~0U;
  };

private:
  std::vector<Hint> hints;
  std::vector<Late> late;
  std::vector<Once> once;
  std::vector<Block> blocks;
  /// The statements that `findLateClears` moved.
  std::vector<std::pair<clang::SourceRange, clang::SourceRange>> cleared;
  unsigned depth = 0;
};

/// RFC 0041 amendment 50: the locals below `body` that are declared before
/// their value, and the blocks that the rules read in place of theirs.
void findLateValues(clang::ASTContext &ast, clang::Stmt *&body,
                    std::vector<BranchHints::Late> &late,
                    std::vector<BranchHints::Block> &blocks);
/// RFC 0041 amendment 52: the comparisons below `slot` that clear the link
/// whose block was given away before them, which the rules read before that.
void findLateClears(
    clang::ASTContext &ast, clang::Stmt *&slot,
    std::vector<BranchHints::Block> &blocks,
    std::vector<std::pair<clang::SourceRange, clang::SourceRange>> &moved);

/// `range` with the parentheses that it has one of: `(a)->n` begins at `a`,
/// once its parentheses are out of the tree. In a file.
clang::CharSourceRange balanced(clang::CharSourceRange range,
                                const clang::SourceManager &sources,
                                const clang::LangOptions &options);
/// `at`, or where the parentheses that open just before it do.
clang::SourceLocation beforeParentheses(clang::SourceLocation at,
                                        const clang::SourceManager &sources);
/// What the source says at `range`, its parentheses in pairs.
llvm::StringRef sourceText(clang::CharSourceRange range,
                           const clang::SourceManager &sources,
                           const clang::LangOptions &options,
                           bool *invalid = nullptr);

/// `at` is in the file that is compiled, or in a source file that it includes
/// (a program built as one file): no other file reads what is declared there.
[[nodiscard]] bool inSourceFile(const clang::SourceManager &sources,
                                clang::SourceLocation at);

/// Gives the pointers that `function`'s declaration says nothing of the
/// annotations of an earlier one.
void inheritAnnotations(clang::FunctionDecl &function);
/// The argument `text` of an annotation, with each parameter's name replaced
/// as `names` has it. None if one has no name to be replaced by.
[[nodiscard]] std::optional<std::string>
renamed(llvm::StringRef text, const llvm::StringMap<std::string> &names);

/// RFC 0043 amendment 26: what a call returned, as a program tests it (a
/// pointer that is not null is positive).
constexpr unsigned ResultNegative = 1;
constexpr unsigned ResultZero = 2;
constexpr unsigned ResultPositive = 4;
constexpr unsigned ResultAny = 7;
/// RFC 0063 §1: the results (`Result…`) for which the condition of a
/// `WEAVEC_OWNED_IF` holds; none if it is not one.
[[nodiscard]] std::optional<unsigned> resultsIf(llvm::StringRef condition,
                                                const clang::ASTContext &ast);
/// Those with which a function takes the owner that a pointer of `type` to it
/// gives it, or leaves one there; none if it says no condition.
[[nodiscard]] std::optional<unsigned> ownedIf(clang::QualType type,
                                              const clang::ASTContext &ast);

/// RFC 0041 amendment 23: whether an integer made a pointer (`MAP_FAILED`,
/// `SIG_ERR`) is only compared with one, so that no access is made from it.
[[nodiscard]] bool onlyCompared(const clang::CastExpr &cast,
                                clang::ASTContext &ast);

/// `file:line:column` of `at`, for the records that the link compares.
[[nodiscard]] std::string placeIn(const clang::ASTContext &ast,
                                  clang::SourceLocation at);

/// A type as an error names it: as the source writes it, without its
/// qualifiers; or, where that is a name of the library's own
/// (`_NonArray<T>`), what it stands for.
[[nodiscard]] std::string shownType(clang::QualType type,
                                    const clang::ASTContext &ast);

/// (What is `WEAVEC_KEPT_BY` escapes too, in one place: RFC 0069.)
[[nodiscard]] bool hasAnnotation(llvm::ArrayRef<TypeAnnotation> annotations,
                                 llvm::StringRef name);
/// Whether an attribute on `declaration` itself says `name`.
[[nodiscard]] bool hasAnnotateAttr(const clang::Decl &declaration,
                                   llvm::StringRef name);

/// RFC 0064 §1: the member that counts the owners of a struct of `type`, its
/// own or that of a struct in it; null if none does.
[[nodiscard]] const clang::FieldDecl *refcountOf(clang::QualType type);

/// RFC 0064 amendment 9: whether a count for which `op against` holds is one
/// that no number of owners reaches: of an object that is never released
/// (`refs == (size_t)-1`).
[[nodiscard]] bool onlyImmortal(clang::BinaryOperatorKind op,
                                const llvm::APSInt &against);
/// Whether `address` is that of an object with static storage whose count
/// starts at such a number.
[[nodiscard]] bool immortalObject(const clang::Expr *address,
                                  const clang::ASTContext &ast);

/// The count that `lvalue` is, of the struct that `object` points to; without
/// `declared`, any integer member that could be one.
struct CountPlace {
  const clang::Expr *object = nullptr;
  const clang::FieldDecl *field = nullptr;
};
[[nodiscard]] std::optional<CountPlace> countPlace(const clang::Expr *lvalue,
                                                   bool declared = true);
/// What `pointer` points to, or what it points into: `c` of `&c->ref`, a part
/// of `*c` with the count in it.
[[nodiscard]] const clang::Expr *countedObject(const clang::Expr *pointer);

/// §2: a change of a count: `at` counts `by` more owners of what `object`
/// points to (fewer, if it is negative).
struct CountStep {
  const clang::Expr *at = nullptr;
  const clang::Expr *object = nullptr;
  const clang::FieldDecl *field = nullptr;
  int by = 0;
  /// Its value is the count before it.
  bool before = false;
  bool atomic = false;
};
[[nodiscard]] std::optional<CountStep> countStep(const clang::Stmt &statement,
                                                 const clang::ASTContext &ast,
                                                 bool declared = true);

/// The object that `statement` counts one more owner of, itself or by a call of
/// a function here that does (`retain(o)`); null if it counts none.
[[nodiscard]] const clang::Expr *countedUp(const clang::Stmt &statement,
                                           const clang::ASTContext &ast,
                                           bool declared = true);

/// RFC 0064 amendment 15: what a function does that only gives up the share its
/// parameter `parameter` is, and whose result says whether that was the last:
/// where it is not zero, with `nonzero`, else where it is.
struct CountTold {
  const clang::ParmVarDecl *parameter = nullptr;
  CountStep step;
  bool nonzero = false;
};
[[nodiscard]] std::optional<CountTold>
countTold(const clang::FunctionDecl *function, const clang::ASTContext &ast,
          bool declared = true);

/// The count of what `object` points to is given `value`.
struct CountSet {
  const clang::Expr *object = nullptr;
  const clang::FieldDecl *field = nullptr;
  const clang::Expr *value = nullptr;
};
[[nodiscard]] std::optional<CountSet> countSet(const clang::Stmt &statement,
                                               bool declared = true);

/// How a program names a place, to compare two; none if it does more than name
/// one (a call, `i++`).
[[nodiscard]] std::optional<std::string>
spelledPlace(const clang::Expr *expression);
/// The same of a variable.
[[nodiscard]] std::string spelledVariable(const clang::ValueDecl &variable);

/// `s->ready.first`, which a macro spells `(&s->ready)->first`, for a message;
/// empty for what is no path of members from a variable.
[[nodiscard]] std::string spelledOut(const clang::Expr *expression);

/// RFC 0064 §2: the argument of `call` that gives a block back whole, as what
/// a `void *` points to, where it is a local or a parameter that points to a
/// struct that counts its owners; the member and where it is.
struct CountReleased {
  unsigned argument = 0;
  const clang::FieldDecl *field = nullptr;
  std::string name;
  std::uint64_t offset = 0;
};
std::optional<CountReleased> countReleased(const clang::CallExpr &call,
                                           const clang::ASTContext &ast);

/// An error of a rule, with a note: at `noteAt` when it is valid (where the
/// error's cause is), else at the error.
using RuleReport = std::function<void(
    clang::SourceLocation at, llvm::StringRef rule, llvm::StringRef message,
    clang::SourceLocation noteAt, llvm::StringRef note)>;

/// RFC 0049 §1: whose code the errors reported until the next owner are in.
struct ErrorOwner {
  std::string name;
  std::string file;
  unsigned line = 0;
  bool global = false;
  /// Code that is not safe yet, under the survey: recorded, not printed.
  bool surveyed = false;
  /// The function, for the fixes that read its body.
  const clang::FunctionDecl *function = nullptr;
};

/// RFC 0049 §3: what an error wants of a declaration, said just before the
/// error is reported (at the same place); its fixes come from it.
struct Want {
  enum class Kind : std::uint8_t {
    /// A bound on a pointer: `declaration`, or the one `expression` (a
    /// local's value) comes from (index-single, call-args).
    Bound,
    /// The value is the end of its own bound: `WEAVEC_COUNTED_BY(0)` on the
    /// place it goes, `declaration` (C3).
    End,
    /// A parameter, or `this` (`declaration` a member function), is kept
    /// (C1); `keeper`, the member it is stored in (D5); `expression`, a local
    /// struct the callee that keeps it is given too.
    Escapes,
    /// A global that never changes (C4).
    Const,
    /// A class changed through pointers other objects keep: a choice.
    Aliased,
    /// What a function's result borrows from: its parameter (E7).
    Lifetime,
    /// The declarations of a function, `declaration` and `subjects[0]`
    /// (an earlier one, or the function an override overrides), disagree:
    /// what each states is written on the other (C2).
    Agree,
    /// No fix: the declaration (or the one `expression` comes from) is the
    /// error's subject, for the fixer to withdraw a fix by (§6).
    Subject,
    /// RFC 0061 §2: `expression`'s value owns a block: the declarations the
    /// value comes from (a member, a parameter, a function's result, the
    /// elements of one) are owners. `declaration`: the function whose result
    /// is one, instead.
    Owned,
    /// RFC 0061 §3: `declaration`, a parameter, is `WEAVEC_DROPS`: the
    /// function releases what the object it is given owns. `expression`: the
    /// call of a function whose body is not in this unit, instead.
    Drops,
    /// RFC 0064 §5: `declaration`, a parameter: a pointer to a struct of
    /// which the function counts a share for its caller (`WEAVEC_SHARES`); a
    /// struct with owners that it only borrows (`WEAVEC_BORROWED`).
    Shares,
    Lent,
    /// RFC 0066 §4: `declaration`, a parameter, is `WEAVEC_PRESERVES`, if the
    /// unit that defines the function shows it (`rests`).
    Preserves,
    /// RFC 0067 §4: `declaration`, a parameter, is `annotation`
    /// (`WEAVEC_LOCKED` or `WEAVEC_UNSHARED`), as `description` says.
    Says,
    /// RFC 0051 §4.1: the text of `removal`, which only asserts, taken out
    /// (certain).
    Remove,
    /// RFC 0054 §4: a fix the rule spells itself: `insertions`, and the text
    /// of `removal` taken out when it is valid, at `level`, on
    /// `declaration` (`aspect`, `fact` and `description` say what it is).
    Write,
  };
  Kind kind = Kind::Bound;
  const clang::Decl *declaration = nullptr;
  const clang::Expr *expression = nullptr;
  const clang::FieldDecl *keeper = nullptr;
  /// Other declarations the rule read.
  std::vector<const clang::Decl *> subjects;
  /// `Owned`: `expression` is given to an owner, which `subjects` says.
  /// `Lifetime`: the function's flow shows that its result is below it.
  bool into = false;
  /// `Owned`: of `declaration`'s pointer behind this many others.
  unsigned depth = 0;
  /// `Owned`: of what the functions that `declaration` points to take as this
  /// parameter, or (-1) return. (RFC 0069 §4: `annotation`, `escapes`,
  /// `lifetimebound`, `preserves` or `kept_by`, is what they say of it instead,
  /// the last with the number of the parameter that keeps it: `depth`.)
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::optional<int> signature = {};
  /// Remove: the characters to take out, and what goes in their place.
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  clang::CharSourceRange removal = {};
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::string replacement = {};
  // Names that stand for something else once the rest is written.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::vector<std::pair<clang::SourceLocation, std::string>> renames = {};
  /// Write: what goes where; whether the text spells WeaveC's macros.
  // NOLINTBEGIN(readability-redundant-member-init)
  std::vector<std::pair<clang::SourceLocation, std::string>> insertions = {};
  std::string level = {};
  std::string aspect = {};
  std::string fact = {};
  std::string description = {};
  std::string annotation = {};
  /// Write: a header the text needs.
  std::string header = {};
  // NOLINTEND(readability-redundant-member-init)
  bool macros = false;
  /// Write: after what the statement has its value from, which a local that is
  /// made just before it has (`BranchHints::Once`).
  bool after = false;
  /// Write: the owners it was written for. Without one of them, it is taken
  /// out again.
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::vector<const clang::Decl *> because = {};
  /// Write, Escapes: the facts of other units it rests on (`factOf`), if it
  /// is a choice without them.
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::vector<std::string> rests = {};
  /// What is written where nothing can be for the rest.
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::shared_ptr<const Want> otherwise = {};
  /// Another way, for the fixer to take where this is a choice that no unit
  /// shows.
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::shared_ptr<const Want> also = {};
};

class FixPlanner;

/// RFC 0047 §6: whether `at` lies in a file that said WEAVEC_SAFE_FILE,
/// after it said so.
[[nodiscard]] bool inSafeFile(const SafeUnit &unit,
                              const clang::SourceManager &sources,
                              clang::SourceLocation at);

/// RFC 0051 §4 (SafeUndefined.cpp): `assumed`, `signal-handler`, and the
/// `bool` cases of `pointer-bytes` and `union-pointer`, for one safe
/// function, C or C++.
void checkUndefined(
    clang::ASTContext &ast, const clang::FunctionDecl &function,
    const std::function<void(clang::SourceLocation, llvm::StringRef,
                             llvm::StringRef, llvm::StringRef)> &report,
    FixPlanner *fixes);

/// SafeHandlers.cpp: `volatile sig_atomic_t`, which a handler may set.
[[nodiscard]] bool volatileFlag(clang::QualType type);

/// RFC 0051 amendment 26 (SafeHandlers.cpp): why a safe function may not make
/// `call`, which registers a signal handler; null if it may.
[[nodiscard]] std::optional<std::string>
refusedHandler(const clang::CallExpr &call, clang::ASTContext &ast);

/// `expression` as the program wrote it, without parentheses, implicit
/// conversions and the compiler's marks (SafeSpelling.cpp).
[[nodiscard]] const clang::Expr *unmarked(const clang::Expr *expression);

/// RFC 0041 amendment 34 (SafeVariadic.cpp): the attribute of the format that
/// `call` gives `callee`, `format(printf, 2, 3)`: a literal, the last argument
/// before the variadic ones, that takes as many as there are; empty if none.
[[nodiscard]] std::string formatOfCall(const clang::FunctionDecl &callee,
                                       const clang::CallExpr &call);
/// Proposes `attribute` on `callee`, for the error at `at`.
void wantFormat(const clang::FunctionDecl &callee, const std::string &attribute,
                clang::SourceLocation at, const clang::SourceManager &sources,
                FixPlanner &fixes);

/// RFC 0041 amendment 26 (SafeVariadic.cpp): `variadic` in the body of a
/// safe function, C or C++: variadic arguments are only passed on, with the
/// function's own format.
void checkVariadic(
    clang::ASTContext &ast, const clang::FunctionDecl &function,
    const SafeUnit &unit,
    const std::function<void(clang::SourceLocation, llvm::StringRef,
                             llvm::StringRef, llvm::StringRef)> &report);
/// RFC 0074 §1 and §2 (SafeIterators.cpp): `iterator-end`, for the body of a
/// safe function and those of its lambdas. `atElement` is told of each call of
/// `operator*`, `operator->` or `operator++`, the body that it is in, and
/// whether the iterator is known to be at an element.
void checkIterators(
    clang::ASTContext &ast, const clang::FunctionDecl &function,
    const std::function<void(clang::SourceLocation, llvm::StringRef,
                             llvm::StringRef, llvm::StringRef)> &report,
    const std::function<void(const clang::FunctionDecl &,
                             const clang::CallExpr &, bool)> &atElement);
/// §4 (SafeIterators.cpp): finds what safe code reads through an
/// iterator of a container that keeps its elements in nodes, for the passes
/// (`SafeUnit::nodeReads`).
class NodeReads {
public:
  NodeReads(clang::ASTContext &ast, SafeUnit &unit);
  ~NodeReads();
  NodeReads(const NodeReads &) = delete;
  NodeReads &operator=(const NodeReads &) = delete;
  NodeReads(NodeReads &&) = delete;
  NodeReads &operator=(NodeReads &&) = delete;
  /// The reads in the body of safe `function`, and in the library's functions
  /// that it calls. `made` is told of the constructors that those call.
  void add(const clang::FunctionDecl &function,
           llvm::function_ref<void(const clang::CXXConstructorDecl &)> made);
  /// §5: `call`, in the body of `within`, reads through an iterator that is
  /// known to be at an `element`, or not, or steps from there
  /// (`SafeUnit::elementReads`, `elementSteps`).
  void read(const clang::FunctionDecl &within, const clang::CallExpr &call,
            bool element);

private:
  /// Whether `callee` gives the value of a node; notes it.
  bool node(const clang::CXXMethodDecl &callee);
  /// RFC 0045, amendment 29: notes `callee` if it needs an element that the
  /// library does not ask for (`SafeUnit::elementAsks`).
  void asks(const clang::FunctionDecl &callee);

  struct Finder;
  SafeUnit &unit;
  std::unique_ptr<Finder> finder;
};

/// RFC 0071 (SafeIndexes.cpp): `index-bound`, for the accesses in the body of
/// a safe function that a declared bound says are always outside.
/// `constantNamed`: the number that a macro or an enumerator stands for.
void checkIndexes(
    clang::ASTContext &ast, const clang::FunctionDecl &function,
    const std::function<std::optional<std::uint64_t>(llvm::StringRef)>
        &constantNamed,
    const std::function<void(clang::SourceLocation, llvm::StringRef,
                             llvm::StringRef, llvm::StringRef)> &report);
/// RFC 0041 amendment 29: `variadic` for a function that reads arguments by a
/// format its callers give with no attribute that says so, with the certain
/// fix that adds it.
void reportMissingFormat(
    clang::ASTContext &ast, const SafeUnit::MissingFormat &missing,
    const std::function<void(clang::SourceLocation, llvm::StringRef,
                             llvm::StringRef, llvm::StringRef)> &report,
    FixPlanner &fixes);
/// Whether a format attribute says how `function` reads its `...`, so that
/// Clang checks the arguments of each call, or an error asks for one.
[[nodiscard]] bool readsByFormat(const clang::FunctionDecl &function,
                                 const SafeUnit &unit);

/// RFC 0061 amendment 11 (SafeConst.cpp): the fix for a call through a
/// function pointer that may change the owners below argument `index`: `const`
/// in the pointer's type and in every function it is given, where they only
/// read it.
[[nodiscard]] std::optional<Want>
constWant(const clang::CallExpr &call, unsigned index, clang::ASTContext &ast);

/// RFC 0051 §4.2: whether `type` holds a `bool` at any depth of its own
/// bytes (not behind a pointer).
[[nodiscard]] bool holdsBool(clang::QualType type, unsigned depth = 0);

/// RFC 0051 §8: the calls of `function` that register a signal handler
/// (the table's `handler` rows), for the audit of code that is not safe.
[[nodiscard]] unsigned countHandlers(const clang::FunctionDecl &function);

/// `value` in 64 bits, with its sign: one that no `std::int64_t` holds
/// (`SIZE_MAX`) wraps, as a conversion does.
[[nodiscard]] inline std::int64_t wordOf(const llvm::APSInt &value) {
  return value.extOrTrunc(64).getSExtValue();
}

/// Whether `type` is a struct (or an array of them) with a field, at some
/// depth, marked `WEAVEC_BORROWED`, or whose elements are, or that owns a block
/// of such structs (RFC 0072 §2).
[[nodiscard]] bool holdsBorrowed(clang::QualType type,
                                 const clang::ASTContext &ast);

/// RFC 0072 §1: whether what a pointer of `type` points to, or the elements of
/// an array of it, are pointers that say `WEAVEC_BORROWED`.
[[nodiscard]] bool lendsElements(clang::QualType type,
                                 const clang::ASTContext &ast);

/// Whether the annotation `name` says what a function does with a pointer, and
/// nothing of where it may point.
[[nodiscard]] bool isParameters(llvm::StringRef name);

/// The name of parameter `index` of `function`: the one in the typedef that
/// declares it (`static Handler start;`), or in the definition, if the
/// declaration has none of its own.
[[nodiscard]] llvm::StringRef parameterName(const clang::FunctionDecl &function,
                                            unsigned index);

/// RFC 0069: where a function keeps one of its parameters.
struct Keepers {
  /// In what these parameters point to (amendment 7: more than one).
  llvm::SmallVector<unsigned, 1> in;
  /// Or anywhere.
  bool anywhere = false;

  /// Nowhere but in what parameters point to.
  [[nodiscard]] bool known() const { return !anywhere; }
  [[nodiscard]] bool says(unsigned keeper) const {
    return llvm::is_contained(in, keeper);
  }
  [[nodiscard]] static Keepers unknown() {
    return {.in = {}, .anywhere = true};
  }
};
/// Where parameter `index` of `function` says that it is kept, if it says
/// `WEAVEC_KEPT_BY` (anywhere: it names no parameter).
[[nodiscard]] std::optional<Keepers>
keeperOf(const clang::FunctionDecl &function, unsigned index,
         const clang::ASTContext &ast);
/// What a call may keep of its argument `index`, by what the function, or the
/// type of the pointer to it, says: nothing (null), a pointer in the structs
/// that other arguments point to, or one anywhere.
[[nodiscard]] std::optional<Keepers> keptAt(const clang::CallExpr &call,
                                            unsigned index,
                                            const clang::ASTContext &ast);
/// The bytes that the declaration of what `call` calls (the function's, or that
/// of the pointer to it) says its result has, if one of its arguments or a
/// constant says it.
[[nodiscard]] std::optional<DeclaredSize>
sizeOfResult(const clang::CallExpr &call, const clang::ASTContext &ast);
/// The same of a function that `function`, an expression, names or points to.
[[nodiscard]] std::optional<Keepers> keptThrough(const clang::Expr &function,
                                                 unsigned index,
                                                 const clang::ASTContext &ast);
/// The same of one that a pointer of `type`, which `declared` (or null) has,
/// points to.
[[nodiscard]] std::optional<Keepers> keptThrough(clang::QualType type,
                                                 const clang::Decl *declared,
                                                 unsigned index,
                                                 const clang::ASTContext &ast);
/// Whether the result of a function that `function` names or points to may
/// point into its argument `index`: the parameter says `WEAVEC_LIFETIMEBOUND`,
/// there or in the type of the pointer.
[[nodiscard]] bool boundThrough(const clang::Expr &function, unsigned index);
/// The same of a pointer that `declared` declares.
[[nodiscard]] bool boundThrough(const clang::Decl *declared, unsigned index);
/// Whether `type`, a parameter's, says `WEAVEC_ESCAPES` itself.
[[nodiscard]] bool escapesAnywhere(clang::QualType type,
                                   const clang::ASTContext &ast);

/// The library table's row for a direct call.
core::LibraryMatch rowOf(const clang::CallExpr &call);
/// Whether `call`, to the function of `row`, returns a block that its caller
/// owns (`realpath(path, NULL)` does, and `realpath(path, buffer)` does not).
bool givesBlock(const clang::CallExpr &call, const core::LibraryMatch &row);
/// Calls `visit` for a statement and all that is in it.
void forEachStatement(const clang::Stmt *statement,
                      const std::function<void(const clang::Stmt *)> &visit);
/// The pointer that `statement` steps, as it is written: `s->next`, in
/// `*s->next++ = c;`.
[[nodiscard]] const clang::Expr *steppedPlace(const clang::Stmt &statement);
/// RFC 0061 amendments 49 and 84: the member, or the variable that stays when
/// a function returns, that `statement` steps: it does not hold the start of a
/// block, and owns none.
[[nodiscard]] const clang::ValueDecl *
steppedVariable(const clang::Stmt &statement);
/// Whether what `call` returns is an owner of a block.
bool madeOwner(const clang::CallExpr &call, const clang::ASTContext &ast);
/// Whether argument `index` of `count` that C++ code gives C's `callee` is
/// released by it: a stream (`fclose`), or what a declaration says it takes
/// (`WEAVEC_OWNED`).
bool releasesHandle(const clang::FunctionDecl &callee, unsigned index,
                    unsigned count, const clang::ASTContext &ast);
/// Whether `call` asks for the size of an object, which evaluates nothing:
/// Darwin's `memcpy` is a macro that passes `__builtin_object_size(d, 0)`.
[[nodiscard]] bool asksObjectSize(const clang::CallExpr &call);
/// Whether `function` is the program's own, whatever its name: a function a
/// file of the program defines, or declares with types of its own
/// (`int stat(struct sample *s, int x)`). The table's rows are not for it.
[[nodiscard]] bool isProgramsOwn(const clang::FunctionDecl &function);
/// Clang's builtin that `function` is, 0 if none: a function of the C library
/// also where the command line says that calls of it are to be made
/// (`-fno-builtin`; RFC 0041 amendment 48).
[[nodiscard]] unsigned builtinOf(const clang::FunctionDecl &function);
/// The same, of a header's wrapper of one too.
[[nodiscard]] inline unsigned
wrappedBuiltin(const clang::FunctionDecl &function) {
  const unsigned id = function.getBuiltinID(/*ConsiderWrapperFunctions=*/true);
  return id != 0 ? id : builtinOf(function);
}
/// The builtin that `call` calls, 0 if none; and whether it is `std::move`.
[[nodiscard]] unsigned builtinCalled(const clang::CallExpr &call);
[[nodiscard]] bool isMove(const clang::CallExpr &call);
/// What Clang says of a function of the library that it knows, where the
/// command line has it know none: its format, the size of what it returns.
void describeBuiltin(clang::FunctionDecl &function);
/// The table's row for a call of `callee` with `arguments` arguments, if it
/// has one and `callee` is the library's.
[[nodiscard]] std::optional<core::LibraryMatch>
libraryRowOf(const clang::FunctionDecl &callee, unsigned arguments);

/// Whether what a call returns may point into what argument `index` points
/// to: a `lifetimebound` parameter, or a row's `ptr:of(aN)`.
bool resultPointsInto(const clang::CallExpr &call, unsigned index);
/// RFC 0056 amendment 49: whether a pointer to `pointee` with no declared
/// bound may be where its object's elements end: a pointer to a number, or to
/// `void`. It is compared with its bound at every access; a pointer to a
/// struct or to a pointer is believed to point to one.
bool isPositionType(clang::QualType pointee);
/// The argument that is the result of `call` (`strcpy`'s first), or null.
const clang::Expr *resultArgument(const clang::CallExpr &call);
/// RFC 0043 amendment 326: `add(page, item)`, of a C function whose body always
/// returns a parameter that it never changes, that is no owner, and that it
/// keeps nowhere: that argument, where it is a local, the address of a variable
/// or a call; or null.
const clang::Expr *returnedArgument(const clang::CallExpr &call);

/// The argument that the pointer a library call stores behind argument
/// `index` points into (null: it stores none).
const clang::Expr *storedInto(const clang::CallExpr &call, unsigned index);

/// RFC 0043 amendment 120: the nodes that take the place of others in the body
/// of a function: `r` of `r->next = old->next; … old->prev->next = r;`.
class Replacements {
public:
  Replacements(const clang::Stmt *body, const clang::ASTContext &ast);

  /// `old->next`, by the node that takes its place.
  [[nodiscard]] clang::MemberExpr *linkOf(const clang::VarDecl *node) const {
    return links.lookup(node);
  }
  /// Whether `assign` is `r->next = old->next`, which gives the rest to `r`.
  [[nodiscard]] bool passesOn(const clang::BinaryOperator &assign) const {
    return passing.contains(&assign);
  }
  /// `old->next`, of that, or of `next = old->next; … r->next = next;`.
  [[nodiscard]] const clang::MemberExpr *
  passedLink(const clang::BinaryOperator &assign) const {
    return passing.lookup(&assign);
  }

  /// Whether `assign` is `P = r`, which puts `r` where `old` was.
  [[nodiscard]] bool puts(const clang::BinaryOperator &assign) const {
    return putting.contains(&assign);
  }

  /// `r->next`, where `P = r` also runs where nothing was replaced: `if (found)
  /// { old = *at; r->next = old->next; } else r->next = *at; *at = r;`.
  [[nodiscard]] clang::MemberExpr *
  perhapsPut(const clang::BinaryOperator &assign) const {
    return perhaps.lookup(&assign);
  }

  /// Whether the local is still there where `at` stands.
  [[nodiscard]] bool inScope(const clang::VarDecl &local,
                             const clang::Stmt &at) const;

  /// What the local `next` is given, `n->next`, if that is all it ever holds.
  [[nodiscard]] clang::Expr *savedIn(const clang::VarDecl &local) const;

  /// Amendment 331: `n->left`, if `local` holds one of two links of `n`, or
  /// null, and nothing else: `child = n->left ? n->left : n->right;`.
  [[nodiscard]] clang::MemberExpr *pickedIn(const clang::VarDecl &local) const {
    return picked.lookup(&local);
  }

  /// Amendment 152: `n->prev`, where `assign` takes `n`, the last of its list,
  /// out of it: `n->prev->next = NULL;`, or `l->head = NULL;` on the other
  /// branch.
  [[nodiscard]] clang::MemberExpr *
  lastOf(const clang::BinaryOperator &assign) const {
    return closing.lookup(&assign);
  }

  /// Amendment 153: whether `assign` is `l->head = n;` where the other branch
  /// puts the same `n` after a node, `l->tail->next = n;`: the list was empty.
  [[nodiscard]] bool startsList(const clang::BinaryOperator &assign) const {
    return firsts.contains(&assign);
  }

  /// Amendment 264: a node that goes in front of another, `n->next = at;
  /// if (at->prev) at->prev->next = n; else l->head = n;`: what the stores of
  /// `n` go with.
  struct Before {
    /// `n->next = at`, and whether it stands before the stores.
    const clang::BinaryOperator *link = nullptr;
    /// `at->prev`, which the function reads somewhere.
    clang::MemberExpr *back = nullptr;
    bool first = false;
  };
  /// Of `P = n;`, or of the link itself; with no link for any other.
  [[nodiscard]] Before before(const clang::BinaryOperator &assign) const {
    return inserted.lookup(&assign);
  }

  /// Amendment 275: `u->up`, where `assign` puts the owner `v`, a parameter,
  /// in the place that has `u`, and gives it nothing of `u`: `if (!u->up)
  /// t->root = v; else if (u == u->up->left) u->up->left = v; else …`.
  [[nodiscard]] clang::MemberExpr *
  exchanged(const clang::BinaryOperator &assign) const {
    return exchanges.lookup(&assign);
  }

  /// Amendment 281: `y->up == z`, or `!=`, where `y` was found below a link of
  /// `z`, `y = least(z->right);`: if it holds, that link owns `y`.
  struct Child {
    /// `y`, as `y->up` reads it.
    clang::Expr *named = nullptr;
    clang::MemberExpr *link = nullptr;
    clang::MemberExpr *up = nullptr;
    /// What `y` was given: `z->right`, or the call that was given that; and
    /// the value of `z->right` there.
    const clang::Expr *from = nullptr;
    const clang::Expr *owned = nullptr;
    /// Whether the link owns it where the comparison does not hold.
    bool other = false;
  };
  /// With no link, for a comparison that is no such.
  [[nodiscard]] Child childIn(const clang::BinaryOperator &equality) const {
    return children.lookup(&equality);
  }
  /// Amendment 347: `p->left == n`, or `!=`, after `p = n->up;`: if it does
  /// not hold, the other of the two links of `p`, `p->right`, owns `n`.
  [[nodiscard]] Child otherIn(const clang::BinaryOperator &equality) const {
    return others.lookup(&equality);
  }

  /// Whether an assignment takes `node` out as the last of its list.
  [[nodiscard]] bool wasLast(const clang::VarDecl &node) const {
    return ends.contains(&node);
  }

private:
  /// What the constructor finds in the body.
  struct Parts {
    std::vector<const clang::BinaryOperator *> assigns;
    /// The assignments on the two ways that an `if` goes: in its branches, or
    /// in the one that returns and in what follows the `if`.
    using Way = std::vector<const clang::BinaryOperator *>;
    std::vector<std::pair<Way, Way>> ways;
    /// What locals and places are given, and calls.
    std::vector<const clang::Expr *> given;
    std::vector<const clang::CompoundStmt *> lists;
    std::vector<const clang::IfStmt *> tests;
    /// `n->prev`, of a local or a parameter `n`: no owner.
    llvm::SmallDenseMap<const clang::VarDecl *, clang::MemberExpr *, 4> backs;
    std::vector<const clang::BinaryOperator *> equalities;
    /// Every `p->right`, where `p` is a variable and that an owner's link; and
    /// the variables whose address is taken, or that step.
    std::vector<clang::MemberExpr *> owned;
    llvm::SmallPtrSet<const clang::VarDecl *, 2> exposed;
  };
  void findLast(const Parts &parts, const clang::ASTContext &ast);
  void findFirst(const Parts &parts, const clang::ASTContext &ast);
  /// Amendment 350: `if (!n->up) { t->root = NULL; free(n); }`, in either
  /// order, among the statements of `list`, which run where `back` is null.
  void findAlone(llvm::ArrayRef<const clang::Stmt *> list,
                 clang::MemberExpr *back, const clang::ASTContext &ast);
  void findAlone(const clang::Stmt *body, const Parts &parts,
                 const clang::ASTContext &ast);
  void findBefore(const clang::CompoundStmt &list, const Parts &parts,
                  const clang::ASTContext &ast);
  void findExchange(const clang::IfStmt &test, const Parts &parts,
                    const clang::ASTContext &ast);
  void findChild(const clang::BinaryOperator &equality, const Parts &parts,
                 const clang::ASTContext &ast);

  void findOther(const clang::BinaryOperator &equality, const Parts &parts,
                 const clang::ASTContext &ast);

  llvm::SmallDenseMap<const clang::BinaryOperator *, Child, 2> children;
  llvm::SmallDenseMap<const clang::BinaryOperator *, Child, 2> others;
  llvm::SmallDenseMap<const clang::BinaryOperator *, Before, 4> inserted;
  llvm::SmallDenseMap<const clang::BinaryOperator *, clang::MemberExpr *, 4>
      exchanges;

  llvm::SmallDenseMap<const clang::BinaryOperator *, clang::MemberExpr *, 2>
      closing;
  llvm::SmallPtrSet<const clang::VarDecl *, 2> ends;
  llvm::SmallPtrSet<const clang::BinaryOperator *, 2> firsts;
  /// Amendment 150: of locals with no initializer, the one value of each.
  llvm::SmallDenseMap<const clang::VarDecl *, clang::Expr *, 4> saved;
  llvm::SmallDenseMap<const clang::VarDecl *, clang::MemberExpr *, 4> picked;
  llvm::SmallDenseMap<const clang::VarDecl *, clang::MemberExpr *, 2> links;
  llvm::SmallPtrSet<const clang::BinaryOperator *, 4> putting;
  llvm::SmallDenseMap<const clang::BinaryOperator *, clang::MemberExpr *, 2>
      perhaps;
  /// The statement that each local is declared in.
  llvm::SmallDenseMap<const clang::VarDecl *, const clang::Stmt *, 8> scopes;
  llvm::SmallDenseMap<const clang::BinaryOperator *, clang::MemberExpr *, 2>
      passing;
};

/// RFC 0043 amendment 49: whether `member` is a link: it owns a struct of the
/// kind it is in (`next`, `left`).
/// Amendment 70: `n->next` of `P = n->next`, for a local or a parameter `n`
/// and a link `next` of its struct, where P is a pointer to that struct too:
/// null for any other assignment.
/// Amendment 120: `old->next` for `P = r` where `r` takes the place of `old`.
/// Amendment 152: `n->prev` for `P = NULL` where `n` was the last there.
[[nodiscard]] clang::MemberExpr *unlinkedBy(const clang::BinaryOperator &assign,
                                            const Replacements &replaced,
                                            const clang::ASTContext &ast);
[[nodiscard]] bool ownerLink(const clang::Decl &member,
                             const clang::ASTContext &ast);

/// Amendment 149: `n->link` of `n->link.next`, a link in a struct within the
/// node; `n->next` itself of `n->next`, and null where no arrow leads there.
[[nodiscard]] const clang::MemberExpr *
nodeMember(const clang::MemberExpr &link);
[[nodiscard]] clang::MemberExpr *nodeMember(clang::MemberExpr &link);

/// The bytes of a node before its link `link`, and how the link is named from
/// it (`link.next`).
struct LinkIn {
  std::uint64_t offset = 0;
  std::string name;
};
[[nodiscard]] LinkIn linkIn(const clang::FieldDecl &link,
                            const clang::ASTContext &ast);

/// RFC 0066 amendment 7: the types of the blocks that the pointers in a `type`
/// lead to an owner of, however far, by references too.
void addReferred(clang::QualType type, const clang::ASTContext &ast,
                 OrderedTypes &blocks);

/// Whether a `type` is an owner, or holds one in its own bytes.
[[nodiscard]] bool ownsWithin(clang::QualType type,
                              const clang::ASTContext &ast, unsigned depth = 0);

/// RFC 0043 amendment 117: the links of the struct whose block `call`, a
/// `free(n)` of a local or a parameter, releases; none for another call.
[[nodiscard]] llvm::SmallVector<const clang::FieldDecl *, 2>
linksReleased(const clang::CallExpr &call, const clang::ASTContext &ast);

/// RFC 0043 amendment 29: whether `call` is a `memmove` of whole elements
/// within one array that holds owners (`memmove(&a[i], &a[i + 1], (n - i - 1)
/// * sizeof *a)`), which moves them.
[[nodiscard]] bool movesElements(const clang::CallExpr &call,
                                 const clang::ASTContext &ast);

/// Whether `call` is a `memmove` of whole elements within one array, whatever
/// they are: the array holds afterwards what it held before.
[[nodiscard]] bool movesWithin(const clang::CallExpr &call,
                               const clang::ASTContext &ast);

/// RFC 0043, amendment 19: what a safe function of the unit leaves in
/// owners, for the functions of the unit that call it.
struct OwnerSummary {
  /// Its flow settled: the rest is so.
  bool settled = false;
  /// Amendment 297: while it is made, a call of the function asked for it.
  bool asked = false;
  /// Nothing is known of the calls that the function makes of itself: they are
  /// taken not to return.
  bool never = false;
  bool returned = false;
  /// Every owner in the block (or the struct) it returns is null.
  bool fresh = false;
  /// It returns the only share of its block (RFC 0064 amendment 16).
  bool whole = false;
  /// Those that are, by their path.
  std::set<std::vector<const clang::FieldDecl *>> nulls;
  /// Amendment 328: those that hold what a parameter was given and nothing
  /// else, by its number: null where that is.
  std::map<std::vector<const clang::FieldDecl *>, unsigned> holds;
  /// Amendment 152: the links of the node it returns, which it took out as the
  /// last of its list, of which it knows nothing.
  DeclSet<const clang::FieldDecl *> lasts;
  /// Amendment 260: the links of the node it returns, which is one that it was
  /// given, of which it knows nothing.
  DeclSet<const clang::FieldDecl *> passes;
  /// The parameters below which an owner may still have its block when it
  /// returns (RFC 0061 §3).
  std::set<unsigned> keeps;
  /// The parameters whose block it releases (true), or gives to another
  /// owner on some path (RFC 0061 §4).
  std::map<unsigned, bool> releases;
  /// The parameters whose struct it initializes, whatever its owners held
  /// (RFC 0043 amendment 25).
  std::set<unsigned> initializes;
  /// It gives up an owner in the elements of an array that a parameter leads
  /// to, or may (amendment 163).
  bool empties = false;
  /// Amendment 217: it calls a function while an owner below one of its
  /// parameters has given its block up.
  bool exposes = false;
  /// The links in the block of a parameter that is an owner which it assigns
  /// without having looked at them, by their path (amendment 49).
  std::map<unsigned, std::set<std::vector<std::uintptr_t>>> starts;
  /// The same, which it releases the block with (amendment 117).
  std::map<unsigned, std::set<std::vector<std::uintptr_t>>> dropsLinks;
  /// The parameters whose block it takes out of the place that owns it
  /// (amendment 70), and what it does with the block then.
  struct Unlink {
    enum class End : std::uint8_t {
      Left,     ///< Nothing: its caller owns the block (amendment 72).
      Returned, ///< It returns it.
      Gone,     ///< It releases it, or gives it to another place.
    };
    End end = End::Left;
    /// On some path it takes nothing out.
    bool stays = false;
    /// The state of the owners in a block it leaves, or gives up, by their
    /// path.
    std::map<std::vector<std::uintptr_t>, unsigned> owners;
    /// Amendment 275: it assigns none of the links of the node, and puts the
    /// block of another parameter where the node was.
    bool whole = false;
    std::optional<unsigned> with = std::nullopt;
    bool operator==(const Unlink &) const = default;
  };
  std::map<unsigned, Unlink> unlinks;
  /// Amendment 279: the parameters whose block it may release by another name,
  /// a local that it gave the pointer.
  std::set<unsigned> releasesAlso;
  /// Amendment 243: that of the owners in the block of a parameter that it took
  /// out of its place, where it gives the block up.
  std::map<unsigned, std::map<std::vector<std::uintptr_t>, unsigned>>
      givenLinks;
  /// Whether it counts one more share of what a parameter points to, for its
  /// caller, on every path (RFC 0064 §3).
  std::map<unsigned, bool> shares;
  /// For a negative, a zero (false, null) and a positive result: whether the
  /// function returns one, and the owners below each parameter that are null
  /// when it does, by their path (RFC 0043 amendment 26).
  struct Outcome {
    bool seen = false;
    std::map<unsigned, std::set<std::vector<std::uintptr_t>>> nulls;
    /// Those it has not touched, which are null if they were (amendment 37).
    std::map<unsigned, std::set<std::vector<std::uintptr_t>>> untouched;
    /// And those it leaves null, or with a block that it allocated and stored
    /// nothing in: an array whose elements own nothing yet.
    std::map<unsigned, std::set<std::vector<std::uintptr_t>>> blank;
    /// Amendment 170: those that hold what another parameter, an owner, was
    /// given, by its number.
    std::map<unsigned,
             std::set<std::pair<std::vector<std::uintptr_t>, unsigned>>>
        given;
    /// For a parameter that is an owner: the parameters and globals its block
    /// is below then (none: it was null); `lost`, that it may not be
    /// (amendment 50).
    std::map<unsigned, DeclSet<const clang::VarDecl *>> kept;
    /// Of those that are below what it returns, by their path from that, the
    /// places that own them (amendment 241).
    std::map<unsigned, std::set<std::vector<std::uintptr_t>>> made;
    /// And the states of the parameter itself, and whether what its block
    /// owns is null, or as it was (amendment 75).
    std::map<unsigned, unsigned> owned;
    std::set<unsigned> changed;
    std::set<unsigned> filled;
    std::set<unsigned> lost;
    /// The parameters that are no owners, and whose block it leaves, on some
    /// path, in the place that owns it (amendment 132).
    std::set<unsigned> stayed;
    /// Amendment 220: the parameters through which it always stores a pointer
    /// (`*out = p;`).
    std::set<unsigned> outs;
    /// Of those in `kept`, those that are also, on some path, where no owner
    /// that the function knows of leads.
    std::set<unsigned> loose;
    bool operator==(const Outcome &) const = default;
  };
  std::array<Outcome, 3> outcomes;
  /// The owners below what it gives each function as an owner (a parameter,
  /// by its index) that are null whenever it does (RFC 0061 amendment 4).
  DeclMap<std::pair<const clang::FunctionDecl *, unsigned>,
          std::set<std::vector<std::uintptr_t>>>
      given;
  /// The parameters that what it returns, other than null, is below on some
  /// path; `unlent`, on some path it is not known to be below any, or only
  /// those (RFC 0061 amendment 6).
  std::set<unsigned> lends;
  bool unlent = false;
  bool elsewhere = false;
  /// Amendment 221: the parameters that a result is beyond (`givesBeyond`);
  /// `elsewhere`, on some path it is not.
  std::set<unsigned> beyond;
  /// Where it first returns what is below each.
  std::map<unsigned, clang::SourceLocation> lentAt;
  /// The parameters of which it keeps what they own in a WEAVEC_BORROWED member
  /// of what another, the second, points to, and where it does first.
  std::map<std::pair<unsigned, unsigned>, clang::SourceLocation> fills;
  /// The parameter that what it returns, other than null, is what that points
  /// to or a block that this leads to through owners, on every path;
  /// `astray`, on some path it is not known to be (RFC 0043 amendment 102).
  std::optional<unsigned> within;
  bool astray = false;
  /// Amendment 281: the parameters that are owners, with a parameter that
  /// their block is only kept below by a link that owns nothing:
  /// `u->up->left = v;`.
  std::set<std::pair<unsigned, unsigned>> keptAcross;
  /// And those that it stores, while it moves nothing else: what their blocks
  /// own is there still.
  std::set<unsigned> keptWhole;
  [[nodiscard]] std::optional<unsigned> inside() const {
    return settled && !astray ? within : std::nullopt;
  }
  [[nodiscard]] const std::set<unsigned> &lent() const {
    static const std::set<unsigned> None;
    return settled && !unlent ? lends : None;
  }
  /// Amendment 221: whether the result is what the struct that parameter
  /// `index` points to refers to, by a WEAVEC_BORROWED member, or is below
  /// that.
  [[nodiscard]] bool givesBeyond(unsigned index) const {
    return settled && !elsewhere && beyond.contains(index);
  }
  bool operator==(const OwnerSummary &) const = default;
};
/// RFC 0043 amendment 91: members of what a parameter points to: null,
/// anything below it.
using OwnerMembers = DeclSet<const clang::FieldDecl *>;
/// A parameter that leads somewhere, and the member of what it points to that
/// the way goes through first; `exact`, the way ends at the parameter's value.
struct OwnerRoot {
  unsigned parameter = 0;
  const clang::FieldDecl *member = nullptr;
  bool exact = true;
  auto operator<=>(const OwnerRoot &) const = default;
};
/// RFC 0043 amendment 178: the parameters of a function (by their bits, of the
/// first 32) that a call gives the constant 0 or null (SafeZeros.cpp). `given`:
/// those of `caller`, which makes the call.
using ZeroArguments = std::uint32_t;
ZeroArguments zeroArguments(const clang::CallExpr &call,
                            const clang::FunctionDecl &callee,
                            const clang::ASTContext &ast,
                            const clang::FunctionDecl *caller = nullptr,
                            ZeroArguments given = 0);

/// Whether an object of `type` has an owner in its bytes, or its members are
/// not known: a borrow of what an owner owns ends with the object.
[[nodiscard]] bool holdsOwner(clang::QualType type,
                              const clang::ASTContext &ast);

/// RFC 0069 amendment 6: the parameters of the functions that the file defines
/// which are used only to read and to write what they point to: no pointer to a
/// part of it is in what the function returns or keeps (`SafeUnit::onlyHeld`,
/// and `seenAsBytes`).
void findOnlyHeld(clang::ASTContext &ast, SafeUnit &unit);

/// RFC 0061 amendment 55: whether `assign`, in `function`, stores a pointer in
/// an object that is below what it points to: `left->parent = e;` after `e =
/// binary(op, left, right);`, or `e->left = left;`, where that takes `left`; or
/// in a member that `sparedLinks` names. Such a place refers, and does not own.
[[nodiscard]] bool storesReference(const clang::BinaryOperator &assign,
                                   const clang::FunctionDecl &function);
/// And the members of the struct whose blocks `function` releases, calling
/// itself for what the others point to (`tree_free(t->left);
/// tree_free(t->right); free(t);`), that are pointers of the same type and that
/// it does not mention: `t->parent`.
[[nodiscard]] llvm::SmallVector<const clang::FieldDecl *, 2>
sparedLinks(const clang::FunctionDecl &function);

/// RFC 0068 amendment 10: finds the structs of C whose objects a collector
/// marks (in `marks`) and sweeps (in `sweeps`).
void findCollected(const clang::ASTContext &ast,
                   llvm::function_ref<void(const clang::RecordDecl &,
                                           const clang::FunctionDecl &marks,
                                           const clang::FunctionDecl &sweeps)>
                       found);

/// Amendment 212: whether the function of the file that `call` calls does
/// nothing but copy what its parameters `one` and `other` point to between
/// them, each part to the same part: a swap.
[[nodiscard]] bool exchanges(const clang::CallExpr &call, unsigned one,
                             unsigned other, const clang::ASTContext &ast);
/// Amendment 294: whether the pointers `one` and `other`, which `at` is given
/// in `function`, are two, by what is tested on the way there. `leaves`:
/// whether nothing after a statement in its block runs once it ran.
[[nodiscard]] bool
toldApart(const clang::Expr &one, const clang::Expr &other,
          const clang::Stmt &at, const clang::FunctionDecl &function,
          const clang::ParentMap &parents, const clang::ASTContext &ast,
          llvm::function_ref<bool(const clang::Stmt *)> leaves);
/// RFC 0053, amendment 263: whether the places `one` and `other`, which a call
/// in `function`, of C++, is given, are two, by how they are written and by
/// what is tested on the way there. `Elements`: of one container, so that
/// neither is in the other. `position`: whether a class is an iterator. Where
/// they may be one, `test` gets the test that would tell: `i != j`.
enum class PlacesApart : std::uint8_t { No, Objects, Elements };
struct PlaceGiven {
  const clang::Expr &expression;
  /// The place is what `expression`, a pointer, points to.
  bool pointed = false;
};
[[nodiscard]] PlacesApart
placesApart(const PlaceGiven &one, const PlaceGiven &other,
            const clang::FunctionDecl &function,
            const clang::ParentMap &parents, const clang::ASTContext &ast,
            llvm::function_ref<bool(clang::QualType)> position,
            std::string *test = nullptr);
/// Those of `zeros` that `function` never changes.
ZeroArguments keptZeros(const clang::FunctionDecl &function,
                        ZeroArguments zeros, const clang::ASTContext &ast);
/// Whether `argument` of `call`, in `function`, is a parameter among `zeros`
/// that the function gives another value only once the call returned: `p =
/// realloc(p, n);`.
bool stillZero(const clang::FunctionDecl &function, ZeroArguments zeros,
               const clang::CallExpr &call, const clang::Expr &argument);
/// The statements of `function` that do not run where `zeros` are 0.
std::set<const clang::Stmt *> notRun(const clang::FunctionDecl &function,
                                     ZeroArguments zeros,
                                     const clang::ASTContext &ast);
/// A function, as the calls that give it those run it.
using RunFunction = std::pair<const clang::FunctionDecl *, ZeroArguments>;

/// RFC 0043 amendment 39: the parameters below which a function of the unit
/// may move, release or replace an owner, itself or through what it calls.
struct OwnerChanges {
  std::map<unsigned, OwnerMembers> parameters;
  /// Amendment 249: those below which it may store an owner, and what is in
  /// the blocks that it may store there, by the types (null: anything).
  std::map<unsigned, OrderedTypes> fills;
  /// Amendment 250: those of them where it does through a local that points to
  /// an owner (`*p = n;`), which may be null before.
  std::set<unsigned> refills;
  /// Below any of them: it changes an owner that is reached some other way.
  bool all = false;
  /// What it gives to other functions of the unit: the parameters that lead
  /// to the argument.
  struct Given {
    RunFunction callee;
    unsigned parameter = 0;
    std::set<OwnerRoot> roots;
    bool all = false;
  };
  std::vector<Given> given;
  std::set<RunFunction> callees;
  /// Amendment 207: of a member that is an array, the parameter that says which
  /// element of it the function changes (`p->field[i]`), if that is all it
  /// does to it; none where it does more.
  std::map<OwnerRoot, std::optional<unsigned>> elements;
  /// Amendment 111: it calls what the unit does not define and the library
  /// table does not have, or may give a pointer variable of the program
  /// another value.
  bool leaves = false;
  /// Amendment 196: it does the second.
  bool assigns = false;
};
/// The blocks that a function may release, but those that it made itself.
struct Releases {
  /// Not known.
  bool any = false;
  /// What the pointers it releases point to; those that it reached from a
  /// parameter, or that are one, by the parameter.
  OrderedTypes types;
  std::map<unsigned, OrderedTypes> from;
  /// The parameters from which some of those were reached: of any other, only
  /// the block it points to (amendment 141).
  std::set<unsigned> inside;
  /// Amendment 243: what those pointers point to.
  std::map<unsigned, OrderedTypes> below;
  /// RFC 0066: it may release a table of pointers of what an argument owns, in
  /// a function that says it preserves the rest.
  bool tables = false;
  /// Some of `types` are what a function that the unit does not have may
  /// release, by the types of its arguments (amendment 194).
  bool unseen = false;
  /// RFC 0066 amendment 7: what those functions may release by the references
  /// in what they are given.
  OrderedTypes referred;
  /// Amendment 217: what `types` and `from` say, by the parameter that each was
  /// reached through, whatever the function stored below it; and the others.
  std::map<unsigned, OrderedTypes> passed;
  OrderedTypes elsewhere;
  /// What makes `any` or `unseen` so, and, for each type, one that releases it.
  const clang::Stmt *why = nullptr;
  TypeMap<const clang::Stmt *> where;
  /// The call that `why` stands for, in a function that it runs.
  const clang::CallExpr *inner = nullptr;
};

class WholeObjects;

struct OwnerSummaries {
  /// RFC 0043 amendment 253: whether what a function returns is a number that
  /// it computes from the numbers it is given, and from nothing else.
  DeclMap<const clang::FunctionDecl *, bool> computes;
  /// Amendment 287: whether what a function does reads a global that leads
  /// anywhere.
  DeclMap<const clang::FunctionDecl *, bool> unaware;
  /// The results of the function that is checked that the rules of `escape`
  /// found to point into its own storage, by their places.
  std::set<clang::SourceLocation> gone;
  /// Whether they reported anything of it.
  bool escapes = false;
  /// The conditions as the rules read them, for the names of locals that are
  /// tested right after they were made.
  const BranchHints *hints = nullptr;
  /// How deep one function's summary asks for another's.
  static constexpr unsigned MaxDepth = 8;
  DeclMap<const clang::FunctionDecl *, OwnerSummary> of;
  /// How often what a function says of itself was asked again, in the file: no
  /// more than so many times.
  unsigned rounds = 0;
  static constexpr unsigned MaxRounds = 512;
  /// Those that are being made, and those that were, in that order.
  DeclSet<const clang::FunctionDecl *> making;
  std::vector<const clang::FunctionDecl *> made;
  /// RFC 0067: the calls that join a thread and get the block that it returns.
  llvm::DenseSet<const clang::CallExpr *> joins;
  /// The functions that give back a lock their caller holds.
  DeclSet<const clang::FunctionDecl *> givesUp;
  std::map<RunFunction, OwnerChanges> changes;
  /// What each may release (amendments 135 and 139).
  std::map<RunFunction, Releases> releases;
  /// Whether a function puts what a link of its parameter has into another
  /// place (amendment 244).
  std::map<std::tuple<const clang::FunctionDecl *, unsigned,
                      const clang::FieldDecl *>,
           bool>
      passesLink;
  /// The members whose blocks go back to a function of the library other than
  /// `free`, by what the unit stores in them and how it releases that.
  std::optional<DeclMap<const clang::FieldDecl *, llvm::StringRef>> families;
  /// RFC 0061 amendment 52: and the function of the program that does, with the
  /// first such call; null for one that takes more than the block, or that a
  /// pointer names.
  struct Releaser {
    const clang::FunctionDecl *function = nullptr;
    const clang::CallExpr *call = nullptr;
  };
  DeclMap<const clang::FieldDecl *, Releaser> releasers;
  /// The calls in a function's body that return a `void *`, and what each is
  /// converted to there (amendment 196).
  DeclMap<const clang::FunctionDecl *,
          llvm::DenseMap<const clang::CallExpr *, clang::QualType>>
      converted;
  /// Those that return only blocks that they made.
  DeclMap<const clang::FunctionDecl *, bool> makes;
  /// And those that return new blocks, which may own shares of others (RFC
  /// 0066, amendment 11).
  DeclMap<const clang::FunctionDecl *, bool> news;
  /// The WEAVEC_BORROWED members that each, or what it calls, may store a
  /// pointer in that another member held (RFC 0041 amendment 37).
  DeclMap<const clang::FunctionDecl *, DeclSet<const clang::FieldDecl *>> mixes;
  /// Whether each stores owners that it did not make below a parameter.
  DeclMap<std::pair<const clang::FunctionDecl *, unsigned>, bool> gives;
  /// What each returns, by the parameters it is below (amendment 91).
  DeclMap<const clang::FunctionDecl *,
          std::optional<std::map<unsigned, OwnerMembers>>>
      returned;
  /// The members by which a function of the file finds the place of a node,
  /// found when first asked for (amendment 281).
  std::optional<DeclSet<const clang::ValueDecl *>> backs;
  /// The members of what a parameter points to that the function names, and
  /// those that it gives it to do; null, it does more with it (amendment
  /// 103).
  DeclMap<std::pair<const clang::FunctionDecl *, unsigned>,
          std::optional<OwnerMembers>>
      touched;
  /// The same members, or, of a struct within, the member of that which it
  /// names (`n->link.previous`).
  DeclMap<std::pair<const clang::FunctionDecl *, unsigned>, OwnerMembers>
      touchedWithin;
  /// What the functions that a function of the file runs write: members by
  /// their names, and whole structs (amendment 263).
  struct Writes {
    llvm::SmallPtrSet<const clang::FieldDecl *, 8> members;
    llvm::SmallPtrSet<const clang::RecordDecl *, 4> records;
    /// Amendment 291: the arrays of which they write an element, and the types
    /// of what they write through any other pointer.
    llvm::SmallPtrSet<const clang::FieldDecl *, 4> arrays;
    llvm::SmallPtrSet<const clang::Type *, 4> pointees;
    /// One runs what is not seen here.
    bool unseen = false;
  };
  DeclMap<const clang::FunctionDecl *, Writes> writes;
  /// The members that a function of the file indexes, found when first asked
  /// for (amendment 104).
  std::optional<DeclSet<const clang::ValueDecl *>> indexed;
  unsigned depth = 0;
  /// How the functions of the file are used, found when first asked for.
  struct Uses {
    /// Those that something else than a call names (amendment 72).
    DeclSet<const clang::FunctionDecl *> addressTaken;
    /// Those of which a caller goes on to give up the variable it gave as
    /// argument `i` (amendment 75): `if (add(l, n) != 0) free(n);`.
    DeclSet<std::pair<const clang::FunctionDecl *, unsigned>> givenUpAfter;
    /// RFC 0061 amendment 78: for the parameters of `static` functions, those
    /// of functions that other files see, whose argument they are given.
    DeclMap<std::pair<const clang::FunctionDecl *, unsigned>,
            DeclSet<std::pair<const clang::FunctionDecl *, unsigned>>>
        handedFrom;
    /// The functions that call each.
    DeclMap<const clang::FunctionDecl *,
            llvm::SmallSetVector<const clang::FunctionDecl *, 4>>
        callers;
    /// The functions of a `void *` alone, `free` too, that are given a pointer
    /// to each type (RFC 0061 amendment 77).
    TypeMap<llvm::SmallSetVector<const clang::FunctionDecl *, 4>> erased;
  };
  std::optional<Uses> uses;
  /// RFC 0062 amendment 5.
  std::shared_ptr<const WholeObjects> wholes;
  /// Amendment 112: an owner in the block that a function takes as a
  /// parameter, by the members that lead to it.
  struct Taken {
    const clang::FunctionDecl *callee = nullptr;
    unsigned parameter = 0;
    std::vector<std::uintptr_t> path;
    /// It released what the node's other links own (amendment 257).
    bool among = false;
    auto operator<=>(const Taken &) const = default;
  };
  /// The call that gives a function a block in which that owner may hold one;
  /// null: none does.
  std::map<Taken, const clang::CallExpr *> holding;
  /// Those whose answer is being looked for (amendment 172).
  std::set<Taken> asking;
  /// Amendment 297: those of them that an answer to another was built on: that
  /// is one only once they are.
  std::set<Taken> relied;
  /// Amendment 113: whether the annotated locals of a function borrow until
  /// the place they were read from is assigned.
  /// Amendment 275: or any local, until it is given up.
  enum class Taking : std::uint8_t { AtOnce, Unannotated, Late };
  DeclMap<const clang::FunctionDecl *, Taking> borrowing;
  /// Amendment 233: what the rules say of a function that is given one object
  /// for both of two parameters: nothing, or its first error.
  struct Alike {
    bool fine = false;
    clang::SourceLocation at;
    std::string message;
  };
  std::map<std::tuple<const clang::FunctionDecl *, unsigned, unsigned>, Alike>
      alike;
  /// Amendment 261: whether the rules say nothing of a function whose second
  /// parameter of the two is given a pointer into what the first leads to.
  /// The third part of the question is where: the path from there to each
  /// place that it may point to, or below (the last step's bits: 1, below; 2,
  /// within), or none, for anywhere.
  /// `open`: it is being asked, as the question of that depth.
  struct Beneath {
    bool fine = false;
    unsigned open = 0;
    /// What the rules say of its body then.
    clang::SourceLocation at;
    std::string message;
  };
  using Paths = std::vector<std::vector<std::uintptr_t>>;
  std::map<std::tuple<const clang::FunctionDecl *, unsigned, unsigned, Paths>,
           Beneath>
      beneath;
  unsigned asked = 0;
  /// The first open question that an answer since then took to be a yes.
  unsigned assumed = ~0U;
};

/// RFC 0043 amendment 23: the functions a global's initializer gives to
/// function pointers take and return owners as the pointers' types say.
void checkGlobalOwners(clang::ASTContext &ast, const clang::VarDecl &global,
                       const RuleReport &report, FixPlanner *fixes);

/// RFC 0043 amendment 97 (SafeElements.cpp): the local arrays whose elements
/// `function` releases are arrays of owners; their types say so from here on
/// (a second call finds nothing new).
void findElementOwners(const clang::FunctionDecl &function);

/// RFC 0043: ownership's rules (§3) for one safe function's body.
void checkOwnership(clang::ASTContext &ast, const clang::FunctionDecl &function,
                    SafeUnit &unit, const RuleReport &report,
                    OwnerSummaries &summaries, FixPlanner *fixes);

/// RFC 0043 amendment 369 (SafeInlined.cpp): the calls in a C function of one
/// that only stores an element, `put(q, i, j);`, which ownership's rules may
/// read as what its body does.
class InlinedStores {
public:
  InlinedStores(clang::ASTContext &ast, const clang::FunctionDecl &function);
  ~InlinedStores();
  InlinedStores(const InlinedStores &) = delete;
  InlinedStores &operator=(const InlinedStores &) = delete;
  InlinedStores(InlinedStores &&) = delete;
  InlinedStores &operator=(InlinedStores &&) = delete;

  [[nodiscard]] bool empty() const { return calls.empty(); }
  /// Puts the stores in the place of the calls, and the calls back.
  void apply();
  void undo();
  /// Where the calls stand: the rules read something else there.
  [[nodiscard]] std::vector<std::pair<clang::SourceRange, clang::SourceRange>>
  ranges() const;
  /// Whether `statement` stands for a call.
  [[nodiscard]] bool made(const clang::Stmt *statement) const;

private:
  clang::ASTContext &ast;
  clang::FunctionDecl &function;
  /// In the order of the source.
  llvm::MapVector<const clang::CallExpr *, llvm::SmallVector<clang::Stmt *, 3>>
      calls;
  std::vector<std::pair<clang::Stmt **, clang::Stmt *>> changed;
  clang::Stmt *whole = nullptr;
  bool applied = false;

  void walk(clang::Stmt *&slot);
};

/// RFC 0061 amendment 27: for the fixes of every file, the structs of which
/// this one makes objects whose bytes are zero or given (`zeroed`), and those
/// of which it makes others (`raw`).
void reportObjects(clang::ASTContext &ast, FixPlanner &fixes);

/// RFC 0061 amendment 86: the functions of other files whose result a function
/// of `definitions` reads and keeps nowhere: it owns no block there.
[[nodiscard]] DeclSet<const clang::FunctionDecl *>
lookedAt(llvm::ArrayRef<const clang::FunctionDecl *> definitions);

/// RFC 0047 §1: what Safe C's bounds give Safe C++ (SafeCheck.cpp).
struct BoundsRules {
  /// The bounds a function's declarations give its parameters (without
  /// `this`) and its result.
  std::function<FunctionBounds(const clang::FunctionDecl &)> tableOf;
  /// §1.2: the rules of bounds over one safe C++ function; whether it uses
  /// bounds (indexes or steps a pointer, passes an array as one, names a
  /// member with a bound).
  std::function<bool(const clang::FunctionDecl &)> check;
  /// The bounds of a class's members name what they should.
  std::function<void(const clang::RecordDecl &)> checkRecord;
  /// RFC 0049 §1 (RFC 0047 §7): whose code the errors reported until the
  /// next call are in; null ends that.
  std::function<void(const ErrorOwner *)> owner;
  /// RFC 0049 §3: the unit's fix planner.
  FixPlanner *fixes = nullptr;
};

/// RFC 0057 (SafeForeign.cpp): what the unit's checker gives the rules of
/// foreign code.
struct ForeignRules {
  /// The bounds a declaration's annotations give (a contract's `*p` counts
  /// with them).
  std::function<FunctionBounds(const clang::FunctionDecl &)> tableOf;
  std::function<void(clang::SourceLocation, llvm::StringRef, llvm::StringRef,
                     llvm::StringRef)>
      report;
  /// Whose code the errors reported until the next call are in; null ends
  /// that.
  std::function<void(const clang::FunctionDecl *, bool surveyed)> owner;
  FixPlanner *fixes = nullptr;
};
/// RFC 0057 §3, §4.1, §7.1, §9: reads the unit's contracts (the
/// declarations marked `WEAVEC_FOREIGN`), lowers each function's to a row
/// (`SafeUnit::contractRows`), and lists what the unit's functions call,
/// take the address of or name that the unit does not define: with a row or
/// a contract (`foreign`), with neither where a pointer crosses (`expects`
/// from safe code, `unchecked` from other code) and where nothing crosses
/// (`uncrossed`). Reports `bad-annotation` for a contract that says what it
/// cannot, `foreign-call` for a pointer passed through `...` (§3.6), and
/// `call-args` for a callback that does not declare the bound its
/// contract's function-pointer type declares (§3.5).
void checkForeign(clang::ASTContext &ast, SafeUnit &unit,
                  const ForeignRules &rules);
/// RFC 0057 §3.1: the declaration that is `function`'s contract (the first
/// that wrote WEAVEC_FOREIGN and has no body), or null when it has none or
/// the unit defines it.
[[nodiscard]] const clang::FunctionDecl *
contractDeclaration(const clang::FunctionDecl &function);
/// RFC 0057 §3.1: makes every declaration of a function with a contract say
/// what the contract says, whichever came first and whichever a call names:
/// the library's own prototype then has the contract's types (in C a later
/// declaration takes the type of the earlier one, which would drop what a
/// contract says of the result) and its `lifetimebound` parameters.
void adoptContract(const clang::FunctionDecl &function);
/// RFC 0057 §10 (E10): the contract the planner proposes for `function`,
/// from its prototype: the declaration's text.
[[nodiscard]] std::string proposeContract(const clang::FunctionDecl &function);
/// RFC 0057 §2: whether a pointer crosses a value of `type` (it is, or
/// holds, a pointer; in C++ a reference to a complete object type and a
/// class that is no C struct do not need a contract).
[[nodiscard]] bool pointerCrosses(clang::QualType type,
                                  const clang::ASTContext &ast);

/// RFC 0048 §2.2, §4: the local pointer an expression names; the values
/// each local pointer of a statement is given, and those stepped in place.
using LocalValues =
    llvm::DenseMap<const clang::VarDecl *, std::vector<const clang::Expr *>>;
const clang::VarDecl *localPointer(const clang::Expr *expression);
void localValues(const clang::Stmt *statement, LocalValues &values,
                 llvm::DenseSet<const clang::VarDecl *> *stepped = nullptr);

/// RFC 0048 §4, §5.1: marks a C++ function's kept locals with the implicit
/// `annotate("weavec.placed <type>")` the passes place them by and, in a
/// safe function, reports `escape` for any other kept address (`report`
/// null: marks only).
void keptAddresses(clang::ASTContext &ast, const clang::FunctionDecl &function,
                   bool safe, const RuleReport *report,
                   FixPlanner *fixes = nullptr);

/// Whether `function` is declared never to return.
[[nodiscard]] bool saysNoReturn(const clang::FunctionDecl &function);
/// RFC 0043, amendment 184: whether it is, or was found never to.
[[nodiscard]] bool neverReturns(const clang::FunctionDecl &function);
/// Finds whether the body of `function` never reaches its end; true if that is
/// new.
bool inferNoReturn(clang::FunctionDecl &function);
/// RFC 0043, amendment 311: ends, in `graph`, which was built of `body` with
/// the ends of its locals, those that `goto *target;` leaves.
void endAtJumps(clang::CFG &graph, const clang::Stmt &body,
                const clang::ParentMap &parents);

/// RFC 0053, amendment 113: makes the classes, from templates, that the
/// program's declarations name and nothing used yet.
void completeTypes(clang::ASTContext &ast, clang::Sema &sema);

/// RFC 0056 amendment 75: fills `SafeUnit::steppedMembers`.
void findSteppedMembers(const clang::ASTContext &ast, SafeUnit &unit);
/// `field`, in the template that its class is made from, if it is.
[[nodiscard]] const clang::FieldDecl *
writtenField(const clang::FieldDecl *field);
/// Whether the pointer member `field` may be where an array ends: its
/// declaration says so, or the code beside its struct does.
[[nodiscard]] bool isPositionMember(const clang::FieldDecl &field,
                                    const SafeUnit &unit,
                                    const clang::ASTContext &ast);

/// RFC 0053, amendment 181: the parameters of the constructors of the program's
/// iterators and other classes that give access, whose objects borrow from what
/// they name, are `lifetimebound` as if they said so.
void findCursors(clang::ASTContext &ast);

/// Gives each lambda that `declaration` writes and Clang left without a number
/// the next one, so that its symbol does not depend on who asks for it.
void numberLambdas(clang::Decl &declaration, unsigned &next);

/// RFC 0045 §4: the symbols of `function` as the IR names them: the
/// mangled names without the target's label prefix (Darwin's `_`), each
/// between `before` and `after`.
void symbolsOf(const clang::FunctionDecl &function,
               clang::ASTNameGenerator &names, llvm::StringSet<> &into,
               const llvm::Twine &before = "", const llvm::Twine &after = "");

/// Fills `cxxInternal` with the symbols of `instances`, the library's functions
/// that only this unit has.
void nameInternalLibrary(clang::ASTContext &ast,
                         llvm::ArrayRef<const clang::FunctionDecl *> instances,
                         SafeUnit &unit);

/// RFC 0044: Safe C++'s rules for a C++ unit, and its functions and
/// classes' members for the ledger.
void checkCxx(clang::ASTContext &ast, bool unitSafe, SafeUnit &unit,
              const RuleReport &report, const BoundsRules &bounds);

/// RFC 0056 §8: where a declaration is, as the list of found bounds and an
/// arrival name it: its file's absolute path, its line and its column.
struct DeclarationPlace {
  std::string file;
  unsigned line = 0;
  unsigned column = 0;
  [[nodiscard]] std::string text() const {
    return file + ":" + std::to_string(line) + ":" + std::to_string(column);
  }
};

/// RFC 0049: the fixes of a unit's errors. A rule says what it wants just
/// before it reports; the report takes the want, and the planner turns it
/// into fixes, from what the declarations and the functions that use them
/// show (§3), and into the note's text and its fix-its (§2).
class FixPlanner {
public:
  FixPlanner(clang::ASTContext &ast, const clang::Preprocessor *preprocessor);
  ~FixPlanner();
  FixPlanner(const FixPlanner &) = delete;
  FixPlanner &operator=(const FixPlanner &) = delete;

  /// What the error reported next at `at` wants.
  void want(clang::SourceLocation at, Want wanted);
  /// No fix is written into one of `ranges`, or between the two of a pair.
  void
  leave(std::vector<std::pair<clang::SourceRange, clang::SourceRange>> ranges);
  /// The same of these too.
  void leaveAlso(
      llvm::ArrayRef<std::pair<clang::SourceRange, clang::SourceRange>> ranges);
  /// A note with its fix-its: where, the text, and the insertions.
  struct Note {
    clang::SourceLocation at;
    std::string text;
    std::vector<std::pair<clang::SourceLocation, std::string>> insertions;
    /// RFC 0051 §4.1: the characters a removal takes out.
    // A designated initializer may leave it out.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::vector<clang::CharSourceRange> removals = {};
  };
  /// Fills the fixes and subjects of the error reported at `at` from the
  /// want said for it (else, in `function`, from the error's message); the
  /// note to print with it, if any fix was found.
  std::optional<Note> attach(clang::SourceLocation at, RuleError &error,
                             const clang::FunctionDecl *function);
  /// RFC 0056 §8: the declaration whose bound the error `attach` filled
  /// last wanted (its key, name, kind and place), if it wanted one of a
  /// declaration of the program.
  struct Target {
    std::string declaration;
    std::string name;
    std::string of;
    std::string kind;
    std::string file;
    unsigned line = 0;
    unsigned column = 0;
  };
  [[nodiscard]] std::optional<Target> boundTarget() const;
  /// Where the declaration a fix of `declaration` is written on is (a
  /// template's for an instantiation's, the first of a function's).
  [[nodiscard]] static DeclarationPlace
  placeOf(const clang::Decl &declaration, const clang::SourceManager &sources);
  /// C2: the bounds `other` gives that `first` (an earlier declaration of
  /// the same function) does not, written on `other`, and back.
  std::optional<Note> agree(const clang::FunctionDecl &first,
                            const clang::FunctionDecl &other, RuleError &error);
  /// RFC 0061 amendment 20: `kind` is so of `declaration`, as a fix that
  /// rests on it and the unit that reports it (`report`) both spell it.
  [[nodiscard]] std::string factOf(llvm::StringRef kind,
                                   const clang::Decl &declaration) const;
  void report(std::string fact);
  /// Amendment 90: what rests on each function that is given to `pointer`, or
  /// to another one whose type is written in the same place, preserving what
  /// it is given as `parameter`. A unit reports this text with, after a space,
  /// the fact that says so of a function which it gives to one.
  [[nodiscard]] std::string givenFact(const clang::Decl &pointer,
                                      unsigned parameter) const;
  /// Amendment 86: the functions whose results this unit only looks at
  /// somewhere, as facts.
  void looked(std::vector<RuleFix> &out);
  /// RFC 0043, amendment 184: `function`, which other files may call, never
  /// returns and does not say so.
  void neverReturns(const clang::FunctionDecl &function);
  /// RFC 0068 amendment 10: the objects of `record` are a collected heap's,
  /// which its functions `marks` and `sweeps` show.
  void collected(const clang::RecordDecl &record,
                 const clang::FunctionDecl &marks,
                 const clang::FunctionDecl &sweeps);
  /// §5: what this unit's evidence says of the wanted declarations.
  void evidence(const std::vector<std::string> &wants,
                std::vector<RuleFix> &out);
  /// RFC 0061 §2: where an annotation goes in the unit's declarations of what
  /// other units may declare too.
  void places(std::vector<RuleFix> &out);
  /// §6: the project's files the unit read.
  void files(std::vector<ReadFile> &out) const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};

} // namespace weavec::frontend

#endif // WEAVEC_LIB_FRONTEND_SAFECHECKIMPL_H
