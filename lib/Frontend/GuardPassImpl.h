//===- GuardPassImpl.h - The guard passes' parts ----------------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Shared by GuardPass.cpp (the module's context, the markers, the
// registration), GuardInsert.cpp (accesses and their markers, pruning),
// GuardLibrary.cpp (C library calls), GuardLoops.cpp (loop ranges),
// GuardExpand.cpp (removal and inline checks), GuardFrames.cpp (stack
// objects and non-local exits) and GuardGlobals.cpp (global redzones). Not
// installed.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_LIB_FRONTEND_GUARDPASSIMPL_H
#define WEAVEC_LIB_FRONTEND_GUARDPASSIMPL_H

#include "weavec/Core/LibrarySpec.h"
#include "weavec/Frontend/GuardPass.h"
#include "weavec/Frontend/SafeCheck.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DebugLoc.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/ValueMap.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace llvm {
class AAResults;
class IntrinsicInst;
class DominatorTree;
class Loop;
class LoopInfo;
class ScalarEvolution;
} // namespace llvm

namespace weavec::frontend::guard {

/// The flags of a site record (runtime/weavec_rt.h).
inline constexpr unsigned SiteWrite = 1;
inline constexpr unsigned SiteReport = 2;
inline constexpr unsigned SiteProven = 4;
inline constexpr unsigned SiteNullOk = 8;
/// RFC 0045 §3: a release by safe code, which returns a typed block to its
/// pool; §10: a monitor of a believed access, which a released heap block
/// passes.
inline constexpr unsigned SiteTyped = 16;
inline constexpr unsigned SiteBelieved = 32;
/// RFC 0056 §5: a found bound's comparison where a pointer is stored,
/// passed or returned (`bounds-conversion`), not at an access.
inline constexpr unsigned SiteConvert = 64;
/// RFC 0057 §5.1: a call of a function with a declared contract; a second
/// record follows the site's, the place the contract is declared at.
inline constexpr unsigned SiteContract = 128;

/// The markers GuardInsert puts before accesses and GuardExpand turns into
/// checks:
///
///   void __weavec.guard(ptr at, i64 width, i32 flags, ptr base, i32 row)
///   void __weavec.range(ptr at, i64 length, i32 flags, i32 row)
///   i64  __weavec.strlen(ptr string, i64 max, i32 flags, i32 row)
///
/// `base`, when not null, is tested for null (section 2.4); `row` is the
/// access's ledger row.
inline constexpr llvm::StringLiteral MarkerGuard = "__weavec.guard";
/// The shadow byte of a released heap block's granules
/// (`WeavecRtShadowHeapFreed` in runtime/weavec_rt.h).
inline constexpr std::uint8_t ShadowHeapReleased = 0xFD;
inline constexpr llvm::StringLiteral MarkerRange = "__weavec.range";
/// RFC 0054 amendment 40: metadata of what makes a block whose object the
/// function only begins.
inline constexpr llvm::StringLiteral BegunBlock = "weavec.begun";
inline constexpr llvm::StringLiteral MarkerString = "__weavec.strlen";
/// `void __weavec.disjoint(ptr destination, ptr source, i64 length)`: a
/// copy whose operands must not overlap (section 2.5).
inline constexpr llvm::StringLiteral MarkerDisjoint = "__weavec.disjoint";
/// `void __weavec.scope()`: beside each lifetime marker until the frame is
/// laid out, a write of the runtime's memory that keeps the guards of an
/// object's accesses inside its scope (no pass hoists a guard above the
/// object's `lifetime.start`); removed once the lifetime marker is.
inline constexpr llvm::StringLiteral MarkerScope = "__weavec.scope";

/// Marker flags: the access writes; verify mode's monitor of a guard a rule
/// removed; the log2 of the access's alignment in bits 8 to 15.
inline constexpr unsigned MarkerWrite = 1;
inline constexpr unsigned MarkerProven = 2;
/// A string marker's string may be null (the call accepts it).
inline constexpr unsigned MarkerNullOk = 4;
inline constexpr unsigned MarkerAlignShift = 8;
/// A guard the loop ranges of rule 6.4 keep (the guarded copy of a
/// versioned loop's).
inline constexpr unsigned MarkerKeep = 1U << 16U;
/// RFC 0042 §8: a range a library call scanned (RFC 0038 §2), which a
/// search of a string stops within.
inline constexpr unsigned MarkerScan = 1U << 17U;
/// RFC 0045 §10: verify mode's monitor of an access §4 or §5 believed. Without
/// MarkerProven, the comparison of a pointer that is copied, not used, which a
/// released block passes (RFC 0056 amendment 74).
inline constexpr unsigned MarkerBelieved = 1U << 18U;
/// RFC 0048 §6.4: a read-only library call of a safe function whose
/// arguments are strings it holds: called as it is, not redirected.
inline constexpr llvm::StringLiteral InHandMetadata = "weavec.inhand";
/// RFC 0050, amendment 13: the operand bundle of a call of the C library that
/// only reads, in a trusted function: what the optimizer makes of the call
/// (`bcmp` of `memcmp`) has it too. The late pass takes it off, and neither
/// guards nor redirects the call.
inline constexpr llvm::StringLiteral TrustedBundle = "weavec.trusted";
/// RFC 0056 §5: on a call GuardLibrary redirected to the runtime's checked
/// version in a safe function whose unit finds bounds: the row's name and
/// the number of its arguments, the call argument its first became, and the
/// call argument that
/// is the limit of what the call writes (-1: none), so that GuardSafe can
/// compare what the row accesses through a pointer whose bound was found.
inline constexpr llvm::StringLiteral WrappedMetadata = "weavec.wrapped";
/// RFC 0056 amendment 49: on a store or a call, the operands that the
/// checker marked as positions (PositionMarker).
inline constexpr llvm::StringLiteral PositionMetadata = "weavec.position";
/// RFC 0069 §4: the numbers of the arguments that a call through a pointer may
/// keep.
inline constexpr llvm::StringLiteral KeepsMetadata = "weavec.keeps";
/// RFC 0074 §3: a library call whose result, a reference, is guarded where it
/// is made, with its bytes; and that guard.
inline constexpr llvm::StringLiteral MadeMetadata = "weavec.made";
/// RFC 0048 amendment 31: on the guard of an object that a reference is made
/// to (RefersMarker), with its bytes: what the function already knows of the
/// object removes it.
inline constexpr llvm::StringLiteral RefersMetadata = "weavec.refers";
/// Marks the local in which a caller passes the bounds it holds (RFC 0056
/// amendment 69): no pointer of the program is to it.
inline constexpr llvm::StringLiteral HeldMetadata = "weavec.held";
/// RFC 0048 §3: a string marker at a fast unit's entry: in constant time
/// when the string is in a live heap block.
inline constexpr unsigned MarkerHeapString = 1U << 19U;
/// A lane of a vector (RFC 0035 amendment 16): one that is not selected, of no
/// bytes, is accessed nowhere, so that it may lie outside every object.
inline constexpr unsigned MarkerLane = 1U << 20U;

/// The redzone between a frame's objects and after a global (section 3.2,
/// section 4): at least 16 bytes, one eighth of the object up to 4 KiB, so
/// that the object and its redzone end on a 32-byte boundary.
[[nodiscard]] std::uint64_t paddedSize(std::uint64_t size);

/// The size of an object whose extent the unit knows exactly: a static
/// alloca, or a global defined here that no other definition can replace.
[[nodiscard]] std::optional<std::uint64_t>
exactSize(const llvm::Value *object, const llvm::DataLayout &layout);

/// What `pointer` is a constant offset from, that offset added to `offset`;
/// null when the `width` bytes at `pointer` do not lie inside an object of
/// known size on the way (`checkedObject`: a checked conversion's, or the
/// array member a pointer was made from).
[[nodiscard]] const llvm::Value *strippedBase(const llvm::Value *pointer,
                                              std::uint64_t width,
                                              llvm::APInt &offset,
                                              const llvm::DataLayout &layout);

/// Whether `width` bytes at a constant `offset` lie inside `object`.
[[nodiscard]] bool insideAt(const llvm::Value *object, std::int64_t offset,
                            std::uint64_t width,
                            const llvm::DataLayout &layout);

/// Section 3.3: whether an instruction may run while a local is out of
/// scope, after one of its lifetime ends and before the next start. Rule
/// 6.1 removes the guard of an access to a local only when it cannot, so
/// that the guard catches a use after its scope.
class Scopes {
public:
  [[nodiscard]] bool mayBeOutOfScope(const llvm::AllocaInst &alloca,
                                     const llvm::Instruction &at);

private:
  /// Per alloca with lifetime ends: the blocks it may be out of scope at
  /// the start of.
  llvm::DenseMap<const llvm::AllocaInst *,
                 llvm::DenseSet<const llvm::BasicBlock *>>
      deadAtEntry;
};

/// RFC 0042 §5: what a typed unit's field annotations said, by the address
/// of the field each annotated access computed, and what the typed
/// functions' preparation added: the count each counted access reads, and
/// the store that a count's or a pointer's store is paired with (§6).
struct TypedField {
  /// A `weavec.count` field (`counts`), else a pointer field (`field`).
  bool count = false;
  FieldBounds field;
  llvm::SmallVector<CountBounds, 1> counts;
};
struct TypedState {
  llvm::DenseMap<const llvm::Value *, TypedField> fields;
  /// A counted pointer's load or store: the count read with it.
  llvm::DenseMap<const llvm::Instruction *, llvm::Value *> countAt;
  /// A count's store: its old value, read before it.
  llvm::DenseMap<const llvm::Instruction *, llvm::Value *> oldCount;
  /// The store of a counted pointer: the store of its count; and the pointers'
  /// that come after it.
  llvm::DenseMap<const llvm::Instruction *, llvm::Instruction *> pairs;
  llvm::DenseSet<const llvm::Instruction *> seconds;
  /// A count's store: how far from it the pointers are that are stored with
  /// it. (RFC 0042 amendment 52: it may bound others, which it has to fit.)
  llvm::DenseMap<const llvm::Instruction *, llvm::SmallVector<std::int64_t, 2>>
      covers;
  /// Whether `store`, of `field`, is stored with all that it bounds, or that
  /// bounds it.
  [[nodiscard]] bool isPaired(const llvm::StoreInst &store,
                              const TypedField &field) const;
};

/// What the passes need of the module: types, the markers, the runtime's
/// entry points, the shadow descriptor, the site records (deduplicated) and
/// the ledger.
class ModuleContext {
public:
  ModuleContext(llvm::Module &module, const GuardOptions &options);

