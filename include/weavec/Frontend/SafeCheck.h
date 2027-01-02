//===- SafeCheck.h - Safe C's rules and its bounds table --------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0041. The checker runs over the AST of a unit before code generation.
// It finds the safe functions (`WEAVEC_SAFE`, or every function the unit
// defines outside system headers under `-fweavec-safe`), checks each against
// Safe C's rules (§3), and reports a broken rule as a Clang error that names
// the rule (`[weavec-safe:<id>]`) with a note giving the accepted form. It
// also fills a table that the guard passes read: the safe functions, and the
// bounds that every function's declaration gives its pointer parameters and
// result (§2), whether a parameter escapes or is `lifetimebound` (§5).
//
// RFC 0042: the checker adds typed memory's rules (§3) to safe functions,
// and gives each pointer field of a C unit's structs an implicit
// `annotate("weavec.field", ...)` attribute, and each field that counts one
// an `annotate("weavec.count", ...)`, which Clang emits at every access to
// the field (`llvm.ptr.annotation`), so that the guard passes know a loaded
// pointer's bound (§5).
//
// RFC 0049: every error is also recorded as data (`SafeUnit::errors`), with
// the fixes the compiler can propose from the function it is compiling.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_FRONTEND_SAFECHECK_H
#define WEAVEC_FRONTEND_SAFECHECK_H

#include "weavec/Frontend/RuleFix.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSet.h"

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace clang {
class ASTConsumer;
class CompilerInstance;
class DiagnosticsEngine;
class FunctionDecl;
class BinaryOperator;
class CallExpr;
class DeclRefExpr;
class Expr;
class FieldDecl;
class MemberExpr;
class ParmVarDecl;
class VarDecl;
class Stmt;
class Type;
} // namespace clang

namespace weavec::core {
class LibrarySpec;
} // namespace weavec::core

