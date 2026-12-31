//===- LibrarySpec.h - The C library table of the guards --------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0036 §6: one declarative table, `lib/Core/LibrarySpec.txt`, states what
// the guards need of each C library, POSIX and platform function: which
// pointer arguments the call reads or writes and how many bytes, whether
// null is allowed, which arguments must not overlap, how a format reads its
// arguments, the runtime's checked version that replaces the call, and the
// fortified aliases with their object-size argument.
//
// CMake embeds the text in the library; `LibrarySpec::shipped()` parses it
// once on first use. `LibrarySpec::parse` parses any text in the same syntax
// (tests). The syntax and its meaning are documented at the top of
// `LibrarySpec.txt`.
//
// Which calls a row governs: a direct call whose callee's name is the row's
// name, `__builtin_<name>`, or one of the row's `chk` aliases (with the
// alias's arguments remapped onto the row's), provided the unit does not
// define a function of that name (the guard pass's check).
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_CORE_LIBRARYSPEC_H
#define WEAVEC_CORE_LIBRARYSPEC_H

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace weavec::core {

/// A small expression over a call's arguments:
///
///   term ::= INT | 'a' N | '*a' N | 'strlen(a' N ')' | 'a' N '-' 'a' N
///          | term '*' term | term '+' term | term '-' INT | term '/' INT
///          | 'min(' term ',' term ')' | '(' term ')'
///
/// `*` and `/` bind tighter than `+` and `-`; all associate to the left.
/// `strlen(aN)` counts the elements of argument N's string before its
/// terminator; inside `min(t, …)` it is the bounded length `strnlen(aN, t)`
/// and requires no terminator within `t` elements. `*aN` (RFC 0057 §4.2) is
/// the unsigned integer argument N points to when the call is made, of the
/// width the parameter's `bytes(W)` gives (zero when the argument is null).
/// `aE-aS` (RFC 0057 amendment 4) is the bytes from pointer argument S to
/// pointer argument E; an end before its start is more than any object has.
/// Terms are mathematical integers.
struct LibTerm {
  enum class Kind : std::uint8_t {
    Constant,     ///< `value`
    Argument,     ///< `a<arg>`
    StringLength, ///< `strlen(a<arg>)`
    Product,      ///< `operands[0] * operands[1]`
    Sum,          ///< `operands[0] + operands[1]`
    Difference,   ///< `operands[0] - value`
    Min,          ///< `min(operands[0], operands[1])`
    Quotient,     ///< `operands[0] / value`, rounded down
    Pointee,      ///< `*a<arg>`
    Distance, ///< `a<arg> - a<value>`: the bytes from one pointer to another
  };
  Kind kind = Kind::Constant;
  std::int64_t value = 0;
  std::uint8_t arg = 0;
  // NOLINTNEXTLINE(readability-redundant-member-init): designated-init default
  std::vector<LibTerm> operands = {};

  [[nodiscard]] static LibTerm constant(std::int64_t value);
  [[nodiscard]] static LibTerm argument(unsigned index);
  [[nodiscard]] static LibTerm stringLength(unsigned index);
  [[nodiscard]] static LibTerm pointee(unsigned index);
  /// RFC 0057 amendment 4: the bytes from pointer argument `start` to
  /// pointer argument `end`.
  [[nodiscard]] static LibTerm distance(unsigned end, unsigned start);
  [[nodiscard]] static LibTerm product(LibTerm left, LibTerm right);
  [[nodiscard]] static LibTerm sum(LibTerm left, LibTerm right);
  [[nodiscard]] static LibTerm difference(LibTerm left, std::int64_t right);
  [[nodiscard]] static LibTerm min(LibTerm left, LibTerm right);
  [[nodiscard]] static LibTerm quotient(LibTerm left, std::int64_t divisor);

  /// The canonical spelling, which `parse` reads back to an equal term.
  [[nodiscard]] std::string str() const;
  /// Parses a whole term; `std::nullopt` with `error` set otherwise.
  [[nodiscard]] static std::optional<LibTerm> parse(std::string_view text,
                                                    std::string &error);

  /// Known values for the leaves of a term; an empty function or a
  /// `std::nullopt` answer makes the leaf unknown.
  struct Values {
    std::function<std::optional<std::int64_t>(unsigned)> argument;
    std::function<std::optional<std::int64_t>(unsigned)> stringLength;
    // A designated initializer may leave it out.
    // NOLINTNEXTLINE(readability-redundant-member-init)
    std::function<std::optional<std::int64_t>(unsigned)> pointee = {};
  };
  /// Evaluates the term, or `std::nullopt` when a leaf is unknown or the
  /// value leaves the range of `std::int64_t`.
  [[nodiscard]] std::optional<std::int64_t>
  evaluate(const Values &values) const;

  friend bool operator==(const LibTerm &, const LibTerm &) = default;
};

/// `disjoint(first, second, length)`: the first `length` bytes behind the
/// two arguments must not overlap (`memcpy`, `strcpy`).
struct LibDisjoint {
  std::uint8_t first = 0;
  std::uint8_t second = 0;
  LibTerm length;

  friend bool operator==(const LibDisjoint &, const LibDisjoint &) = default;
};

/// `wrapper(name)`: the runtime's checked `__weavec_rt_<name>` replaces the
/// call. It takes the call's arguments and the site (first when the call is
/// variadic, last otherwise) and checks what the call reads and writes as
/// it runs. A C row's wrapper is named after it (RFC 0040 §5.5: a
/// release's, after it and `_at`); a C++ row's (a mangled name) by the name
/// given.
struct LibWrapper {
  std::string name;
  /// `wrapper(name, limit)`: the wrapper takes the limit of the array field
  /// its first written argument names (RFC 0037 §10) before the site, as a
  /// fortified form's object size, though no fortified form passes one: a
  /// call that writes a buffer its caller gives without a size (`gcvt`).
  bool limit = false;

  friend bool operator==(const LibWrapper &, const LibWrapper &) = default;
};

/// RFC 0067 §1: what a C function does with the lock, or the thread, that an
/// argument names: `locks(aN)` and `trylocks(aN)`, each with `, shared` for a
/// lock that several readers may hold, `unlocks(aN)`, `waits(aN)` (it gives
/// the lock back and takes it again), `makeslock(aN)` (it initializes or
/// destroys it), `joins(aN)`, `detaches(aN)`, `quits(aN)` (the
/// calling thread ends, and returns it), and `once(aN)` (of the calls with
/// that argument, the first calls the row's function, and the others wait).
struct LibThread {
  enum class Does : std::uint8_t {
    Locks,
    TryLocks,
    Unlocks,
    Waits,
    MakesLock,
    Joins,
    Detaches,
    Quits,
    Once,
  };
  Does does = Does::Locks;
  unsigned argument = 0;
  bool shared = false;
  /// `joins(aH, aR)`: where the pointer goes that the thread's function
  /// returned.
  std::optional<unsigned> result = std::nullopt;

  friend bool operator==(const LibThread &, const LibThread &) = default;
};

/// RFC 0067 §1: `spawns(aH, aF, aG)`: the call fills the handle that argument
/// H points to with a thread that calls argument F with argument G.
struct LibSpawn {
  unsigned handle = 0;
  unsigned function = 0;
  unsigned argument = 0;

  friend bool operator==(const LibSpawn &, const LibSpawn &) = default;
};

/// The `printf(f, v)` / `scanf(f, v)` clause.
struct LibFormat {
  enum class Kind : std::uint8_t { Printf, Scanf };
  Kind kind = Kind::Printf;
  /// The format argument.
  std::uint8_t format = 0;
  /// The first variadic argument; for a `v…` function (`vprintf`), whose
  /// row is not variadic, the `va_list` argument.
  std::uint8_t first = 0;
  /// True when `first` is a `va_list` (the row is not variadic): the
  /// conversions cannot be matched against the arguments.
  bool vaList = false;

  friend bool operator==(const LibFormat &, const LibFormat &) = default;
};

/// One parameter of a row.
struct LibraryParam {
  enum class Type : std::uint8_t { Int, Pointer, Function, Other };
  Type type = Type::Int;
  /// What the call does to the bytes behind a pointer.
  enum class Access : std::uint8_t { None, Read, Write, ReadWrite };
  Access access = Access::None;
  /// Bytes the call accesses behind the pointer. Without `bytes`, `count`
  /// or `string`, its first byte is guarded.
  std::optional<LibTerm> bytes;
  /// `wchar_t` elements the call accesses (wide rows).
  std::optional<LibTerm> count;
  /// The pointee holds a terminated string.
  bool string = false;
  /// `scan(t)` (RFC 0038 §2): the call reads from the pointer up to the
  /// element where it stopped, which its result says (a pointer result
  /// stopped at `result - pointer`, an integer result at `result`), and `t`
  /// elements from there (`scan` alone is `scan(1)`). A null result means
  /// it did not stop early: the extent is then `bytes`, `count` or the
  /// string. The argument is guarded after the call.
  std::optional<LibTerm> scan;
  enum class Null : std::uint8_t { Forbidden, Allowed, AllowedIfZero };
  Null null = Null::Forbidden;
  /// AllowedIfZero: null is allowed when this term is zero.
  std::optional<LibTerm> zeroTerm;
  /// `release`, `realloc`: the allocator validates the pointer.
  enum class Effect : std::uint8_t { Borrow, Release, Realloc };
  Effect effect = Effect::Borrow;
  /// `owner` (RFC 0043 §2): the pointer points to a place the call stores
  /// an owner in (`asprintf`'s first argument).
  bool owner = false;
  /// `owner(== 0)` (RFC 0043 amendment 166): the results with which it does,
  /// compared with zero (`== 0`, `>= 0`, `!= 0`); empty for all.
  // NOLINTNEXTLINE(readability-redundant-member-init): designated-init default
  std::string ownerWith = {};
  /// `owner(== 0, NAME)`: `NAME` releases the block, as in `releasedBy`.
  // NOLINTNEXTLINE(readability-redundant-member-init): designated-init default
  std::string releasedBy = {};
  /// `kept` (RFC 0057 §4.2): the callee keeps the pointer past its return
  /// (`WEAVEC_ESCAPES` to the rules).
  bool kept = false;
  /// `handle` (RFC 0057 §4.2): the access of a pointer through which the
  /// callee is given no byte of the caller's (a `FILE *`, a pointer to an
  /// incomplete type). Its `access` is `None` and null is allowed.
  bool handle = false;
  /// `into(aN)`: the pointer the call stores behind this one points into
  /// what argument N points to (`strtol`'s end pointer).
  std::optional<std::uint8_t> into;

  friend bool operator==(const LibraryParam &, const LibraryParam &) = default;
};

/// A fortified alias.
struct LibraryChk {
  /// `__builtin___memcpy_chk`, `__memcpy_chk`.
  std::string name;
  /// For each alias argument, the row's argument index, or -1 (dropped:
  /// a flag, or the object size). Alias arguments beyond the list continue
  /// from the last mapped index (variadic rows only).
  // NOLINTNEXTLINE(readability-redundant-member-init): designated-init default
  std::vector<std::int8_t> argumentOf = {};
  /// The alias argument that carries the size of the object the row
  /// writes (`size`), or -1.
  int sizeArgument = -1;

  friend bool operator==(const LibraryChk &, const LibraryChk &) = default;
};

/// `ptr:table(M, N)`: the bytes a table's pointer may be indexed over.
struct LibTable {
  std::uint32_t below = 0;
  std::uint32_t from = 0;

  friend bool operator==(const LibTable &, const LibTable &) = default;
};

/// One row of the table.
struct LibraryEntry {
  std::string name;
  // NOLINTNEXTLINE(readability-redundant-member-init): designated-init default
  std::vector<LibraryChk> chk = {};
  // NOLINTNEXTLINE(readability-redundant-member-init): designated-init default
  std::vector<LibraryParam> params = {};
  bool variadic = false;
  /// The result: none, a non-pointer, or a pointer.
  enum class Result : std::uint8_t { Void, Int, Pointer };
  Result result = Result::Void;
  /// `ptr:owned` (RFC 0043 §2): the caller owns the block the result
  /// points to.
  bool owned = false;
  /// `ptr:owned-if-null(aN)` (RFC 0043 amendment 166): the same of a
  /// call whose argument N is null (`realpath(path, NULL)`).
  std::optional<std::uint8_t> ownedIfNull;
  /// `ptr:owned(NAME)` (RFC 0043 amendment 54): `NAME` releases the block, and
  /// no other function of the library does (`mmap`'s is `munmap`).
  // NOLINTNEXTLINE(readability-redundant-member-init): designated-init default
  std::string releasedBy = {};
  /// `value(t)` (Int): the result equals `t` (`strlen` is `strlen(a0)`).
  std::optional<LibTerm> value;
  /// RFC 0057 §4.2: `ptr:str`, the result points to a terminated string;
  /// `ptr:bytes(t)`, to `t` bytes; `ptr:of(aN)`, into what argument N
  /// points to or owns (a borrow of it).
  std::optional<LibTerm> resultBytes;
  bool resultString = false;
  /// `ptr:is(aN)`: the result is argument N itself, always.
  bool resultIsArgument = false;
  /// `wide`: the row's strings end in a zero `wchar_t`, and `count` and
  /// `strlen(aN)` count `wchar_t` elements (`wcslen`).
  bool wide = false;
  /// (`ptr:of(aN)`)
  std::optional<std::uint8_t> resultOf;
  /// `ptr:owned:over(aN)` (RFC 0070 §4): the block refers to what argument N
  /// points to until it is released.
  std::optional<std::uint8_t> resultOver;
  /// `ptr:table(M, N)`: the result points to a pointer into a table of the
  /// library's, which has M bytes before what it points to and N from
  /// there on (glibc's `__ctype_b_loc`, indexed from -128 to 255).
  std::optional<LibTable> resultTable;
  /// `fills(t)` (RFC 0051 amendment 18): every byte the call writes into its
  /// first written argument is `t` (`memset`'s `fills(a1)`, `bzero`'s
  /// `fills(0)`), so that a fill with zero is known for one.
  std::optional<LibTerm> fills;
  /// `permutes(t)` (RFC 0051 amendment 18): the call only reorders the
  /// elements, of `t` bytes each, of its first written argument (`qsort`'s
  /// `permutes(a2)`): what it writes was the object's own, and whole objects
  /// where the element is one (RFC 0054 amendment 23).
  std::optional<LibTerm> permutes;
  /// `copies(aN)` (RFC 0054 amendment 32): what the call writes into its first
  /// written argument are the bytes that argument N points to, each at the
  /// place it had there (`memcpy`'s `copies(a1)`): a pointer among them stays
  /// one.
  std::optional<unsigned> copies;
  // NOLINTNEXTLINE(readability-redundant-member-init): designated-init default
  std::vector<LibDisjoint> disjoint = {};
  std::optional<LibFormat> format;
  std::optional<LibWrapper> wrapper;
  /// RFC 0045 §2, RFC 0055 §7: `typed(N, F)`, the runtime's typed entry
  /// point `__weavec_rt_N` (`take`, `calloc_typed`, `realloc_typed`,
  /// `strdup_typed`, `strndup_typed`, and `give` for a release) and its flags;
  /// CharBlocks: the row's blocks are of `char`, which Clang infers for no
  /// call without a size.
  std::optional<LibWrapper> typed;
  unsigned typedFlags = 0;
  static constexpr unsigned CharBlocks = 8;
  /// RFC 0039 §3: `exits`, the call ends the process; `unwinds`, it unwinds
  /// the stack (a throw). Nothing is cleared of the stack's shadow before
  /// either.
  bool exits = false;
  bool unwinds = false;
  /// RFC 0046 §1: `spawns`, the call starts a thread; `unshared`, the
  /// function keeps state of its own between calls (`strtok`, `localtime`).
  bool spawns = false;
  bool unshared = false;
  /// `alone` (RFC 0046 amendment 43): the function changes what others of the
  /// library read (`setenv`, `setlocale`), and nothing takes its place: safe
  /// code calls it while no other thread runs, which the program asks.
  bool alone = false;
  /// `unshared(NAME)`: what does the same and keeps no state (`localtime_r`).
  // NOLINTNEXTLINE(readability-redundant-member-init): designated-init default
  std::string unsharedForm = {};
  /// `requests(aN, NUMBER: TYPE, ...)` (RFC 0057 amendment 26): argument N says
  /// what the pointer that a call passes through `...` is to: with `NUMBER`, to
  /// an object of `TYPE`, which `w NUMBER` stores into.
  struct Request {
    std::uint64_t number = 0;
    bool writes = false;
    std::string type;
  };
  std::uint8_t requestArgument = 0;
  // NOLINTNEXTLINE(readability-redundant-member-init): designated-init default
  std::vector<Request> requests = {};
  std::optional<LibSpawn> spawn;
  std::optional<LibThread> thread;
  /// RFC 0051 §4.3: `handler`, the call registers code the system runs
  /// between any two instructions of the program (a signal handler).
  bool handler = false;
  /// The line of `LibrarySpec.txt` the row starts on.
  unsigned line = 0;

  /// The parameter for argument `index`, or null for a variadic argument.
  [[nodiscard]] const LibraryParam *param(unsigned index) const noexcept;
  /// The function that releases the block the call returns, or stores behind
  /// an argument (`fclose`, `freeaddrinfo`); empty for `free`, or no block.
  [[nodiscard]] std::string_view releaser() const noexcept;
  /// The same of the block that it stores behind an argument.
  [[nodiscard]] std::string_view storedReleaser() const noexcept;
  /// The argument the call writes first: the one a field's limit and a
  /// fortified form's object size are of (and no other).
  [[nodiscard]] std::optional<unsigned> firstWritten() const noexcept;
  /// The string argument the result, an integer, is a position in: no more
  /// than its length (`strlen`, `strnlen`, and what a scan of the string
  /// stopped at, `strcspn`), in the row's elements.
  [[nodiscard]] std::optional<unsigned> stopsWithin() const noexcept;
  /// Whether the row's wrapper takes a limit: some fortified form of the
  /// row passes an object size, or the row says so (`wrapper(N, limit)`, a
  /// buffer its caller gives without a size).
  [[nodiscard]] bool wrapperTakesLimit() const noexcept;

  friend bool operator==(const LibraryEntry &, const LibraryEntry &) = default;
};

/// A resolved callee: the row, and the alias it was reached through.
struct LibraryMatch {
  const LibraryEntry *entry = nullptr;
  /// The fortified alias, or null for the row's own name or `__builtin_X`.
  const LibraryChk *alias = nullptr;

  /// The row argument that call argument `callArgument` becomes, or -1 when
  /// the alias drops it.
  [[nodiscard]] int rowArgument(unsigned callArgument) const noexcept;
  /// The call argument that carries row argument `rowArg`, or -1.
  [[nodiscard]] int callArgument(unsigned rowArg) const noexcept;
  /// The call argument that carries the object size of a fortified alias,
  /// or -1.
  [[nodiscard]] int sizeArgument() const noexcept {
    return alias != nullptr ? alias->sizeArgument : -1;
  }
};

/// RFC 0047 §1.3: a library member's pointer argument and the argument
/// that counts its elements (or, `ended`, points past its last).
struct ArgumentBound {
  unsigned pointer = 0;
  unsigned count = 0;
  bool ended = false;
};

/// The parsed table.
class LibrarySpec {
public:
  /// The table embedded in the library, parsed on first use. A parse error
  /// is a build-time test failure; should it happen anyway the table is
  /// empty.
  [[nodiscard]] static const LibrarySpec &shipped();
  /// The embedded text itself.
  [[nodiscard]] static std::string_view shippedText();

  /// Parses `text`; on failure returns `std::nullopt` and sets `error` to
  /// `LibrarySpec.txt:<line>: <message>`.
  [[nodiscard]] static std::optional<LibrarySpec> parse(std::string_view text,
                                                        std::string &error);

  [[nodiscard]] const std::vector<LibraryEntry> &entries() const noexcept {
    return rows;
  }

  /// RFC 0044 §2, §8, RFC 0046 §1: whether the table's row for the class
  /// `qualified` has the clause `trait`: `erased` (it can hold an object of
  /// a type its own type does not name), `shared` (a pointer whose object
  /// has other owners), `thread`, `lock`, `reenters` (a lock the thread that
  /// holds it may take again), `guard` (exclusive or shared),
  /// `guard(shared)`, `shareable`, `checked` (a view whose element access
  /// and slicing the library's hardening checks: RFC 0050 §2), `inserts`
  /// (what is assigned through it is added to a container), `caches` (a
  /// part of a view that keeps a position in the range), `flattens` (a view
  /// of the elements of a range's elements), `apart` (a pointer whose object
  /// stays where it is when the pointer is moved: RFC 0052, amendment 17),
  /// `nullable` (an object that converts to `false`, or equals `nullptr`,
  /// holds nothing: RFC 0053, amendment 51), `deferred` (a tag that makes a
  /// guard without taking its lock: RFC 0046, amendment 33), `consumes` (an
  /// iterator whose elements are moved from where it is read: RFC 0052,
  /// amendment 21), `values` (an object that holds objects of
  /// its type arguments and is no place in another object: RFC 0053,
  /// amendment 94), `texts` (a pointer to characters that its members, or a
  /// function that is given one of it, take is a string, or as long as the
  /// count after it says: RFC 0050, amendment 13), `formats` (a format that
  /// was compared with the types of the arguments beside it: amendment 15),
  /// `context` (an object that the library makes for a call of the program,
  /// and that keeps nothing of it: RFC 0053, amendment 120), `heap` (an
  /// allocator each of whose blocks is one of the heap's: RFC 0074).
  [[nodiscard]] bool classIs(std::string_view qualified,
                             std::string_view trait) const;
  /// RFC 0044 §5, RFC 0046 §5: whether the row for the class `qualified`
  /// lists `member` under `clause`: `resets` (it leaves the object in a
  /// known state, as an assignment does), `joins`, `detaches`, `locks`,
  /// `makes` (it constructs an element from its arguments), `moves` (it
  /// adds elements or moves them, and destroys none), `takes` (what it is
  /// given is an element afterwards), `strings` (it returns a string: RFC
  /// 0047), `adds` and `rehashes` (it adds elements and ends no borrow of the
  /// others, or only iterators); of what it returns of the object's elements
  /// (RFC 0074), `searches` (one, or the end), `starts` (the first, or the
  /// end), `ends` (the end), `rstarts` and `rends` (from the last), `places`
  /// (the one that it put there), `puts` (that, if it is given one value);
  /// `removes` (it is given the one to take out) and `keyed` (`at` takes the
  /// same key, and stops the program where there is none); `nonempty` (it needs
  /// an element, and a library may not check that there is one: RFC 0045,
  /// amendment 29); `unchecked` (its forms that take an argument check it in no
  /// library: amendment 30).
  [[nodiscard]] bool classMember(std::string_view qualified,
                                 std::string_view clause,
                                 std::string_view member) const;
  /// RFC 0047 §1.1: the member that counts what `member` of the class
  /// returns (`counts(data, size)`), if the table says so.
  [[nodiscard]] std::optional<std::string>
  countOf(std::string_view qualified, std::string_view member) const;
  /// RFC 0047 §1.3: the pointer arguments of `member` (the class's own name
  /// for a constructor) the table bounds by another argument.
  [[nodiscard]] std::vector<ArgumentBound>
  argumentBounds(std::string_view qualified, std::string_view member) const;
  /// RFC 0046 §1: whether the table has `function <qualified> : <trait>;`:
  /// `spawns` (it starts a thread), `fresh` (its result shares no state),
  /// `makes` (its result's parts are made from its arguments, one for one),
  /// `reads` (it changes nothing it is given), `moves` (it moves the
  /// elements of a range within it), `writes` (it assigns the elements of
  /// every range it is given), `fills` (those of the last alone), `reaches`
  /// (it returns a place in what it is given, or a number, and runs no code
  /// of the elements' class: RFC 0053, amendment 55), `swaps` (it moves
  /// two objects, by their class's own moves), `compares` (it compares what a
  /// reference to `const` names with the elements, and keeps none of it),
  /// `adopts` (it owns the object that `new` made for it), `invokes` (it calls
  /// its first argument with the others), `searches`,
  /// `starts` and `ends` (RFC 0074: it returns an element of the range that it
  /// is given or its end, the first or the end, or the end), `walks` (it reads
  /// and writes the elements between its first two iterators, or of its first
  /// argument, and nothing past them, whatever the callable it is given says).
  [[nodiscard]] bool functionIs(std::string_view qualified,
                                std::string_view trait) const;

  /// RFC 0067 §1: the kind of the table's row for the C type that the typedef
  /// `name` names (`type NAME : KIND;`): `lock`, `shareable` or `thread` (a
  /// handle); `std::nullopt` when the table has none.
  [[nodiscard]] std::optional<std::string_view>
  type(std::string_view name) const;

  /// RFC 0057 §3.4: the kind of the table's row for the global `name`
  /// (`global NAME : KIND;`): `handle` (a pointer safe code passes on and
  /// does not read through, `stdout`), `str` (a string or null, `optarg`),
  /// `strings` (an array of strings, `environ`) or `object` (an object of
  /// its type); `std::nullopt` when the table has none.
  [[nodiscard]] std::optional<std::string_view>
  global(std::string_view name) const;
  /// How many global rows the table has.
  [[nodiscard]] std::size_t globalCount() const { return globals.size(); }

  /// The row named exactly `name` (the first, if it has overloads).
  [[nodiscard]] const LibraryEntry *find(std::string_view name) const;
  /// Resolves a callee name: the row's own name, a `chk` alias, or either
  /// behind a `__builtin_` prefix. With `arguments`, the first overload
  /// whose arity the call matches (a variadic row accepts more), else the
  /// first.
  [[nodiscard]] std::optional<LibraryMatch>
  lookup(std::string_view callee,
         std::optional<unsigned> arguments = std::nullopt) const;

private:
  /// The rules ask for the row of a call each time that they meet it.
  struct NameHash {
    // NOLINTNEXTLINE(readability-identifier-naming): the standard library's
    using is_transparent = void;
    std::size_t operator()(std::string_view name) const {
      return std::hash<std::string_view>{}(name);
    }
  };
  std::vector<LibraryEntry> rows;
  /// The rows of each name, in the order of the table.
  std::unordered_map<std::string, std::vector<std::size_t>, NameHash,
                     std::equal_to<>>
      byName;
  /// Alias name to (row index, index into the row's `chk`).
  std::unordered_map<std::string, std::pair<std::size_t, std::size_t>, NameHash,
                     std::equal_to<>>
      byAlias;
  /// (class, trait) and (class, clause, member) of the class rows;
  /// (function, trait) of the function rows.
  std::set<std::pair<std::string, std::string>> traits;
  std::set<std::tuple<std::string, std::string, std::string>> members;
  std::set<std::pair<std::string, std::string>> functions;
  /// RFC 0057 §3.4: the global rows, each with its kind.
  std::map<std::string, std::string, std::less<>> globals;
  /// RFC 0067 §1: the type rows, each with its kind.
  std::map<std::string, std::string, std::less<>> types;
  /// RFC 0047: (class, member) to its count's member; to its arguments'
  /// bounds.
  std::map<std::pair<std::string, std::string>, std::string> counts;
  std::multimap<std::pair<std::string, std::string>, ArgumentBound> bounds;
  friend class LibrarySpecParser;
};

} // namespace weavec::core

#endif // WEAVEC_CORE_LIBRARYSPEC_H
