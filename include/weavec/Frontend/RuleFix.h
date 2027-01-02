//===- RuleFix.h - Rule errors as data, and their fixes ---------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0049 §1. Every error of Safe C's and Safe C++'s rules is recorded as
// data: where it is, what it says, the declarations whose stated facts the
// rule read (its subjects), and the fixes the compiler can write. The
// checker fills them, the enforcement ledger carries them, and
// `weavec check`, `weavec fix` and `weavec audit` read them.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_FRONTEND_RULEFIX_H
#define WEAVEC_FRONTEND_RULEFIX_H

#include <cstdint>
#include <string>
#include <vector>

namespace weavec::frontend {

/// An edit of a source file: `text` inserted at `offset`; RFC 0051 §4.1:
/// after `removed`, the text there, is taken out (a certain fix that
/// deletes what only asserts).
struct FixEdit {
  /// An absolute path.
  std::string file;
  unsigned offset = 0;
  std::string text;
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::string removed = {};
  /// The file does not define WeaveC's macros where the edit is (no
  /// `weavec.h` before it): the fixer adds the include with it.
  bool needsInclude = false;
  /// Another header the text needs (`weavec/cell.h`), or none.
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::string header = {};
};

/// A fix of an error, or (§5) what a unit's evidence says about a
/// declaration other units want.
struct RuleFix {
  /// `certain`, `likely` or `choice` (§1).
  std::string level;
  /// The declaration, by `<file>:<line>:<column>` of its first
  /// declaration's name (a template's, for an instantiation's).
  std::string declaration;
  /// Its name (`Class::member` for a member), which an error's message may
  /// quote.
  std::string name;
  /// What the fix states of the declaration, for merging: `bound`,
  /// `escapes`, `borrowed`, `const`, `lifetimebound`, `aliased`, `copy`;
  /// and the fact itself (`counted_by(size_)`, `escapes`). `place`: no fix,
  /// but where one goes in a unit's own declaration (RFC 0061 §2).
  std::string aspect;
  std::string fact;
  /// What to write, for the note.
  std::string text;
  /// A likely fix's evidence (§3.2): its kind and where.
  std::string evidence;
  /// Applied together, or not at all; empty for a choice.
  std::vector<FixEdit> edits;
  /// The declarations whose owners it was written for, as `declaration` says
  /// them: `weavec fix` takes it out with any of theirs.
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::vector<std::string> because = {};
  /// RFC 0061 amendment 20: of a choice, what would make it a likely fix that
  /// this unit cannot see: facts that other units may report. With all of
  /// them, `weavec fix` writes it.
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::vector<std::string> rests = {};
};

/// RFC 0059 §4: a note under an error or a warning, where it points.
struct RuleNote {
  std::string file;
  unsigned line = 0;
  unsigned column = 0;
  std::string message;
};

/// RFC 0059 §4: an error or a warning of the compile that is not a rule's.
struct CompileDiagnostic {
  /// `error` or `warning`.
  std::string level;
  /// The warning group (`unused-variable`), of a warning and of an error
  /// that is a promoted one; else empty.
  std::string option;
  std::string file;
  unsigned line = 0;
  unsigned column = 0;
  std::string message;
  std::vector<RuleNote> notes;
  /// What Clang proposes to write.
  std::vector<FixEdit> edits;
};

/// One rule error.
struct RuleError {
  std::string rule;
  std::string file;
  unsigned line = 0;
  unsigned column = 0;
  std::string message;
  /// The function (or, `global`, the global) whose code has the error.
  std::string owner;
  std::string ownerFile;
  unsigned ownerLine = 0;
  bool global = false;
  /// Under -fweavec-safe-survey: of code that is not safe yet, not printed.
  bool surveyed = false;
  /// The declarations whose stated facts the rule read.
  std::vector<std::string> subjects;
  std::vector<RuleFix> fixes;
  /// RFC 0059 §4, under `weavec check`: the notes printed below it.
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::vector<RuleNote> notes = {};
};

/// RFC 0056 §8: a declaration with no bound whose bound safe functions
/// need, so that it is found when they run: what
/// `-fweavec-safe-bounds=declared` asks to be declared.
struct FoundBound {
  /// The declaration's key (a fix's `declaration`); empty for a local
  /// whose value comes from no one declaration of the program (a library
  /// function's result, several places).
  std::string declaration;
  /// A parameter's or a local's name, `Class::member`, a function (its
  /// result), a global; and the function a parameter or a local is of.
  std::string name;
  std::string of;
  /// `parameter`, `member`, `result`, `global` or `local`.
  std::string kind;
  /// Where it is declared (a local: where its bound is first needed).
  std::string file;
  unsigned line = 0;
  unsigned column = 0;
  /// The safe functions that need the bound, and in how many places.
  std::vector<std::string> functions;
  unsigned places = 0;
  /// The rules `declared` reports at those places (`index-single`,
  /// `call-args`).
  std::vector<std::string> rules;
  /// What RFC 0049's evidence proposes to declare, with its level.
  std::vector<RuleFix> fixes;
};

/// RFC 0057 §9: a function with a contract (a row of the library table,
/// or a declaration marked `WEAVEC_FOREIGN`) that a unit calls.
struct ForeignFunction {
  std::string function;
  /// `table` or `declared`.
  std::string contract;
  /// A declared contract: where it is written. A table row: the header
  /// that declares the function.
  std::string file;
  unsigned line = 0;
  unsigned column = 0;
  /// The row (a declared contract's as it was lowered: §4.1).
  std::string row;
  /// The calls from safe and from guarded functions.
  unsigned safeCalls = 0;
  unsigned guardedCalls = 0;
  /// A global's contract (§3.4).
  bool global = false;
};

/// RFC 0057 §7.1, §9: a function or a global with no body, no row and no
/// contract in the unit. `expects`: safe code calls it, takes its address
/// or names it, and a pointer crosses (the link must find it in code
/// WeaveC compiled). `uncrossed`: safe code uses it and nothing crosses.
/// `unchecked`: code that is not safe calls it and a pointer crosses.
struct ForeignUse {
  /// The source's name and the linker's symbol (without Mach-O's `_`).
  std::string function;
  std::string symbol;
  /// `call`, `address` or `global`.
  std::string use;
  /// The first place, its function, and how many places there are.
  std::string file;
  unsigned line = 0;
  unsigned column = 0;
  std::string caller;
  unsigned places = 0;
  /// The contract the planner proposes (§10); empty where nothing crosses.
  std::string proposal;
  /// Under the survey: of code that is not safe yet.
  bool surveyed = false;
};

/// A file of the project a unit read (§6): to refuse to edit one that
/// changed since.
struct ReadFile {
  std::string path;
  std::uint64_t size = 0;
  std::string hash;
};

/// RFC 0059 §5: a file of the system's a unit read, by its size and its time
/// of change (nanoseconds).
struct SystemFile {
  std::string path;
  std::uint64_t size = 0;
  std::int64_t changed = 0;
};

} // namespace weavec::frontend

#endif // WEAVEC_FRONTEND_RULEFIX_H