namespace weavec::frontend {

/// The annotations of `resources/include/weavec.h` (§1, §2, §5), which spells
/// the same.
inline constexpr llvm::StringLiteral SafeAnnotation = "weavec.safe";
inline constexpr llvm::StringLiteral GuardedAnnotation = "weavec.guarded";
inline constexpr llvm::StringLiteral CountedByAnnotation = "weavec.counted_by";
inline constexpr llvm::StringLiteral CountedByOrNullAnnotation =
    "weavec.counted_by_or_null";
inline constexpr llvm::StringLiteral SizedByAnnotation = "weavec.sized_by";
inline constexpr llvm::StringLiteral SizedByOrNullAnnotation =
    "weavec.sized_by_or_null";
inline constexpr llvm::StringLiteral EndedByAnnotation = "weavec.ended_by";
inline constexpr llvm::StringLiteral NullTerminatedAnnotation =
    "weavec.null_terminated";
inline constexpr llvm::StringLiteral NullTerminatedOrNullAnnotation =
    "weavec.null_terminated_or_null";
inline constexpr llvm::StringLiteral EscapesAnnotation = "weavec.escapes";
/// RFC 0069: kept in a member of what another parameter points to.
inline constexpr llvm::StringLiteral KeptByAnnotation = "weavec.kept_by";
inline constexpr llvm::StringLiteral BorrowedAnnotation = "weavec.borrowed";
/// RFC 0046 §8: the function may hand the callable to another thread.
inline constexpr llvm::StringLiteral SendsAnnotation = "weavec.sends";
/// RFC 0047 §5: objects of the class are changed through pointers other
/// objects keep.
inline constexpr llvm::StringLiteral AliasedAnnotation = "weavec.aliased";
/// RFC 0048 §5.1: the checker's implicit mark on a local the passes place
/// in typed memory, followed by a space and the local's type.
inline constexpr llvm::StringLiteral PlacedAnnotation = "weavec.placed";
/// RFC 0047 §6: WEAVEC_SAFE_FILE is `_Pragma("weavec safe")`: the pragma's
/// namespace and its one word.
inline constexpr llvm::StringLiteral SafeFilePragmaNamespace = "weavec";
inline constexpr llvm::StringLiteral SafeFilePragmaWord = "safe";
/// RFC 0043 §2: the one pointer responsible for releasing its block.
inline constexpr llvm::StringLiteral OwnedAnnotation = "weavec.owned";
/// RFC 0064: on a member of a struct, that it counts the struct's owners; on a
/// parameter, that the function counts one more, for its caller.
inline constexpr llvm::StringLiteral RefcountAnnotation = "weavec.refcount";
inline constexpr llvm::StringLiteral SharesAnnotation = "weavec.shares";
/// RFC 0057 §3: `WEAVEC_FOREIGN`, on a declaration with no body: the
/// contract of a function or a global that code WeaveC did not compile
/// defines. `WEAVEC_FOREIGN_FIELD(type, field, annotations)`: a typedef,
/// never used, of the member's type with the annotations, marked with the
/// names (§3.3).
inline constexpr llvm::StringLiteral ForeignAnnotation = "weavec.foreign";
inline constexpr llvm::StringLiteral ForeignFieldAnnotation =
    "weavec.foreign_field";
/// RFC 0043 amendment: the function leaves every owner below the parameter
/// null (a destructor of a struct the caller keeps).
inline constexpr llvm::StringLiteral DropsAnnotation = "weavec.drops";
/// RFC 0066: the function releases no block below the parameter, but tables of
/// pointers.
inline constexpr llvm::StringLiteral PreservesAnnotation = "weavec.preserves";
/// RFC 0067 §4: on a parameter: the caller holds the lock of what it points
/// to; no other thread has what it points to while the function runs.
inline constexpr llvm::StringLiteral LockedAnnotation = "weavec.locked";
inline constexpr llvm::StringLiteral UnsharedAnnotation = "weavec.unshared";
/// RFC 0054 §3: a union in a struct whose members are used under a
/// comparison of the struct's field the annotation names (and, with a
/// second argument, a mask); the values of that field a member is for.
inline constexpr llvm::StringLiteral TaggedByAnnotation = "weavec.tagged_by";
inline constexpr llvm::StringLiteral WhenAnnotation = "weavec.when";
/// RFC 0054 §1.2: the checker's implicit mark on a local of a safe function
/// whose address leaves it, recorded for its scope; its one argument is the
/// index of the local's type in SafeUnit::recordedLocals.
inline constexpr llvm::StringLiteral RecordedAnnotation = "weavec.recorded";
/// RFC 0054 §2.3: the markers the checker puts in a safe function's code,
/// each `ptr <marker>(ptr, i64 index)` returning its pointer: a checked
/// conversion (SafeUnit::casts), the struct of a tagged union's member
/// access (SafeUnit::taggedAccesses), and the struct whose tag is stored
/// (SafeUnit::tagStores). GuardInsert expands them first.
inline constexpr llvm::StringLiteral CastMarker = "__weavec.cast";
inline constexpr llvm::StringLiteral MemberMarker = "__weavec.member";
inline constexpr llvm::StringLiteral TagMarker = "__weavec.tag";
/// What a checked conversion gives, until the guard passes are done with
/// it: `ptr __weavec.object(ptr returned, i64 size)`, one object of the
/// target's size.
inline constexpr llvm::StringLiteral ObjectMarker = "__weavec.object";
/// RFC 0056 §2: `ptr __weavec.arrival(ptr value, i64 arrival)`, which the
/// checker puts around each pointer a safe function reads (from a variable,
/// from memory, a call's result) while the unit's bounds are found: the
/// value itself, with the index of what the unit knows of it
/// (SafeUnit::arrivals: its element's layout and its text). GuardInsert
/// reads the marks and takes them out before anything else sees the code.
inline constexpr llvm::StringLiteral ArrivalMarker = "__weavec.arrival";
/// RFC 0056 amendment 49: the marker of a pointer that goes, as a position,
/// where no declaration of a parameter or a member says that it may be one:
/// a variable, `*end`, an element, an argument of an indirect call.
inline constexpr llvm::StringLiteral PositionMarker = "__weavec.position";
/// RFC 0056 §3 (B2), amendment 29: `ptr __weavec.extent(ptr value, i64
/// bytes)`, which the checker puts around an array a safe function converts
/// to a pointer when the array is a member (not one its struct may extend)
/// or a row of an array: the pointer, one object of `bytes`. GuardInsert
/// makes it a checked object (`__weavec.object`), so that the function's
/// accesses and the bound it passes on are the array's, not its struct's.
inline constexpr llvm::StringLiteral ExtentMarker = "__weavec.extent";
/// RFC 0048 amendment 31: `ptr __weavec.refers(ptr value, i64 bytes)`, which
/// the checker puts around the address of what a reference is made to in a
/// fast unit of Safe C++, where an index or a pointer leads there (`use(a[i])`,
/// `[&r = *p]`, `return a[i]`): who holds the reference believes it.
/// GuardInsert makes it a guard of the object, which is removed where the
/// function knows the object already.
inline constexpr llvm::StringLiteral RefersMarker = "__weavec.refers";
/// RFC 0056 amendment 74: the same of a pointer that a container keeps, or a
/// member that a function of the library assigns: it is null or points to an
/// object of that many bytes.
inline constexpr llvm::StringLiteral HoldsMarker = "__weavec.holds";
/// The same of the pointer in the place whose address it is given, which it
/// returns. Its number is that of the pointer's arrival (below 2^32), and
/// above that the bytes of the object.
inline constexpr llvm::StringLiteral PlaceMarker = "__weavec.place";

/// RFC 0043 amendment 29: `ptr __weavec.moved(ptr destination, i64 element)`,
/// which the checker puts around the destination of a `memmove` within one
/// array of owners: the call moves them, and GuardInsert clears what it leaves
/// of its source.
inline constexpr llvm::StringLiteral MovedMarker = "__weavec.moved";
/// RFC 0043 amendment 49: `ptr __weavec.starts(ptr node, i64 index)`, which
/// the checker puts around `n` in `n->next = l->head`, an assignment of a
/// link: where the rules then find that nothing is known of what it holds
/// (SafeUnit::startedLinks), GuardInsert compares it with null first
/// (`owner-leak`).
inline constexpr llvm::StringLiteral StartsMarker = "__weavec.starts";
/// RFC 0043 amendment 70: `ptr __weavec.unlinks(ptr node, i64 index, ptr
/// place)`, which the checker puts around `n` in `l->head = n->next`: where
/// the rules find that this takes `n` out of `l->head` (SafeUnit::unlinked),
/// GuardInsert compares the two first (`owner-leak`).
inline constexpr llvm::StringLiteral UnlinksMarker = "__weavec.unlinks";
/// RFC 0058 amendment 23: `ptr __weavec.given(ptr value, i64 index)`, which
/// the checker puts around `p` in `a[i] = p` and `*link = p`: where the rules
/// find that the place is an owner (SafeUnit::given), the store is a link's.
inline constexpr llvm::StringLiteral GivenMarker = "__weavec.given";
/// The metadata of such a store, until its fact is recorded.
inline constexpr llvm::StringLiteral GivenMetadata = "weavec.given";
/// RFC 0043 amendment 136: `ptr __weavec.taken(ptr element, i64 index)`, which
/// the checker puts around the place of `a[i]`, an owner that a statement
/// reads to give it on: where the rules find that the function does not look
/// at the element again (SafeUnit::takenElements), GuardInsert clears it.
inline constexpr llvm::StringLiteral TakenMarker = "__weavec.taken";
/// RFC 0067 §7: `ptr __weavec.alone(ptr global, i64 index)`, which the checker
/// puts around a global that a function names: where the rules find that no
/// other thread may run then (SafeUnit::aloneUses), the program asks the
/// runtime, before the use and after a call that is given it
/// (`use-while-shared`).
inline constexpr llvm::StringLiteral AloneMarker = "__weavec.alone";
/// RFC 0067 §5: `ptr __weavec.parts(ptr struct, i64 index)`: the parts of
/// arrays that the struct says it has (SafeUnit::lentParts), which the program
/// compares with those that running threads were lent (`overlap-while-shared`).
inline constexpr llvm::StringLiteral PartsMarker = "__weavec.parts";
/// RFC 0069 §4: `ptr __weavec.keeps(ptr argument, i64 0)`, which the checker
/// puts around an argument that a call through a pointer to a function may
/// keep, as the pointer's type says.
inline constexpr llvm::StringLiteral KeepsMarker = "__weavec.keeps";
/// RFC 0054 amendment 35: `ptr __weavec.lend(ptr member, i64 0)`, which the
/// checker puts around `&v->as.list`, an argument of a call: the union is lent
/// until the call returns. And `ptr
/// __weavec.whole(ptr object, i64 size)`, around what an assignment of a whole
/// struct with such a union (or, of size 0, a function of the C library)
/// writes: no lent union is there (`union-member`).
inline constexpr llvm::StringLiteral LendMarker = "__weavec.lend";
inline constexpr llvm::StringLiteral WholeMarker = "__weavec.whole";
/// RFC 0062: `ptr __weavec.change(ptr value, i64 index)`, which the checker
/// puts on the called function of a call, or on the pointer it releases, and
/// on a pointer that is read out of an owner's place: `SafeUnit::unfollowed`
/// says what each does.
inline constexpr llvm::StringLiteral ChangeMarker = "__weavec.change";
/// `ptr __weavec.empty(ptr place, i64 index)`, after a call that gives up the
/// block of `place`: null is stored there if the mark is needed.
inline constexpr llvm::StringLiteral EmptyMarker = "__weavec.empty";
/// RFC 0054 amendment 32: `ptr __weavec.memory(ptr pointer, i64 index)`: what
/// the use of a pointer says of memory whose type nothing records yet
/// (SafeUnit::memory): around a pointer converted to `void *`, around what a
/// library call writes bytes through a `void *` to, and around an allocation
/// that is to have no type.
inline constexpr llvm::StringLiteral MemoryMarker = "__weavec.memory";
/// RFC 0054 amendment 32: `ptr __weavec.divides(ptr pointer, i64 0)`, around a
/// pointer into bytes that a function that is not safe returns as a `void *`:
/// the block it is in is divided among objects.
inline constexpr llvm::StringLiteral DividesMarker = "__weavec.divides";
/// RFC 0056 §2: `{ptr, ptr} __weavec.bound(ptr pointer, ptr element, ptr
/// question, i64 low, i64 high)`: the question GuardSafe places for an
/// arrival whose bound is needed. `low` and `high` are the bound a safe
/// caller held for it (§6; zero: none); GuardExpand makes it the runtime's
/// call when they are zero.
inline constexpr llvm::StringLiteral BoundMarker = "__weavec.bound";

/// RFC 0042 §5: the compiler's own field annotations (not spellings a
/// program writes).
inline constexpr llvm::StringLiteral FieldAnnotation = "weavec.field";
/// How many integers it has: those of FieldBounds.
inline constexpr unsigned FieldAnnotationValues = 7;
inline constexpr llvm::StringLiteral CountAnnotation = "weavec.count";
/// RFC 0058 §4.1: the compiler's mark on a member of the structure of a
/// library owner (a pointer the library keeps to a block its object owns:
/// a container's buffer, a node's links); a store into it is a link.
inline constexpr llvm::StringLiteral LinkAnnotation = "weavec.link";
/// RFC 0058 amendment 20: the compiler's mark on a local of a class of the
/// program with a member of a library's class that holds pointers of the
/// program's (`std::pair<const User *, int>`): it stays in memory until the
/// marks are made.
inline constexpr llvm::StringLiteral HolderAnnotation = "weavec.holder";
/// RFC 0058 amendment 3: the compiler's mark on a parameter of a library
/// function that is a pointer or a reference to a class of the library,
/// which the function's template does not write as one of its type
/// parameters; a store of it is the library's own address.
inline constexpr llvm::StringLiteral LibraryObjectAnnotation =
    "weavec.library.object";
/// RFC 0058 amendment 25: the compiler's mark on the first parameter of a
/// constructor of a library's owner of one object, which is one pointer wide
/// (`std::unique_ptr` with a deleter that has no state): a pointer the
/// constructor stores, itself or in what it calls, is the owner's link.
inline constexpr llvm::StringLiteral OwnerMadeAnnotation = "weavec.owner.made";

/// What a `weavec.field` annotation says of a pointer field, in its six
/// integer arguments, in order.
struct FieldBounds {
  enum class Kind : std::uint8_t {
    /// One object of `elementSize` bytes (0: a size the unit does not know).
    Single = 1,
    /// `count` elements of `elementSize` bytes; the count is the integer of
    /// `countWidth` bytes at `countOffset` from the field, or, when
    /// `countWidth` is 0, `countOffset` itself.
    Counted = 2,
    /// A string.
    NullTerminated = 3,
  };
  static constexpr std::uint64_t OrNull = 1;
  static constexpr std::uint64_t CountSigned = 2;
  /// The field is an array of such pointers.
  static constexpr std::uint64_t Array = 4;
  /// RFC 0043 §7: the field is `WEAVEC_OWNED`; one that is neither this nor
  /// `Borrowed` is a reference, tested when a safe function loads it.
  static constexpr std::uint64_t Owner = 8;
  static constexpr std::uint64_t Borrowed = 16;
  /// RFC 0058 §4.1: the field points to an array of `WEAVEC_OWNED` pointers
  /// (`struct item *WEAVEC_OWNED *items`): a store into an element is a link.
  static constexpr std::uint64_t ElementOwner = 32;
  /// RFC 0056 amendment 49: a position (PointerBounds::position): `Single`,
  /// but not believed to point to an object.
  static constexpr std::uint64_t Position = 64;