  llvm::Module &module;
  const llvm::DataLayout &layout;
  llvm::LLVMContext &context;
  const GuardOptions &options;
  llvm::Type *i8;
  llvm::Type *i32;
  llvm::Type *i64;
  llvm::PointerType *ptr;

  [[nodiscard]] bool verify() const {
    return options.mode == GuardOptions::Mode::Verify;
  }

  /// The markers, declared with the attributes that keep them.
  llvm::FunctionCallee markerGuard();
  llvm::FunctionCallee markerRange();
  llvm::FunctionCallee markerString();
  llvm::FunctionCallee markerDisjoint();
  llvm::FunctionCallee markerScope();
  /// Whether `call` is a scope barrier.
  [[nodiscard]] static bool isScope(const llvm::CallBase &call);
  /// The marker `call` is, if any.
  [[nodiscard]] static std::optional<llvm::StringRef>
  markerOf(const llvm::CallBase &call);

  /// Inserts a guard marker of `width` bytes at `pointer` before `before`.
  llvm::CallInst *insertGuard(llvm::Instruction *before, llvm::Value *pointer,
                              std::uint64_t width, llvm::Align alignment,
                              unsigned flags, llvm::Value *nullBase,
                              unsigned row);
  /// Inserts a range marker of `length` (an integer) bytes.
  llvm::CallInst *insertRange(llvm::Instruction *before, llvm::Value *pointer,
                              llvm::Value *length, unsigned flags,
                              unsigned row);
  /// Inserts a disjointness marker of a copy of `length` bytes.
  void insertDisjoint(llvm::Instruction *before, llvm::Value *destination,
                      llvm::Value *source, llvm::Value *length);
  /// Inserts a string marker; its result is the string's length, at most
  /// `max` (an i64).
  llvm::Value *insertString(llvm::IRBuilder<> &builder, llvm::Value *pointer,
                            llvm::Value *max, unsigned row, unsigned flags);

