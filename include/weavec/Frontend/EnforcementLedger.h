//===- EnforcementLedger.h - What the guard pass decided --------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0035 §9. The guard pass records each access it collected, before it
// removes any guard: where it is, what it does, and whether it is guarded,
// proven (its guard removed by a rule of §6) or unguarded. `weavec-cc`
// writes the rows of a unit as JSON (`weavec-ledger` version 8: RFC 0039
// §8 adds each row's `display`, RFC 0042 §10 the functions' tiers, RFC 0043
// §11 the pointer fields' kinds, RFC 0045 §10 the safe mode and what a fast
// unit trusts of the standard library and could not type) under
// `-fweavec-ledger` and prints the summary line under `-fweavec-summary`.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_FRONTEND_ENFORCEMENTLEDGER_H
#define WEAVEC_FRONTEND_ENFORCEMENTLEDGER_H

#include "weavec/Frontend/RuleFix.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/JSON.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace weavec::frontend {

/// The version of the `weavec-ledger` JSON this writes.
inline constexpr unsigned EnforcementLedgerVersion = 19;

/// What the pass decided for one access.
struct LedgerRow {
  enum class Outcome : std::uint8_t { Guarded, Proven, Unguarded };
  /// The function's symbol (a C++ function's mangled name).
  std::string function;
  std::string file;
  unsigned line = 0;
  unsigned column = 0;
  /// `load`, `store`, `rmw`, `copy`, `set`, `lane`, `call:<name>`.
  std::string operation;
  /// The bytes it accesses; 0 when they are computed at run time.
  std::uint64_t bytes = 0;
  Outcome outcome = Outcome::Guarded;
  /// `access`, `range`, `string`, `checked-call`, `loop-range`,
  /// `typed-unbounded`, `reference`; `in-bounds`, `dominated`, `merged`,
  /// `typed`, `believed`, `trusted` (RFC 0045 §4, §5); `unsafe`.
  std::string reason;
};

/// RFC 0042 §10: a function the unit defines, and its tier: `safe`,
/// `guarded` or `unsafe` (RFC 0043 §1); whether a parameter or its result
/// is `WEAVEC_OWNED`.
struct LedgerFunction {
  std::string function;
  std::string tier;
  std::string file;
  unsigned line = 0;
  bool owns = false;
  /// RFC 0046 §12: the thread starts the function makes, whether it uses a
  /// lock or a guard object, and whether a parameter is WEAVEC_SENDS.
  unsigned starts = 0;
  bool locks = false;
  bool sends = false;
  /// RFC 0051 §8: the signal handlers it registers.
  unsigned handlers = 0;
  /// RFC 0047 §7: under -fweavec-safe-survey, a function that is not safe
  /// was surveyed (its errors are among the unit's, RFC 0049 §7).
  bool surveyed = false;
  /// RFC 0054 §4: not safe, and only converts and calls.
  bool adapter = false;
};

/// RFC 0043 §11: a pointer field of a struct the unit defines, and its
/// kind: `owner`, `reference` or `borrowed`; or (`kind` `global`) a global
/// owner a safe function reads in place. RFC 0046 §12: the kinds `lock`,
/// `locked` and `thread`; `class`, a class the unit defines (no field),
/// with whether it is sendable and shareable; `thread-global`, a global
/// that code which is not safe defines and a safe function names. RFC 0047
/// §8: `counted`, a pointer member with a bound (a reference, tested where
/// safe code loads it); `aliased`, a WEAVEC_ALIASED class (no field).
struct LedgerField {
  std::string record;
  std::string field;
  std::string kind;
  std::string file;
  unsigned line = 0;
  bool sendable = false;
  bool shareable = false;
};

/// RFC 0045 §10: what a fast unit rests on beyond its own code: a library
/// function it runs without guards (`trusted`), or an allocation it could
/// not type (`untyped`, with the reason).
struct LedgerLibrary {
  std::string kind;
  std::string function;
  std::string file;
  unsigned line = 0;
  std::string reason;
};

/// RFC 0051 §8: whether the unit was compiled with -fweavec-safe, so that
/// its options define arithmetic in the library code it instantiates too,
/// and what GuardDefine placed in its safe functions.
struct LedgerDefined {
  bool unit = false;
  std::uint64_t unreachable = 0;
  std::uint64_t missingReturn = 0;
  std::uint64_t division = 0;
  std::uint64_t shifts = 0;
  std::uint64_t conversions = 0;
  /// Safe functions whose frames are probed page by page.
  std::uint64_t probed = 0;
};