  Kind kind = Kind::Single;
  std::int64_t elementSize = 0;
  std::int64_t countOffset = 0;
  std::int64_t countWidth = 0;
  std::uint64_t flags = 0;
  /// A single pointer to a type incomplete where the field was declared: an
  /// index into SafeUnit::pointeeSizes, whose size the end of the unit gives.
  std::int64_t pointee = 0;
  /// RFC 0056 amendment 75: an index into SafeUnit::steppedIndexes, which says
  /// at the end of the unit whether the member is a position after all.
  std::int64_t step = 0;

  bool operator==(const FieldBounds &) const = default;
};

/// What a `weavec.count` annotation says of a field that counts a pointer
/// field, in its three integer arguments: the pointer field's offset from
/// the count, the pointer's element size, and FieldBounds' flags.
struct CountBounds {
  std::int64_t pointerOffset = 0;
  std::int64_t elementSize = 1;
  std::uint64_t flags = 0;
  bool operator==(const CountBounds &) const = default;
};

/// The elements of `element` bytes that a declaration says there are: as many
/// as argument `argument` of the call, or `constant`.
struct DeclaredSize {
  int argument = -1;
  /// (A negative count is empty.)
  bool isSigned = false;
  std::uint64_t constant = 0;
  std::uint64_t element = 1;
};

/// What a declaration says about one pointer (§2).
struct PointerBounds {
  enum class Kind : std::uint8_t {
    /// Not a pointer, or a pointer the table says nothing about.
    None,
    /// One object (no annotation).
    Single,
    /// `count` elements of `elementSize` bytes.
    Counted,
    /// Up to the pointer `end`.
    Ended,
    /// Up to and with its NUL.
    NullTerminated,
  };
  Kind kind = Kind::None;
  /// Counted: the parameter that holds the count, or -1 for `constant`.
  int count = -1;
  /// Counted: the count's type is signed (a negative count is empty).
  bool countSigned = false;
  /// RFC 0057 §3.2, in a contract: the count is the integer of
  /// `pointeeWidth` bytes that parameter `countPointee` points to when the
  /// call is made (`WEAVEC_COUNTED_BY(*p)`); `count` is then -1.
  int countPointee = -1;
  unsigned pointeeWidth = 0;
  std::uint64_t constant = 0;
  /// Counted: the bytes of one element (1 for `WEAVEC_SIZED_BY`).
  std::uint64_t elementSize = 1;
  /// Single: the pointee's size, 0 when the unit does not
  /// know it (`void`, an incomplete type, a function).
  std::uint64_t pointeeSize = 0;
  /// Ended: the parameter that is the end.
  int end = -1;
  /// The pointer may be null whatever its count (`_OR_NULL`).
  bool orNull = false;
  /// A parameter: `WEAVEC_ESCAPES`, or `WEAVEC_KEPT_BY`.
  bool escapes = false;
  /// A parameter: `lifetimebound`.
  bool lifetimeBound = false;
  /// RFC 0043 §2: `WEAVEC_OWNED` (a parameter that takes its block, a
  /// result that gives one).
  bool owned = false;
  /// RFC 0063: the results for which a `WEAVEC_OWNED_IF` holds, a bit each,
  /// and, three bits on, for what the pointer points to; 0: none is said.
  std::uint8_t ownedIf = 0;
  /// RFC 0047 §1.1: a member function's result counted by a data member of
  /// its object: the integer of `memberWidth` bytes at `memberOffset` from
  /// the first argument (`this`); -1 when the count is not a member.
  std::int64_t memberOffset = -1;
  std::uint64_t memberWidth = 0;
  /// RFC 0056 amendment 49: the pointer is a position: with no declared
  /// bound, it may be where its object's elements end, and is not believed to
  /// point to one (isPositionType).
  bool position = false;
  /// RFC 0056 §6: a parameter with no declared bound that points to an
  /// object type: its function's body takes the bound a safe caller holds
  /// for it. (From the declaration alone, in every mode.)
  bool held = false;
  /// RFC 0047 amendments 3 and 17, in a checked C++ unit: a declared bound
  /// left to the pointer's guards. RFC 0056: not a pointer whose bound is
  /// found (amendment 37).
  bool guarded = false;
  /// A parameter: how many arguments of the compiled function it is, when it
  /// is not passed as a pointer to a copy. A struct of up to 16 bytes is one
  /// or two on x86-64. 0 when the checker cannot tell.
  unsigned slots = 1;