  /// A call of a slow path (`guardFunction`, `nullFunction`) with its
  /// calling convention.
  static llvm::CallInst *callSlow(llvm::IRBuilder<> &builder,
                                  llvm::FunctionCallee callee,
                                  llvm::ArrayRef<llvm::Value *> args);

  /// `__weavec_rt_<name>` with the given type, declared once.
  llvm::FunctionCallee runtime(llvm::StringRef name, llvm::FunctionType *type);
  llvm::FunctionCallee guardFunction();
  llvm::FunctionCallee nullFunction();
  llvm::FunctionCallee rangeFunction();
  /// RFC 0037 §8.3: the access and its root differ in color.
  llvm::FunctionCallee jumpFunction();
  /// The guard's slow path and the color's in one call.
  llvm::FunctionCallee guardJumpFunction();
  llvm::FunctionCallee rangeOkFunction();
  llvm::FunctionCallee strlenFunction();
  /// RFC 0036 §6: a fortified call writes more than its object size.
  llvm::FunctionCallee limitFailFunction();
  /// RFC 0041 §4: an access of a safe function outside its pointer's bounds.
  llvm::FunctionCallee boundsFailFunction();
  /// RFC 0042 §6: a pointer stored, passed or returned whose bounds do not
  /// cover its destination's (`bounds-conversion`); a string with no zero
  /// byte in its bounds (`unterminated-string`).
  llvm::FunctionCallee convertFailFunction();
  llvm::FunctionCallee convertStringFunction();
  /// RFC 0056 §2: the question a safe function asks once where a pointer
  /// with no declared bound arrives and its bound is needed,
  ///
  ///   {i64, i64} __weavec.bound(ptr pointer, ptr layout, ptr question,
  ///                             i64 heldLow, i64 heldHigh)
  ///
  /// whose answer is the bound a caller held (§6) when `heldLow` is not
  /// zero and the runtime's otherwise. It reads only memory the program
  /// cannot name, does not unwind and returns, so that the optimizer merges
  /// two questions about one pointer and moves one out of a loop that calls
  /// nothing; GuardExpand makes it `__weavec_rt_bound`.
  llvm::FunctionCallee markerBound();
  /// §3: `{low, high} __weavec_rt_bound(pointer, layout, question)`.
  llvm::FunctionCallee boundFunction();
  /// An access or a conversion outside a found bound: `bounds_fail`'s
  /// arguments and the question, for the report's lines.
  llvm::FunctionCallee foundFailFunction();
  /// §2: the pointers the checker marked where a safe function reads them
  /// (`__weavec.arrival`), with the index of their record in
  /// SafeUnit::arrivals; a value that replaces one (a promoted local's)
  /// takes its entry.
  llvm::ValueMap<llvm::Value *, unsigned> arrivals;

  /// RFC 0042: the field annotations' state.
  TypedState typedState;

  /// `__weavec_rt_shadow`.
  llvm::GlobalVariable *shadowDescriptor();

  /// The site record of an access at `location` (section 2.3), with the
  /// mode's flags added to `flags`.
  llvm::Constant *site(const llvm::DebugLoc &location, unsigned flags);
  /// RFC 0057 §5.1: says that the call at `location` is of a function with
  /// the declared contract `contract`: every site made there afterwards
  /// names it (SiteContract).
  void contractAt(const llvm::DebugLoc &location,
                  const SafeUnit::Contract &contract);
  /// RFC 0057 §8: the monitor of a checked build.
  llvm::FunctionCallee foreignBeforeFunction();
  llvm::FunctionCallee foreignAfterFunction();

  /// The source location of an instruction, for the ledger and the unsafe
  /// regions: its file (absolute where the debug information says), line
  /// and column.
  struct Position {
    std::string file;
    unsigned line = 0;
    unsigned column = 0;
  };
  [[nodiscard]] Position positionOf(const llvm::DebugLoc &location) const;
  /// `location` as a report names it (`fileName`).
  [[nodiscard]] Position namedPosition(const llvm::DebugLoc &location) const;

  /// Whether `location` lies in a `WEAVEC_UNSAFE` region.
  [[nodiscard]] bool isUnsafe(const llvm::DebugLoc &location) const;

  /// Adds a ledger row for an access of `function`; its index.
  unsigned row(const llvm::Function &function, const llvm::DebugLoc &location,
               llvm::StringRef operation, std::uint64_t bytes,
               LedgerRow::Outcome outcome, llvm::StringRef reason);
  /// A copy of `row`'s guard stays, or a rule removed it with `reason`.
  void copy(unsigned row, bool stays, llvm::StringRef reason);
  /// RFC 0042 §10: why `row`'s guard stays (`typed-unbounded`).
  void reason(unsigned row, llvm::StringRef reason);

  /// Whether `name` is the runtime's or a guard's own function.
  [[nodiscard]] static bool isRuntimeName(llvm::StringRef name);