/// The rows of one unit, and their counts by outcome. The pass adds a row
/// for each access when it inserts the access's guard, and later says, for
/// each copy of that guard the optimizer left (inlining and unrolling copy
/// guards; redundancy elimination merges them), whether the copy stays or a
/// rule removed it; `finish` settles each row's outcome: guarded when a copy
/// stays, proven otherwise.
struct EnforcementLedger {
  std::vector<LedgerRow> rows;
  std::vector<LedgerFunction> functions;
  std::vector<LedgerField> fields;
  /// RFC 0049 §7: the rule errors, what the unit's evidence says of the
  /// declarations other units want, and the project's files it read.
  std::vector<RuleError> errors;
  std::vector<RuleFix> evidence;
  std::vector<ReadFile> files;
  /// RFC 0059 §4, §5, §6, under `weavec check`: the compile's errors and
  /// warnings that are not a rule's, the system's files it read, and what
  /// its safe code believes of the names it shares (Definitions.h), which
  /// the ledger writes in base 64.
  std::vector<CompileDiagnostic> diagnostics;
  std::vector<SystemFile> system;
  std::string definitions;
  /// RFC 0059 amendment 11: the source says WEAVEC_SAFE_FILE.
  bool safeFile = false;
  std::vector<LedgerLibrary> library;
  /// RFC 0045: the typed allocation sites of a fast unit; RFC 0055 §7: its
  /// typed releases (`__weavec_rt_give`).
  std::uint64_t typedSites = 0;
  std::uint64_t typedReleases = 0;
  /// RFC 0048 §5.1: the locals placed in typed memory.
  std::uint64_t placedLocals = 0;
  /// RFC 0058 §10: the stores that mark the block of the pointer they
  /// store, and those exempt by each fact of §4 (an owner's link, a move
  /// by the library, the library's own address, a copied reference); the
  /// functions with marks, and how many (by the name the functions list
  /// gives them, a copy's suffix dropped); and the stores that mark through
  /// each reference member, by the member's `file:line`.
  std::uint64_t referenceMarks = 0;
  std::uint64_t linkStores = 0;
  std::uint64_t movedStores = 0;
  std::uint64_t ownStores = 0;
  std::uint64_t copiedStores = 0;
  std::map<std::string, std::uint64_t> functionMarks;
  std::map<std::string, std::uint64_t> memberMarks;
  /// RFC 0056 §8: the declarations whose bound the unit's safe functions
  /// find when they run, and the questions those functions ask.
  std::vector<FoundBound> found;
  std::uint64_t foundBounds = 0;
  /// RFC 0057 §9: the functions with a row or a contract the unit calls;
  /// what safe code uses that the link must find (`expects`); the
  /// functions with no body in the unit that safe code calls and through
  /// which nothing crosses; and the calls from functions that are not safe
  /// of functions with no body, no row and no contract through which a
  /// pointer crosses.
  std::vector<ForeignFunction> foreign;
  std::vector<ForeignUse> expects;
  std::vector<ForeignUse> uncrossed;
  std::vector<ForeignUse> unchecked;
  /// The globals the unit defines that other units can name (`defines`),
  /// among which the audit finds what another unit expects.
  std::vector<std::string> defines;
  /// RFC 0054 §5: the checked conversions and the checked accesses of a
  /// tagged union's members in safe code.
  std::uint64_t checkedCasts = 0;
  std::uint64_t checkedMembers = 0;
  LedgerDefined defined;
  std::uint64_t guarded = 0;
  std::uint64_t proven = 0;
  std::uint64_t unguarded = 0;

  /// Adds a row; its index names it.
  unsigned add(LedgerRow row);
  /// A copy of row `index`'s guard stays, or was removed with `reason`.
  void copy(unsigned index, bool stays, llvm::StringRef reason);
  /// RFC 0042 §10: row `index`'s guard stays for `reason` (RFC 0050 §2.3:
  /// a view's guard where it is made keeps saying so).
  void setReason(unsigned index, llvm::StringRef reason) {
    if (index < rows.size() && rows[index].reason != "view")
      rows[index].reason = reason.str();
  }
  /// Settles the outcomes of the rows whose guards were inserted, and
  /// counts them.
  void finish();

  [[nodiscard]] std::uint64_t accesses() const {
    return guarded + proven + unguarded;
  }

private:
  struct Copies {
    unsigned stay = 0;
    unsigned removed = 0;
    std::string reason;
  };
  std::vector<Copies> copies;
};

