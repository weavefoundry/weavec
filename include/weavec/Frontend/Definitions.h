//===- Definitions.h - Safe units agree when they are linked ----*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0051 §5 (N6). A unit with safe functions records what its safe code
// believes of the names it shares with other units: the layout and the
// annotations of each type other units can name, the declaration of each
// function it defines or calls, the type of each global it defines or
// names; each as a name, a hash and a place. The record goes in a section
// of the unit's object that a linked image does not keep
// (`__DWARF,__weavec_defs`, `.weavec.defs`), and `weavec-cc` compares the
// records of every object of a link before the linker runs: two that
// disagree are an error, and the program is not linked. Nothing is
// inferred from another unit: it is a comparison.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_FRONTEND_DEFINITIONS_H
#define WEAVEC_FRONTEND_DEFINITIONS_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Support/raw_ostream.h"

#include <string>
#include <utility>
#include <vector>

namespace clang {
class ASTContext;
} // namespace clang

namespace weavec::frontend {

struct SafeUnit;

/// The section's names: Mach-O's segment, section and attributes (debug:
/// the linker does not copy it into the image it links), and ELF's.
inline constexpr llvm::StringLiteral DefinitionsSectionMachO =
    "__DWARF,__weavec_defs,regular,debug";
inline constexpr llvm::StringLiteral DefinitionsSectionName = "__weavec_defs";
inline constexpr llvm::StringLiteral DefinitionsSectionELF = ".weavec.defs";
/// The bytes each unit's record starts with.
inline constexpr llvm::StringLiteral DefinitionsHeader = "weavec-defs 4\n";
/// RFC 0057 §7.3: the section that marks an image every object of which
/// carries a record (it holds the runtime's ABI, a 32-bit integer; ELF's
/// is a note of the owner `WeaveC`).
inline constexpr llvm::StringLiteral ImageMarkSegmentMachO = "__DATA";
inline constexpr llvm::StringLiteral ImageMarkSectionMachO = "__weavec_img";
inline constexpr llvm::StringLiteral ImageMarkSectionELF = ".note.weavec";

/// §5.1: the record of a unit, from its AST at the end of the unit: what a
/// safe unit shares, and (RFC 0057 §7.1) what every unit calls that it
/// does not define. A unit with no safe function has a record too, which
/// marks its object as code WeaveC compiled.
[[nodiscard]] std::string recordDefinitions(clang::ASTContext &ast,
                                            const SafeUnit &unit);

/// An error of the comparison: what a link prints, and `weavec check` before
/// one.
struct LinkError {
  std::string rule;
  /// The input the error is of; empty for none.
  std::string input;
  std::string message;
  /// Each with its place (`<file>:<line>:<column>`, or empty) and the input
  /// whose record says so.
  struct Note {
    std::string place;
    std::string message;
    std::string input;
  };
  std::vector<Note> notes;
};

/// What one comparison found.
struct DefinitionsCompared {
  unsigned objects = 0;
  unsigned safe = 0;
  unsigned types = 0;
  unsigned functions = 0;
  unsigned globals = 0;
  unsigned mismatches = 0;
};

/// RFC 0057 §7.2: what a link's records say of the code WeaveC did not
/// compile.
struct ForeignChecked {
  /// The functions and globals safe code uses that their units do not
  /// define (`X`), and those of them no input WeaveC compiled defines:
  /// each is a `foreign-call` error.
  unsigned expected = 0;
  unsigned missing = 0;
  /// The functions the link's units call by a contract or a row; with
  /// the read's `counts`, those no input WeaveC compiled defines through
  /// which nothing crosses, and those code that is not safe calls with no
  /// contract.
  unsigned contracts = 0;
  unsigned uncrossed = 0;
  unsigned unchecked = 0;
  /// Every relocatable object and archive member read carries a record
  /// (and there is one): the image is WeaveC's whole (§7.3).
  bool whole = false;
};

/// What one read of a link's inputs found.
struct LinkRead {
  DefinitionsCompared definitions;
  ForeignChecked foreign;
  /// The first input that is (or, an archive, holds) a relocatable object
  /// defining the allocator's symbol strongly: the program's own allocator
  /// (RFC 0032 §2.6); empty for none.
  std::string allocator;
  /// With `LinkWanted::join`: the records of every input, one after
  /// another.
  // A designated initializer may leave it out.
  // NOLINTNEXTLINE(readability-redundant-member-init)
  std::string joined = {};
};

/// What a read of a link's inputs is to do: compare the safe units'
/// records (§5.2); count, for the summary line, the functions the link's
/// units call that no input WeaveC compiled defines; keep the bytes of
/// every record read (`joined`), for a partial link to carry; and find the
/// input that defines the `allocator` symbol.
struct LinkWanted {
  bool compare = true;
  bool counts = false;
  bool join = false;
  /// The link is a partial one (`-r`): what its records use is looked for
  /// by the link of the image.
  bool partial = false;
  llvm::StringRef allocator;
};

/// §5.2: reads each of `inputs` (objects, archives, linked images) once, in
/// parallel: with `compare`, compares the safe units' records, writing an
/// error and its notes to `errors` for each name two disagree on; with an
/// `allocator` symbol, finds the input that defines it. RFC 0057 §7.2:
/// whatever `compare` says, each function or global safe code uses that
/// no input WeaveC compiled defines is an error (`foreign-call`); the
/// inputs' symbols are read only when a record names one, or for the
/// counts.
[[nodiscard]] LinkRead readLink(llvm::ArrayRef<std::string> inputs,
                                const LinkWanted &want,
                                llvm::raw_ostream &errors);

/// RFC 0059 §6: the comparison of units that have no objects yet, from
/// their names and records: the definitions two disagree on; and the
/// functions and globals safe code uses that `defined` does not know, by
/// the symbol and the name of each.
using UnitRecords = llvm::ArrayRef<std::pair<std::string, llvm::StringRef>>;
using DefinedSymbol =
    llvm::function_ref<bool(llvm::StringRef symbol, llvm::StringRef name)>;
[[nodiscard]] std::vector<LinkError> disagreements(UnitRecords records);
/// The functions that a unit's record says something of, by the names the
/// ledger gives them (a C++ function's has no parameters): those it defines,
/// and those it declares and may call.
[[nodiscard]] std::vector<std::string> sharedFunctions(llvm::StringRef record);
[[nodiscard]] std::vector<LinkError> undefinedUses(UnitRecords records,
                                                   DefinedSymbol defined);

/// A record that says the object it is in holds code WeaveC did not
/// compile too: what a partial link of such inputs adds, so that the
/// object's definitions are not taken for WeaveC's by the link that
/// follows.
[[nodiscard]] std::string mixedRecord();

} // namespace weavec::frontend

#endif // WEAVEC_FRONTEND_DEFINITIONS_H