  /// A private constant C string, once per text.
  llvm::Constant *text(llvm::StringRef value);
  /// RFC 0040: `target`'s address less the address of the field `indices`
  /// names in `record`, an i64 (names are offsets from their records).
  llvm::Constant *relative(llvm::Constant *target, llvm::GlobalVariable *record,
                           llvm::ArrayRef<unsigned> indices) const;
  /// RFC 0040 §5.3: the unit's frame descriptors, registered with its
  /// globals.
  std::vector<llvm::GlobalVariable *> frames;

private:
  /// Past the frames inlined from artificial functions and the unit's
  /// system headers; `systemFiles` remembers which files are those.
  const llvm::DILocation *reportedAt(const llvm::DILocation *at) const;
  mutable llvm::DenseMap<const llvm::DIFile *, bool> systemFiles;
  llvm::StringMap<llvm::Constant *> files;
  std::map<std::tuple<llvm::Constant *, unsigned, unsigned, unsigned>,
           llvm::Constant *>
      sites;
  llvm::StructType *siteType = nullptr;
  /// The calls of functions with declared contracts, by place.
  std::map<std::tuple<llvm::Constant *, unsigned, unsigned>,
           const SafeUnit::Contract *>
      contractSites;
  llvm::GlobalVariable *descriptor = nullptr;
};

/// The shadow descriptor's fields, loaded once per function.
struct ShadowValues {
  llvm::Value *base = nullptr;
  llvm::Value *mask = nullptr;
};

/// Shadow values as runs of granules of one value: a frame's shadow costs
/// the compiler its number of objects, not its size (RFC 0037 §4).
struct ShadowRun {
  std::uint64_t count;
  std::uint8_t value;
};
using ShadowRuns = llvm::SmallVector<ShadowRun, 8>;

/// Appends `count` granules of `value` to `runs`, merging equal neighbors.
inline void appendRun(ShadowRuns &runs, std::uint64_t count,
                      std::uint8_t value) {
  if (count == 0)
    return;
  if (!runs.empty() && runs.back().value == value)
    runs.back().count += count;
  else
    runs.push_back({.count = count, .value = value});
}

/// RFC 0051 (GuardDefine.cpp): whether `function` is the code of a safe
/// function, before GuardInsert splits one (C or C++, either mode).
[[nodiscard]] bool definesSafe(const ModuleContext &module,
                               const llvm::Function &function);
/// RFC 0051 §2, §3: what `function`, a safe function, leaves undefined
/// given one result or made a stop; run first, before GuardInsert.
void defineSafe(ModuleContext &module, llvm::Function &function);
/// A local that holds only zeros (the padding of a struct that was made in
/// one, which `-ftrivial-auto-var-init=zero` fills) is no memory: a copy of
/// it fills its destination. The optimizer sees that itself unless the
/// destination is one of many pointers, as an interpreter's stack pointer is.
void dropZeroLocals(llvm::Function &function);
/// RFC 0039 §6: the traps of the C++ library's checks are not made one by
/// the optimizer: the message is their debug location's, which a merged trap
/// does not have, and the program would stop without a word.
void keepLibraryTraps(llvm::Function &function);
/// RFC 0051: an access through a null pointer faults, in every function of
/// a unit compiled with -fweavec-safe and in any other's safe functions.
void defineNull(const ModuleContext &module, llvm::Module &ir);
/// RFC 0051 §2.3: in a unit with a safe function, no allocation call says
/// that its block's bytes are undefined (nor zeroes: a program's own
/// allocator may serve it), so that the optimizer loads them.
void defineAllocations(ModuleContext &module, llvm::Module &ir);
/// RFC 0051 §5: the unit's record of what its safe code believes of the
/// names it shares, in a section of its own.
void emitDefinitions(ModuleContext &module);

/// RFC 0041: whether `function` is safe; before GuardInsert, its locals
/// promoted, its address arithmetic without `inbounds` and the locals whose
/// address may outlive their scope placed on the heap; after GuardInsert,
/// its parameters validated and its guards replaced by bounds checks where
/// its pointers' roots have bounds (GuardSafe.cpp).
[[nodiscard]] bool isSafe(const ModuleContext &module,
                          const llvm::Function &function);
void prepareSafe(ModuleContext &module, llvm::Function &function);
/// RFC 0048 §5.1: the locals the checker marked `weavec.placed`, in any
/// function, each given a block for its scope (from its type's pool in a
/// fast unit).
void placeLocals(ModuleContext &module, llvm::Function &function);
/// RFC 0045 §2: whether an allocation's printed type `name` tells its type
/// from every other type of the unit (no type declared in a function that
/// shares its name with another of the unit's types is mentioned).
[[nodiscard]] bool typeIdentified(const ModuleContext &module,
                                  llvm::StringRef name);
/// RFC 0045 §2: the pool key of a type by its name.
[[nodiscard]] std::uint64_t typeKey(const ModuleContext &module,
                                    llvm::StringRef name, bool array);
void boundSafe(ModuleContext &module, llvm::Function &function);
/// The same for the indices into the library's tables (`<ctype.h>`'s) in a
/// function of a fast unit that is not safe.
void boundTables(ModuleContext &module, llvm::Function &function);
/// RFC 0056 §6: once every safe function has its comparisons, a body that
/// reads nothing of a slot of its `held` array is passed none for it by the
/// callers that see the body, and a caller that only passed its own
/// parameter's bound on stops reading it in turn.
void pruneHeld(ModuleContext &module);

/// RFC 0042 (GuardTyped.cpp). Reads the field annotations of the module's
/// functions into `module.typedState` (those of typed functions) and
/// removes them all.
void readTypedFields(ModuleContext &module, llvm::Module &ir);
/// Before GuardInsert, in a typed function: the counts its counted
/// accesses read, the old values of counts stored alone, the pairs of
/// stores (§6), and pointer-holding locals zeroed (§2).
void prepareTyped(ModuleContext &module, llvm::Function &function);
/// The field annotation that the address `address` may be, through phis,
/// selects and a zero offset, and an element of an annotated array field;
/// null when none or when they differ.
const TypedField *typedFieldOf(const ModuleContext &module,
                               const llvm::Value *address);
/// Every field annotation `address` may be, and whether it may be
/// something else too.
void typedFieldsOf(const ModuleContext &module, const llvm::Value *address,
                   llvm::SmallVectorImpl<const TypedField *> &found,
                   bool &other);

/// Whether `pointer` names a stack or global object, at a constant offset,
/// with `width` bytes inside it; the object, or null.
[[nodiscard]] const llvm::Value *namedObject(const llvm::Value *pointer,
                                             std::uint64_t width,
                                             const llvm::DataLayout &layout);

/// The name a report gives `file`: as the command line gave it when the
/// debug information says it relative to `unit`'s directory, else with the
/// directory it is relative to (Clang splits the path of a file outside the
/// compile's directory at the deepest directory the two share).
std::string fileName(const llvm::DIFile *file, const llvm::DICompileUnit *unit);

/// An array of at most one element (-fstrict-flex-arrays=1's flexible).
[[nodiscard]] bool flexible(const llvm::Type *type);

/// Whether a step of `gep` selects a struct's last field that is a flexible
/// array, followed by another step (`last`: as its last step).
[[nodiscard]] bool trailing(const llvm::GEPOperator &gep, bool last);

/// RFC 0037 §10: the size of the array field of a struct `pointer` names
/// by its getelementptr, unless the field is the struct's last (a flexible
/// array by another spelling).
std::optional<std::uint64_t> fieldLimit(const llvm::Value *pointer,
                                        const llvm::DataLayout &layout);

/// RFC 0037 §7.1: the n-th color of the shadow encoding (the runtime's
/// weavecRtColor): 111 values, never 0, low three bits never 7.
inline std::uint8_t colorAt(std::uint64_t n) {
  const unsigned m = static_cast<unsigned>(n % 111) + 1;
  return static_cast<std::uint8_t>(((m / 7U) << 3U) | (m % 7U));
}

/// RFC 0037 §8: the object an access's offset is relative to (its root),
/// and the root's shadow byte, an i32 (sign-extended: never equal to a
/// shadow byte zero-extended unless it is a whole granule's color).
/// `monitor`: a check rule §8.1 would skip, emitted in verify mode, whose
/// failure reports `weavec.proven`.
struct RootCheck {
  llvm::Value *root = nullptr;
  llvm::Value *shadow = nullptr;
  /// The site a monitor's mismatch reports with (`SiteProven`), or null.
  llvm::Constant *monitorSite = nullptr;
  [[nodiscard]] explicit operator bool() const { return shadow != nullptr; }
};

/// One function's state while GuardExpand runs on it.
class FunctionContext {
public:
  FunctionContext(ModuleContext &module, llvm::Function &function);
  ~FunctionContext();
  FunctionContext(const FunctionContext &) = delete;
  FunctionContext &operator=(const FunctionContext &) = delete;