/// The ledger spelling of an outcome.
[[nodiscard]] const char *outcomeName(LedgerRow::Outcome outcome);

/// Where a unit's ledger comes from.
struct EnforcementUnit {
  std::string source;
  std::string object;
  std::string target;
  /// `trap`, `report` or `verify`.
  std::string checks;
  bool zeroInit = true;
  /// RFC 0051 §8: compiled with -fweavec-safe.
  bool defined = false;
  /// RFC 0045 §1: `fast` or `full` for a unit compiled as safe, else empty.
  std::string safe;
  /// RFC 0049 §7: the compile's directory and the driver's command line
  /// (empty for a hand-written `-cc1` line); whether it is the C++ driver.
  std::string directory;
  std::vector<std::string> command;
  bool cxx = false;
  /// The unit did not reach code generation (-fsyntax-only, or an error):
  /// the ledger has the checker's part only.
  bool partial = false;
};

/// A `-fweavec-ledger` value names a directory when it ends in a path
/// separator or names an existing directory.
[[nodiscard]] bool isLedgerDirectory(llvm::StringRef value);

/// Writes the unit's ledger where `path` says: the file, or
/// `<object>.ledger.json` in the directory, through a temporary file renamed
/// into place. False with `error` set when it cannot.
bool writeEnforcementLedger(const EnforcementLedger &ledger,
                            const EnforcementUnit &unit, llvm::StringRef path,
                            std::string &error);

/// The summary line: `weavec: <source>: <n> accesses: <p> proven, <g>
/// guarded, <n> unguarded`, and in a unit with safe functions `; <k> of
/// <f> functions safe; <o> owner and <r> reference fields` (RFC 0043 §11).
[[nodiscard]] std::string enforcementSummary(const EnforcementLedger &ledger,
                                             llvm::StringRef source);

/// RFC 0049 §7: an error or a fix as the ledger writes it, and read back
/// (false when `value` is not one).
[[nodiscard]] llvm::json::Value fixJson(const RuleFix &fix);
[[nodiscard]] llvm::json::Value errorJson(const RuleError &error);
bool readFix(const llvm::json::Value &value, RuleFix &fix);
bool readError(const llvm::json::Value &value, RuleError &error);
[[nodiscard]] llvm::json::Value diagnosticJson(const CompileDiagnostic &each);
bool readDiagnostic(const llvm::json::Value &value, CompileDiagnostic &each);
/// RFC 0057 §9: an entry of a unit's `foreign` list, and one of its
/// `expects`, `uncrossed` and `unchecked` lists.
[[nodiscard]] llvm::json::Value foreignJson(const ForeignFunction &function);
bool readForeign(const llvm::json::Value &value, ForeignFunction &function);
[[nodiscard]] llvm::json::Value foreignUseJson(const ForeignUse &use);
bool readForeignUse(const llvm::json::Value &value, ForeignUse &use);

/// A unit as a ledger records it: what `weavec check` and `weavec fix` read
/// of it.
struct LedgerUnit {
  std::string source;
  std::string directory;
  std::vector<std::string> command;
  bool cxx = false;
  std::vector<ReadFile> files;
  std::vector<SystemFile> system;
  std::vector<RuleError> errors;
  std::vector<CompileDiagnostic> diagnostics;
  std::vector<RuleFix> evidence;
  std::vector<FoundBound> found;
  /// Their files absolute.
  std::vector<LedgerFunction> functions;
  std::vector<ForeignFunction> foreign;
  std::vector<std::string> defines;
  std::string definitions;
  bool safeFile = false;
  /// The unit's ledger as read.
  llvm::json::Value raw = nullptr;
};

/// Reads the units of the ledger at `path`; false, with `error`, when it is
/// not one.
bool readLedger(const std::string &path, std::vector<LedgerUnit> &units,
                std::string &error);

/// RFC 0056 §8: an entry of a unit's `found` list.
[[nodiscard]] llvm::json::Value foundJson(const FoundBound &found);
bool readFound(const llvm::json::Value &value, FoundBound &found);

/// Whether `operand` names a ledger (`*.ledger.json`), or a directory that
/// has one.
[[nodiscard]] bool namesLedgers(llvm::StringRef operand);

/// The ledgers `operand` names: a file, or a directory's `*.ledger.json`
/// (not those under the fixer's `weavec-fix`), added to `paths`, sorted.
void ledgersOf(llvm::StringRef operand, std::vector<std::string> &paths);

} // namespace weavec::frontend

#endif // WEAVEC_FRONTEND_ENFORCEMENTLEDGER_H