  [[nodiscard]] bool bounded() const {
    return kind == Kind::Counted || kind == Kind::Ended ||
           kind == Kind::NullTerminated;
  }
  bool operator==(const PointerBounds &) const = default;
};

/// What a function's declarations say, and whether its definition is safe.
struct FunctionBounds {
  std::vector<PointerBounds> parameters;
  PointerBounds result;
  bool safe = false;
  /// RFC 0042 §6: a declaration carries `WEAVEC_SAFE`, so the function is
  /// defined safe and its body is external.
  bool declaredTyped = false;

  /// Whether `other` gives the same bounds (whatever it says of safety).
  [[nodiscard]] bool sameBounds(const FunctionBounds &other) const {
    return parameters == other.parameters && result == other.result;
  }
};

/// RFC 0062 §2: some types of blocks, a bit each.
struct TypeSet {
  static constexpr std::uint64_t All = ~std::uint64_t{0};
  /// RFC 0068 §1: no type, but in what a block holds: an object of an aliased
  /// class (`WeavecRtHoldsAliased` in `weavec_rt.h`).
  static constexpr std::uint64_t HoldsAliased = std::uint64_t{1} << 63U;
  std::uint64_t bits = 0;
  /// And the structs, not defined in this unit, of which belong here the
  /// types of the blocks they own; all that they and those blocks hold; all
  /// that is changed through what they refer to.
  std::uint64_t owned = 0;
  std::uint64_t below = 0;
  std::uint64_t beyond = 0;