  ModuleContext &module;
  llvm::Function &function;

  /// The descriptor's fields, loaded at the function's entry (and removed
  /// again if nothing used them).
  ShadowValues shadow();
  /// Where code that must run first at entry goes: right after the
  /// descriptor's loads.
  [[nodiscard]] llvm::Instruction *entry() const;

  /// The shadow byte address of `address` (an i64), at `builder`.
  llvm::Value *shadowAddress(llvm::IRBuilder<> &builder, llvm::Value *address);

  /// One access a merged guard covers, checked on its own on the slow
  /// path so that a failure names the access that fails.
  struct Member {
    llvm::Value *pointer;
    std::uint64_t width;
    llvm::Constant *site;
  };

  /// The guard of `width` constant bytes at `pointer`, before `before`:
  /// inline where the width allows, the runtime's range guard otherwise.
  /// `nullBase`, when set, is tested for null first (section 2.4). The slow
  /// path of a merged guard checks its `members` in order.
  void emitGuard(llvm::Instruction *before, llvm::Value *pointer,
                 std::uint64_t width, llvm::Align alignment,
                 llvm::Constant *site, llvm::Value *nullBase,
                 llvm::ArrayRef<Member> members = {}, RootCheck root = {});
  /// RFC 0037 §8.2: compares the color of `address`'s granule with the
  /// root's; a mismatch goes to the runtime with the width.
  void colorCheck(llvm::Instruction *before, llvm::Value *address,
                  llvm::Value *width, llvm::Constant *site, RootCheck root);
  /// A range guard of `length` (an integer) bytes: inline when it is short.
  void emitRange(llvm::Instruction *before, llvm::Value *pointer,
                 llvm::Value *length, llvm::Constant *site);
  /// A bounded string guard of at most 113 bytes at `pointer`: inline when
  /// every byte of the bound is addressable, the runtime's scan otherwise.
  void chunkCheckString(llvm::Instruction *before, llvm::Value *pointer,
                        std::uint64_t bound, llvm::Constant *site);
  /// The inline check of up to 113 bytes (`width`, an i64) at `address` (an
  /// i64), whose shadow byte address is `shadowAt` if known. Its slow path
  /// is `slow` with `(address, width, site)`, the guard's by default.
  void chunkCheck(llvm::Instruction *before, llvm::Value *address,
                  llvm::Value *width, llvm::Constant *site,
                  llvm::Value *nullTest, llvm::Value *shadowAt,
                  llvm::FunctionCallee slow = {},
                  llvm::ArrayRef<Member> members = {});

  /// Writes `runs` (shadow values, a run of granules each) over the shadow
  /// of the granules from `pointer` (16-aligned), before `before`, when the
  /// shadow exists.
  void writeShadow(llvm::Instruction *before, llvm::Value *pointer,
                   llvm::ArrayRef<ShadowRun> runs);

private:
  /// The slow path of a failed inline check: the runtime's guard of the
  /// bytes, or of each member.
  void slowGuard(llvm::IRBuilder<> &builder, llvm::Value *address,
                 llvm::Value *width, llvm::Constant *site,
                 llvm::ArrayRef<Member> members);

