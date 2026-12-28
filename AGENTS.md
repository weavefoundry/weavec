# Notes for AI coding agents

Read this before making changes; it summarizes the conventions that matter
most and where to find the rest.

## Project in one paragraph

WeaveC is a Clang/LLVM-based drop-in C and C++ compiler that enforces memory
safety at run time. `weavec-cc` (and `weavec-c++`, a link to it in Clang's
g++ mode) guards every memory access of the C and C++ it compiles:
LLVM passes (`lib/Frontend/Guard*.cpp`) put a guard before every load,
store, atomic operation, memory intrinsic and library-call memory argument,
remove a guard only where a local rule proves it redundant, lay out stack
frames (locals whose lifetimes never overlap share space) and globals with
redzones and colors, check fortified and field-bounded calls against their
sizes, and expand each remaining guard into an inline check of the runtime's
shadow memory (an access computed from a pointer also against the color of
the pointer's object); the program traps at the first bad access with a
report. A C function marked `WEAVEC_SAFE` (or every one, under
`-fweavec-safe`) is *safe*: it is also checked when it compiles, against a
few local rules (`lib/Frontend/SafeCheck.cpp`), and its guards become
bounds checks (`lib/Frontend/GuardSafe.cpp`). The rules keep every pointer
in memory within the bound its declaration states (*typed memory*), so a
pointer loaded from a field is believed and its accesses are compared with
that bound instead of guarded (`lib/Frontend/GuardTyped.cpp` reads the
fields' implicit annotations), and they follow ownership: a
`WEAVEC_OWNED` pointer is released once and not used afterwards, no owner
is leaked, and no borrow outlives what owns its block
(`lib/Frontend/SafeOwnership.cpp`, a dataflow over Clang's CFG). A pointer
field that is not an owner is a *reference*, tested against the shadow
when a safe function loads it. A C++ function is safe under
`weavec-c++ -fweavec-safe` too (*Safe C++*, RFC 0044): it is checked when
it compiles against rules over owners (objects), borrows and views
(references, iterators, `std::string_view`, types that hold them) and
references (pointer members), which reject a use after `std::move`, a
borrow used after its container changed or died, a view returned or
stored past what it points into, and raw `new`, `delete` and pointer
arithmetic (`lib/Frontend/SafeCxx.cpp`, `SafeCxxFlow.cpp`). A unit compiled
as safe is fast by default (*type-stable memory*, RFC 0045,
`lib/Frontend/GuardFast.cpp`): its allocations carry the type Clang
infers, a block its safe code releases goes back to a pool of that type
and is reused at once only for it (`runtime/weavec_alloc.c`, the pools),
and in C++ an access at a constant offset through a reference parameter,
`this` or a trusted function's result has no guard, and the standard
library's functions safe code calls whose checks the library's hardening
makes run as guard-free clones (`.weavec.t`). Since RFC 0048 a fast unit's safe code
is checked against what it holds, not the shadow: a pointer it receives,
loads or a project function returns is believed to point to an object of
its type (its accesses at constant offsets that the access's type tag
places in a member have no guard), a string stepped by a constant is
checked where it is stepped, a read-only C library call on strings it
holds is called directly, and its locals live in plain frames; the shadow
is read where pointers arrive from code that is not safe (the validating
entries). A function keeps the address of what a parameter or `this`
refers to only if it says `WEAVEC_ESCAPES` (or the class is aliased), a
local whose address is kept is placed in typed memory for its scope (the
checker marks it `weavec.placed` before the function's code is made), and
a position is not a plain pointer (an end is `WEAVEC_COUNTED_BY(0)`).
Without optimization a safe unit is checked (`full`) by default. Since
RFC 0050 a fast unit checks each fact once: the library's checked views
(`std::string_view`, `std::span`; the table's `checked` classes) are
trusted as its owners are, a view safe code makes from a pointer is
guarded once where it is made, a range-based `for`'s iterator calls are
trusted, a pooled slot safe code released keeps its shadow, and Safe C
rejects a library call on a pointer to one object (`call-args`). Since
RFC 0055 a fast unit's heap is one design for C and C++: a `realloc` keeps its block's type
(`__weavec_rt_realloc_typed`), and each thread keeps an entry for each pool
it uses, so that a typed allocation is a pop and one stored word
(`__weavec_rt_take`) and a typed release a compared and stored word, the
object zeroed and a push (`__weavec_rt_give`), with no compare-and-swap,
record or counter (`poolTake`, `poolGive`, `refillEntry`, `flushEntry`;
the entries are off, and the slow paths RFC 0050's, in a program with a
checked or verify unit, heap stacks, counters or its own allocator). Since
RFC 0049 every rule error is data with the fixes the compiler can write
(`lib/Frontend/SafeFix.cpp`: certain, likely from the uses one function
shows, or a choice it never writes), its note says the text as a fix-it,
and `weavec fix` (`lib/Frontend/Fixer.cpp`) applies them over
a survey's ledgers, runs the rules again and repeats. Nothing
rests on the rules but that: a stale pointer reaches memory of its own
type. Safe C++ has no
data races (*thread safety*, RFC 0046), by rules alone: what a thread start
gives a thread by value is *sendable* (`thread-send`), what it reaches by
reference is *shareable* or immutable (`thread-share`) or a local *lent*
to the thread object until it ends (`thread-lent`), a class's one mutex
guards its other members (`lock-held`), and every global is shareable,
`const` or `thread_local`; nothing of it changes what is compiled.
`-fweavec-safe-checks=full` is the checked mode: every guard, every
release through the quarantine, a safe C++ unit compiled exactly as a
guarded one. Code that is not safe is trusted to keep
the bounds and the owners, and the ledger and `weavec audit`
list it; `weavec explain <rule>` prints a rule's page
(`resources/safe/rules.md`). `runtime/` is the C
runtime every enforcing link carries: the shadow, the arena allocator (with
per-thread caches) whose quarantine reuses a released block only after a
*sweep* (marked in parallel by worker threads) finds no pointer to it, the
guards' slow paths, the checked library wrappers, ASan's interface, the
fault handler, the reports and the `malloc` family over the arena, one shared
library (`libweavec_rt.so.<abi>`, `libweavec_rt.dylib`) that every image
`weavec-cc` links depends on, so a process has one runtime (and
`libweavec_rt.a` for `-static` Linux programs). Two C++ libraries: `weavec::Core` (only the library
table, `LibrarySpec`; **no Clang/LLVM includes allowed**) and
`weavec::Frontend` (the guard passes, Safe C's checker, unsafe regions, the
enforcement ledger, the compiler driver). `tools/weavec-cc` is Clang's
driver with WeaveC inside; under the name `weavec` it is the command that
works on a project (RFC 0059: `check`, `fix`, `explain`, `audit`, `new`,
`agents`); there is no other tool, and no analysis beyond
Safe C's rules, each decided inside one function. Since RFC 0051 a safe function has no behavior
the language leaves undefined: `lib/Frontend/GuardDefine.cpp` makes its
arithmetic wrap, its shifts and float conversions total, its struct copies
moves, its frames probed, and its unreachable code, missing returns and
divisions stop (with the runtime's handlers); a unit compiled with
`-fweavec-safe` gets the arithmetic from its options too; the rules
`assumed`, `signal-handler` and the `bool` cases of `pointer-bytes` and
`union-pointer` (`lib/Frontend/SafeUndefined.cpp`) reject what only
asserts; and each safe unit records what it shares, which the driver
compares before a link (`lib/Frontend/Definitions.cpp`,
`definition-mismatch`). `resources/safe/undefined.md` lists every item of
C23's Annex J.2 and C++'s core list with its disposition and test
(`scripts/check-undefined.py`). Since RFC 0052 Safe C++'s borrows end by
default: what a call may reach is read from types (`CxxKinds::reaches`,
what an object owns), a reference or pointer a call returns points into
every argument whose type reaches it, `const` on a view is shallow, a
lambda the function sees changes what its body changes where it is called
and passed, a callable passed beside what it changes is `call-alias` for
every callee, a kept callable captures no reference, `this` or pointer,
and a value built from a borrow (a struct with a pointer member, a
`std::initializer_list`, the aliasing `shared_ptr`) is a view of it. Since
RFC 0053 every callable is a view (a lambda wherever it is held, a binder,
a functor, a pointer to a member function with its object) whose call, or
a call it is passed to, ends the borrows into what its loans reach, unless
the function wrote it and its body only reads a capture; the library's
containers of views or pointers are views however they are made; a
virtual call reaches what its object was made from; a call of the program
may change any mutable global; `mutable` makes `const` shallow for a
caller; and a function returns no borrow its type does not show unless
the parameter is `WEAVEC_LIFETIMEBOUND`. Since RFC 0054 a value of one of several types is a checked form: a union
in a struct says its tag (`WEAVEC_TAGGED_BY`, `WEAVEC_WHEN`) and a safe
function uses a member under a comparison of the tag, which the compiler
adds (`union-member`), stores the tag only by an assignment (which clears
the union) and takes no member's address; a `void *` converted to a
struct, a struct to one that begins with it, `container_of`, a C++ downcast
and a `static_cast` from `void *` ask the runtime whether an object of the
target type is there (`bad-cast`); the runtime keeps the type of every
heap block, registered global and recorded local, from layouts the checker
computes (`lib/Frontend/SafeTypes.cpp` marks the forms in the AST before
code is made, `GuardTypes.cpp` expands the marks, `runtime/weavec_types.c`
answers). Since RFC 0056 a safe function indexes a pointer with no
declared bound: where such a pointer arrives (a parameter, a load, a
call's result, a global) and is indexed or stepped, the checker marks it
(`__weavec.arrival`, `Arrivals` in `SafeTypes.cpp`), the pass asks the
runtime for its bound once (`__weavec_rt_bound`, the run of objects of its
type the records give: a heap block, a registered global's extent, a
recorded local; memory with no record is one object), a safe caller that
holds the bound passes it in the hidden last parameter `held` of the
callee's body, and every access is compared with the answer
(`pointer-out-of-bounds`, its report saying where the bound came from);
the checker lists each such declaration (`found`, ledger 16, audit 11) with
the bound the planner proposes, `weavec fix --bounds` writes
them, and `-fweavec-safe-bounds=declared` keeps the language before it
(`index-single`, `call-args`). Since RFC 0057 a safe function reaches code
WeaveC did not compile (*foreign* code: the C library, a system library, a
unit built with `-fno-weavec`) only through a *contract*: a row of the
library table, which has one for every function and global of the covered
headers through which a pointer crosses (`scripts/check-table.py` holds it
to the platform's headers), or a declaration the program marks
`WEAVEC_FOREIGN` (with `*p` counts and `WEAVEC_FOREIGN_FIELD` for a foreign
struct's members), which the checker lowers to a row
(`lib/Frontend/SafeForeign.cpp`) so that the guards, the comparisons and
the thunks read it as they read the table; each safe unit records what it
calls with no contract, and the driver refuses a link in which no input
WeaveC compiled defines one (`foreign-call`, with the contract proposed);
the checked build watches the bytes after what a contract lets foreign code
write (`__weavec_rt_foreign_before`, `__weavec_rt_foreign_after`,
`foreign-overflow`); and the ledger and the audit list every contract and
say whether the program is `closed`. Since RFC 0058 a block is not
reused while a pointer to it is kept in memory: every store of a pointer
into memory, in every function the compiler makes, marks the pointer's
granule in a map of one byte per 16 bytes of the heap
(`lib/Frontend/GuardRefs.cpp`, at `VectorizerStartEP`), unless a fact
recorded before inlining exempts it (an owner's link, a move by the
standard library, the library's own address, a copy of a reference loaded
from a reference member; alias scopes of the domain `weavec.refs`); a
typed release that finds a mark zeroes the block and sends it through the
quarantine and a sweep, and one that finds none pools it as before, so a
stale reference reads its own dead block, zeroed, and never another
object; the reference test of RFC 0043 is gone; verify mode watches the
blocks released with no mark and reports a pointer the sweep finds to one
(`weavec.proven: unmarked-reference`); and the ledger and the audit count
the marks by function and by reference member. Since RFC 0062 a Safe C
function changes what an object owns through any pointer that is not to
`const`: what a function borrows by a path no rule follows (another pointer
to the same object, a global, a callback's context) is held while it calls
(`lib/Frontend/SafeChanges.cpp` finds the calls and the types,
`GuardChanges.cpp` sets their bits in a word of the thread), a typed release
of a block that holds such a type waits for a sweep, and the borrow reads its
own block, zeroed. Since RFC 0060
`weavec::cell<T>` (`resources/include/weavec/cell.h`) is a value several
owners in one thread change, its readers and writers checked when the
program runs; the rules know it from its table row (`unsynchronized`).
Since RFC 0061 the errors of ownership carry their fix too: `weavec fix`
writes `WEAVEC_OWNED` on what a released, returned or stored block comes
from, `WEAVEC_DROPS` on a parameter whose owners the function releases, and
null in a pointer that a release left, or offers that as a choice. A
local needs none: one that takes a block out of a place and frees or gives it
away is an owner (RFC 0043, amendments 34 and 38). Since RFC 0063 a
parameter says with which results a function takes a block, or leaves one in
what the parameter points to: `WEAVEC_OWNED_IF(return == 0)`, checked in the
body at each `return` and read by callers as the body of a `static` function
is. Since RFC 0064 a struct may count its owners (`WEAVEC_REFCOUNT` on the
member, `lib/Frontend/SafeCounts.cpp`): each owner is then one share, which
`p->refs++` counts and `--p->refs` gives up, `WEAVEC_SHARES` says that a
function counts one for its caller, and a struct with owners may be lent by
value (`WEAVEC_BORROWED` on the parameter). Since RFC 0066
`WEAVEC_PRESERVES` on a parameter says that a function releases nothing below
it but tables of pointers: its body is checked for it, its callers keep their
borrows across the call, and `<weavec/arena.h>`, an arena in safe C, is made of
such functions. Since RFC 0067 a Safe C function may start a thread
(`pthread_create`, `thrd_create`): the rules of Safe C++'s threads hold in C
too, with a struct and its lock, locals lent until the join, and globals by
their uses in the file (under one lock, set once, or changed only while no
thread runs, which the program asks: `use-while-shared`); two annotations,
`WEAVEC_LOCKED` and `WEAVEC_UNSHARED`; and a block that a thread was given is
not released while the thread runs (`release-while-shared`). Since RFC 0068 a
pointer or a reference to an object of a `WEAVEC_ALIASED` class is a reference
wherever it is held (`parent->remove(*child)`): no call ends it, a block that
holds such an object always waits for a sweep, and a borrow into what the object
owns ends at a change of any object that may be the same. In C the annotation
goes on the struct that the objects of a collected heap begin with (amendment
1). Since RFC 0069 a Safe C function may keep a parameter in a
`WEAVEC_BORROWED` member of another parameter's struct
(`WEAVEC_KEPT_BY(p)`, inferred where only its file declares it), its caller's
struct is then a borrow of what was given, and a function that keeps a parameter
or returns a pointer into one is given only to a pointer to a function whose
type says so, in C++ too. Since RFC 0071 an index that its declared
bound says is always outside, or is so in the last turn of its loop, is an error
(`index-bound`). Since RFC 0070 a block may borrow: a function that
returns a new block may store a `WEAVEC_LIFETIMEBOUND` parameter in a
`WEAVEC_BORROWED` member of it, the block's owner is then a borrow of what was
given, and it goes nowhere that outlives that. Since RFC 0072 an array may hold
pointers that are borrowed (`T *WEAVEC_BORROWED *`): what stands in an element is
held as what a `WEAVEC_BORROWED` member holds is, and a function that is given the
address of a pointer keeps none of what it finds there if its declaration says so.
Since RFC 0073 a Safe C++ function may be a coroutine: what it returns, an object
that owns the frame (known by its `promise_type` or its `std::coroutine_handle`
member, never by name), is a view of everything the coroutine was given, a
suspension ends each borrow into what others may change, handles are `raw-owner`,
and `<weavec/task.h>` and `<weavec/generator.h>` have the types; the same RFC says
that a scope's locals end in the reverse of their order. Since RFC 0074 the result
of a search (`m.find(k)`) may not be read before it was compared with the end
(`iterator-end`), the runtime is asked whether a node is where any other iterator
of a list, a map or a set is, and an iterator that was compared costs nothing.
Full picture:
`docs/architecture.md`. Design and the reasoning behind it: `docs/rfcs/`.
Read `0074-iterators-that-may-be-the-end.md` (`iterator-end`, and what is
checked where a library function returned a reference),
`0073-coroutines.md` (coroutines in Safe C++ and the two headers),
`0072-elements-that-are-borrowed.md` (arrays of borrowed pointers, pointers
to pointers), `0071-indexes-that-are-always-outside.md` (`index-bound`),
`0070-blocks-that-borrow.md` (owners whose block refers to what a
function was given), `0069-kept-by-another-parameter.md` (`WEAVEC_KEPT_BY`, what the type of
a pointer to a function says), `0068-references-to-aliased-objects.md` (trees
with back pointers in Safe C++), `0067-threads-in-safe-c.md` (threads in C: what crosses, locks, globals),
`0066-what-a-call-preserves.md` (`WEAVEC_PRESERVES`, the arena),
`0065-leaks-at-exit.md` (the runtime's leak check),
`0064-blocks-with-several-owners.md` (reference counts: shares, what
counts and gives up one, the last share, structs lent by value, the fixer),
`0063-owners-by-the-result.md` (`WEAVEC_OWNED_IF`: the condition, the
check of the body, its callers, the fixer), `0062-changes-no-rule-follows.md`
(what a caller's borrows hold across a call), `0061-owners-from-uses.md` (what each error of ownership wants, when a
fix is certain, likely or a choice), `0060-shared-state-in-one-thread.md` and
`0059-check-the-project.md`
(the command, what `check` runs, merges and prints, the cache; its
*Implementation amendments* and *Measured gates*) first, then
`0058-no-reuse-while-referenced.md` (references and their
marks, the exemptions and their records, the release's test, the
monitor, the lists; its *Implementation amendments* and *Measured
gates*), then `0057-foreign-code-by-contract.md` (the three kinds of code,
what crosses, contracts and their rows, the checks at the call, the link's
check and the image mark, the monitor, the lists; its *Implementation
amendments* and *Measured gates*), then
`0056-bounds-without-declarations.md` (found bounds: the
arrivals and their questions, the records' answers, `held`, the list and
`weavec fix --bounds`; its *Implementation amendments* and *Measured
gates*), then `0055-a-heap-for-safe-code.md` (the entries and the short
paths, typed `realloc`, one contract for both languages; its
*Implementation amendments* and *Measured gates*), then
`0054-one-of-several-types.md` (tagged unions, checked
conversions, the type records; its *Implementation amendments* and
*Measured gates*), then `0053-callables-and-containers-by-their-loans.md` (callables by
their loans, containers of views, polymorphic objects, globals,
`mutable`; its *Implementation amendments* and *Measured gates*), then
`0052-what-a-call-may-reach.md` (reach, results, views, callables, values
built from borrows; its *Implementation amendments* and *Measured
gates*), then `0051-nothing-undefined.md` (the list and its
dispositions, the definitions and the stops, the rules, the comparison at
the link; its *Implementation amendments* and *Measured gates*), then
`0050-checked-once.md` (what a fast unit
checks once: views, range-based `for`, the pooled slots' shadow, the
allocator's short paths, Safe C's library calls; its *Implementation
amendments* and *Measured gates*), then `0049-errors-that-carry-their-fix.md` (errors as
data, the evidence a fix is proposed from, the fixer's rounds and
withdrawals; its *Implementation amendments* and *Measured gates*), then
`0048-safe-code-without-the-shadow.md` (what a fast
unit believes and where the shadow is still read; kept parameters and
placed locals; ends; the `-O0` default; its *Implementation amendments*
and *Measured gates*), then `0046-thread-safety.md` (sendable, shareable
and frozen types; thread starts, loans, locked classes, globals; its
*Implementation amendments* and *Measured gates*), then
`0045-type-stable-memory.md` (the fast and the
checked mode; pools by type; believed pointers and trusted library
functions; what rests on the rules; its *Implementation amendments*), then
`0044-safe-cxx.md` for C++ (safe C++ units;
kinds of types; moves, borrows, views and what ends them; the expression
rules; what is trusted of the standard library; its *Implementation
amendments* say what was built differently), then `0043-ownership.md`,
the current design of safe C (one
safe tier; owners, borrows and references; the ownership rules and the
dataflow that checks them; the reference test, removed by RFC 0058; `weavec explain`; the
ledger's fields and the audit's references), then `0042-typed-memory.md`
(typed memory and what keeps it, bounds from fields, the comparisons, the
sweep through released blocks, the audit), then `0041-safe-c.md` (safe
functions, their rules and annotations, bounds checks in place of guards,
the split entry point, locals placed on the heap), then
`0040-actionable-reports.md` (the reports' stacks, the objects they name,
the symbolizer, JSON), then `0039-cxx.md` (C++ guarded as
C: `weavec-c++`, invokes, exceptions marking only the frames they unwind,
`new`/`delete` forms, container annotations, the C++ library's checks as
`library-assertion`, mangled rows of the library table), then
`0038-drop-in-everywhere.md` (the
runtime as one shared library, searches checked over what they read, color
roots through the optimizer's arithmetic, the fault handler's re-raise, the
gates on every platform and the programs tier, self-contained toolchains),
then `0037-complete-sweep-and-colors.md` (the sweep's complete roots,
thread caches, parallel marking, the guards' holes closed, library
wrappers, fault reports, object colors, returned frames, field limits,
self-relative site records; its *Alternatives* record why cutting the
guards' cost was measured and not taken), then
`0036-deterministic-heap-reuse.md` for sweep-before-reuse,
shared frame space, fortified sizes and ASan's contract, and
`0035-guard-by-default.md` for the guards, the shadow, frames and globals,
the library-call guards, the removal rules, the modes and the ledger. Read
each one's *Implementation amendments* too; they override its body. RFCs
0001–0034 record the analysis and the enforcement designs that came
before.

## Before touching the passes or the runtime

Design decisions for `LibrarySpec.txt`, `weavec.h`, what is guarded and
which rules remove a guard, the shadow encoding, frames and globals, the
runtime (`runtime/`: the allocator, the quarantine and the sweep, ASan's
interface), the report formats, the enforcement ledger, and the driver's
flags are recorded as RFCs in `docs/rfcs/`. **Read the relevant RFC before
changing any of these**, and treat it as authoritative over comments in
the code. If the change you are about to make is not covered by an
Accepted RFC, or contradicts one, stop and write or amend an RFC first
(`docs/rfcs/README.md` explains when one is required and the process); do
not encode a new design decision in code alone. Bug fixes that bring code
in line with an RFC need no RFC. A rule that removes a guard must be local
to a function and monitored by `verify` mode (RFC 0035 §6); the one other
justification is typed memory, in a safe function (RFC 0042 §10), and it
is monitored the same way. Ownership's rules (RFC 0043) and Safe C++'s
(RFC 0044) remove nothing at run time.

## Build and test

```sh
export WEAVEC_LLVM_PREFIX="$(brew --prefix llvm)"   # or /usr/lib/llvm-23
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
```

- Unit tests: `build/dev/unittests/WeaveC{Core,Frontend}Tests`
  (`LibrarySpecTest` checks every row of the library table;
  `GuardPassTest` runs the passes on IR text).
- Runtime test: `ctest --preset dev -R '^runtime$'` (`runtime/test/rt_test.c`,
  built as `weavec_rt_test`; test names as arguments run only those).
- Integration tests: `lit -v build/dev/test` (FileCheck-based; see
  `test/README.md`). `test/Guards/` pins the passes' IR (`ir-*.c`, on
  `-emit-llvm`) and the run-time reports; `test/Driver/` the driver,
  `test/Convert/` plain C programs that `weavec fix` alone must make safe.
- Test cases: `scripts/run-cases.py [--filter 'determinism/**']` (see
  `test/cases/README.md`); CTest runs them as `cases-<suite>`. `--asan` adds
  the ASan oracle; `--checks verify` fails on any `weavec.proven` report.
- Corpus gate: `scripts/corpus-gate.py --quick` (see `test/corpus/README.md`);
  `--programs` builds the large programs of `test/corpus/programs.json`
  from their release archives.
- A self-contained toolchain: `cmake --preset release` (`WEAVEC_SELF_CONTAINED`),
  `cmake --install build/release --prefix <dir>`, then
  `scripts/check-toolchain.py <dir>` (or a `cpack` archive).
- Documentation examples: `python3 docs/scripts/check-examples.py
  --weavec-cc build/dev/bin/weavec-cc` (every example and session of the
  site; what a fence means: `docs/pages/contributing/website.md`); the site: `npm ci && npm test &&
  npm run build` in `docs/`.
- Hygiene gate: `scripts/check-hygiene.py`.
- Spelling: `scripts/check-spelling.py` (American English; `--fix`
  rewrites what it finds).
- Format: `scripts/format.sh`; check: `scripts/check-format.sh`.

## Rules that reviewers will enforce

1. Never add `clang/` or `llvm/` includes under `include/weavec/Core` or
   `lib/Core`.
2. WeaveC's only compile-time diagnostics are Safe C's and Safe C++'s
   errors (RFC 0041, RFC 0044), each ending in `[weavec-safe:<rule>]` with
   a note, and each pinned by a `test/Safe/` test (`cxx-*.cpp` for C++);
   under RFC 0056 a found bound is a remark (`-Rpass=weavec-safe`), not a
   diagnostic; RFC 0051's one exception: in a unit compiled with `-fweavec-safe`,
   Clang's `-Wreturn-type`, `-Winvalid-noreturn`, `-Wformat`,
   `-Wformat-security`, `-Wformat-nonliteral`, `-Wuninitialized` (its group)
   and `-Wunsequenced` (and in C
   `-Wdeprecated-non-prototype`) are errors under Clang's own names
   (`test/Safe/defined.cpp`, `defined.c`), and a link's
   `definition-mismatch`, `foreign-call` (RFC 0057,
   `test/Driver/foreign-link.c`), `thread-share` and `thread-send` (RFC 0067) end in the rule's tag. A new run-time report
   kind gets a `test/Guards/` test that pins its exact report line, and an
   entry in the reports reference (`docs/pages/reference/reports.md`); the case
   runner's list of kinds (`scripts/run-cases.py`) must know it too.
3. The annotations are `WEAVEC_UNSAFE`, Safe C's (RFC 0041) and the
   contracts' `WEAVEC_FOREIGN` and `WEAVEC_FOREIGN_FIELD` (RFC 0057). Each
   spelling lives in exactly two places that must agree:
   `resources/include/weavec.h`, and `UnsafeAnnotation` in
   `include/weavec/Frontend/UnsafeRegions.h` (`annotate("weavec.unsafe")`)
   or the `*Annotation` constants in `include/weavec/Frontend/SafeCheck.h`.
4. Warnings are errors in CI (`WEAVEC_WARNINGS_AS_ERRORS=ON`). Do not add
   suppressions without a comment.
5. Follow the existing file header block and naming (`CamelCase` types and
   constants, `camelBack` functions/variables, `static` free functions rather
   than anonymous namespaces); `.clang-tidy` enforces it.
6. Use Conventional Commit PR titles and document user-visible changes in the
   relevant guides. `CHANGELOG.md` is generated solely by release-please's
   release pull request; do not edit it manually.
7. Do not commit generated files (`build/`, `compile_commands.json`,
   `docs/.generated/`).
8. Changes to the library table, the guard passes, the runtime, the
   annotation or the report kinds reference the RFC that specifies them in
   the PR. New tests are named by feature (`test/cases/<area>/…`,
   `test/Guards/<feature>.c`); existing `rfcNNNN-` names may stay.
9. Keep the library table and the runtime clean (`scripts/check-hygiene.py`;
   RFC 0037 gate H1): library behavior goes in `lib/Core/LibrarySpec.txt`
   (the guards read it through `GuardLibrary.cpp`), never in
   `name == "…"` tests; nothing under `lib/` names a corpus project. The
   library code (`lib/`, `include/`, `tools/`) and the runtime have no line
   limit (RFC 0050 amendment 12): the hygiene gate prints their lines and
   code lines, and an RFC reports the code lines it adds and removes in its
   gates. Do not shorten comments or fold code to make a count smaller. The
   runtime is C and
   includes no WeaveC header but its own `weavec_rt.h`, and every runtime
   entry point the passes declare (and every `wrapper(NAME)` of the table)
   must be declared there with the same signature. What the runtime's
   library exports (`WEAVEC_RT_API`) is listed in `runtime/weavec_rt.exports`,
   which the hygiene gate checks; raise `WEAVEC_RT_ABI` when an entry point,
   the shadow encoding or a site record changes. The runtime's `preserve_all` entry points
   (`WEAVEC_RT_SLOW`) stay trivial wrappers that call non-inlined helpers:
   Apple clang 21 miscompiles a `preserve_all` function that uses many
   callee-saved registers (it saves some below the stack pointer).
10. Write American English (behavior, initialize, color) in code, comments,
    documentation, RFCs and file names; `scripts/check-spelling.py` checks
    every tracked file in CI.

## Where things are

| Task                                 | Look at                                                |
| ------------------------------------ | ------------------------------------------------------ |
| Propose a design change              | `docs/rfcs/README.md`, `docs/rfcs/0000-template.md`    |
| Change what weavec-cc adds to a compile (zero-init, array bounds, locations, the passes) | `configureEnforcement` in `lib/Frontend/Driver.cpp`; `registerGuardPasses` in `lib/Frontend/GuardPass.cpp` (RFC 0035 §1, amendment 1; RFC 0036 §1) |
| Change fortification or ASan's contract (`_FORTIFY_SOURCE=3`, `__SANITIZE_ADDRESS__`, `-fno-weavec-asan-compat`) | `applyAsanCompat`, `wantsLibraryChecks` and `AsanOptionsReset` in `lib/Frontend/Driver.cpp` (RFC 0036 §1, §5); tests `test/Driver/fortify.c`, `asan-compat.c`, `asan-compat-fortify.c` |
| Change which accesses get a guard    | `lib/Frontend/GuardInsert.cpp` (`GuardInsert`, at `PipelineStartEP`: the markers `__weavec.guard`, `.range`, `.strlen`, `.disjoint`, `.scope`; RFC 0035 §2.1, amendments 1–2); what a call reads of a structure passed by value (`copyPassed`; amendment 15, test `test/Guards/passed-by-value.c`); the processor's vector instructions (`vectorAccesses`, `inlineVectorWrappers` in `GuardVectors.cpp`, `MarkerLane`; amendment 16, tests `test/Guards/vector-instructions.c`, `ir-vector-instructions.c`) |
| Change C++ support (the driver mode, hardening macros, `new`/`delete`, exceptions, containers, `library-assertion`) | `cxxDriverMode`, `wantsLibraryChecks` in `lib/Frontend/Driver.cpp`; `unpoisonBeforeNoReturn` (landing pads, `exits`/`unwinds` rows) in `GuardFrames.cpp`; `reportLibraryTraps` in `GuardExpand.cpp`; `runtime/weavec_cxx.c`, `weavec_unwind.c`, the container annotations in `weavec_asan.c` (RFC 0039); libraries with an `operator delete` of their own (`bindsDelete`); tests `test/Guards/cxx-*.cpp`, `container-overflow.cpp`, `library-assertion.cpp`, `test/Driver/cxx-driver.cpp`, cases `test/cases/detection/cxx/` |
| Change how a library call is guarded, fortified limits included | `lib/Frontend/GuardLibrary.cpp` (row-driven guards, `wrapper(…)` redirection, `chk` object sizes, field limits and `limit` arguments, `wide` rows scanned by `__weavec_rt_wcslen`, `%s`/`%n` arguments, thunks of library functions whose address is taken, `scan` arguments guarded after the call; RFC 0037 §5, §10; RFC 0038 §2); the rows and their clauses in `lib/Core/LibrarySpec.txt` (one unit test per row in `unittests/Core/LibrarySpecTest.cpp`); the wrappers, their limits and the number parsers in `runtime/weavec_libc.c` (RFC 0035 §2.5, amendment 7; RFC 0036 §6); tests `test/Guards/checked-calls.c`, `intra-object.c`, `library-scan.c`, cases `test/cases/semantics/library/scan-*.c` |
| Change the rules that remove guards  | `GuardPrune` (`PeepholeEP`; `pruneGuards` in `lib/Frontend/GuardInsert.cpp`: rule 6.1 after inlining) and `GuardExpand` (`OptimizerLastEP`; `lib/Frontend/GuardExpand.cpp`: rules 6.1–6.3); the passes' entry points are in `GuardPass.cpp`; `lib/Frontend/GuardLoops.cpp` (`GuardLoop`, `VectorizerStartEP`: loop versioning, rule 6.4); `lib/Frontend/GuardCompares.cpp` (`liftComparisons`, in the same pass: the bounds comparisons of safe code that hold in a loop's first and last iteration, RFC 0042 amendment 37; tests `test/Guards/ir-lifted-comparisons.c`, `lifted-comparisons.c`); each removal must stay monitored by `verify` mode |
| Change the inline checks (fast paths, null bases) | `lib/Frontend/GuardPass.cpp`, `GuardPassImpl.h`; the shadow encoding in `runtime/weavec_rt.h` (RFC 0035 §2.2–§2.4, amendments 3–4; RFC 0037 §7); a long range in one heap block (`LongRange` in `weavec_guard.c`, `weavecRtInOneBlock`; RFC 0035 amendment 17); tests `test/Guards/ir-inline-check.c`, `null-base.c` |
| Change colors (who gets which, which accesses are checked, the slow path) | `colorRoot` and `loadRootShadows` in `lib/Frontend/GuardExpand.cpp` (roots through integer arithmetic, phis and selects: RFC 0038 §3), the frame colors in `GuardFrames.cpp`, the loop ranges' color test in `GuardLoops.cpp`; `weavecRtColorOfHeap` in `runtime/weavec_alloc.c`, `__weavec_rt_jump` and `__weavec_rt_color_ok` in `weavec_guard.c` (RFC 0037 §7–§8); tests `test/Guards/color-jump.c`, `color-roots.c`, cases `test/cases/semantics/colors/` |
| Change returned frames (use after return) | the exit shadow in `lib/Frontend/GuardFrames.cpp`, `settle` in `runtime/weavec_guard.c` (RFC 0037 §9); test `test/Guards/use-after-return.c` |
| Change stack frames, shared frame space, scopes, dynamic allocas, non-local exits | `lib/Frontend/GuardFrames.cpp` (RFC 0035 §3, amendment 5; RFC 0036 §2: `StackLifetime`); tests `test/Guards/ir-frames.c`, `shared-frame.c`, `stack-overflow.c`, `use-after-scope*.c`, `vla-overflow.c`, `alloca-entry.c`, `longjmp.c`, `ir-noreturn.c`; case `test/cases/determinism/shared-frame_ok.c` |
| Change global redzones and registration | `lib/Frontend/GuardGlobals.cpp`; `__weavec_rt_globals_register` in `runtime/weavec_guard.c` (RFC 0035 §4, RFC 0036 §4); tests `test/Guards/ir-globals.c`, `global-overflow.c`, `test/Driver/image-globals.c`, `shared-virtual.cpp` (globals that another image may define: `isPreemptible`, RFC 0056 amendment 71) |
| Change unsafe regions                | `lib/Frontend/UnsafeRegions.cpp` (the AST collector; `no_sanitize("address")` functions too; RFC 0035 §2.6, amendment 8) |
| Change the enforcement ledger or the summary line | `lib/Frontend/EnforcementLedger.cpp` (`weavec-ledger` version 7, `EnforcementLedgerVersion`; RFC 0035 §9, amendment 10; RFC 0042 §10: the `functions` list and `runAudit`; RFC 0043 §11: `owns`, the `fields` list, the `reference` reason; RFC 0044 §12: C++ members, the kinds `shared` and `erased`, `weavec-audit` version 3); tests `test/Guards/ledger.c`, `test/Driver/safe-cxx-units.cpp` |
| Change the allocator, the quarantine or when to sweep | `runtime/weavec_alloc.c` (arena, slot words, quarantine, huge blocks, the heap's shadow; the soft and hard budgets and the pacing, `overBudget`; recycling in address order; RFC 0036 §3; thread caches, spare regions for full classes, the 64 MiB default, RFC 0037 §2), `weavec_malloc.c` (the `malloc` family; C23's sized releases are `free_sized`, RFC 0040 amendment 18); pages that the program unmapped (`weavecRtReserve`, `weavecRtUnreserve`, `heldFor`; `__weavec_rt_munmap` in `weavec_libc.c`; RFC 0036 amendment 12, test `test/Guards/unmapped-memory.c`); `rt_test` tests `pacing`, `sweep-*`, `thread-caches` |
| Change the leak check (`WEAVEC_RT_LEAKS=1`, `__lsan_*`; RFC 0065) | `weavecRtFindLeaks` in `runtime/weavec_sweep.c` (when, the threads, the roots); *Leaks at exit* in `weavec_alloc.c` (the mark through live blocks, `reach`, `lose`, `weavecRtLeaksFound`; blocks that stay: `WeavecRtStays`, `staying`) and in `weavec_report.c` (`weavecRtReportLeaks`, `checkLeaks`); test `test/Guards/leaks.c` |
| Change the sweep                     | `runtime/weavec_sweep.c` (stopping threads: Darwin `thread_suspend`, Linux signals; the roots: registers and vector registers, stacks, thread-specific data, readable mappings, the image table for the dyld shared cache; the conservative mark and its workers; RFC 0036 §3.4, RFC 0037 §1, §3); `rt_test` tests `sweep-*`, `*-is-scanned`, `vector-registers-are-scanned`, `signals-during-sweeps`; threads in a system call (`noteCall`, `waitOn`, `goOn`) |
| Change ASan's interface              | `runtime/weavec_asan.c` (RFC 0036 §5); test `test/Guards/use-after-poison.c`, case `test/cases/determinism/asan-pool_*.c` |
| Change the rest of the runtime (slow paths, reports) | `runtime/weavec_guard.c` (slow paths, ranges, strings, frames' helpers, globals, fortified-size failures), the fault handler in `weavec_report.c` (RFC 0037 §6, RFC 0038 §4), `weavec_report.c` (report formats and their JSON, `WEAVEC_RT_*` variables, a function's own name and its one frame, `ownName` and `entryOf`, the check for a second runtime and a foreign allocator, RFC 0038 §1; RFC 0040 §5–§7), `weavec_stack.c` (the unwinder and the stack store, RFC 0040 §1–§2), `weavec_symbolize.c` (the symbolizer's client, RFC 0040 §4; its Linux side `lib/Frontend/Symbolizer.cpp`, `--weavec-symbolize`), `weavec_rt.h`; its C test `runtime/test/rt_test.c` (CTest `runtime`); cases in `test/cases/semantics/runtime/` |
| Change the runtime's library, its link line and fallbacks | `runtime/CMakeLists.txt` (the shared library, its export list `weavec_rt.exports`, the `-static` archive); `lib/Frontend/Driver.cpp` (`addRuntimeLibraries`, `-fweavec-rpath`, `runtimeObstacle`, `checkLinkInputs`; RFC 0038 §1); a safe library in a program that another compiler linked, whose `free` the runtime serves: `runtime/weavec_host.c` (amendment 31; its own blocks, amendment 33; test `test/Guards/host-program.c`); `test/Driver/runtime-link*.c`, `shared-images.c` |
| Change `weavec-cc` (driver, cc1 wrapping, flags) | `lib/Frontend/Driver.cpp` (`DriverOptions::consume`, `driverFlagsHelp`, `runCc1Job`, `createAction`), `include/weavec/Frontend/Driver.h`, `tools/weavec-cc/main.cpp`; document flags in `docs/pages/reference/cli.md` and `WEAVEC_RT_*` variables in `docs/pages/reference/runtime.md`; a build system's probes, which are no files of the program (`isProbe`) |
| Change how a toolchain is built, laid out or released | `cmake/WeaveCLLVM.cmake` (`WEAVEC_SELF_CONTAINED`: static LLVM on Linux), `cmake/WeaveCBundleLLVM.cmake` (Darwin's bundled libraries), `cmake/WeaveCInstall.cmake` (the layout, `cpack`), `.github/workflows/release.yml`, `packaging/`, `scripts/check-toolchain.py`, `scripts/render-formula.py` (RFC 0038 §6) |
| Debug what a guarded program did     | the report's first line names the kind, the access and the address; then come the access's stack, a paragraph for its object (a heap block with its allocation and release stacks, a local of a named frame, a global and its definition) and a summary line; `WEAVEC_RT_REPORT_FORMAT=json` writes it as one JSON line; `WEAVEC_RT_SYMBOLIZE=0` leaves frames as module and offset, which `weavec symbolize <log>` names later; `-fweavec-checks=report` prints each failing site once and goes on; `WEAVEC_RT_STATS=1 ./prog` prints the runtime's counters (sweeps and their pauses included) at exit; `-fweavec-ledger=out/ -fweavec-summary` shows which accesses kept their guard |
| Debug the passes                     | `weavec-cc -O2 -S -emit-llvm file.c -o -` (the expanded guards and the frame layout); `-mllvm -print-after-all` (the markers through the pipeline; the passes print as `weavec::frontend::GuardInsertPass` and so on); `-fweavec-checks=verify` (removed guards kept as monitors) |
| Add or run a test case               | `test/cases/README.md`, `scripts/run-cases.py`         |
| Measure on real code                 | `scripts/corpus-gate.py`, `test/corpus/` (README, manifest with per-platform forms, expected ratchet, triage, prerequisites, the programs tier) |
| Change typed memory in safe functions (field annotations, bounds of loaded pointers, the comparisons' form, conversions at stores, calls and returns, store pairs, strings, the audit) | the typed rules and `annotateFields` in `lib/Frontend/SafeCheck.cpp`; `lib/Frontend/SafeInherit.cpp` (annotations a definition leaves out); `lib/Frontend/GuardTyped.cpp` (reading the annotations, count reads, store pairs, those of an element too (`sameStruct`; `sameNumber` in `SafeCheck.cpp`; amendment 42), zeroed locals); `SafeBounds` in `lib/Frontend/GuardSafe.cpp` (`boundedField`, `outside`, `convert*`, `findStrings`); released blocks in `runtime/weavec_alloc.c`, `__weavec_rt_convert_fail` in `weavec_guard.c` (RFC 0042); strings made in place (`madeString`), out parameters that are elements (`outParameter`); what a call returns of another object (`mayHold`, `onlyStrings`, `elsewhere`; amendment 40); tests `test/Safe/typed-rules.c`, `test/Guards/typed-*.c`, `ir-typed.c`, `test/Driver/typed-units.c`, cases `test/cases/typed/`, `rt_test` `release-keeps-bytes` and `sweep-follows-released-blocks`; the guide `docs/pages/guides/safe-c/bounds.md` |
| Change Safe C (the one safe tier, its rules, annotations, bounds checks, entry points, heap-placed locals, `weavec explain`) | `lib/Frontend/SafeCheck.cpp` (the rules and the table, `include/weavec/Frontend/SafeCheck.h`), `lib/Frontend/GuardSafe.cpp` (bounds, entries, heap placement), `resources/include/weavec.h`, the rules' pages `resources/safe/rules.md` (one section per rule, embedded for `weavec explain` (`lib/Frontend/Explain.cpp`), rendered as the site's rules reference, examples compiled by `docs/scripts/check-examples.py`) (RFC 0041, RFC 0043 §1, §12); tests `test/Safe/`, `test/Guards/safe-*.c`, `ir-safe.c`, cases `test/cases/safe/`; the guides `docs/pages/guides/safe-c.md` and `docs/pages/guides/safe-c/` |
| Change what is said of a `WEAVEC_` name that is no annotation | `lib/Frontend/AnnotationNames.cpp` (`AnnotationWatch`, a watcher of the preprocessor's tokens; what other tools call each annotation: `Synonyms`; RFC 0041 amendment 41); test `test/Safe/annotation-names.c` |
| Change ownership (`WEAVEC_OWNED`, owners, borrows and references, the rules `owner-*`, `stale-borrow`, `call-alias`, the table's `ptr:owned` results and `owner` arguments) | `lib/Frontend/SafeOwnership.cpp` (the dataflow over Clang's CFG and its errors), `OwnedAnnotation` in `include/weavec/Frontend/SafeCheck.h`; the `owned`, `owner` and `release` clauses in `lib/Core/LibrarySpec.txt`; locals that own with no annotation, from what the function does with them (`findTaker`, `givesUp`, `foundLocals`, `regained`), and local arrays whose elements do (`findElementOwners` in `lib/Frontend/SafeElements.cpp`, `endsUnread`), and those that borrow a place's block until the place is assigned (`Slot`, `Behind`, `lendLocal`, `takeBack`, `giveOn`, `borrowerOf`), what may run before a moved slot is assigned (`assignedNext`, `assignedFrom`, `startOf`, `shiftOf`, `leavesAlone`, `releasedWithArray`, `movedWithArray`), a `memmove` of owners (`movesElements`, the marker `__weavec.moved` that `GuardTypes.cpp` expands), which parameters' owners a function of the file changes (`mayChange`, `ownChanges`), what its callers give it there (`emptyInCalls`, `whoGives`), links whose state is not known, compared with null when the program runs (`startsLink`; the marker `__weavec.starts`, which `TypeMarks::starts` puts and `GuardTypes.cpp` expands; the report `owner-leak`), a local after a function of the file stored its block (`lendKept`, `summarizeKept`), a member just stored elsewhere (`Flow::stored`), a node taken out through its link back (`unlinkedBy`, `findUnlinked`, `takenOut`, `unlinksIn`, `endUnlinked`, `leavesToCaller`; the marker `__weavec.unlinks`), where a cursor walks on from (`BorrowState::walks`, `walksFrom`), a function that takes a block only with some results (`Outcome::owned`, `leavesWith`, `givenUnless`, `refineResult`, `UseFinder`), a rotation (`takeAbove`), an element's block that grows (`regrown`) and a table whose elements move to a larger one (`movedThrough`), a gap closed in an array of owners (`closesGap`, `movesWithin`), a slot's address returned (`returnsSlot` in `SafeCheck.cpp`), which members a call changes (`OwnerMembers`, `rootsOf`, `returnedBelow`, `membersOf`, `changedBelow`), a local that is a buffer inside the frame or a block (`StateInside`, `insideLocals`, `findInside`), a pointer that steps along an array of owners (`cursorOf`, `OwnerState::past`), a result that is only null (`onlyNull`), which function releases a block (`ptr:owned(NAME)`, `familyOf`, `checkFamily`, of a member `familyAt`), a parameter that is taken and kept below another argument, across files (`WEAVEC_OWNED WEAVEC_ESCAPES`: `keptBelow`, `lendDeclared`, `checkKept`), a null comparison of what is gone (`onlyNullTest`), a block taken out or made (`BorrowState::elseNull`, `takeInto`), the locals above a node that a function made (`BorrowState::above`, `summarizeWithin`, `aboveResult`), two arguments apart by the members the callee names (`touchedBy`, `touchesApart`, `BorrowState::part`; one that the callee uses as a reference: `onlyRefers`), the place that a comparison finds to own a block (`Compared`, `comparedIn`, `refineSame`, `whereEqual`, `lastOf`, `takeClosed`), what a function did with the block of a pointer it was given, by its result (`Outcome::stayed`, `BorrowAnswers`, `endTaken`), and the locals that are copies of it (`Flow::names`), a walk that keeps the parent (`findPairs`, `noteWalk`, `refineWalks`), a link that is assigned after its node was stored (`filledLater`, `holesIn`, `fillHole`), a call that moves blocks and releases none (`movedBy`), a local read from an owner in the block that a function releases (`readAfter`), a struct made to search with (`findSearchKeys`), a struct copied after its tag was tested (`emptyByTag`, `lib/Frontend/SafeTags.cpp`), a link in a struct within the node (`nodeMember`, `linkIn` in `SafeCheck.cpp`), a node that leaves a list while it is walked (`BorrowState::link`, `savedLink`, `endNodes`, `walkedOn`, `takesOutThrough`, `foundElsewhere`), the lists of `<sys/queue.h>` (`resources/include/weavec/queue.h`; the fixer's include: `ownedLists` in `SafeFix.cpp`), the path on which a block is lost (`heldWhen`, `edgesInto`), the first turn of a loop that builds a list (`firstTime`, `changedOnce`), a walker and the node it left (`findStep`), a node told to be the first by its place (`refineFirst`), calls that change no global (`leavesGlobals`), a static function that frees its parameter (`givenBelow`), a node freed with a link of its own (`dropsLink`, `linksReleased`), an annotated local that only borrows (`betterBorrowing`), `?:` between owners (`eachChoice`, `storeChoice`), two owners of which one is null (`Flow::either`), a result that lost its `const` (`checkConstResults`), a node put in the place of another (`Replacements` in `SafeCheck.cpp`, `takenLater`), a test of a copy of an owner's place (`Flow::copies`), paths that flags, repeated tests and the arms of a `?:` keep apart (`lib/Frontend/SafePaths.cpp`, `solveApart`, `betterApart`), a C function's body read without parentheses (`lib/Frontend/SafeSpelling.cpp`: `dropParentheses`, and `sourceText`, `balanced`, `beforeParentheses` for what the source says), what a tagged union still holds where its struct is left (`unionOwners`, `lostInUnion`; a member's use says the tag: `refineMember`), an element taken out of an array whose count goes down, which the compiler clears (`clearedTaken`, `clearRefill`, `clearedLater`, `startsShift`, `SafeUnit::takes`, and one whose place the last takes unless it was the last: `removedAt`, `orderIn`, `testedApart`; the marker `__weavec.taken`, which `TypeMarks::takes` puts and `GuardTypes.cpp` expands), and that the fixer never clears one that may be the one just stored (`mayPutBack`), an owner in an element or behind a reference that is stored over at once (`lib/Frontend/SafeRefills.cpp`, `checkRefills`), what a function of the file may release, by its types (`releasesOf`, `mayRelease`, `mayBeIn`, `madeIn`), the last node of a list and the first (`Replacements::lastOf`, `wasLast`, `startsList`, `OwnerSummary::lasts`), an argument into a block that another argument owns (`blockWithin`, `mayReleaseIn`), a tagged union released unseen (`checkUnions`), results that point into what a parameter owns, in a header (`OwnerSummary::lentAt`, `checkLentResult`), what both ways of an `if` start (`findSet`, `forEachAlways`), what a function of the file leaves in the elements of a table (`leavesBlank`, `mayEmpty`), an element that turned out to be null (`Flow::unnamed`, `refineUnnamed`) elements released one at a time before their array ends (`endsWithArray`), a loop that takes every match out of a list with the node before in a local (`onward`, `trailOf`, `passedTo`, `stepOver`, `goneOn`; the walk's node in a second local that releases it: `victims`, `findVictim`, `victimOf`, `goesTo`), a function that takes a node and does not reach its link (`untouched`, `passedEmpty`), a part of an object that is released with it (`endsWithBlock`, `inFirstPart`), what does not run for a call that gives a 0 (`lib/Frontend/SafeZeros.cpp`: `zeroArguments`, `notRun`), an owner that a call of another file fills again (`fillsAgain`; the compiler stores null first: `TypeMarks::fills`, `SafeUnit::Taken::Filled`), what an argument of null leaves in the object beside it (`Outcome::given`, `keepsArgument`), and what a function of another file may release, by its arguments' types (`ownedUnder`, `outlastsByTypes`, `apartByTypes`, `releasesByTypes`, `releasesNoneOf`) (RFC 0043, amendments 29 to 197), a function that takes one element (`givenElement`, `changesAnother`, `OwnerChanges::elements`), what a `void *` result of another file's function is (`resultUnder`); `weavec_leak` in `weavec.h` (amendment 71); opaque handles (`opaque`, `releasesHandle`, `closes`), functions that never return (`inferNoReturn` in `SafeEnds.cpp`), a list whose head a local keeps (`findKeptHead`), a node made and pushed in one call (`pushesNew`), a pointer that is only stored or set (`onlyStores`, `onlySets`), a reader made from what it reads (`findReader`, `holdsMade`), what is below a global (`slotOf`, `steady`), pointers to `const` that only read what is below a parameter (`constLocals`, `readLocals`, `staysBelow`, `summarizeLent`), what stands before a walk's step (`onlyLooksAt`), a function that is given an object and what owns it and releases nothing (`changesNoneOf`), which call of another file ended a borrow (`releasedWithin`), an operand beside a call that ends it (`besideCall`, `endsBeside`), a link whose node is cleared or released next (`clearedInSight`), the reading of a function that is reported (`errorsWith`, `betterApart`), what a call that keeps a struct is given (`contentsGiven`), a node that a function released if it found it (`summarizeUnlink`); tests `test/Safe/ownership*.c`; the guide `docs/pages/guides/safe-c/ownership.md`, `docs/pages/reference/specification.md` (W5), (O1)–(O5) |
| Change Safe C++ (which functions are safe, the kinds of types, moves, borrows and views, the expression rules, erased classes) | `lib/Frontend/SafeCxx.cpp` (`CxxUnit`: the unit's safe functions, lambdas and instantiations, the ledger's functions and members; `CxxRules`: `raw-owner`, `index-single`, `pointer-cast`, `pointer-bytes`, `union-pointer`, `not-modeled` and the rest), `SafeCxxFlow.cpp` (the dataflow: loans with a root and a depth, what ends them, `owner-moved`, `stale-borrow`, `call-alias`, `owner-path`, `escape`), `SafeCxxKinds.h` (holds owners, lends, view, accessor: structural, or from Clang's `gsl::Owner`/`gsl::Pointer`; shared, erased and reset functions from the table; never by name); `SafeNames.cpp` (the symbols that the rules and the passes both use, a number for each lambda: `numberLambdas`, `cxxInternal`; RFC 0047 amendment 25); the class rows of `lib/Core/LibrarySpec.txt` (`class … : erased`, `shared`, `resets(…)`); the rules' pages `resources/safe/rules.md` (`### In C++` parts, `safe-cxx`, examples compiled by `docs/scripts/check-examples.py`) (RFC 0044 and its amendments); owners made and adopted (`soleOwner`, `ownedAtOnce`, `adopts`); tests `test/Safe/cxx-*.cpp`, `test/Driver/safe-cxx-units.cpp`; the guides `docs/pages/guides/safe-cxx.md` and `docs/pages/guides/safe-cxx/`, `docs/pages/reference/specification.md` (X1)–(X6) |
| Change thread safety (sendable, shareable and frozen types, locked classes, thread starts, loans, guards, globals, `WEAVEC_SENDS`, the `const` path) | `CxxKinds::sendable`, `shareable`, `frozen`, `lockedClass`, `holdsThread` in `lib/Frontend/SafeCxxKinds.h`; in `lib/Frontend/SafeCxxFlow.cpp` `threadStart`, `cross`, `crossCopy`, `slotOf`, `joinsEach`, `lentUse`, `constUse` and `readsLent` (what a lent owner owns; amendment 47), `lockedUse`, `lockCall`, `declareGuard`, `threadMember`, `sends`, `ended`; `global`, `constView` and the `spawns`/`unshared` rows in `lib/Frontend/SafeCxx.cpp`; `threadFacts` and `threadGlobals` for the ledger; what is called while no other thread runs (`alone` rows: `askAlone` in `GuardLibrary.cpp`, `__weavec_rt_alone`; amendment 43, test `test/Guards/called-alone.cpp`); the class rows of `lib/Core/LibrarySpec.txt` (`thread`, `joins(…)`, `detaches(…)`, `lock`, `guard`, `locks(…)`, `shareable`, `spawns`; `function std::async : spawns;`), `SendsAnnotation` (RFC 0046); why a type is not shareable (`why`, `innerBlocker`), constant tables (`StaticViews`, `givesNumbers`), `takesAsConst`; classes derived in other files (`Relying`, `noteRelied`, `forEachUnfit` in `SafeCxxKinds.h`, `recordDerived` in `SafeCxx.cpp`, the records `P` and `Q` and `checkDerivedClasses` in `Definitions.cpp`; amendment 49, test `test/Driver/threads-derived.cpp`), a lock that is reached through a smart pointer or an optional (`LockedObject`, `lockedObject`, `replaced`, `inherited`; amendment 55, test `test/Safe/cxx-lock-owners.cpp`), what is only copied out of a `const` object (`copiesGiven`, `comparedOnly`; amendment 54, test `cxx-copied-from-const.cpp`), a list and its iterators under one lock (`lockedSends`, `listPositions`, `besideList`, `keepsPositions`, `mayGiveElements`; amendment 50), the member that is the cause (`reasonIn`, `unsafeMember`; amendment 51; of a read under a shared lock, amendment 53); tests `test/Safe/cxx-thread-*.cpp`, `cxx-lock-held.cpp`, `cxx-lock-callables.cpp`, `cxx-try-lock.cpp`, `cxx-sent-copies.cpp`, `cxx-sends.cpp`, `cxx-const-path.cpp`, `cxx-globals.cpp`, `test/Driver/safe-cxx-threads.cpp`; the guide `docs/pages/guides/safe-cxx/threads.md`, `docs/pages/reference/specification.md` (Z1)–(Z6) |
| Change the fast mode (typed allocations and pools, believed pointers, trusted library functions and their clones, frames that share no bytes, the result check, the switching-storage case of `escape`) | `lib/Frontend/GuardFast.cpp` (`markAllocations`, `typeAllocations`, `believedAccess`, `cloneTrusted`, `checkResults`); the symbol lists and `TrustedCalls` in `lib/Frontend/SafeCxx.cpp`; `switchingStore` in `SafeCxxFlow.cpp`, `switches` in `SafeCxxKinds.h`; the `typed(…)` clause of `lib/Core/LibrarySpec.txt`; the pools in `runtime/weavec_alloc.c` (`poolAlloc`, `poolRelease`, `givePooled`), `__weavec_rt_new_typed` in `weavec_cxx.c`, `__weavec_rt_fast_program` in `weavec_asan.c`, `__weavec_rt_frame_escape` in `weavec_guard.c` (RFC 0045); what an access at a variable offset is believed for (`believedObject`, `dropBounded`), copies that cannot overlap (`neverOverlap`); tests `test/Guards/ir-pools.c`, `ir-believed.cpp`, `ir-trusted.cpp`, `typed-reuse.c`, `typed-reuse.cpp`, `stack-escape-result.cpp`, `test/Safe/cxx-switching.cpp`, `test/Driver/safe-checks-modes.cpp`, `rt_test` `pool-*`; the guide `docs/pages/guides/builds.md`, `docs/pages/reference/specification.md` (Y1)–(Y6) |
| Change what RFC 0050 checks once (checked views, views made from pointers, range-based `for`, a pooled slot's shadow, the short paths, hardening) | `TrustedCalls` (`checkedView`, `viewLayout`, `madeView`, `rangeFor`) in `lib/Frontend/SafeCxx.cpp`, `libraryHardened` in `SafeCheck.cpp`; `guardMadeViews`, `rangeElement` and the range calls of `cloneTrusted` in `GuardFast.cpp`; `class … : checked` in `lib/Core/LibrarySpec.txt`; `keepsShadow`, `poolTake`, `poolGive`, `lookPool` in `runtime/weavec_alloc.c`, `__weavec_rt_tests_released`, `announce` in `GuardFast.cpp`; texts given to the library, checked once (`class … : texts`, `takesTexts` and `textOf` in `SafeCxx.cpp`, `guardTexts` in `GuardFast.cpp`, the bundle `TrustedBundle` in `GuardLibrary.cpp`, self-pointing locals in `escapes`, `GuardExpand.cpp`, `givesObject` and `boundTables` in `GuardSafe.cpp`; amendment 13); a string's own text (`givenTexts`, `givenText` in `GuardLibrary.cpp`; amendment 14) and `std::format` (`class … : formats`, `isFormat`, `formattedTexts`; the copies of a library class's virtual functions, `tableAt` in `GuardFast.cpp`; amendment 15) (RFC 0050); tests `test/Guards/texts.cpp`, `ir-texts.cpp`, `ir-views.cpp`, `view-made.cpp`, `range-instances.cpp`, `ir-pools.c`, `typed-reuse.cpp`, `test/Safe/typed-rules.c`, `rt_test` `pool-keeps-shadow` |
| Change a fast unit's heap path (the threads' entries, `__weavec_rt_take` and `__weavec_rt_give`, refill and flush, joining fresh slots, typed `realloc`, when the short paths are off; RFC 0055) | `PoolEntry`, `takeEntries`, `entryCount`, `shortPaths`, `poolTake`, `poolGive`, `refillEntry`, `flushEntry`, `joinPool`, `weavecRtReallocTyped`, `__weavec_rt_take`, `__weavec_rt_give` in `runtime/weavec_alloc.c`; `weavecRtForeign` (`findProgramAllocator` in `weavec_malloc.c`, `findReplaced` in `weavec_cxx.c`); the `typed(take, F)`, `typed(give, F)`, `typed(realloc_typed, 0)` and `typed(strdup_typed, 8)` clauses of `lib/Core/LibrarySpec.txt` (`CharBlocks`: a block of `char`, whatever it is assigned to); `typeAllocations`, `allocationRecord` and `prepareFast` in `lib/Frontend/GuardFast.cpp`, the `give` and `realloc_typed` redirections in `redirect` (`GuardLibrary.cpp`); tests `test/Guards/ir-pools.c`, `typed-reuse.c`, `reference-load.c`, `rt_test` `entries-*`, `realloc-keeps-type`; `docs/pages/reference/specification.md` (O4), (Y1) |
| Change what a fast unit believes, kept parameters or placed locals (RFC 0048) | `typedAccess`, `typedPointer`, `checkStep`, `inHand`, `placeLocals` and the split of inline functions in `lib/Frontend/GuardSafe.cpp`; `shadowless` in `GuardFast.cpp`, the `memcpy` and `memset` of a header (`findFills`, `fillOf`, `callPlain`; amendment 29); the plain frames in `escapes` (`GuardExpand.cpp`); the heap string check in `expand` (`GuardExpand.cpp`) and `__weavec_rt_string_entry` in `runtime/weavec_guard.c`; `Kept` and `keptAddresses` in `lib/Frontend/SafeCxx.cpp` (`callOrigins`: what an accessor returns; `makes`: the constructors the library's templates run), `keptInside` in `SafeCxxFlow.cpp` (an address in a struct), `holdsInside` and `ownBytes` in `SafeCxxKinds.h`, the placement marks in `SafeChecker` (`SafeCheck.cpp`); the `call-args` and `index-single` cases `positionIntoSingle`, `libraryAccess`, `readsEnd` in `SafeCheck.cpp`; the pools' slot lists in `runtime/weavec_alloc.c`; where a reference is made to an object (`findReferences` and `refers` in `SafeTypes.cpp`, the marker `__weavec.refers`, `guardReference` in `GuardFast.cpp`, `holdsObject`; amendment 31, test `test/Guards/references-made.cpp`; what a local tuple holds, `heldReference`, amendment 32, test `held-references.cpp`), and an element of an array that a smart pointer owns (`TypeMarks::element`, the table's `elements`; RFC 0045 amendment 31); what a kept address may be in (`contents`, `holderOf`, `inOwnLocal`, `partOf`, `standardKeeps`), arrays in objects (`findElements`, `elementOf`, `guardLarge` in `GuardSafe.cpp`); tests `test/Safe/cxx-kept.cpp`, `cxx-kept-inside.cpp`, `cxx-kept-forwarded.cpp`, `cxx-ends.cpp`, `test/Guards/placed-local.cpp`, `ir-typed-cxx.cpp`, `ir-strings.c`, `stack-escape-entry.cpp`, `test/Driver/safe-checks-modes.cpp` |
| Change the fixes errors carry, the evidence, or `weavec fix` (RFC 0049) | `FixPlanner` in `lib/Frontend/SafeFix.cpp` (wants, evidence E1–E7, edits, notes), the `want(...)` calls beside the rules' reports in `SafeCheck.cpp`, `SafeCxx.cpp`, `SafeCxxFlow.cpp`; `include/weavec/Frontend/RuleFix.h`; the fixer in `lib/Frontend/Fixer.cpp`; the ledger's `errors`, `evidence`, `command`, `files` and the audit's plan in `EnforcementLedger.cpp`; `useOf`, `viewReleased`, `sayEndless`, `systemOwns`; tests `test/Safe/fix-*.c*`, `notes.c`, `test/Driver/safe-fix*.cpp`, `safe-survey.cpp`, `unittests/Frontend/RuleFixTest.cpp`; the rules' page `fix` |
| Change what a safe function leaves undefined (definitions, stops, probes, the rules that reject what asserts, the comparison at the link) | `lib/Frontend/GuardDefine.cpp` (`defineSafe`, run first by GuardInsert; `dropZeroLocals`: the padding of a struct made in a local), the safe unit's options and `promoteSafeWarnings`, `assumingFlag`, `checkLinkInputs` in `lib/Frontend/Driver.cpp`; `lib/Frontend/SafeUndefined.cpp` (`assumed`, `bool` bytes, member pointers, owners of a base), `SafeHandlers.cpp` (`signal-handler`: what a handler may do; the table's `signal-safe` functions); `lib/Frontend/Definitions.cpp` (`recordDefinitions`, `emitDefinitions`, `readLink`); the `handler` row clause of `lib/Core/LibrarySpec.txt`; `__weavec_rt_unreachable`, `__weavec_rt_missing_return`, `__weavec_rt_division`, `__ubsan_handle_missing_return` in `runtime/weavec_guard.c`; the alternate signal stacks and `stack-exhaustion` in `runtime/weavec_report.c` (RFC 0051); the list `resources/safe/undefined.md` and `scripts/check-undefined.py`; `checkDeclared`, `canonical`; tests `test/Guards/ir-defined.c*`, `unreachable.cpp`, `missing-return.c*`, `division.c`, `stack-exhaustion.cpp`, `test/Safe/assumed.c*`, `signal-handler.cpp`, `bool-bytes.cpp`, `defined.c*`, `undefined-translation.c*`, `fix-assumed.cpp`, `test/Driver/safe-flags.cpp`, `definitions.cpp` |
| Change what a callable or a container holds (callables by their loans, the narrowing, binders and pointers to member functions, the library's containers of views, out parameters, polymorphic objects, globals, `mutable`, `= default`, results a type does not show; RFC 0053) | `anyCallable`, `reachOf`, `lambdaReach`, `changedBy`, `deepen`, `holdsCallable`, `closures`, `keptCallable`, `heldIn`, `outStored`, `onlyPolymorphic`, `known`, `shows`, `changesGlobals`, `referencesIn`, the `Global` roots and the `escape` cases of `returned` in `lib/Frontend/SafeCxxFlow.cpp`; `libraryOfViews`, `readsOnly`, `polymorphicHolder`, `mutableOwners`, `runsProgram`, `ownsBlocks`, `changesOnly` in `SafeCxxKinds.h`; an object that points into itself: `pointsIntoItself`, `nodeIterators`; what a lambda's body leaves in its captures: `storesViews`, `handsTemporaries`, `leaves`; classes that a file only names, completed before the rules run (`completeTypes` in `lib/Frontend/SafeComplete.cpp`), and views behind `struct Impl;` (`hidesBorrows`, `showsBorrows`, `declaresBorrows` in `SafeCxxKinds.h`; amendment 113); a range of views that a container copies (`copiesElements`; amendment 115); what a member keeps of its own object in a class that cannot be copied (`pin` in `SafeCxxKinds.h`; amendments 83 and 84); a callback beside the object it looks into, adds to or changes a part of (`endsCaptured`, `outlasts`, `membersChanged`, `plainReference`; amendments 94 and 95); what a formatter is given (`class … : context`; amendment 120); views of a range's elements (`ofElements`, `ofOwner`; amendment 127), the locals of a `try` block at its handlers (`caught`, `endsLocal`; amendment 128); copies of polymorphic objects, what they hide and what refers to a whole object (`leadsToHolders`, `heldFrom`, `takesWhole`, `returnedBy`, `returnsInside`; `madeBorrowing`, `namesWhole`, `givesViews` in `SafeCxxKinds.h`; amendment 126); `memberItself`, `withoutBeyond`, `onlyCopies`, `ownedBy`; a view of an object's own part that is stored in what the object only refers to (`storedOutside`, `ownedByReceived`, `onlyBeyond`, `keepsViews` in `SafeCxxKinds.h`; amendment 147) and lambdas in a member of an object whose function runs them (`holdsLambda`, `keepMade`; amendment 148); callables that are made of others (`noteCopies`, `callerAnswers`; amendment 156), member functions that call themselves and copies of types that contain themselves (amendments 176 and 177, test `cxx-recursive-visitors.cpp`), a borrow into a member that a call leaves alone (`leavesBorrow` in `alias`; amendment 178, test `cxx-memoized-members.cpp`), what is lent to a constructor (`lentForCall`; amendment 157), nodes taken out of a container (`byReferenceTo`; amendment 158), variables declared `const` (`neverChanges`; amendment 159), views given to a member function of a base class (`hasNoPlace`; amendment 160); tests `test/Safe/cxx-loans-*.cpp`, `cxx-lambda-calls.cpp`, `cxx-lambda-stores.cpp`, `cxx-polymorphic-kept.cpp`, `cxx-ranges.cpp`, `cxx-own-*.cpp`, `cxx-local-callables*.cpp`, `cxx-registrars.cpp`, `cxx-callback-*.cpp`, `test/Driver/safe-fix-copies.cpp` |
| Change what a call of a member function whose body the unit has ends, what is read through a `const` owner, which library calls run nothing of the program, or what a step of a view of a range may change (RFC 0053, amendments 50 to 54, 63 to 68, 93 and 101) | `MemberFacts`, `CalleeFacts`, `factsOf`, `facts`, `returnedPart`, `viewRead`, `onlyReaches`, `onlyLent`, `givesOwn`, `leavesMember`, `runsMember`, `onlyLooks` (a body that only reads ends nothing; amendment 114), operators that are `static` or take their object explicitly (`objectArguments` in `SafeCheck.cpp`; amendment 173), a lambda that returns a reference into its own capture (amendment 174), `givenUp`, `shallowConst`, `stepsOf`, `readsHeld` in `lib/Frontend/SafeCxxFlow.cpp`; `onlySteps`, `runsProgram` in `SafeCxxKinds.h`; `surveying` in `SafeCxx.cpp` (`weavec fix` reads the bodies of functions that are not safe yet); tests `test/Safe/cxx-member-effects*.cpp`, `cxx-const-owner-reads.cpp`, `cxx-steps.cpp`, `cxx-results-apart.cpp`, `cxx-shallow-const.cpp`, `cxx-view-loops.cpp` |
| Change what a call may reach (reach by types, results, views' shallow `const`, lambdas' changes, `call-alias` for callables, kept callables, values built from borrows; RFC 0052) | `reaches`, `writesThrough`, `pointsAt`, `borrowing`, `mayBorrow`, `keptCapture` in `lib/Frontend/SafeCxxKinds.h`; `result`, `fit`, `lambdaChanges`, `lambdaObjects`, `closures`, `keptCallable`, `keptLambdas`, the `Reached` and `Runs` ends in `lib/Frontend/SafeCxxFlow.cpp`; which reference arguments a view is of, by the body or by `WEAVEC_LIFETIMEBOUND` (`resultOf`, `comesFrom`, `showsBody`, `unseen`, `onlyThrough`; RFC 0053, amendment 129; test `test/Safe/cxx-results-of-references.cpp`); how deep in its argument a result may point (`hidesWhere`, `hideWhere`, `Loan::deeper`, `endsDeeper`, and `mayOwn` in `SafeCxxKinds.h`; RFC 0053, amendment 98); calls through pointers and what `std::invoke` passes on (`calledType`, `parameterOf`, `passedOn`, `throughMember`; amendment 99); a view kept where no type shows it (`hidesKept`; amendment 100); structs of references, and what a polymorphic object may change (`checkApart`, `anotherMember`, `onlyRefers`, `reachedThrough`, `endsThrough`; amendment 107); views that are only lent (`lentView`, `checkLent`; amendment 108), and functions that keep nothing of their object (`lendsObject` in `SafeCxxKinds.h`, `bodyLets`, `madeLets` in `SafeCxx.cpp`; amendment 116); arguments apart: an object beside what it refers to, elements, two objects that share one (`changedThrough`, `changesPart`, `element` in `alias`, `otherPlace`, `shareOwner`, `endsShared`; amendment 109; views of one object: `holdsReferences`, `ledTo`, and `changesSame`, `leadsTo` in `SafeCxxKinds.h`; amendments 165 and 166); a member that can own nothing of the kind (`besideMember`; amendment 117), a callback beside a reference member that the callee does not use (`leavesNamed`; amendment 131), results that hold nothing they were given (`mayCarry`), elements that a container copies (`makesElement`) and local arrays of pointers (`arrayOfPointers`, `onlyIndexed`, `elementOfBraces`; amendment 132), members of what a pointer owns (`Root::part`, `Loan::select`; amendment 133) two members of a member (`Root::inner`; amendment 137), owners made from `this` (`givesOwner`; amendment 138), callables that an object does not keep (`onlyRuns`; amendment 139), and what is moved out of one (`movesPart`, `follow`, `halfOf`; amendment 134), values that are a view or an owner (`valueReturned`, `givesUpObject`; amendment 140), members that a call on the same object changes through (`MemberFacts::held`, `heldAnywhere`; amendment 141), the alternative of a variant (`class … : alternatives`; `alternative`, `holdsAsOne`, `saysWhich`; amendment 142), views apart from the object that holds them, for which callers answer (`Root::viewed`, `holdsNoneOfItself`, `isApartFromViews`, `partOfItself`, `membersMeet`, `onlyHolder`, `holdsPinned`; amendment 143) and members that the class joins (`MemberFacts::joined`, `joinedIn`, `withJoined`, `functionsGiven`; amendment 144), parameters that are only lent (`lentForCall`, `errorLent`; amendment 145), functions whose bodies change nothing they are given, themselves too (`leavesArguments`; amendment 154), the member that ends a borrow, for the note (`reachingMember`; amendment 155), and what a callback changes beside the object (`leavesNamed`, `ownsBelow`, `memberwise`, `alsoReads`; amendment 135); the elements of a tuple and the names of a structured binding (`elementField`, `halfOf`, `partOf`, `Root::twoElements`, `Root::within`, `movingAccessor`, `joinsElements` for `std::tuple_cat`; amendment 167), what a callable's result cannot be of (`besideNumbers`, `onlyNumbers`; amendment 168), assignments from another element (`assignsMembers`, `inOneContainer`, `copyRunsProgram`; amendment 169), views in structs within structs (`membersWithin`; amendment 170), and what a constructor keeps and must say (`mayBorrowShown`, `saysItKeepsNone`, `makesBorrowing`, `keptInside`; `inMade`, `partOfThis` in `SafeCxx.cpp`; amendments 171 and 172); what a member function changes through what its object refers to, and what was given as `const` (`placeType`, `givenConst`, `Loan::reads`, `MemberFacts::changesHeld`; amendment 118), and constructors that hide a borrow (`hidesGiven`; amendment 119); `keptDefault` in `SafeCxx.cpp`; views whose elements are pointers (`holdsPointer`, `reachesObject` in `SafeCxxKinds.h`, `gives`; RFC 0053, amendment 151), a pointer that a shared pointer was told to share (`Loan::aside`); E8 in `lifetime` (`SafeFix.cpp`); results that name the object itself (`atObjects`, `returnsReached`, `returnsWhatItNames`, `saysKept`); tests `test/Safe/cxx-reach-*.cpp`, `cxx-view-or-owner.cpp`, `cxx-variant-alternatives.cpp`, `cxx-members-joined.cpp`, `cxx-points-into-itself.cpp`, `cxx-context-members.cpp`, `cxx-lent-references.cpp`, `cxx-lambda-given-views.cpp`, `cxx-kept-through-const.cpp`, `cxx-tuple-elements.cpp`, `cxx-binding-parts.cpp`, `cxx-element-assignments.cpp`, `cxx-nested-view-members.cpp`, `cxx-constructors-that-*.cpp`, `cxx-hidden-pointers.cpp`, `cxx-members-apart.cpp`, `cxx-lent-views.cpp`, `cxx-arguments-apart.cpp`, `cxx-through-this.cpp`, `cxx-constructor-hides.cpp` |
| Change one of several types (tagged unions, checked conversions and downcasts, the type records, `bad-cast`, `union-member`; RFC 0054) | `lib/Frontend/SafeTypes.cpp` (`taggedUnion`, `taggedBy` (several unions of one tag), `checkedConversion`, `TypeLayouts`, `TypeMarks`: the AST marks undone while the rules run, the rules `UnionRules`, E9 `tagWant` and `gather`: a tag that was just stored, RFC 0061 amendment 51), the gates in `SafeCheck.cpp` (`checkPointerCast`, `byteViewAllowed`, `checkGlobalInits`), `SafeCxx.cpp`, `SafeUndefined.cpp`, `clearTagged` and `refineTag` in `SafeOwnership.cpp`; `lib/Frontend/GuardTypes.cpp` (the markers' expansion, `layoutGlobal`, `typeRecord`, `recordLocals`, `noteAllocations`, `dropObjects`), structs that a unit only names (amendment 39: `opaqueRecord`, `layoutOfName`, `nameIdentity`, `namedAt` in `runtime/weavec_types.c`; unions with no tag, and the system's (`untaggedUnion`, `systemUnion`, `untaggedNote`, `WeavecRtLayoutSystem`), bytes that are shared (`storedIn`, `sharesBytes`), locals lent to the library (`lendsLibrary`); tests `test/Guards/cast-named.c*`), what a block with no type holds (amendment 32: `PassedOn` and `UntypedMemory` in `SafeTypes.cpp`, the marker `__weavec.memory`, `__weavec_rt_opens`, `__weavec_rt_written`, the row clause `copies(aN)`) and blocks that a function divides among objects (`lib/Frontend/SafeDivided.cpp`, `readsBytes` in `SafeCheck.cpp`, `__weavec.divides`, `__weavec_rt_divides`; tests `test/Guards/cast-untyped.c`, `test/Safe/bytes-given-out.c`), the instances of generic lambdas (`OwnCodeVisitor`, `forEachInstance` in `SafeCheck.cpp`; amendment 48, test `test/Guards/generic-lambdas.cpp`), objects allocated as their first part (amendment 40: `Begun`, `__weavec_rt_begins`, `becomes`, `WEAVEC_RT_BEGUN`, `saidUntyped` in `GuardFast.cpp`; test `test/Guards/cast-begun.c`), the checked object as a root in `GuardSafe.cpp` and `GuardFast.cpp`; the size that an allocator's declaration says (`sizeOfResult`, `declaredCount`, `__weavec_rt_sized`; amendment 51; test `test/Guards/sized-by-its-allocator.c`); locals that the code records itself (`recordLocal`, `expandRecords` in `GuardTypes.cpp`, the words `recorded` and `locals` of `__weavec_rt_held`; amendment 52) and the last answer of a conversion (`keepCasts`; amendment 53, test `test/Guards/cast-kept.c`); `runtime/weavec_types.c`, the slot types in `weavec_alloc.c`; a part of a union that a call is lent (amendments 35 and 37: `partOfUnion`, `UnusedCalls`, `lentMember`, `lendsUnions` in `SafeTypes.cpp`, and a local that names a member: `memberNamed`, `MemberNames`, `memberNames`, amendment 50, the markers `__weavec.lend` and `__weavec.whole`, `lend` and `unlent` in `GuardTypes.cpp`, `__weavec_rt_lend_union`, `__weavec_rt_lent_check`); tests `test/Safe/tagged-union*.c`, `cxx-tagged-union-uses.cpp`, `checked-cast.c`, `cxx-checked-cast.cpp`, `fix-tagged.c`, `test/Guards/union-member.c`, `union-lent.c`, `bad-cast.c*`, `ir-tagged.c`, `ir-cast.c*`, cases `test/cases/sum/`, `rt_test` `type-at-*`, `frame-records`, `union-member` |
| Change which indexes are always out of bounds (`index-bound`; RFC 0071) | `lib/Frontend/SafeIndexes.cpp` (`extentOf`: what a declaration says (a macro or an enumerator too, `constantNamed`); `allocated`: a block that the function made; `extentsOf`, `constructed`: a container of the library, `Contained`: what may resize it; `sumOf`: an index as a place and a constant; `outside`; `checkLoop`, `turnsOf`: the first and the last turn of a loop; `checkCall`: the bytes a library call always uses; `advice`: the count that was meant); tests `test/Safe/index-bound.c`, `index-bound-blocks.c`, `cxx-index-bound.cpp`, `cxx-container-indexes.cpp` |
| Change found bounds (pointers with no declared bound in safe code, their questions, the records' answers, `held`, the list, `weavec fix --bounds`, `-fweavec-safe-bounds`; RFC 0056) | `Arrivals` and `arrivalDeclared` in `lib/Frontend/SafeTypes.cpp`; the `found` reports and `listFound` in `SafeCheck.cpp` (`libraryAccess`, the `held` flag in `Declarations`), `lambdasOf` in `SafeCxx.cpp`; `boundTarget` and `placeOf` in `SafeFix.cpp`; `findArrivals`, `placeQuestions`, `boundLibraryCalls`, `heldParameters`, `addHeld`, `pruneHeld`, `proposalOf` in `GuardSafe.cpp`, `readArrivals`, `recordLocals` and `keepAnswers` (the last answer kept, what ends it: `endingOf`, `endsArray`, `countEnds`, `__weavec_rt_held.ended`; amendments 51 and 69) in `GuardTypes.cpp`, the extents in `GuardGlobals.cpp` (and the byte after a literal, `keepApart`; amendment 52); the ledger's `found` list in `EnforcementLedger.cpp`, the bounds mode of `lib/Frontend/Fixer.cpp`, `-fweavec-safe-bounds` in `Driver.cpp`, a safe caller of another file's safe function (`linkName`, `linkedElsewhere`, `callLinked`, `replaceCall`, `forwarder`, `misses`, `oneMember` in `GuardSafe.cpp`; amendment 60; tests `test/Guards/linked-bodies*`); `__weavec_rt_bound` in `runtime/weavec_alloc.c`, `boundOf`, `runIn`, `unionIn`, `endingAt` (arrays in unions and inside elements, `WeavecRtPartInnerShift`; amendment 58), `weavecRtBoundSlow`, `weavecRtBoundRecord`, what is answered where nothing could be reserved (`weavecRtUnrecorded`; RFC 0038 amendment 32), `globalAnswer` (the thread's last answers about globals; amendment 53), arrays inside the library's own objects (`holdsArray`, `boundAsked` in `GuardExpand.cpp`; amendment 59) in `weavec_types.c`, the extents and `__weavec_rt_found_fail` in `weavec_guard.c`, the report's bounds line and the statistics in `weavec_report.c`; the members of an array's element, compared once (`WholeElement`, `elementAt`; amendment 64; test `test/Guards/whole-elements.c`); tests `test/Safe/found-bounds.c`, `bounds-declared.c`, `cxx-found-bounds.cpp`, `test/Guards/found-bounds*.c*`, `reference-bytes.cpp`, `ir-found-bounds.c`, `test/Driver/found-bounds.c`, cases `test/cases/bounds/`, `rt_test` `bound-*`; the guide `docs/pages/guides/safe-c/bounds.md`, `docs/pages/reference/specification.md` (B1)–(B3) |
| Change which pointers to structs may be the end of an array (what a lambda captured, `T *&`, `T **`, a pair; RFC 0056 amendment 74) | `PointerPlaces` in `lib/Frontend/SafePositions.cpp` (`mayEnd`: what a place may hold; `keepsObject`: what a library function stores as an object; `endsInside`: arrays that are members), the class clause `positions` of `lib/Core/LibrarySpec.txt`; `Arrivals::keeps` and `findKept`, `TypeMarks::holds` in `SafeTypes.cpp`, the markers `__weavec.holds` and `__weavec.place` (`GuardTypes.cpp`, `guardReference` in `GuardFast.cpp`); `unsaid`, `copies`, `inArray` in `GuardSafe.cpp`; a copy of a pointer to a released block passes (`MarkerBelieved` with no `MarkerProven`); tests `test/Guards/array-ends*.c*` |
| Change foreign code by contract (what crosses, `WEAVEC_FOREIGN` declarations and their rows, `*p` counts, `WEAVEC_FOREIGN_FIELD`, foreign globals, callbacks, the link's `foreign-call`, the image mark, the monitor, the table's completeness, `-fweavec-contracts`; RFC 0057) | `lib/Frontend/SafeForeign.cpp` (`crosses`, `contractsIn`, `lowerContracts`, `contractDeclaration`, `adoptContract`, `proposeContract` (evidence E10), the `...` case of `foreign-call`, `givesEnded` for a struct with a member an end bounds, `keptLocals`); `markIn`, `parameterNamed`, the `*p` checks and `storesBounded` (a member's pair stored by an initializer in a checked C++ unit) in `SafeCheck.cpp`; `lent` in `SafeTypes.cpp` and `lentByContract` in `GuardExpand.cpp` (a local lent to a contract call keeps its plain frame); `keeps` in `SafeCxxFlow.cpp` (a table row's `kept`); the unit rows in `lib/Core/LibrarySpec.cpp` (`*aN`, `aE-aS` for a bound that is an end, `handle`, `kept`, `ptr:str`, `ptr:bytes`, `ptr:of`, `global` rows) and the rows of `lib/Core/LibrarySpec.txt`; the comparisons, guards, thunks and the monitor's calls in `GuardLibrary.cpp` and `GuardSafe.cpp`; the records' `X`, `K`, `N`, `U` entries, the image mark and `checkForeignUses` in `lib/Frontend/Definitions.cpp`, `-fweavec-contracts` and the link summary in `Driver.cpp`; the ledger's `foreign`, `expects`, `uncrossed`, `unchecked` and the audit's `closed` in `EnforcementLedger.cpp`; the monitor's calls (`monitor` in `GuardLibrary.cpp`, made only at a redzone by `gateWatches` in `GuardExpand.cpp`), `__weavec_rt_foreign_before`, `__weavec_rt_foreign_after` in `runtime/weavec_guard.c` (`weavecRtHeapSlotEnd` in `weavec_alloc.c`), `weavecRtFailForeign` and the contract line in `weavec_report.c`; `scripts/check-table.py` (the hygiene gate's `table-row`); `ioctl`-like requests (`answersRequest`, `guardRequest`), formats (`formatOfCall`); tests `test/Safe/foreign-*.c`, `cxx-foreign-call.cpp`, `test/Guards/foreign-*.c`, `foreign-member.cpp`, `ir-foreign.c`, `test/Driver/foreign-link.c`, `foreign-audit.c`, `contracts-flag.c`, cases `test/cases/foreign/`, `rt_test` `foreign-watch*`, `unittests/Core/LibrarySpecTest.cpp` (`ContractGrammar`, the contract rows); the rule's page `foreign-call`, the guide `docs/pages/guides/foreign-code.md`, `docs/pages/reference/specification.md` (F1)–(F4) |
| Change references and their marks (which stores mark, the exemptions and their records, the release's test, the monitor, the counts; RFC 0058) | `lib/Frontend/GuardRefs.cpp` (`recordReferences`: the facts as alias scopes of `weavec.refs`, `widenScopes`, the members' `weavec.refs.member`; `markReferences`: private locals, `markValue`, the kept arguments of foreign calls, `-weavec-print-marks`; the owners of a struct literal, which its stores do not name: `ownersOf`, `linkByOffsets`, `splitCopies`; a store of an owner into a member that owns, which the rules saw, `__weavec.given`, put by `TypeMarks::gives`; a constructor of a library owner of one pointer, `makesOwnerOfOne` in `SafeCheck.cpp` and `makesOwner`; a structure that comes in registers, which was marked where it was made: `isPassed`, `PassedFact`, amendment 26; a pointer that is put back where it was read, or was already: `stays`, `unwritten`, `isThere`; a call in a `try` block, whose scopes the inliner drops: `calledBeside`; a member assigned through a function that returns its address: `recordAccessors`; a local that a table row writes a pointer into: `ForeignRow`, `writesWord`; amendment 28, tests `test/Guards/refs-containers*.cpp`; `expandMarks`: the `__weavec.mark` calls made inline after GuardExpand), `GuardRefsPass` in `GuardPass.cpp`, the `-O0` call in `GuardExpand.cpp`; the link bit (`WeavecRtPartLink`) in `flatten` (`SafeTypes.cpp`); the ledger's `referenceMarks`, `linkStores`, `movedStores`, `ownStores`, `copiedStores`, `marks` and the audit's reference fields in `EnforcementLedger.cpp`; `__weavec_rt_heap.marks`, `referencedMapped`, `release`, `poolGive`, the watched blocks (`watch`, `noteWatched`, `OwnedMark`: only owners held it; `weavecRtReportWatched`) in `runtime/weavec_alloc.c`, `weavecRtLinkAt` in `weavec_types.c`, `weavecRtFailUnmarked` in `weavec_report.c`; `loadsPointers`; tests `test/Guards/ir-refs.c*`, `refs-*.c*`, `reference-load.c`, `typed-reuse.c*`, cases `test/cases/refs/`, `rt_test` `marks-*`; the guide `docs/pages/guides/builds.md`, `docs/pages/reference/specification.md` (R1)–(R4) |
| Change what a caller's borrows hold across a call (changes no rule follows; RFC 0062) | `lib/Frontend/SafeChanges.cpp` (`typeBit`, `blockTypes`, `reachable`, `heldDuring`, `mayKeep`, `leads`, `findShared`: the types as bits, what each call may change and what is borrowed across it; `leadingTypes`, `mayKeep`, `keptIn`: what a kept reference may change; `addCxxLeads`), the larger structs that a struct may be a part of (`WholeObjects` in `SafeTypes.cpp`; a release below a pointer that went from a part to the whole, `leavesMember`, `Origin::widened`: amendment 6, which ownership's questions about types ask too: `wholes`, `ownsAt`; in C++ `tellsDerived`, `namedDerived` in `SafeCxxKinds.h` and `checkDowncast` in `SafeCxx.cpp`), `TypeSet`, `HeldTypes` and `SafeUnit::Unfollowed` in `include/weavec/Frontend/SafeCheck.h`; the markers `__weavec.change` and `__weavec.empty`, which `TypeMarks::around`, `kept` and `emptied` (`SafeTypes.cpp`) put and `lib/Frontend/GuardChanges.cpp` expands (`holdDuring`, `typesOf`, `announceLeads`, `-mllvm -weavec-print-held`); `unmarked` sees through the marker; `__weavec_rt_held`, `heldPool`, `Pool.holds`, `__weavec_rt_leads`, `__weavec_rt_add_leads` in `runtime/weavec_alloc.c`; the `const` that callers rely on (`owner-path`) and the places that gave their block up (`leavesPlaces`; a local's, only if its address was kept: `exposed`, `lentForCall`) in `SafeOwnership.cpp`; tests `test/Guards/changes-*.c`, `test/Safe/borrowed-within.c`, `test/Safe/ownership-lent-struct.c`, cases `test/cases/refs/borrowed*.c`, `rt_test` `held-*`; the guide `docs/pages/guides/safe-c/ownership.md`, `docs/pages/reference/specification.md` (R3a) |
| Change `weavec` (its commands; `check`: which files, the cache, how errors are merged and printed, JSON, `--deny-exempt`, the link's checks; `explain`, for C and C++; `new`, `agents`; RFC 0059) | `lib/Frontend/Command.cpp` (the commands), `Project.cpp` (the compile database, a unit's flags, running compiles), `Check.cpp`, `Collector.cpp` (a compile's diagnostics as data, `-fweavec-check`, an internal flag), `Explain.cpp` (`explain <rule> c++`), `New.cpp` with `resources/new/` and `resources/safe/agents.md` (also the site's page `docs/pages/guides/agents.md`), the project modes in `Fixer.cpp` and `runAudit` (`EnforcementLedger.cpp`); `disagreements` and `undefinedUses` in `Definitions.cpp`; which build was read, and a configuration that is older than its lists (`Project::others`, `newerLists`), files that `fix` leaves out (`Fixer::unread`; amendment 17), edits that break a compile (`Fixer::writtenWhereBroken`; RFC 0049, amendment 30), several programs in one target (`linkErrors`: `program`, `compare`; `sharedFunctions` in `Definitions.cpp`; amendment 18); tests `test/Driver/check*.c*`, `new.c`; `docs/pages/reference/weavec.md` |
| Change how `weavec fix` writes owners (RFC 0061) | the wants beside ownership's errors in `lib/Frontend/SafeOwnership.cpp` (`ownedWant`, `leakWant`, `returnWant`, `assignedWant`, `clearWant`, `leftWant`, `emptyWant`, `emptyStop`, `putsElsewhere`, `returnedWant`, `leavesArray`, `splitWant`, `branchWant`, `releaseOfMember`, `droppable`, `leaveToReader`, `releaseInside`, `againFilled`, `takeOutWant`, `initializing`, `heldWant`, `OwnerSummary::keeps` and `releases`); `const` for the functions of a table in `lib/Frontend/SafeConst.cpp` (`constWant`); `owners`, `owned`, `releasedAlways`, `storesResult`, `dropped`, a callback's context (`besideReader`; amendment 53), and which of several places that hold a block owns it (`holding`, `standing`, `goesAlong`, `storesInOwner`; the two ends of a list: `ownerLinkOf`, `ownerEnd`) in `lib/Frontend/SafeFix.cpp`; fixes that rest on what other files show (`RuleFix::rests`, `FixPlanner::factOf` and `report`, the facts `kept`, `checked`, `initializes`, `untouched`, `zeroed` and `raw` (`reportObjects`), `Fixer::shown` and the late merge; amendments 20 to 30; a stop that ended nothing: `Fixer::repeated`, amendment 31, a release of the program's own allocator: `releasedBeside`, amendment 54); tests `test/Safe/fix-owned.c`, `fix-ownership.c`, `fix-queue.c`, `fix-heap.c`, `fix-release-beside.c`, `test/Driver/safe-fix-owners.c`, `safe-fix-release.c`, `safe-fix-stop.c`, `safe-fix-entry.c`, `safe-fix-elements.c`, `safe-fix-kept.c`, `safe-fix-other-files.c`, `safe-fix-inside.c`; the guide `docs/pages/guides/convert-c.md` |
| Change owners by the result (`WEAVEC_OWNED_IF`; RFC 0063) | `resultsIf`, `ownedIf` and `checkConditions` (where it may stand) in `lib/Frontend/SafeCheck.cpp`, `PointerBounds::ownedIf`; in `lib/Frontend/SafeOwnership.cpp` `leavesWith` and `givenUnless` (a call), `leavesNull` (what `*out` holds), a value that was tested before it is returned (`eachAnswer`, `testsOf` in `SafePaths.cpp`; amendment 7), `resultOf` and `refineOutcome` (tests of the result, a pointer's too), `GivenParts` (what the block owned before the call), `eachOutcome`, `checkConditions` and `putThere` (the body), `failedWant` and `reportEmpty` (the condition on a struct: amendment 1), `conditionsDiffer` (functions given to pointers), `conditionWant`, `underResult` and `reportTaken` (the fixes); `ownedSignature` in `SafeFix.cpp`; `testedResults`, `checkPlaces`; tests `test/Safe/ownership-result.c`, `ownership-result-errors.c`, `test/Driver/safe-fix-owned-if.c`, `test/Guards/owned-if.c`; the guide `docs/pages/guides/safe-c/ownership.md`, `docs/pages/reference/specification.md` (O1) |
| Change reference counts, or structs lent by value (`WEAVEC_REFCOUNT`, `WEAVEC_SHARES`, `WEAVEC_BORROWED` on a parameter; RFC 0064) | `lib/Frontend/SafeCounts.cpp` (what is a count, and a step of one: `refcountOf`, `countStep`, `countSet`; `countReleased`; objects that are never released: `onlyImmortal`, `immortalObject`); the section *Shares* of `lib/Frontend/SafeOwnership.cpp` (`findCounts`, `countUp`, `takeShare`, `countDown`, `givesShare`, `refineCount`, `untested`, `checkShare`, `exitCounted`; `dropAround`, `underLast`: a decrement and its release as one statement; `isLent`, `takeShares`, `lendRecord`, `lentWant`; `refineSwitch`: tags and `switch` labels), `OwnerState::shared`; `checkCount`, `checkShares` and `sharedParameters` in `SafeCheck.cpp`; the comparison when the program runs: `TypeMarks::drops` (`SafeTypes.cpp`), `start` in `GuardTypes.cpp`, `__weavec_rt_link_fail` (`owner-count`); the fixer: `countOf`, `givesBack`, `unsaidCount`, `standingOfShare` in `SafeFix.cpp`, `merge` in `Fixer.cpp`; `givesCounted`, `settleShares`; tests `test/Safe/shares*.c`, `tagged-switch.c`, `test/Guards/owner-count.c`, `test/Convert/counted-*.c`, `shared-buffer.c`, `interned-names.c`; the rule's page `owner-count`, the guide `docs/pages/guides/safe-c/ownership.md`, `docs/pages/reference/specification.md` (O6) |
| Change what a call preserves, or the arena (`WEAVEC_PRESERVES`, `<weavec/arena.h>`; RFC 0066) | `PreservesAnnotation` in `include/weavec/Frontend/SafeCheck.h`; where it may stand: `checkPreserves` in `lib/Frontend/SafeCheck.cpp`; in `lib/Frontend/SafeOwnership.cpp` `preservedBy`, `movedBy`, `inTable` and `outlastsTables` (a caller), `breaksUp` and `checkPreserves` (the body; calls given no pointer: `givesNumbers`; `Releases::why`, `where`, `tables`), `functionsDiffer` (pointers to functions), `preservesWant` (the fixer, by the fact `preserves`), what refers to what the parameter owns (`addReferred`; amendment 7); values of statement expressions: `findValueLocals`, `endValueLocals`; `resources/include/weavec/arena.h`, checked as the program's code is (`SafeFilePragma` in `SafeCheck.cpp`); tests `test/Safe/ownership-preserves.c`, `ownership-statement-values.c`, `arena.c`, `test/Guards/arena.c`, `test/Driver/safe-fix-preserves.c`; the guide `docs/pages/guides/safe-c/ownership.md`, `docs/pages/reference/specification.md` (O2) |
| Change threads in Safe C (RFC 0067) | `lib/Frontend/SafeThreads.cpp` and `.h` (`ThreadKinds`: what is shareable, sendable, a lock; `Threads`, a dataflow over the CFG: held locks, lent locals, objects that no other thread has, lock wrappers; `ThreadFacts`: what the rounds over a unit's functions find), `lib/Frontend/SafeGlobals.cpp` (which functions a thread may run, how the uses of a global keep it safe: `Decision`), `WEAVEC_LOCKED` and `WEAVEC_UNSHARED` in `SafeCheck.h`; the `spawns`, `lock`, `locks`, `once` clauses and the `type … : lock` rows of `lib/Core/LibrarySpec.txt`; the end of borrows at an unlock in `SafeOwnership.cpp` (`givenBack`); the records `S`, `R`, `H`, `V` in `Definitions.cpp` (`checkThreadUses`); the marker `__weavec.alone` (`TypeMarks::globals`, `GuardTypes.cpp`); `runtime/weavec_threads.c` (`__weavec_rt_lend`, `__weavec_rt_running`; the reports `release-while-shared` and `use-while-shared`), what a lent struct points to and nodes that go into a list under the lock (`State::within`), parameters that a function keeps only in themselves (`ThreadFacts::keeps`), locals whose address several others have (`State::heldBy`), structs that are given only to look (`onlyBorrows`, `Alias::reads`), paths that a flag tells apart (`State::Result`, `Way`; amendment 33), parts of one array (`linksOf`, `aliasesOf`, `lendParts`, `touched`, `findIndexed`; the marker `__weavec.parts`, `TypeMarks::parts`, `__weavec_rt_parts`; the report `overlap-while-shared`); what a guarded value is read with (`readWith`), members of structs that several threads use (`recordThreadMembers`, `checkThreadMembers` in `Definitions.cpp`), what a pool or a shared object keeps of a local (`Loan`, `lendTo`, `giveBackLoans`, `ThreadKinds::mayKeep`, `takerOf`), functions that give their caller's lock back for a while (`Leaves::relocks`, `ThreadFacts::givesUp`; `OwnerSummaries::givesUp` for its borrows), structs that a file only names (`ThreadKinds::hidden`, `Threads::assumes`; the records `A` and `B`: `assumedStructs`, `unsharedStructs`), `volatileFlag`; blocks that go to a pool as a `void *` (`lib/Frontend/SafeErased.cpp`: `ErasedBlocks`, `recordErased`; the records `D`, `E`, `J`; `ErasedMoves` and `checkErased` in `Definitions.cpp`; amendment 30) and graphs that threads read through a pointer to `const` (`ThreadKinds::readable`, `readIn`, `readsBeyond`; what a function changes: `changes`, `changesWhole`, `compares` in `SafeGlobals.cpp`; the records `Y` and `I`, `checkThreadReads`; amendment 31); tests `test/Safe/threads-*.c`, `test/Convert/thread-*.c`, `test/Guards/release-while-shared.c`, `use-while-shared.c`, `threads-c11.c`, `overlap-while-shared.c`, `test/Driver/threads-*.c`; the guide `docs/pages/guides/safe-c/threads.md`, `docs/pages/reference/specification.md` (K1)–(K6) |
| Change references to aliased objects (`WEAVEC_ALIASED`; RFC 0068) | how far in a value the nearest one is (`CxxKinds::nearestAliased`, `Reached::deeper`; amendment 9, test `test/Safe/cxx-aliased-depths.cpp`); which blocks wait: `holdsAliased` in `lib/Frontend/SafeTypes.cpp`, `TypeSet::HoldsAliased` in `SafeCheck.h`, `typeRecord` in `GuardTypes.cpp`, `WeavecRtHoldsAliased`, `namedPool` and `heldPool` in `runtime/`; objects that end in place: `clearEnded` in `GuardFast.cpp`, `aliasedInPlace` in `SafeCxx.cpp`; the rules: `refersToAliased` and `borrowsOfAliased` in `SafeCxxKinds.h`, `Reference`, `reachedBy`, `endsAliased`, `invalidate` and `alias` in `SafeCxxFlow.cpp`; what keeps the address of one: `keeps`, `bodyLets`, `madeLets`, `storesCopy`, `movesOn` in `SafeCxx.cpp`; in C (amendment 1): `refersToAliased` in `SafeTypes.cpp`, `keepsAliased`, `inAliased`, `besideAliased` and `aliasedHint` in `SafeOwnership.cpp`, `Origin::aliased` and `leadsToAliased` in `SafeChanges.cpp`; `keepsAsReference`, `onlyRefersToAliased`; owners of aliased objects taken out of a local (`outlivesRoot`, `endsWithAliased`), member functions that keep nothing of one (`bodyLetsObject`), temporaries made from references (`madeFromOne`), what a shared pointer leads to (`Reference::follow`, `sharesAliased`), what elements and accessors of one are of (`reached`, `partOfObject`), and a callback beside the object that is walked (`leavesCalled`, `receivedCallable`, `addressCompared`); what waits while a C++ function borrows from one (`crossed`, `waits`, `waitsFor` in `SafeCxxFlow.cpp`, `ownedTypes` in `SafeChanges.cpp`, `SafeUnit::cxxWaiting`, `holdWhile` and `restoreCaught` in `GuardChanges.cpp`, `-mllvm -weavec-print-held`; amendment 5), what a function of the program finds and hands out (`onlyLeadsTo`, `namedAlike`), places that an object keeps in its list (`placeInList`), objects returned with what refers to their own parts (`goesAlong`), `const` functions whose bodies are not here (`keptOnly`, `givenToRead`), a change of a member that can own nothing of the kind (`mayBeWithin`), and pointers that no owner's block is behind (`ownsBlock`; amendment 6); tests `test/Safe/aliased-structs.c`, `cxx-aliased*.cpp`, `cxx-keeps-nothing.cpp`, `cxx-tree-edits.cpp`, `test/Guards/aliased-*.c*`; the guide `docs/pages/guides/safe-cxx/patterns.md`, `docs/pages/reference/specification.md` (X3), (X6), (R2) |
| Change what a parameter's struct keeps of another, or what a pointer to a function has to say (`WEAVEC_KEPT_BY`; RFC 0069) | `KeptByAnnotation` in `SafeCheck.h`; in `lib/Frontend/SafeCheck.cpp` `keeperOf` and `keptThrough` (which parameter keeps one, by a declaration or by a pointer's type), `checkKeepers` (where it may stand), `keptWithin`, `keeperIn` and `partOfGiven` (what the body may store where), `passedToKeeper` (a call), `inferKeepers` and `saysKept`, `givenToCall` and `filledWith` (a caller's struct), `heldWithin` and `holdsNoLocal` (a cursor stored back: amendment 3), `givenItself` and `overwritten` (a parameter that was stepped or assigned: amendment 4, and RFC 0041 amendment 40), `lendsOne` (what a struct found may be of its lent members), `givenWhole` and `passesWhole` (a struct given by value); in `SafeOwnership.cpp` `callView` and `keptElsewhere` (what a caller's struct is a borrow of), `functionsDiffer` (C: a function given to a pointer); in C++ `KeepersGiven` in `SafeCxx.cpp` (functions, lambdas and functors given to pointers, templates and what hides them); the placement of a local given through such a pointer: the marker `__weavec.keeps` (`TypeMarks::keeps`, `KeepsMetadata`, `mayOutlive` in `GuardSafe.cpp`); the fixer: the fact `kept_by` and `ownedSignature` in `SafeFix.cpp`; tests `test/Safe/kept-by*.c`, `function-pointers-keep.c`, `cxx-function-pointers-keep.cpp`, `test/Guards/kept-by.c`, `function-pointer-keeps.c`, `test/Driver/safe-fix-kept-by.c`, `definitions-kept-by.c`; the guide `docs/pages/guides/safe-c/ownership.md`, `docs/pages/reference/specification.md` (S4), (X4) |
| Change blocks that borrow (RFC 0070) | the row clause `ptr:owned…:over(aN)` (`LibraryEntry::resultOver`); in `lib/Frontend/SafeCheck.cpp` `makesOwner`, `isMade` and `blockOf` (a block that the function made), `eachLent`, `givesBorrow`, `mayKeepBlock` and `leavesWithBorrow` (where one may go); in `SafeOwnership.cpp` `isLocalOwner`, `heldBy`, `useOwner` and `onlyFrees` (its owner as a view); the placement of a local that one refers to: `mayOutlive` in `GuardSafe.cpp`; tests `test/Safe/blocks-that-borrow*.c`, `memory-streams.c`, `test/Guards/block-of-a-local.c`; the guide `docs/pages/guides/safe-c/ownership.md`, `docs/pages/reference/specification.md` (S4), (O2) |
| Change arrays of borrowed pointers, or what a function does with the address of a pointer (`T *WEAVEC_BORROWED *`; RFC 0072) | in `lib/Frontend/SafeCheck.cpp` `lendsElements`, `holdsBorrowed`, `saysLent`, `inferLent` (which parameters keep none, where only their file declares them), `addLending`, `addHeld`, `unsaid` (a value that holds borrows and does not say so), `keepsElements`, `givesElements`, `returnsElement`, `elementOf`, `elementsOf`, `rootOf`, `keptInOne`, `wantsElement`, an out parameter whose block borrows (`ownsBorrowed`, `storedByCalls`, `fillsBlock`; `keepsFor` in `SafeOwnership.cpp`); `callersDiffer` in `SafeOwnership.cpp` (functions given to pointers); the fixer: `Want::Kind::Lent`, the fact `lends` in `SafeFix.cpp`; tests `test/Safe/elements-borrowed-*.c`, `slots.c`, `field-address.c`, `test/Guards/element-of-a-local.c`, `test/Driver/safe-fix-elements-borrowed.c`; the rule's page `escape`, `docs/pages/reference/specification.md` (S4) |
| Change coroutines in Safe C++, or the headers `weavec/task.h` and `weavec/generator.h` (RFC 0073) | which objects run one: `coroutineClass`, `ownsCoroutine`, `keepsHandle`, `promiseOf`, `generates`, `givesValues`, `holdsCoroutine` in `lib/Frontend/SafeCxxKinds.h`, and the class clause `coroutine` of `lib/Core/LibrarySpec.txt` (the handle); in `lib/Frontend/SafeCxxFlow.cpp` `coroutineMade` and `lentAs` (what one is a view of), `coroutineGives`, `awaitedValue` and `stepsOn` (what one gives, and until when), `othersRun`, `afterOthers`, `staysAsGiven` and `constReference` (what a suspension ends), `suspends` and `guardAt` (awaited operands, locks), `keepsTask`, `keptTask` and `runsOwn` (where one is kept), `coreturned`; what a call or a function keeps in an object of its caller's (`keepsNamed`, `keepsOut`, `leavesOut`, `fillsAgain`, `Loan::between`), when a scope runs nothing any more (`finishes`, the table's clause; `endsWhileWaiting`), parts of a structured binding (`placeOf`; amendments 1 to 7); the operands of one expression (`besides`, `operandBorrow`, `endsBeside`; RFC 0052, amendment 28), the handlers of a `try` block (`mayThrow`, `throwsFrom`; RFC 0044, amendment 25), the order in which locals end (`endsBefore`); in `lib/Frontend/SafeCxx.cpp` the return types that own nothing (`not-modeled`), `usesHandle` (`raw-owner`) and `Kept::yields`; `holdInCalls` in `lib/Frontend/GuardChanges.cpp`; `resources/include/weavec/task.h`, `generator.h` (their stops are `library-assertion`); tests `test/Safe/cxx-coroutine-*.cpp`, `cxx-operands.cpp`, `cxx-try-handlers.cpp`, `cxx-destroyed-before.cpp`, `test/Guards/coroutine-*.cpp`; the guide `docs/pages/guides/safe-cxx/coroutines.md`, `docs/pages/reference/specification.md` (X7) |
| Change what is known of iterators (`iterator-end`, the question about nodes, references that are passed on; RFC 0074) | `lib/Frontend/SafeIterators.cpp` (`IteratorFlow`: where each local iterator is, a dataflow over the CFG, `Where::firm` and `inside`: whether a check may be left out; `NodeFinder`: the node type in the library's own code; `NodeReads`, which walks a safe function and the library's functions that it calls, and fills `SafeUnit::nodeReads`, `nodeReaders`, `elementReads`, `elementSteps` and `elementAsks`); the clauses `searches`, `starts`, `ends`, `rstarts`, `rends`, `places`, `puts`, `removes`, `keyed`, `heap`, `walks`, `nonempty` and `indexes` of `lib/Core/LibrarySpec.txt`; `askNodes`, `askElements` (a list with no element, a bit past the last: RFC 0045 amendment 29), `guardPassedOn`, `guardGivenByLibrary` (amendment 28) and `trustedPlace` in `lib/Frontend/GuardFast.cpp`, `MadeMetadata`; `__weavec_rt_element` in `runtime/weavec_types.c`; tests `test/Safe/cxx-iterator-end.cpp`, `test/Guards/iterator-end.cpp`, `iterator-known.cpp`, `references-passed-on.cpp`, `algorithm-ranges.cpp`, `elements-needed.cpp`, `ir-iterators.cpp`; the rule's page `iterator-end`, `docs/pages/reference/specification.md` (X8), (Y3) |
| Change `weavec::cell` (shared state in one thread; RFC 0060) | `resources/include/weavec/cell.h`; its row (`class weavec::cell : unsynchronized;`) in `lib/Core/LibrarySpec.txt`, read by `computeLibrary` in `lib/Frontend/SafeCxxKinds.h`; tests `test/Safe/cxx-cell.cpp`, `test/Guards/cell.cpp`; the guide `docs/pages/guides/safe-cxx/patterns.md` |
| Add an annotation                    | Don't, without an RFC: `WEAVEC_UNSAFE`, Safe C's and RFC 0057's `WEAVEC_FOREIGN` are the only ones (`UnsafeRegions.h`, `SafeCheck.h`, `weavec.h`, `docs/pages/reference/annotations.md`) |
| Change build flags / warnings        | `cmake/WeaveCWarnings.cmake`, `cmake/WeaveCLLVM.cmake` |
| Add a CI job                         | `.github/workflows/ci.yml`                             |