  [[nodiscard]] bool empty() const {
    return (bits | owned | below | beyond) == 0;
  }
  /// Whether it says all its types.
  [[nodiscard]] bool known() const { return (owned | below | beyond) == 0; }
  void add(const TypeSet &other) {
    bits |= other.bits;
    owned |= other.owned;
    below |= other.below;
    beyond |= other.beyond;
  }
  /// What is in both, or more.
  [[nodiscard]] TypeSet within(const TypeSet &other) const {
    if (!other.known())
      return *this;
    return known() ? TypeSet{.bits = bits & other.bits} : other;
  }
  /// Whether a type may be in both.
  [[nodiscard]] bool meets(const TypeSet &other) const {
    return known() && other.known() ? (bits & other.bits) != 0
                                    : !empty() && !other.empty();
  }
  bool operator==(const TypeSet &other) const = default;
};

/// RFC 0062 §4: the types that are both borrowed and may be released.
struct HeldTypes {
  TypeSet borrowed;
  TypeSet released;
};

class DividedMemory;

/// The unit's table (§8), filled at the end of the unit, before the guard
/// passes run.
struct SafeUnit {
  /// The number that a macro or an enumerator of the unit stands for, while
  /// the rules run.
  std::function<std::optional<std::uint64_t>(llvm::StringRef)> constantNamed;
  /// By the function's symbol.
  llvm::StringMap<FunctionBounds> functions;
  /// `-fweavec-safe-checks=full` (§7): safe functions keep their guards.
  bool full = false;
  /// RFC 0045 §1: a unit compiled as safe (`-fweavec-safe`) in the fast
  /// mode: its allocations are typed and its safe code's releases return
  /// typed blocks to their pools (§3); in C++ its believed accesses (§4)
  /// and its trusted library functions (§5) carry no guard.
  bool fast = false;
  /// A C++ unit (RFC 0044).
  bool cxx = false;
  /// RFC 0041 amendment 45: the `WEAVEC_LIFETIMEBOUND` parameters of functions
  /// of the file whose results point only into blocks that what they are given
  /// owns, by their bodies: what stays in memory of such a result is a
  /// reference, as any pointer that was read there.
  std::set<const clang::ParmVarDecl *> intoBlocks;
  /// RFC 0072 §4: the parameters, as `NAME#INDEX`, of functions that other
  /// files call that could say that they only borrow the pointers they point
  /// to.
  llvm::StringSet<> lends;
  /// RFC 0069 amendment 6 (C): the parameters of the functions that this file
  /// defines of which a function gives its caller, or keeps, only what the
  /// struct that they point to holds, and never the address of a part of it.
  llvm::DenseSet<const clang::ParmVarDecl *> onlyHeld;
  /// Of the others, those of a function that may see what one points to as
  /// bytes, and the cast: a pointer into it may be one to characters, whatever
  /// the types of its members are.
  llvm::DenseMap<const clang::ParmVarDecl *, const clang::Expr *> seenAsBytes;
  /// RFC 0045 §4, §5 (C++): the symbols of the unit's safe functions (their
  /// lambdas and the implicit members of its safe classes), of the unit's
  /// other functions, and of the library functions its safe functions call
  /// that are trusted.
  llvm::StringSet<> cxxSafe;
  llvm::StringSet<> cxxOther;
  llvm::StringSet<> cxxTrusted;
  /// RFC 0047, amendment 25: the library's functions that only this unit has
  /// (`std::sort` with one of its lambdas).
  llvm::StringSet<> cxxInternal;
  /// RFC 0050, amendment 13: those whose result is null or points to one
  /// object (`operator->`, and the `get()` of a class that has one).
  llvm::StringSet<> cxxObjects;
  /// RFC 0047 §5.1, amendment 24: the destructors of aliased classes, by
  /// symbol, and the bytes of the object that each leaves cleared: a pointer
  /// that is kept to it reads nothing that it owned.
  llvm::StringMap<std::uint64_t> clearedAtEnd;
  /// RFC 0068, amendment 5: the types whose blocks wait for a sweep, if they
  /// are released while the function, by its symbol, is running: it borrows
  /// what an aliased object owns across a call that may change the object.
  llvm::StringMap<std::uint64_t> cxxWaiting;
  /// RFC 0045 §2 (fast mode): the names of the types the unit declares in
  /// a function, which an allocation's `!alloc_token` prints without the
  /// function (two units' `struct Node` of two functions print alike), and
  /// of those the names that more than one of the unit's types has: an
  /// allocation whose type's name mentions one of the first is keyed by
  /// its unit too, and one that mentions one of the second is not typed.
  llvm::StringSet<> localTypeNames;
  llvm::StringSet<> ambiguousTypeNames;
  /// RFC 0051 §2: the symbols of every safe function the unit emits (C or
  /// C++, either mode: its lambdas, its instantiations and the implicit
  /// members of its safe classes), whose code GuardDefine defines; and
  /// whether the unit was compiled with -fweavec-safe, whose options define
  /// the rest of its code too.
  llvm::StringSet<> definedSafe;
  /// RFC 0043 amendment 216 (C): the functions of which some paths return a
  /// pointer into what a parameter owns, and others a reference: the pass marks
  /// what they return (RFC 0058).
  llvm::StringSet<> marksResult;
  /// RFC 0055 amendment 17 (C): the functions that return a `void *` which the
  /// caller owns, `xmalloc`, and for which type a call of one allocates, by the
  /// number of the call's `__weavec.change` mark.
  llvm::StringSet<> allocators;
  std::map<std::uint64_t, std::string> allocates;
  bool defined = false;
  /// RFC 0041 amendment 20: for each safe C function the unit defines whose
  /// result is a struct or a union, the offsets of its pointers (the first
  /// ones; a union's in every member): the ABI may return it in integer
  /// registers, whose types do not say.
  llvm::StringMap<std::vector<std::uint64_t>> resultPointers;
  /// RFC 0051 §5: what the unit's safe code believes of the types,
  /// functions and globals it shares with other units (Definitions.cpp);
  /// empty for a unit with no safe function.
  std::string definitionRecord;
  /// RFC 0050 §2.3: where a checked library view keeps its pointer and its
  /// count (an integer member, or `constant` elements when it has none).
  struct ViewLayout {
    std::uint64_t pointerOffset = 0;
    std::int64_t countOffset = -1;
    std::uint64_t countWidth = 0;
    std::uint64_t constant = 0;
    std::uint64_t elementSize = 1;
  };
  /// RFC 0050 §2.3: the constructors of checked views that safe code calls
  /// with a pointer or an iterator, by symbol: each view they make is
  /// guarded once, as a range, where it is made.
  llvm::StringMap<ViewLayout> viewMakers;
  /// RFC 0074 §4: what a function of a library's iterator (`operator*` of a
  /// list's) gives: the value, of `bytes` bytes, at `offset` in a node whose
  /// type has the layout `layout`.
  struct NodeRead {
    std::string layout;
    std::uint64_t offset = 0;
    std::uint64_t bytes = 0;
    /// An allocator of the program's own may put the nodes anywhere.
    bool elsewhere = false;
  };
  /// Those that safe code calls, by symbol.
  llvm::StringMap<NodeRead> nodeReads;
  /// The functions of the library that call one, where safe code calls them.
  llvm::StringSet<> nodeReaders;
  /// RFC 0045, amendment 29: a member function of the library's that needs an
  /// element, which the library's own checks do not ask for (libstdc++'s
  /// `std::list::front`, and `operator[]` of its `std::vector<bool>`).
  struct ElementAsk {
    /// A list, which begins with a link to its first node or to itself; or
    /// bits between two positions, each a pointer to a word and a bit's number.
    /// (RFC 0045 amendment 31) or bits, or elements, that a pointer to the
    /// first and their number, or the end, are kept of.
    enum class Shape : std::uint8_t { Ring, Bits, CountedBits, Range };
    Shape shape = Shape::Ring;
    /// Whether its argument has to be less than the number of elements.
    bool indexed = false;
    /// The bytes of an element of a range.
    std::uint64_t element = 0;
    std::string message;
  };
  llvm::StringMap<ElementAsk> elementAsks;
  /// §5: the bytes of what a call of `operator*` or `operator->` gives where
  /// the iterator was compared with the end, and 0 for the other calls:
  /// `FUNCTION:FILE:LINE:COLUMN:CALLEE`, in symbols.
  llvm::StringMap<std::uint64_t> elementReads;
  /// The same of `operator++`: whether the iterator is at an element; and of a
  /// function that uses the elements of a range: whether that is a range of
  /// one container (`std::find_if(v.begin(), v.end(), test)`).
  llvm::StringMap<bool> elementSteps;
  /// RFC 0050, amendment 13: a trusted library function that takes a pointer
  /// to characters: the arguments of its symbol that are the pointer and its
  /// count (none: it is a string), checked where safe code calls it.
  struct TextArgument {
    unsigned pointer = 0;
    std::optional<unsigned> count;
    /// Amendment 15: `pointer` counts from the last argument (which is 1), and
    /// the argument may be the address of the pointer.
    bool fromLast = false;
    bool indirect = false;
  };
  llvm::StringMap<std::vector<TextArgument>> texts;
  /// RFC 0050, amendment 14: the trusted library functions whose result is a
  /// text that their object keeps terminated (`std::string::c_str`), by symbol.
  llvm::StringSet<> givenTexts;
  /// RFC 0050 §2.4: the hidden iterator's calls of the range-based `for`s of
  /// safe functions over an array, a library container or a checked view,
  /// as `<file>:<line>:<column>:<symbol>` (the file's name, the loop's
  /// colon), and the loops whose iterator is a pointer, as `<function's
  /// symbol>:<file>:<line>:<column>` (each instance of a template apart).
  llvm::StringSet<> rangeLoops;
  /// RFC 0050 §2.5: the C++ library's own checks are on (libc++'s
  /// hardening mode is `fast`, `extensive` or `debug`, or libstdc++'s
  /// assertions are defined):
  /// without them no library function is trusted.
  bool hardened = true;
  /// RFC 0042 §5: the guard passes run, which read the fields' annotations.
  bool annotates = false;
  /// RFC 0047 §7: `-fweavec-safe-survey`.
  bool survey = false;
  /// RFC 0059 §4: `weavec check` runs the compile: what the errors say is
  /// recorded, not printed, and so are the unit's files and its record.
  bool check = false;
  /// RFC 0047 §6: the files that say WEAVEC_SAFE_FILE (by the hash of
  /// their FileID), and the offset where they say it.
  std::map<unsigned, unsigned> safeFiles;
  /// Whether the unit's own source is one.
  bool safeSource = false;
  /// RFC 0041 amendment 29: a function that reads arguments by a format its
  /// callers give, and has no attribute that says so: what Clang said, where
  /// (a location of the unit's).
  struct MissingFormat {
    const clang::FunctionDecl *function = nullptr;
    unsigned at = 0;
    /// `format(printf, 2, 3)`, and its numbers.
    std::string attribute;
    unsigned format = 0;
    unsigned first = 0;
  };
  std::vector<MissingFormat> missingFormats;
  /// RFC 0042 §10: each function the unit defines outside system headers,
  /// its tier (`safe`, `guarded`, `unsafe`; RFC 0043 amendment 17:
  /// `unsettled`), file and line.
  struct Definition {
    std::string name;
    std::string tier;
    std::string file;
    unsigned line = 0;
    /// RFC 0043 §11: a parameter or the result is `WEAVEC_OWNED`.
    bool owns = false;
    /// RFC 0046 §12: thread starts, lock or guard objects used, and a
    /// WEAVEC_SENDS parameter.
    unsigned starts = 0;
    bool locks = false;
    bool sends = false;
    /// RFC 0051 §8: the signal handlers the function registers (the
    /// table's `handler` rows), what the audit lists of code that is not
    /// safe.
    unsigned handlers = 0;
    /// RFC 0054 §4: a function that is not safe whose body only makes a
    /// conversion safe code now checks and calls (an adapter of a `void *`
    /// context): the audit lists it as one that can be safe.
    bool adapter = false;
  };
  std::vector<Definition> definitions;
  /// RFC 0043 §11: each pointer field of the structs the unit defines
  /// outside system headers, and its kind: `owner`, `reference` or
  /// `borrowed`.
  struct Field {
    std::string record;
    std::string field;
    std::string kind;
    std::string file;
    unsigned line = 0;
    /// RFC 0046 §12: for `kind` `class`.
    bool sendable = false;
    bool shareable = false;
  };
  std::vector<Field> fields;
  /// RFC 0043 §9: a global owner that a safe function reads in place.
  struct InPlace {
    std::string function;
    std::string global;
    std::string file;
    unsigned line = 0;
  };
  std::vector<InPlace> inPlace;
  /// RFC 0049 §1: every rule error, printed or (under the survey) not.
  std::vector<RuleError> errors;
  /// RFC 0049 §5: the declarations other units want facts about (by their
  /// keys), and what this unit's evidence says of those it sees.
  std::vector<std::string> wants;
  std::vector<RuleFix> evidence;
  /// RFC 0049 §6: the project's files the unit read.
  std::vector<ReadFile> files;
  /// FieldBounds::pointee's sizes (0: still incomplete), by index - 1.
  std::vector<std::uint64_t> pointeeSizes;
  /// RFC 0056 amendment 75: the members, as their structs were written, that
  /// the code beside the struct steps, sets by arithmetic or compares with such
  /// a member: they may be where an array ends.
  llvm::DenseSet<const clang::FieldDecl *> steppedMembers;
  /// Whether the member with FieldBounds::step `index + 1` is one.
  std::vector<bool> steppedIndexes;
  /// The members of a checked C++ unit that its functions use, whose code is
  /// made before all of the unit was read, and which are such.
  std::vector<const clang::FieldDecl *> storedMembers;
  std::vector<bool> storedPositions;