  ShadowValues loaded;
  llvm::Instruction *anchor = nullptr;

public:
  /// RFC 0037 §7.2: the constant color of each alloca the frame holds.
  llvm::DenseMap<const llvm::Value *, std::uint8_t> frameColors;
};

/// Section 2.5: guards and redirects the calls of the library table in
/// `function`, adding their ledger rows.
/// The names of library thunks: `__weavec_thunk_` and the function's.
inline constexpr llvm::StringLiteral ThunkPrefix = "__weavec_thunk_";
/// RFC 0037 §5: replaces each address the unit takes of a library function
/// whose calls guard an argument with that of a thunk that calls it.
void thunkLibraryAddresses(ModuleContext &module, llvm::Module &ir);
/// RFC 0057 §4.1: the row of the callee `name`: the table's, or the row a
/// contract the unit declares was lowered to (a function has one or the
/// other: a contract for a function of the table is `bad-annotation`).
std::optional<core::LibraryMatch>
libraryRow(const ModuleContext &module, llvm::StringRef name,
           std::optional<unsigned> arguments = std::nullopt);
/// Whether a mangled name is a function's of the C++ standard library:
/// namespace `std`'s, or a member's of one of the classes the Itanium ABI
/// abbreviates (`std::string` before C++11's, the narrow streams).
[[nodiscard]] bool namesStandardLibrary(llvm::StringRef name);
/// The contract `name`'s row was lowered from, or null for a row of the
/// table.
const SafeUnit::Contract *contractOf(const ModuleContext &module,
                                     llvm::StringRef name);
/// RFC 0054 amendment 32: what a call of the C library, or the intrinsic it
/// became, writes through its operand `written`.
struct WrittenBytes {
  /// How many bytes; null when the table does not say.
  llvm::Value *bytes = nullptr;
  /// The pointer whose bytes they are, for a row that copies.
  llvm::Value *from = nullptr;
  /// The size of what a row that permutes moves.
  llvm::Value *element = nullptr;
};
[[nodiscard]] WrittenBytes writtenBytes(ModuleContext &module,
                                        llvm::Function &function,
                                        llvm::CallBase &call, unsigned written);
void guardLibraryCalls(ModuleContext &module, llvm::Function &function,
                       bool late);

/// Section 2.6: disables the `array-bounds` checks in unsafe regions.
void dropUnsafeBoundsChecks(const ModuleContext &module,
                            llvm::Function &function);

/// Section 3: lays out the tracked static allocas in one frame with
/// redzones, tracks their scopes, poisons the dynamic ones, and clears the
/// frame at each return. `tracked` lists the static and dynamic allocas
/// to track. Runs before any guard is expanded; returns what replaced each
/// alloca.
llvm::DenseMap<llvm::Value *, llvm::Value *>
layoutFrame(FunctionContext &context,
            llvm::ArrayRef<llvm::AllocaInst *> tracked);

/// Section 3.5: clears the stack's shadow before each call that does not
/// return, but those the library table says end the process or unwind
/// (RFC 0039 §3); and calls the runtime at each landing pad, which marks the
/// frames the exception unwound returned.
void unpoisonBeforeNoReturn(FunctionContext &context);

/// The C name of a callee: Darwin's `\01_name$VARIANT` asm labels and the
/// variant suffixes dropped.
inline llvm::StringRef libraryName(llvm::StringRef name) {
  if (name.consume_front("\1"))
    name.consume_front("_");
  return name.split('$').first;
}

/// Section 4: gives the module's globals redzones and registers them.
void instrumentGlobals(ModuleContext &module);

/// RFC 0035 amendment 16 (GuardVectors.cpp): what one instruction of the
/// processor's accesses.
struct VectorAccess {
  llvm::Value *pointer = nullptr;
  /// The bytes: 0 for a lane that is not selected.
  llvm::Value *length = nullptr;
  bool write = false;
  /// A lane: whether it is accessed (an i1), or null.
  llvm::Value *enabled = nullptr;
};
/// The accesses of a target's intrinsic, and of a masked load or store of a
/// scalable vector; what they need is computed before `call`.
void vectorAccesses(llvm::IntrinsicInst &call, const llvm::DataLayout &layout,
                    std::vector<VectorAccess> &out);
/// Inlines into `function`, a safe function, what the compiler's headers put
/// around such instructions and what they are given pointers for.
void inlineVectorWrappers(const ModuleContext &module,
                          llvm::Function &function);
/// RFC 0035 amendment 15: a structure that is passed by value in memory is
/// read by the call itself, which no access of the program shows
/// (`total(*order)`): it is copied before the call, and the copy is guarded as
/// each access is. The optimizer passes the copied memory again where nothing
/// changes it. Run before anything reads the function's accesses.
void copyPassed(ModuleContext &module, llvm::Function &function);
/// GuardInsert and GuardPrune on one function.
void insertGuards(ModuleContext &module, llvm::Function &function);
void pruneGuards(ModuleContext &module, llvm::Function &function);
/// Rule 6.1 in loops, before the vectorizer: removes the guards of accesses
/// whose offsets the optimizer bounds; whether it removed one.
bool dropBounded(ModuleContext &module, llvm::Function &function,
                 llvm::FunctionAnalysisManager &analyses);
/// Copies `loop`, whose preheader `test` has one predecessor: the original
/// runs after `test` where `enough` (known in the predecessor) and `answer`
/// hold, the copy (`map`, `blocks`) otherwise.
void copyLoop(llvm::Loop &loop, llvm::Value *enough, llvm::BasicBlock *test,
              llvm::Value *answer, llvm::ValueToValueMapTy &map,
              llvm::SmallVectorImpl<llvm::BasicBlock *> &blocks,
              llvm::DominatorTree &dominators, llvm::LoopInfo &loops);
/// RFC 0042 amendment 37: gives `loop`, which is in simplified and LCSSA
/// form, a version without the comparisons that hold in every iteration if
/// they do in the first and the last; whether it did.
bool liftComparisons(ModuleContext &module, llvm::Loop &loop,
                     llvm::DominatorTree &dominators, llvm::LoopInfo &loops,
                     llvm::ScalarEvolution &evolution);
/// Rule 6.4: versions the loops whose guards one range per access covers;
/// whether it changed the function.
bool versionLoops(ModuleContext &module, llvm::Function &function,
                  llvm::FunctionAnalysisManager &manager);
/// Whether `instruction` may end an object's lifetime (a call that may
/// free, a lifetime marker, a stack restore), so that no guard before it
/// covers an access after it.
[[nodiscard]] bool killsGuards(const llvm::Instruction &instruction);
/// Puts a scope barrier beside each lifetime marker that has none.
void addScopes(ModuleContext &module, llvm::Function &function);
/// Removes the scope barriers, or with `orphansOnly` those in a block with
/// no lifetime marker left.
void dropScopes(llvm::Function &function, bool orphansOnly);
/// The roots of the phis and selects a function's searches looked through.
using RootCache = llvm::DenseMap<llvm::Value *, llvm::Value *>;
/// RFC 0037 §8.1, RFC 0038 §3: the root a color check compares an address
/// computed from a pointer with (GuardExpand.cpp); null for none. `cache`,
/// kept while the function's IR is not changed, spares a search the nodes
/// another looked through.
llvm::Value *colorRoot(llvm::Value *base, RootCache *cache = nullptr);

/// RFC 0058 (GuardRefs.cpp). §4: in GuardInsert, before the field
/// annotations are read and removed, the records that exempt a store from
/// its mark: links and copied references from the checker's annotations,
/// and in a fast C++ unit the library's moves and its own addresses.
void recordReferences(ModuleContext &module, llvm::Module &ir);
/// Amendment 24: a struct with owners that is copied from a local of the
/// function (`v[n++] = (struct pair){key, value};`) is copied member by member,
/// each store of an owner recorded as one.
void splitCopies(ModuleContext &module, llvm::Module &ir);
/// RFC 0058 amendment 20: a mark of `pointer`'s block, made before inlining.
void markEarly(llvm::Instruction &before, llvm::Value *pointer);
/// RFC 0062 §4: the runtime's words for what the thread's callers borrow, and
/// its table of what the program's structs lead to.
inline constexpr llvm::StringLiteral HeldName = "__weavec_rt_held";
inline constexpr llvm::StringLiteral LeadsName = "__weavec_rt_leads";
/// The calling thread's word `field` of `__weavec_rt_held`: 0, the types that
/// are held whatever releases them; 1, those held from what a global leads to;
/// 2, how many times a block may have ended (RFC 0056 amendment 51).
llvm::Value *heldWord(ModuleContext &module, llvm::IRBuilder<> &builder,
                      unsigned field);
constexpr unsigned EndedField = 2;
/// RFC 0054 amendment 35: how many unions the thread's calls are lent.
constexpr unsigned LentField = 3;
/// RFC 0054 amendment 52: how many locals the thread records, and where.
constexpr unsigned RecordedField = 4;
constexpr unsigned LocalsField = 5;
/// RFC 0055 amendment 17: the name of the type that a call of an allocating
/// function of the program is for.
inline constexpr llvm::StringLiteral AllocatesMetadata = "weavec.allocates";
/// The record of the type that the thread's next call of
/// an allocating function of the program is for, and which function it is.
constexpr unsigned AllocatesField = 6;
constexpr unsigned AllocatorField = 7;
constexpr unsigned HeldFields = 8;
inline constexpr llvm::StringLiteral PushName = "__weavec_rt_frame_push";
inline constexpr llvm::StringLiteral PopName = "__weavec_rt_frame_pop";
/// The calls that record a function's locals and drop them, made inline where
/// the local is on the stack.
void expandRecords(ModuleContext &module, llvm::Function &function);
/// Makes what the checker's `__weavec.change` marks stand for.
void expandChanges(ModuleContext &module, llvm::Module &ir);

/// RFC 0062 amendment 11: takes out each mark of a place that is not emptied
/// after all, and what computes the place again, before anything reads it: the
/// call before may have changed what the place is named by.
void dropEmptied(const ModuleContext &module, const llvm::Module &ir);
/// Amendment 2: at the peephole points, before the function is inlined
/// into the program, a library function's scope on the library code
/// inlined into it.
void widenScopes(llvm::Function &function);
/// §3: at the vectorizers' start (or in GuardExpand), the marks of the
/// pointers `function` stores into memory that is not a private local.
void markReferences(ModuleContext &module, llvm::Function &function,
                    llvm::AAResults *aliases);
/// RFC 0058 amendment 22: `store`, in a C unit, stores a pointer that was
/// compared with the bounds of the pointers it is made from.
void staysInBlock(llvm::StoreInst &store);
/// RFC 0058 §3: the marks' calls (`__weavec.mark`, of the stored address as
/// an i64) made inline, once every guard of the module is expanded.
void expandMarks(llvm::Module &ir);

/// GuardExpand on one function.
void expandGuards(ModuleContext &module, llvm::Function &function,
                  llvm::FunctionAnalysisManager &analyses);

/// RFC 0056 §6: whether `use` of `call` is the array of the bounds its caller
/// holds, which the passes made and the callee only reads.
[[nodiscard]] bool passesHeld(const llvm::CallBase &call, const llvm::Use &use);

/// Whether the passes leave `function` alone: a declaration, a naked
/// function, or the runtime's.
[[nodiscard]] bool skips(const llvm::Function &function);

/// RFC 0048 amendment 32: whether `pointer` is a reference that was read from
/// an object, also by a function of the library (`std::get` of a tuple): it was
/// compared where it was made, so that it refers to an object.
[[nodiscard]] bool heldReference(const ModuleContext &module,
                                 const llvm::Value &pointer);

/// RFC 0045 (GuardFast.cpp): a unit compiled as safe in the fast mode, and
/// what each of its functions is there: safe code, the standard library's
/// (or the unit's implicit members), a trusted clone (§5), or the unit's
/// other code.
enum class FastCode : std::uint8_t { None, Safe, Library, Trusted };
inline constexpr llvm::StringLiteral TrustedSuffix = ".weavec.t";
[[nodiscard]] bool fastUnit(const ModuleContext &module);
/// RFC 0048: a fast unit's safe code is checked against what it holds, not
/// the shadow.
[[nodiscard]] bool shadowless(const ModuleContext &module);
[[nodiscard]] bool fastCxxUnit(const ModuleContext &module);
[[nodiscard]] FastCode fastCodeOf(const ModuleContext &module,
                                  const llvm::Function &function);
/// §3: a release in `function` returns a typed block to its pool.
[[nodiscard]] bool typedRelease(const ModuleContext &module,
                                const llvm::Function &function);
/// Before GuardInsert: LLVM's token pass disabled, the constructor that
/// tells the runtime, and (C++) the trusted clones.
void prepareFast(ModuleContext &module, llvm::Module &ir);
/// RFC 0050 §2.4: `instruction`, a load in a fast C++ unit's safe
/// function, reads the element of a range-based `for` whose iterator is a
/// pointer.
bool rangeElement(const ModuleContext &module, const llvm::Function &function,
                  const llvm::Instruction &instruction);
/// RFC 0050 §2.3: in a fast C++ unit's safe function, a checked view made
/// from a pointer or an iterator is guarded once, as a range, where it is
/// made.
void guardMadeViews(ModuleContext &module, llvm::Function &function);
/// RFC 0074 §4: in a safe C++ function, the runtime is asked whether a node is
/// where an iterator of a list, a map or a set is read through.
void askNodes(ModuleContext &module, llvm::Function &function);
/// RFC 0048 amendment 31: guards the object of `bytes` that `pointer`, the
/// operand of the mark `marker`, says a reference is made to.
/// `orNull`, that the pointer may be null.
void guardReference(ModuleContext &module, llvm::CallInst &marker,
                    llvm::Value *pointer, std::uint64_t bytes, bool orNull);
/// RFC 0045, amendment 29: and whether a container has the element that a
/// member function needs, where the library does not ask.
void askElements(ModuleContext &module, llvm::Function &function);
/// §3: in a fast C++ unit's safe function, a reference that an untrusted
/// function of the library returns is guarded once, where it is made, if it
/// goes on: to a function, to the caller or into memory, where it is believed.
void guardPassedOn(ModuleContext &module, llvm::Function &function);
/// Amendment 13: there too, the characters that a trusted function of the
/// library is given by a pointer (`text == name`) are checked once, as a
/// string or a range, before the call; a literal is a string.
void guardTexts(ModuleContext &module, llvm::Function &function);
void cloneTrusted(ModuleContext &module, llvm::Module &ir);
/// RFC 0054, amendments 32 and 40: whether the checker says that `call`'s
/// block has no type yet, whatever Clang read in its arguments.
[[nodiscard]] bool saidUntyped(const ModuleContext &module,
                               const llvm::CallBase &call);
/// §2, in GuardExpand: the typed allocation sites' calls.
void typeAllocations(ModuleContext &module, llvm::Function &function);
/// RFC 0055 §3: the type record a fast unit's allocation call carries to
/// GuardExpand, or null; a `realloc`'s redirection passes it on.
[[nodiscard]] llvm::Value *allocationRecord(const llvm::CallBase &call);
/// §4: an access of `width` bytes at `pointer` lies inside what a believed
/// pointer covers, and so gets no guard.
[[nodiscard]] bool believedAccess(const ModuleContext &module,
                                  const llvm::Function &function,
                                  const llvm::Value *pointer,
                                  std::uint64_t width);
/// The bytes from `object` on that such a pointer covers, for accesses at an
/// offset that the optimizer bounds; 0 if it is not believed.
[[nodiscard]] std::uint64_t believedObject(const ModuleContext &module,
                                           const llvm::Function &function,
                                           const llvm::Value *object);
/// §8: whether a frame's locals may share bytes; in a fast C++ unit they
/// never do, and its untracked locals lose their lifetime markers.
[[nodiscard]] bool sharesFrames(const ModuleContext &module);
void dropUntrackedLifetimes(const ModuleContext &module,
                            llvm::Function &function,
                            llvm::ArrayRef<llvm::AllocaInst *> tracked);
/// (Y4): a safe function's pointer result is not into its own frame.
void checkResults(ModuleContext &module, llvm::Function &function);

/// RFC 0054 (GuardTypes.cpp). §1.1: the layout constant of the unit's type
/// `key` (SafeUnit::layouts), once; null for a type it has none of.
llvm::Constant *layoutGlobal(ModuleContext &module, llvm::StringRef key);
/// RFC 0045 §2 as RFC 0054 §1.2 amends it: an allocation site's record of
/// its type, `{key, cache, layout, type}`.
llvm::GlobalVariable *typeRecord(ModuleContext &module, std::uint64_t key,
                                 llvm::StringRef layoutKey);
/// Whether `call` is an array `new` (its row's `typed(take, …)` form 2),
/// which may put a cookie before its elements (GuardFast.cpp).
bool arrayNew(const llvm::CallBase &call);
/// §2.2, §3.3: a safe function's checked conversions and tagged unions'
/// accesses and tag stores, as checks.
void expandTypeMarkers(ModuleContext &module, llvm::Function &function);
/// Clang's declarations of the markers, once none is called.
void dropTypeMarkerDeclarations(const llvm::Module &ir);
/// RFC 0056 §2: reads the checker's arrival marks into `module.arrivals`
/// and removes them; first, before anything replaces a marked value.
void readArrivals(ModuleContext &module, const llvm::Module &ir);
/// In GuardExpand: each question is the runtime's call, or the bound a
/// caller held.
void expandBounds(ModuleContext &module, llvm::Module &ir);
/// §2.2: what a checked conversion gives, `__weavec.object(p, size,
/// extent)`, is one object of `size` bytes: its size, when `value` is one.
[[nodiscard]] std::optional<std::uint64_t>
checkedObject(const llvm::Value &value);
/// Amendment 22: the bytes from a checked object's start that are objects of
/// its type, as the runtime found them (at least `size`); null when `value`
/// is not one.
[[nodiscard]] llvm::Value *checkedExtent(llvm::Value &value);
/// In GuardExpand: the checked objects are their pointers again.
void dropObjects(const llvm::Module &ir);
/// §1.2: a safe function's recorded locals, pushed and popped with their
/// scopes.
void recordLocals(ModuleContext &module, llvm::Function &function);
/// §1.2: in a unit that does not pool its blocks, each allocation whose type
/// Clang inferred records it with the runtime.
void noteAllocations(ModuleContext &module, llvm::Module &ir);

} // namespace weavec::frontend::guard

#endif // WEAVEC_LIB_FRONTEND_GUARDPASSIMPL_H