  /// RFC 0054 §1.1: a type's layout, by the name Clang's allocation tokens
  /// give the type (`clang::infer_alloc::getAllocTokenMetadata`).
  struct TypeLayout {
    /// The type's name, size and the offsets of its pointers, hashed.
    std::uint64_t identity = 0;
    std::uint64_t size = 0;
    /// RFC 0062 §2: the types that a block of it holds, by value.
    std::uint64_t holds = TypeSet::All ^ TypeSet::HoldsAliased;
    /// 1: plain (no pointer, no `bool`); 2: a scalar.
    std::uint32_t flags = 0;
    /// As a report names it (`struct circle`).
    std::string display;
    struct Part {
      std::uint64_t identity = 0;
      std::uint32_t offset = 0;
      std::uint32_t stride = 0;
      std::uint32_t elements = 0;
      std::uint32_t flags = 0;
    };
    std::vector<Part> parts;
  };
  llvm::StringMap<TypeLayout> layouts;
  /// RFC 0054 §2: each checked conversion of the unit's safe code, by the
  /// index its marker carries.
  struct CheckedCast {
    /// The target's layout (a key of `layouts`).
    std::string type;
    /// The marker's pointer less `delta` is the target object's start (a
    /// base's offset in it).
    std::uint64_t delta = 0;
    /// A class with virtual functions: its vtable's type information is
    /// compared first (the mangled names of the two classes' type
    /// information, the target's and the source's).
    bool polymorphic = false;
    std::string derivedInfo;
    std::string baseInfo;
    /// Amendment 51: what is converted is a call's result, whose declaration
    /// says its size: argument `argument` of `arguments`, or a constant.
    std::optional<DeclaredSize> size;
    unsigned arguments = 0;
    /// Amendment 58: it is a new block, of a size that the call was given and
    /// that may be 0: an array of no elements.
    bool mayBeEmpty = false;
  };
  std::vector<CheckedCast> casts;
  /// RFC 0043 amendment 49: each member that a `__weavec.starts` mark names,
  /// and whether it is compared; `starts`, the member expressions that the
  /// rules found to need it.
  struct StartedLink {
    std::string member;
    std::uint64_t offset = 0;
    bool compared = false;
    /// Amendment 117: the local, as written, whose block is released with it.
    std::string released;
    /// Amendment 280: compared only where one of the links at these offsets is
    /// not null.
    // NOLINTNEXTLINE(readability-redundant-member-init): designated init
    std::vector<std::uint64_t> with = {};
    /// RFC 0064 §2: the bytes of the member, if it counts the owners of the
    /// block that is released, and is compared with one.
    unsigned count = 0;
    /// Amendment 372: compared where a loop that empties its object ends.
    bool drained = false;
  };
  std::vector<StartedLink> startedLinks;
  std::vector<const clang::Expr *> starts;
  /// Amendment 372: the conditions of those loops that need the comparison.
  std::vector<const clang::Expr *> drained;
  std::vector<std::pair<const clang::CallExpr *, const clang::FieldDecl *>>
      dropped;
  /// Amendment 280: `call` releases a node of which the function gave one of
  /// the links `link` and `with` away: they are not both there. Not `needed`:
  /// a path on which one of them is null.
  struct EitherLink {
    const clang::CallExpr *call = nullptr;
    const clang::FieldDecl *link = nullptr;
    const clang::FieldDecl *with = nullptr;
    bool needed = true;

    bool operator==(const EitherLink &) const = default;
  };
  std::vector<EitherLink> either;
  /// Amendment 70: the same for `__weavec.unlinks`: the place and the node, as
  /// written; `unlinks`, the assignments that need the comparison.
  struct Unlinked {
    std::string place;
    std::string node;
    bool compared = false;
  };
  std::vector<Unlinked> unlinked;
  /// Amendment 29: the same for `__weavec.moved`: the size of an element, and
  /// whether the first one written was released, which a `memmove` of no
  /// elements leaves; `closes`, the calls that the rules found to be such.
  struct MovedElements {
    std::uint64_t size = 0;
    bool released = false;
  };
  std::vector<MovedElements> movedElements;
  /// RFC 0054 amendment 32: the same for `__weavec.memory`.
  struct Memory {
    enum class Kind : std::uint8_t {
      /// A pointer to `layout` becomes a `void *`.
      Opens,
      /// A call writes bytes there: of any value; those another argument
      /// points to, an object of `layout` if the call names one; the object's
      /// own elements in another order; or zero.
      Text,
      Copies,
      Permutes,
      Zeroes,
      /// An allocation that is to have no type.
      Untyped,
      /// Amendment 40: a new block, whose size says nothing of `layout`, is to
      /// be one, which other structs begin with.
      Begins,
    };
    Kind kind = Kind::Opens;
    std::string layout;
  };
  std::vector<Memory> memory;
  /// Amendment 32: the C unit's memory that is given out as bytes.
  std::shared_ptr<DividedMemory> divided;
  /// The layout of `char`, by its key, once a call writes such bytes.
  std::string textLayout;
  std::vector<const clang::CallExpr *> closes;
  /// Amendment 136: the same for `__weavec.taken`; `takes`, the elements that
  /// the rules found to be given away.
  enum class Taken : std::uint8_t {
    No,
    /// Cleared once it was read: `a[w++] = a[r];` may put it back.
    Read,
    /// Cleared once it was stored: a local has the block that was there.
    Stored,
    /// The mark is on the address of an owner whose block was given up, or of
    /// a struct that holds such ones, which a call is given to fill it again:
    /// cleared before the call.
    Filled,
  };
  struct TakenElement {
    std::uint64_t size = 0;
    Taken taken = Taken::No;
    /// Stored by a later assignment, whose mark in `given` this is, plus one:
    /// `last = a[n - 1]; a[0] = last;`.
    std::size_t after = 0;
    /// Of a struct that is `Filled`, where the owners are that are cleared.
    std::vector<std::uint64_t> owners;
  };
  std::vector<TakenElement> takenElements;
  struct Takes {
    const clang::Expr *element = nullptr;
    Taken how = Taken::No;
    const clang::BinaryOperator *after = nullptr;
    /// Where the owner is in a struct whose address `element` is.
    std::optional<std::uint64_t> offset = std::nullopt;

    bool operator==(const Takes &) const = default;
  };
  std::vector<Takes> takes;
  std::vector<const clang::BinaryOperator *> unlinks;
  /// RFC 0058 amendment 23: for each `__weavec.given` mark, whether the place
  /// is an owner; `gives`, the assignments that the rules found to be such.
  std::vector<std::uint8_t> given;
  std::vector<const clang::BinaryOperator *> gives;
  /// RFC 0062: what a `__weavec.change` mark names. Nothing held nor
  /// `kept`: the mark is taken out.
  struct Unfollowed {
    /// What is held while the call runs, whatever releases it (each: what is
    /// borrowed, as far as it is of the types that the call may release so),
    /// and what is held if a global leads to it.
    std::vector<HeldTypes> held;
    TypeSet globals;
    /// §5: the pointer's block is kept from reuse, or the place emptied.
    bool kept = false;

    void hold(const TypeSet &borrowed, const TypeSet &released);
  };
  std::vector<Unfollowed> unfollowed;
  /// §4: the types that the unit's globals lead to, and what the structs that
  /// it defines hold, own and refer to, for the units that do not.
  TypeSet globals;
  struct Leads {
    std::uint64_t type = 0;
    TypeSet owned;
    TypeSet below;
    TypeSet beyond;
  };
  std::vector<Leads> leads;
  /// RFC 0062 §5: `cause` gave up the block of a place that still holds the
  /// pointer, to a `pointee`, when `call` runs (null: when something is read
  /// by a path the rules do not follow). `whole`: `cause` took it whatever it
  /// returned, by the place's own name.
  struct LeftPlace {
    const clang::Stmt *cause = nullptr;
    const clang::CallExpr *call = nullptr;
    const clang::Type *pointee = nullptr;
    bool whole = false;
  };
  std::vector<LeftPlace> left;
  /// RFC 0056 §9: `-fweavec-safe-bounds=found` (the default): a pointer
  /// with no declared bound is bounded by what the runtime's records show
  /// where a safe function indexes or steps it; `declared` (false) keeps
  /// `index-single` and `call-args` for it.
  bool foundBounds = true;
  /// RFC 0067: a function of the unit starts a thread.
  bool startsThreads = false;
  /// RFC 0056 §2: what a `__weavec.arrival` mark names: the layout of the
  /// pointer's element (a key of `layouts`) and the text of the expression
  /// (`p`, `b->data`), which a report and the statistics print.
  struct Arrival {
    std::string layout;
    std::string text;
    /// Where the declaration the pointer is read from is (`<file>:<line>:
    /// <column>`, as a `FoundBound` gives it), for the remark to say what
    /// the list proposes; empty when it is read from none.
    // A designated initializer may leave it out.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::string declared = {};
    /// Amendment 49: the pointer may be a position (isPositionType).
    bool position = false;
    /// Amendment 74: the pointer, to a struct, is read from a place that no
    /// declaration of the program says it of, and may be where an array ends
    /// (PointerPlaces::mayEnd); `inside`, which may be inside an object.
    bool unsaid = false;
    bool inside = false;
    /// Amendment 75: read from the member `member - 1` of `storedMembers`,
    /// which says at the unit's end whether it is `unsaid`.
    std::uint64_t member = 0;
  };
  std::vector<Arrival> arrivals;
  /// RFC 0056 §8: the declarations with no bound whose bound a safe
  /// function needs, each with the functions that need it and the fixes
  /// the evidence proposes (what `-fweavec-safe-bounds=declared` reports
  /// as errors).
  std::vector<FoundBound> boundsFound;
  /// RFC 0057 §4.1: the unit's contracts as rows, which the passes read
  /// before the table's (null when it declares none), and each contract by
  /// its row's name (the function's symbol as the IR names it, without
  /// Darwin's variant suffix) with where it is declared.
  std::shared_ptr<const core::LibrarySpec> contractRows;
  /// The functions of the program, which another unit defines, whose names
  /// the library table has too (`int stat(struct sample *s, int x)`): their
  /// calls are no library calls.
  llvm::StringSet<> ownFunctions;
  struct Contract {
    std::string file;
    unsigned line = 0;
    unsigned column = 0;
    std::string row;
  };
  llvm::StringMap<Contract> contracts;
  /// RFC 0057 §9: what the unit calls that it does not define.
  std::vector<ForeignFunction> foreign;
  std::vector<ForeignUse> expects;
  std::vector<ForeignUse> uncrossed;
  /// RFC 0067 §7: of the functions other units can call, and of those that a
  /// thread starts with (`started`): what they, and the functions of this unit
  /// that they call, call elsewhere, and the globals they use that are not safe
  /// to share.
  struct ThreadReach {
    std::string name;
    std::string place;
    bool started = false;
    std::vector<std::string> calls;
    struct Use {
      std::string message;
      std::string place;
      /// A global that other files can name and that is only read here: it is
      /// wrong only if one of them keeps its address (`threadKept`).
      std::string global;
    };
    std::vector<Use> uses;
    /// The types whose objects it changes (`global`), each with the place, and
    /// the function (`message`).
    std::vector<Use> changes;
  };
  std::vector<ThreadReach> threadReach;
  std::vector<ThreadReach::Use> threadKept;
  /// RFC 0067 amendment 23, of the structs that a header declares, for the link
  /// to compare with other units: the members that the unit changes where
  /// threads may have the object, those that it reads without their lock, and
  /// the structs with no lock whose objects its threads share.
  struct ThreadMember {
    std::string subject;
    /// `job.id`, or `job`.
    std::string key;
    std::string place;
    std::string message;
  };
  std::vector<ThreadMember> memberChanges;
  std::vector<ThreadMember> memberReads;
  std::vector<ThreadMember> sharedStructs;
  /// Amendment 28: the structs that the unit only names and that its threads
  /// share; and those that functions of the unit take, for others to call, and
  /// that are not safe to share.
  std::vector<ThreadMember> assumedStructs;
  std::vector<ThreadMember> unsharedStructs;
  /// Amendment 30, of the blocks that go to threads as `void *`: where one of a
  /// type that is not safe to send becomes one (`key`: where it goes;
  /// `subject`: the place of the member that cannot go), from what to what it
  /// goes (`key` to `subject`), and the members that threads take one from.
  std::vector<ThreadMember> erasedGiven;
  std::vector<ThreadMember> erasedMoves;
  std::vector<ThreadMember> erasedTaken;
  /// Amendment 31: the types (`subject`) that threads read below what they are
  /// given, or below what goes to `key`.
  std::vector<ThreadMember> threadReads;
  /// RFC 0046, amendment 49: the C++ classes whose derived classes the unit
  /// took to be safe to send to a thread or to share (`subject`: the rule), and
  /// those that it derives from one and that are not.
  std::vector<ThreadMember> reliedClasses;
  std::vector<ThreadMember> unfitClasses;
  /// Amendment 73: of the classes that the unit defines (by their names), what
  /// two threads may not do with an object, for units that only name them: the
  /// number of each such fact, and the member that is the reason.
  std::map<std::string, std::string> unfitParts;
  /// §7: what safe code asks when it runs: that no other thread does, where it
  /// changes a global that threads read (`changed`), or uses one that a lock
  /// guards without it. By the index of an `__weavec.alone` mark; `alone`, the
  /// uses that the rules found to need it.
  struct AloneUse {
    std::string text;
    bool asked = false;
  };
  std::vector<AloneUse> aloneUses;
  std::vector<std::pair<const clang::DeclRefExpr *, std::string>> alone;
  /// The globals that a lock of the file guards, each by one of its uses.
  std::map<const clang::VarDecl *, std::vector<const clang::DeclRefExpr *>>
      lockGuards;
  /// §5: a pointer in a struct that a thread is given, and how much of what it
  /// points to it says it reaches: the bytes from `offset` on in the struct.
  struct LentPart {
    std::string name;
    std::uint64_t offset = 0;
    /// The member that has the count (or the end, if `ended`); -1: `constant`.
    std::int64_t countOffset = -1;
    unsigned countWidth = 0;
    bool countSigned = false;
    bool ended = false;
    std::uint64_t constant = 1;
    std::uint64_t elementSize = 0;
    bool writes = false;
  };
  /// What the program compares with the parts of the threads that run: the
  /// parts that it lends to a thread it `starts`, or passes to a function.
  struct LentParts {
    std::vector<LentPart> parts;
    bool starts = false;
  };
  struct Lent {
    const clang::CallExpr *call = nullptr;
    unsigned index = 0;
    LentParts parts;
  };
  std::vector<Lent> lent;
  /// The same, by the index of an `__weavec.parts` mark.
  std::vector<LentParts> lentParts;
  /// §5: the functions threads start with that take a number for what they are
  /// given (`(void *)(intptr_t)index`), and those whose result is only read as
  /// one.
  std::set<const clang::FunctionDecl *> takesNumber;
  std::set<const clang::FunctionDecl *> givesNumber;
  /// §6: the functions threads start with that borrow what they are given.
  llvm::StringSet<> threadBorrows;
  std::vector<ForeignUse> unchecked;
  /// The globals the unit defines that other units can name (their
  /// symbols): the audit finds another unit's `expects` among them.
  std::vector<std::string> definedGlobals;
  /// RFC 0054 §3: each access of a tagged union's member in safe code.
  struct TaggedAccess {
    /// The tag's offset in its struct, its width in bytes, its mask.
    std::uint64_t tagOffset = 0;
    unsigned tagWidth = 0;
    std::uint64_t mask = ~std::uint64_t{0};
    std::vector<std::uint64_t> values;
    std::string member;
    std::string tag;
    bool write = false;
  };
  std::vector<TaggedAccess> taggedAccesses;
  /// RFC 0054 §3.3: each store of a tag in safe code, which clears its
  /// unions when the value changes.
  struct TagStore {
    std::uint64_t tagOffset = 0;
    unsigned tagWidth = 0;
    /// Each union it is the tag of (amendment 26).
    struct Union {
      std::uint64_t mask = ~std::uint64_t{0};
      std::uint64_t offset = 0;
      std::uint64_t size = 0;
      /// Its bytes can be a pointer: a call may be lent it (amendment 35).
      bool lendable = false;
    };
    std::vector<Union> unions;
  };
  std::vector<TagStore> tagStores;
  /// RFC 0054 §1.2: the layouts of the unit's globals, by symbol, and of
  /// its recorded locals, by their mark's index.
  llvm::StringMap<std::string> globalTypes;
  std::vector<std::string> recordedLocals;
  /// The allocated types an array `new` puts a cookie before (the C++
  /// ABI's: a destructor, or a usual `operator delete[]` that takes the
  /// size): such a block records no type, since its elements do not begin
  /// it.
  llvm::StringSet<> cookieTypes;

  /// Whether `name` is a safe function defined in the unit.
  [[nodiscard]] bool isSafe(llvm::StringRef name) const {
    const auto found = functions.find(name);
    return found != functions.end() && found->second.safe;
  }
  /// The table's entry for `name`, or null.
  [[nodiscard]] const FunctionBounds *find(llvm::StringRef name) const {
    const auto found = functions.find(name);
    return found == functions.end() ? nullptr : &found->second;
  }
};

/// The checker: a consumer to run before code generation. With `unitSafe`
/// (`-fweavec-safe`) every function the unit defines outside system headers
/// is safe unless marked `WEAVEC_GUARDED` or unsafe (RFC 0041, RFC 0042,
/// RFC 0043).
[[nodiscard]] std::unique_ptr<clang::ASTConsumer>
createSafeChecker(clang::CompilerInstance &compiler,
                  std::shared_ptr<SafeUnit> out, bool unitSafe);

/// RFC 0047 §6: registers the handler of `#pragma weavec safe`, which
/// WEAVEC_SAFE_FILE expands to, on the compiler's preprocessor.
void addSafeFilePragma(const clang::CompilerInstance &compiler,
                       std::shared_ptr<SafeUnit> unit);

/// RFC 0041 amendment 41: from here on, a name that begins as an annotation
/// does, stands where one goes and is no macro ends the compile, with the
/// annotation that was meant.
void watchAnnotations(const clang::CompilerInstance &compiler);
/// Whether `message` is its error of an annotation that says nothing where it
/// is (RFC 0041 amendment 42), which `weavec fix` moves.
bool saysPlace(llvm::StringRef message);

/// RFC 0041 amendment 29: from here on, what Clang says of a function that
/// takes a format and does not declare it goes to `unit`, for the rule
/// `variadic` to report with its fix.
void collectMissingFormats(clang::DiagnosticsEngine &diagnostics,
                           SafeUnit &unit);

} // namespace weavec::frontend

#endif // WEAVEC_FRONTEND_SAFECHECK_H
