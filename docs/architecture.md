# Architecture

How WeaveC is built, for people who want to change it or to know how it works. If you only want to use it, start with [What WeaveC is](/getting-started/introduction/).

`weavec-cc` is Clang with extra passes. It compiles a file as Clang does, puts a check before each memory access, and links the program with a small runtime that can answer the checks. This page follows a file through that, and links to the pages with the details.

### When a file compiles

1. **Clang parses it.** If the file has safe functions, the rules check them here, before any code is made. An error stops the compile. ([Safe functions](#safe-functions))
2. **Guards go in.** Before the optimizer runs, a pass puts a guard before every access, and before every library call that takes a pointer. The optimizer then sees the guards, so it cannot use a bug to remove them. ([Guards and the shadow](#guards-and-the-shadow), [Library calls](#library-calls))
3. **Locals and globals move apart.** They get gaps between them, called _redzones_, which no access may touch. ([Stack and global objects](#stack-and-global-objects))
4. **Needless guards come out.** A guard goes away only when a simple rule, inside one function, shows that it cannot fail. ([Removing guards](#removing-guards))
5. **The rest become code.** Each guard is now a few instructions that look at the shadow. The slow side calls the runtime.
6. **The ledger is written,** if you asked for it: every access, and what became of its guard. ([The enforcement ledger](#the-enforcement-ledger))

[Compile pipeline](#compile-pipeline) has the exact passes and where they run.

### When the program links

`weavec-cc` adds the runtime, one shared library that serves the whole process. It also compares what the safe files say about each other, and looks for foreign code without a contract. ([Linking](#linking), [Foreign code](#foreign-code))

### When it runs

The runtime replaces `malloc` and `free`. It keeps one _shadow_ byte for every 16 bytes of memory, which says who they belong to, and that is what the guards read. Freed blocks wait until a _sweep_ of the program's memory finds no pointer to them. When a guard fails, the runtime writes the report and stops the program. ([The runtime](#the-runtime), [References](#references))

### Where things are

| Directory | What it holds |
| --- | --- |
| `lib/Core` | The library table: what each C library function does with its pointers ([`weavec::Core`](#weaveccore--the-library-table)) |
| `lib/Frontend` | The passes, the rules, the ledger and the driver ([`weavec::Frontend`](#weavecfrontend--clang-and-llvm-integration)) |
| `tools/weavec-cc` | The program's `main` ([`tools/weavec-cc`](#toolsweavec-cc)) |
| `runtime` | The runtime, in C |
| `resources` | `weavec.h`, and the text of the rules |

The layers are strict, and `scripts/check-hygiene.py` checks them:

- `lib/Core` includes nothing from Clang or LLVM.
- `lib/Frontend` uses Core, Clang and LLVM.
- The runtime includes nothing of WeaveC's but its own [`weavec_rt.h`](../runtime/weavec_rt.h), which declares every function that the passes call.

[Tests and gates](#tests-and-gates) and [Build structure](#build-structure) cover the rest of the repository, and [Unsafe regions](#unsafe-regions) explains how `WEAVEC_UNSAFE` reaches the passes.

### Which text to trust

These pages describe the code as it is. The reasons are in the [RFCs](rfcs/README.md), which they cite by number. Where an RFC's _Implementation amendments_ differ from its body, the amendments are right.

## Compile pipeline

`weavec-cc` compiles a file as Clang does, in the same process. In an enforcing mode (`-fweavec-checks=trap`, the default, `report` or `verify`) it adds the options and the passes below.

Nothing else changes. A unit compiled with `-fweavec-checks=none` or `-fno-weavec` is compiled exactly as Clang compiles it, and so is one in Objective-C, Objective-C++, OpenCL or CUDA.

### What it asks of Clang

`configureEnforcement`, in `lib/Frontend/Driver.cpp`, sets these before the parser starts:

- **Locals start as zero.** `-ftrivial-auto-var-init=zero`, for locals up to 4 KiB unless the command line sets its own limit.
- **Array indexes are checked.** `-fsanitize=array-bounds`, reported through the runtime's own weak handlers. A sanitizer on the command line keeps its own handlers beside it.
- **Every frame has a line.** Without `-g`, the unit gets line tables (`-gline-tables-only`), and on x86-64 Linux frame pointers. Locals keep their names for the reports. A command line that ends in `-g0` gets none of this.
- **Lifetimes are marked at every level,** so that a use after scope stops the program at `-O0` too.
- **glibc's fortified functions are on.** An optimizing build that says nothing about `_FORTIFY_SOURCE` gets `-D_FORTIFY_SOURCE=3`. Darwin's SDK already uses level 2.
- **The code sees AddressSanitizer.** `__has_feature(address_sanitizer)` and `__SANITIZE_ADDRESS__` are true while the unit is parsed, so that allocators and tests that know ASan tell WeaveC too. The option is taken out before code is made, and ASan's own passes never run.
- **No conditional compares on AArch64,** because the backend folded a guard's rare test back into its fast path.

Two consumers of the AST run before any code is made: one collects the [unsafe regions](#unsafe-regions), the other checks the [safe functions](#safe-functions).

Design: [RFC 0035](rfcs/0035-guard-by-default.md) §1 and amendment 1, [RFC 0036](rfcs/0036-deterministic-heap-reuse.md) §1 and §5, [RFC 0040](rfcs/0040-actionable-reports.md) §4.5 and §8.

### The passes

`registerGuardPasses`, in `lib/Frontend/GuardPass.cpp`, adds five LLVM passes. At `-O0` only the first and the last run, and `GuardExpand` places the reference marks as well:

| Pass | Where it runs | What it does |
| --- | --- | --- |
| `GuardInsert` | first (`PipelineStartEP`) | Defines a safe function's arithmetic, then puts a marker before each access and each memory argument of a library call |
| `GuardPrune` | after inlining (`PeepholeEP`) | Removes the markers on locals and globals at constant offsets, so that those locals still become registers |
| `GuardLoop` | before the vectorizers (`VectorizerStartEP`) | Makes a copy of a loop with one check in front in place of a guard in each iteration |
| `GuardRefs` | the same place | Marks the blocks that a stored pointer refers to ([References](#references)) |
| `GuardExpand` | last (`OptimizerLastEP`) | Removes the covered guards, lays out frames and globals, and turns each marker into its check |

`GuardPassImpl.h` holds what they share: the markers, the runtime's functions, and the inline checks. The passes run on 64-bit targets only. They skip declarations, naked functions and the runtime's own functions.

### Why the guards go in first and expand last

The optimizer may assume that a program has no undefined behavior. It can turn a loop that reads past an array into an endless one, and a read after `free` into no read at all. A pass at the end of the pipeline would never see those accesses.

So the guards go in before anything is optimized, as calls that the optimizer must respect:

```text
void __weavec.guard(ptr at, i64 width, i32 flags, ptr nullBase, i32 row)
void __weavec.range(ptr at, i64 length, i32 flags, i32 row)
i64  __weavec.strlen(ptr string, i64 max, i32 flags, i32 row)
void __weavec.disjoint(ptr destination, ptr source, i64 length)
```

The markers read only the runtime's memory (`__weavec.strlen` reads its string too), capture nothing, and are not `willreturn`. The optimizer may not drop or merge them, or move an access past one. It may hoist them and remove duplicates, as it does with loads.

`GuardInsert` also puts a `__weavec.scope()` beside each lifetime marker. It writes the runtime's memory, so no guard is hoisted above the start of a local declared in a loop.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) §2 and amendment 2.

### What gets a marker

- A load, a store or an atomic operation: a guard of the bytes of its type.
- `memcpy`, `memmove` and `memset`: a range for each memory operand.
- A masked load or store, a gather or a scatter: one access per lane, under its mask bit.
- A call of a function in the library table: a range or a string for each memory argument.

An access to a local or a global at a constant offset inside it gets none. The operands of inline assembly and accesses in another address space are not collected.

An inline function defined elsewhere (`available_externally`) is guarded too, since the inliner copies it into the unit. A C++ `invoke` is treated as the call it is.

## Guards and the shadow

The runtime keeps one _shadow_ byte for every 16 bytes of memory (a _granule_). The values are in [`weavec_rt.h`](../runtime/weavec_rt.h):

| Value | Meaning |
| --- | --- |
| `0x00` | All 16 bytes addressable, in memory nobody tracks or that has no color |
| `0x01`–`0x7F` | All 16 bytes addressable, in an object of this color |
| `0x80`–`0xEF` | `1ccc kkkk`: the first k bytes (1 to 15) addressable, in an object whose color ends in the bits ccc |
| `0xF1` | A frame's left redzone |
| `0xF2` | A redzone between a frame's objects |
| `0xF3` | A frame's right redzone |
| `0xF4` | The redzone of a dynamic stack object |
| `0xF5` | A frame that returned |
| `0xF7` | Poisoned by the program through ASan's interface |
| `0xF8` | A tracked local out of scope |
| `0xF9` | A global's redzone |
| `0xFA` | A heap slot after its object, slots not handed out yet, and the granule before each class region |
| `0xFC` | A container's storage past its elements |
| `0xFD` | A released heap object |
| `0xFE` | The lowest 64 KiB (the null page) |

### Finding the byte

The shadow of an address `a` is the byte at `base + ((a >> 4) & mask)`. `GuardExpand` reads `base` and `mask` from the descriptor `__weavec_rt_shadow` once per function.

The runtime reserves the shadow for a _window_ of the address space when the program starts, without memory behind it. On Linux the window is the whole user address space. On Darwin it is 2^42 bytes, because the kernel's cost of a reservation grows with its size. An address above the window shares the byte of a lower one. The fast path may then fail for nothing, and the slow path, which knows the window, lets it pass.

If the reservation fails, `mask` is 0 and `base` points to zeros. Every guard passes, and the runtime says so once on standard error.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) §2.2 and amendment 3.

### The fast path

A guard whose bytes lie in one granule is three instructions: the shift and mask, the load, and a branch on the byte's sign bit. The rare test, whether the access ends within the first k bytes, is on the slow side.

An access of up to 16 bytes that may cross a granule loads both of its shadow bytes at once. A range of constant length up to 113 bytes loads eight. Any other range calls `__weavec_rt_range`, which scans the shadow.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) amendment 4.

### The slow path

`__weavec_rt_guard(a, w, site)` decides exactly, and names a failure by the shadow value that caused it. `site` is a constant record of the file, line and column, with flags for a write, report mode and a monitor.

The slow paths are `preserve_all` on AArch64 and x86-64, so that an inline guard costs the code around it no spilled registers.

### Colors

A redzone catches an access that lands just past an object. One that jumps over it could land in another object. For that, objects have _colors_: 111 values, given so that neighbors differ. A heap slot's comes from its slot and region, a frame's locals take consecutive ones, and globals take theirs in the order they register.

An access computed from a pointer has a _root_: the value under its chain of `getelementptr`s. The guard loads the root's shadow byte once, outside the loops where the root does not change, and compares the access's byte with it. A walk in small constant steps from the root needs no comparison, since it meets the redzone first.

A mismatch calls `__weavec_rt_jump`. It decides exactly for the heap, and by color elsewhere.

Design: [RFC 0037](rfcs/0037-complete-sweep-and-colors.md) §7 and §8.

### Null pointers

An access at `p + x`, where `x` is not a small constant and `p` may be null, also tests `p`. A small constant offset from null needs no test: it faults on the null page, or fails through that page's shadow.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) §2.4.

## Removing guards

A guard is removed only by a rule that looks at one function. The rules need no fact about another function but LLVM's `nofree` attribute.

`-fweavec-checks=verify` checks the rules themselves. It keeps each guard that a rule removed as a _monitor_, and one that fails reports `weavec.proven`. That is always a bug in WeaveC.

Everything else stays guarded. That includes every access through a pointer that was loaded from memory or passed in, however often a guard on another pointer covered the same bytes.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) §6.

### 6.1 Inside a local or a global

The address is `O + x`, where `O` is a static local or a global defined exactly in the unit, and `x` is a constant or an expression whose range fits inside it. A local must also be in scope. `GuardPrune` applies the constant case after inlining, and `GuardExpand` the rest.

### 6.2 Covered by an earlier guard

A guard of the same base value whose bytes cover it ran on every path to it, with no _kill_ since. A kill is an instruction that may release memory or change the shadow: a call that is not `nofree`, the end of a tracked local's lifetime, a release.

### 6.3 Merged in a block

The guards of one block on one base, at constant offsets that together span at most 64 bytes, become one guard at the first of them. Its slow path checks each access it covers, so that a failure still names the right one.

### 6.4 Whole loops

`GuardLoop` makes two versions of a loop that has a known trip count, one exit and nothing that may end a lifetime. In front of it, `__weavec_rt_range_ok` asks whether everything the loop will touch is addressable. If so, and if the trip has at least 16 iterations, a copy without those guards runs, which LLVM may vectorize. If not, the guarded loop runs and stops at the access that fails.

The comparisons of safe code leave their loops in the same way (`GuardCompares.cpp`). What each compares must move by one step, and its bound must not change. Then it holds in every iteration if it holds in the first and the last, which the code in front of the loop computes and tests with no call.

Verify mode does not make the second version.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) amendment 6, [RFC 0042](rfcs/0042-typed-memory.md) amendment 37.

## Stack and global objects

### Which locals are tracked

A local is tracked when a guard that remains may reach it: a guarded pointer may be based on it, or its address escapes (it is stored, passed to a call, returned or converted to an integer). Other locals are left as they are.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) §3.1 and amendment 5.

### The frame

`GuardFrames.cpp` puts a function's tracked locals into one frame, aligned to 32 bytes. It starts with a left redzone of 64 bytes. Each object follows at a 32-byte boundary with its own redzone after it: at least 32 bytes, and an eighth of the object up to 4 KiB.

At entry, the function writes the frame's shadow with constant stores. It also stores two words at the bottom of the left redzone, a tag and the address of the frame's descriptor, from which a report learns the names of the locals.

A lifetime's start makes the object addressable, and its end poisons it (`0xF8`), so that a use after scope stops the program. Before the function returns it writes `0xF5` over the frame. A slow path that meets `0xF5` below its caller's stack pointer reports `stack-use-after-return`. Any other `0xF5` is stale, left by a frame since replaced, and is cleared.

A run of 4,096 granules or more goes to `__weavec_rt_frame_shadow`, which writes only what lies on the thread's stack. A function with a `musttail` call or a `localescape` keeps its locals in place, without redzones.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) §3.2, [RFC 0037](rfcs/0037-complete-sweep-and-colors.md) §9, [RFC 0040](rfcs/0040-actionable-reports.md) §5.3.

### Locals that share space

In a frame larger than 512 bytes, two tracked locals may share bytes when their lifetimes never overlap, as they do in Clang's own frames. LLVM's `StackLifetime` analysis decides, over the lifetime markers left after the optimizer. A local without markers, which is every local at `-O0`, shares nothing.

A shared granule starts out of scope. The start of a lifetime makes its object addressable and writes its redzone again, where another local had been.

Design: [RFC 0036](rfcs/0036-deterministic-heap-reuse.md) §2 and amendment 8.

### Dynamic objects

An `alloca` call, a variable-length array, or a static `alloca` outside the entry block gets 32 more bytes, poisoned `0xF4`. Before the stack is restored, and before a return, `__weavec_rt_alloca_unpoison` clears the shadow of those made since.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) §3.4.

### Leaving a frame another way

A `longjmp`, a `pthread_exit` or an interpreter's own jump leaves frames behind without returning from them. Before each call that does not return, the function calls `__weavec_rt_unpoison_stack()`, which clears the thread's shadow from here to the base of the stack. Functions that the library table marks `exits`, such as `abort`, do not need it.

An exception clears only the frames it unwinds. The runtime stands in front of the unwinder, so it knows where the throw began and where it ended, and marks the bytes between as a frame that returned.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) §3.5, [RFC 0039](rfcs/0039-cxx.md) §3.

### Globals

`GuardGlobals.cpp` replaces a global that the unit defines by one of the same name that holds the original and a redzone. Left as they are: thread-local globals, those in a named section or a comdat, string literals and other constants that may be merged, common and externally initialized ones, and those aligned above 4 KiB.

A constructor that runs first registers the unit's globals with the runtime, with their names and the places they are defined, and the runtime poisons their redzones. A destructor takes them out, so that `dlclose` leaves nothing behind.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) §4, [RFC 0036](rfcs/0036-deterministic-heap-reuse.md) §4.

### The C++ library's own checks

The C++ library's hardening traps when a check fails, `v[i]` past the end for instance. `GuardExpand` turns each such trap into a call of `__weavec_rt_library_assertion`, which reports it like any other failure.

Design: [RFC 0039](rfcs/0039-cxx.md) §6 and §7.

## Library calls

The code of the C library is not guarded, so its calls are checked before they are made. What each function does with its pointers is in the library table, [`LibrarySpec.txt`](../lib/Core/LibrarySpec.txt), and `GuardLibrary.cpp` turns a row into guards.

A function outside the table is not checked at the call. Its own accesses are guarded if `weavec-cc` built it.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) §2.5 and amendment 7, [RFC 0036](rfcs/0036-deterministic-heap-reuse.md) §6.

### Arguments

- **Buffers.** Each pointer that the row reads or writes is guarded over the bytes its term gives: `bytes(t)`, or `count(t)` elements, computed from the call's arguments.
- **Strings.** `__weavec_rt_strlen` scans a `str` argument, and fails with `unterminated-string` if no terminator is in reach. A `printf` or `scanf` call with a constant format guards each `%s` argument as a string, and each `%n` as an `int`. With any other format, a wrapper walks it when the program runs.
- **Null** passes where the row accepts it (`null-ok`).
- **Overlap.** The operands of `memcpy`, and of any row with a `disjoint` clause, must not overlap. If they do, the report is `overlapping-copy`.
- **Wide strings.** A `wide` row counts in `wchar_t`s. `__weavec_rt_wcslen` scans its strings.
- **Searches.** `strchr`, `memchr` and the other `scan` arguments are guarded after the call, over the bytes that the call read before it stopped.

### Fortified calls

A fortified call such as `__strcpy_chk(d, s, 8)` carries the size of the object it writes to. WeaveC checks that size too, and a write past it that stays inside addressable memory reports `intra-object-overflow`.

### Wrappers

Some calls cannot be checked from their arguments alone. A row's `wrapper(NAME)` clause sends them to `__weavec_rt_NAME` in `runtime/weavec_libc.c`. Among them:

| Functions | What the wrapper checks |
| --- | --- |
| `strcpy`, `strcat`, `sprintf`, `snprintf`, `gets` and their relatives | What the call will write, before it writes |
| The `printf` family, when the format is not a constant | Each `%s` and `%n` argument, before the call |
| The `scanf` family | What each conversion wrote |
| `strcmp`, `strncmp`, `strcasecmp`, `strncasecmp` | Only the bytes the call read, up to where it stopped |
| `strtol` to `strtold`, `atoi` and the other number parsers | The bytes the library read, after the call |
| `free`, `realloc`, `operator delete` | Nothing more: they pass the call's place on to the allocator, for its report |
| `mmap`, `munmap` | That what is unmapped is no memory of the heap. They clear the shadow of what they map |

`GuardExpand` redirects the ones that write through no pointer, late, so that the optimizer can still fold a `strcmp` of constants.

## Unsafe regions

`WEAVEC_UNSAFE` on a function or a block makes its source range unsafe. An access whose location lies in one gets no guard and no array check, and a ledger row with the reason `unsafe`. An access inlined from an unsafe function keeps its location, so it stays unguarded.

`UnsafeRegions` collects the ranges from the AST before code is made. It also takes every function that its author keeps from AddressSanitizer (`no_sanitize("address")` and its relatives), so that a garbage collector's stack scan needs no change.

`WEAVEC_UNSAFE` is the only annotation that weakens a check. Its spelling, `annotate("weavec.unsafe")`, is `UnsafeAnnotation` in `include/weavec/Frontend/UnsafeRegions.h`.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) §2.6 and amendment 8.

## Safe functions

A function marked `WEAVEC_SAFE`, and every function of a unit compiled with `-fweavec-safe`, is _safe_. The rules check it when it compiles, and its guards become cheaper checks. [Safe C](/guides/safe-c/) and [Safe C++](/guides/safe-cxx/) describe the language; this is how it is built.

`createSafeChecker` (`lib/Frontend/SafeCheck.cpp`) adds a consumer of the AST that runs before code is made, and under `-fsyntax-only` too. Each error ends in `[weavec-safe:<rule>]`. The rules' pages, [`resources/safe/rules.md`](../resources/safe/rules.md), are embedded in the compiler for `weavec explain`.

### The rules of Safe C

`SafeCheck.cpp` has the rules about bounds and types. It also writes each pointer field's bound and kind (owner, reference or borrowed) where the passes and the ledger can read them.

`checkOwnership` (`SafeOwnership.cpp`) has the rules about owners. It is one forward dataflow over Clang's control-flow graph of the function. For each owner the function names it knows whether it is null, holds a block, or was moved, in part or whole. For each borrow in a local, it knows the owner it points into. Of a struct that counts its owners (`SafeCounts.cpp`), an owner is one share of the block, and the dataflow knows how many shares the function has counted that no owner took yet. What a call keeps in a local struct (`WEAVEC_KEPT_BY`) makes the struct a borrow of it, and a call that returns a new block over what it was given makes the block's owner one ([RFC 0070](rfcs/0070-blocks-that-borrow.md)). A function's own pointers to functions have types that say what those keep and return, so a call through one is checked as a call by name is.

Design: [RFC 0041](rfcs/0041-safe-c.md), [RFC 0042](rfcs/0042-typed-memory.md), [RFC 0043](rfcs/0043-ownership.md), [RFC 0069](rfcs/0069-kept-by-another-parameter.md).

### Threads in Safe C

`SafeThreads.cpp` has the rules about threads. `ThreadKinds` says by its type whether several threads may use an object, one after another or at once. `checkThreads` is a second dataflow over the control-flow graph. It knows which locks are held, which locals a thread that is not joined yet was lent, and which objects no other thread has. A `static` helper that is called with a lock held needs no annotation: `ThreadFacts` holds what each function of the file asks for and leaves behind, and is computed in rounds until nothing changes.

`SafeGlobals.cpp` decides, once every function was looked at, how the uses of each global keep it safe: under one lock, set before any thread runs, or by one thread alone. What one file cannot see is written to its object file, and compared before the link (`checkThreadUses` in `Definitions.cpp`).

Three things are asked when the program runs, by `runtime/weavec_threads.c`: that no thread runs when a global is changed that others read without a lock (`__weavec.alone`), that the parts of an array that threads were given are apart (`__weavec.parts`), and that a block a thread was started with is not released before the thread ends.

Design: [RFC 0067](rfcs/0067-threads-in-safe-c.md).

### The rules of Safe C++

`checkCxx` (`SafeCxx.cpp`) visits every function the unit defines outside system headers, with its lambdas and each instantiation of its templates. It checks the safe ones in two parts:

- **`CxxRules`** (`SafeCxx.cpp`) has the rules that look at one expression, such as `raw-owner` and `pointer-cast`.
- **`checkCxxFlow`** (`SafeCxxFlow.cpp`) is a dataflow over the control-flow graph, which includes destructors, temporaries and exceptions. For each local that is a view, it keeps what the view points into (its _loans_, each with a root and a depth) and what ended them. It also keeps what was moved, which locks are held, and what each running thread was lent.
- **`checkIterators`** (`SafeIterators.cpp`) follows where each local iterator is: at an element, at the end, or not known. It rejects a read of a search's result that was not compared with the end, and tells the passes which reads need no question when the program runs.

`CxxKinds` (`SafeCxxKinds.h`) answers what the rules ask of a type: whether it owns, is a view, may be sent to a thread or shared, or locks its members. It decides from the type's structure, from Clang's `gsl::Owner` and `gsl::Pointer`, and from the library table's `class` rows. It never decides from a name.

Design: [RFC 0044](rfcs/0044-safe-cxx.md), [RFC 0046](rfcs/0046-thread-safety.md), [RFC 0052](rfcs/0052-what-a-call-may-reach.md), [RFC 0053](rfcs/0053-callables-and-containers-by-their-loans.md), [RFC 0074](rfcs/0074-iterators-that-may-be-the-end.md), [RFC 0075](rfcs/0075-loops-in-several-threads.md).

### Fixes

Where a rule reports an error, it also says what it wants (`want(...)`). `FixPlanner` (`SafeFix.cpp`) turns that into edits. It is certain of an edit only when the function's own code shows it is right. `Fixer.cpp` is `weavec fix`: it applies the edits over a whole build, runs the rules again, and repeats.

Design: [RFC 0049](rfcs/0049-errors-that-carry-their-fix.md).

### Bounds in place of guards

`GuardSafe.cpp` compares an access with the bound its pointer declares, instead of asking the shadow. `GuardTyped.cpp` reads the bounds of a struct's fields. An access whose pointer has no known bound keeps its guard (`typed-unbounded` in the ledger).

A safe function has two entries. Safe callers use the one that trusts its arguments. Everyone else uses the one that first checks them against the shadow, and checks that pointers the function keeps do not point into the stack.

A local whose address may outlive its scope is placed on the heap.

Design: [RFC 0041](rfcs/0041-safe-c.md), [RFC 0042](rfcs/0042-typed-memory.md).

### Bounds found at run time

A safe function may index a pointer that declares no bound. The bound is then found when the program runs:

1. Before code is made, `Arrivals` (`SafeTypes.cpp`) wraps each place where such a pointer arrives in a `__weavec.arrival` marker. A parameter's first use is one, and so are a load, a call's result and a global.
2. `GuardSafe` turns the arrivals whose accesses need a bound into one question each, `__weavec_rt_bound`, asked in front of the loop where it can. Every access is compared with the answer.
3. The runtime answers from its records (`boundOf` in `runtime/weavec_types.c`): the heap block's type, a registered global, a recorded local, or the program's arguments. The answer is the run of objects of the element's type around the pointer. Where nothing is recorded it is one object, and in a released block none.
4. A safe caller that already holds the bound passes it in a hidden last parameter, `held`, so that the callee need not ask. `pruneHeld` drops the parameter where no caller fills it.

The checker lists each such declaration in the ledger, with a bound to propose. `-fweavec-safe-bounds=declared` turns all of this off.

Design: [RFC 0056](rfcs/0056-bounds-without-declarations.md).

### Values of several types

`SafeTypes.cpp` finds the uses of tagged unions, conversions from `void *` and downcasts, and marks them in the AST. `GuardTypes.cpp` turns the marks into a comparison of the tag, or a question to the runtime (`runtime/weavec_types.c`), which knows the type of each heap block, registered global and recorded local.

Design: [RFC 0054](rfcs/0054-one-of-several-types.md).

### Nothing undefined

`GuardDefine.cpp` runs first of all. In a safe function it makes arithmetic wrap and shifts and conversions total, and it makes a division by zero, a missing return and unreachable code stop the program. `SafeUndefined.cpp` rejects what only asserts, such as `[[assume]]`. The [undefined behavior](/reference/undefined/) page lists every case, and `scripts/check-undefined.py` checks the list.

Each safe unit also records the types and functions it shares with other units (`Definitions.cpp`), and the driver compares the records before it links.

Design: [RFC 0051](rfcs/0051-nothing-undefined.md).

### The fast build

A unit compiled with `-fweavec-safe` is _fast_ unless `-fweavec-safe-checks=full` asks for the checked build. `GuardFast.cpp` does three things:

- **Typed allocations.** Clang infers the type of each allocation. The call becomes one of the runtime's typed functions, and the block goes back to a pool of that type when it is released ([The allocator](#the-allocator)).
- **Believed pointers.** A pointer that a safe function receives, loads or gets from the project's own code is believed to point to an object of its type. An access at a constant offset inside that object has no guard.
- **Trusted library functions.** The C++ library's functions that safe code calls, and whose checks the library's hardening makes, run as clones without guards (`.weavec.t`).

Some things the library's hardening does not check, and the passes ask for them in both builds: whether an iterator of a list, a map or a set is at a node (`askNodes`), and whether a list or a `std::vector<bool>` has the element that a call needs (`askElements`).

In the checked build nothing else of this reaches the passes. A safe C++ unit is then compiled exactly as a guarded one.

Design: [RFC 0045](rfcs/0045-type-stable-memory.md), [RFC 0048](rfcs/0048-safe-code-without-the-shadow.md), [RFC 0050](rfcs/0050-checked-once.md).

## References

In safe code, a block goes back to its type's pool as soon as it is released, but only if no pointer to it was ever stored in memory, other than by its owner. A stored pointer that is not the owner is a _reference_. The compiler marks the blocks that have one.

Design: [RFC 0058](rfcs/0058-no-reuse-while-referenced.md).

### Where a mark is made

The runtime keeps one byte for each 16 bytes of the heap (`__weavec_rt_heap.marks`). `GuardRefs.cpp` sets the stored pointer's byte after every store of a pointer into memory, in every function the compiler makes: an inline comparison with the heap's range, and a store. Atomic exchanges, masked stores and pointers hidden in integers count too, and so does a pointer given to foreign code that keeps it. A store to a local that nothing else can reach does not.

### What needs none

Four kinds of store are exempt: an owner's link, a move by the standard library, the library's own address, and a copy loaded from a reference member. `recordReferences` notes them at the start of `GuardInsert`, before inlining hides them.

It notes them as alias scopes of the domain `weavec.refs`, because the optimizer keeps those when it rebuilds or inlines an access. `markReferences` reads them back before the vectorizers run. A store whose note was lost is marked, so losing one is safe.

### What a release does

`release` and `poolGive` (`runtime/weavec_alloc.c`) test the block's marks with one or two loads. A block without one goes to its pool. A block with one is zeroed and waits in the quarantine, until a sweep finds no pointer to it. A stale reference then reads its own dead block, zeroed, and never another object.

### What a caller still borrows

A call may release a block by a path that no rule follows, while a function further up has a pointer to it in a local. `lib/Frontend/SafeChanges.cpp` finds the calls where that can happen. For each, it works out the types of the blocks that the caller borrows and the call may release. Each type has one bit of 64, from a hash of its name.

`lib/Frontend/GuardChanges.cpp` sets those bits in `__weavec_rt_held`, a pair of words of the thread, before the call, and puts the old words back after it. `release` and `poolGive` compare the words with the types that the block holds, and send a block that matches to the quarantine.

A caller may not see what a struct of another file owns. Each file therefore tells the runtime, when the program starts, what its structs lead to (`__weavec_rt_leads`), and the caller reads the entry of the struct it names.

Design: [RFC 0062](rfcs/0062-changes-no-rule-follows.md).

### How the exemptions are checked

Under verify mode, a released block without a mark is _watched_ instead of pooled. If a sweep finds a pointer to it, the runtime reports `weavec.proven: unmarked-reference`.

The ledger counts the marks and the exemptions, by function and by member, and the audit lists the members whose stores mark.

## Foreign code

Code that no input of the link defines, of those `weavec-cc` compiled, is _foreign_: the C library, a system library, a unit built with `-fno-weavec`. A safe function reaches it only through a _contract_, which says what the callee does with each pointer. [Call other libraries](/guides/foreign-code/) shows how to write one.

Design: [RFC 0057](rfcs/0057-foreign-code-by-contract.md).

### A contract is a row

The library table has a row for every function and global of the headers it covers through which a pointer crosses. `scripts/check-table.py` compares it with the platform's headers.

A program declares the others with `WEAVEC_FOREIGN`. In `lib/Frontend/SafeForeign.cpp`, `contractsIn` collects the declarations, `adoptContract` gives their types to every declaration of the function, and `lowerContracts` writes the row that the annotations state. From there on the table and the program's own contracts are read by the same code: the guards, the comparisons of a safe caller's arguments, and the monitor below.

### Code without one

When safe code uses a foreign function that has no row and no contract, the unit's record names it, with the place and the contract that `proposeContract` would write.

At the link, `checkForeignUses` (`Definitions.cpp`) looks for an input that defines each: an object that carries a record, or a shared library with the mark that `weavec-cc` gives to what it links whole from its own objects. Any other name is `foreign-call`, and the linker does not run.

### Checking that a contract is true

In the checked build, and under verify mode, a call that lets foreign code write is watched. `__weavec_rt_foreign_before` writes a pattern in the redzone after the bytes the contract allows, and `__weavec_rt_foreign_after` looks for a change, which is `foreign-overflow`.

This happens only where a redzone follows those bytes, so a buffer that ends inside its object costs one load. The watches are a stack for each thread, since a foreign function may call back into the program.

## The enforcement ledger

The ledger records what became of each access. `GuardInsert` adds a row for every access it collected, before any rule removes a guard. `GuardPrune` and `GuardExpand` then record what happened to each copy of its marker.

The outcomes and their reasons, the lists that come with them and the audit's format are in [Ledger and audit](/reference/ledger/).

`EnforcementLedger.cpp` writes the JSON, prints the summary line, and is also `weavec audit`. Raise `EnforcementLedgerVersion` when you change the format.

A path that ends in `/`, or an existing directory, gets one file for each unit. Files are written beside their place and renamed into it, so a build that runs in parallel never leaves half a ledger.

Design: [RFC 0035](rfcs/0035-guard-by-default.md) §9 and amendment 10.

## The runtime

`runtime/` holds the only code WeaveC adds to a program. It is C, and builds one shared library, `libweavec_rt.so.<abi>` on Linux or `libweavec_rt.<abi>.dylib` on Darwin, and on Linux a `libweavec_rt.a` for `-static` programs.

[`weavec_rt.h`](../runtime/weavec_rt.h) is its interface with the compiler: the shadow's values, the records, the functions the passes call. It is not installed. [`weavec_rt.exports`](../runtime/weavec_rt.exports) lists what the library exports. Raise `WEAVEC_RT_ABI` when a function, the shadow's values or a site record changes.

| Source | What it holds |
| --- | --- |
| [`weavec_alloc.c`](../runtime/weavec_alloc.c) | The allocator, the pools, the quarantine, and when to sweep |
| [`weavec_sweep.c`](../runtime/weavec_sweep.c) | The sweep: stopping threads, finding the roots, marking, recycling |
| [`weavec_malloc.c`](../runtime/weavec_malloc.c) | `malloc` and its family, over the allocator |
| [`weavec_guard.c`](../runtime/weavec_guard.c) | The guards' slow paths, frames, globals, and the watches on foreign calls |
| [`weavec_threads.c`](../runtime/weavec_threads.c) | What each thread was started with: not released while it runs, and apart from what others have |
| [`weavec_types.c`](../runtime/weavec_types.c) | The types of objects: checked conversions, tagged unions and found bounds |
| [`weavec_libc.c`](../runtime/weavec_libc.c) | The checked library wrappers |
| [`weavec_asan.c`](../runtime/weavec_asan.c) | The interface of AddressSanitizer and LeakSanitizer |
| [`weavec_cxx.c`](../runtime/weavec_cxx.c) | `operator new` and `operator delete`, and the C++ libraries' failed checks |
| [`weavec_unwind.c`](../runtime/weavec_unwind.c) | Standing in front of the unwinder, for exceptions |
| [`weavec_report.c`](../runtime/weavec_report.c) | Reports as text and JSON, the settings, the fault handler, the counters |
| [`weavec_stack.c`](../runtime/weavec_stack.c) | Following the frames of a stack, and keeping each distinct stack once |
| [`weavec_symbolize.c`](../runtime/weavec_symbolize.c) | Naming a report's frames through a symbolizer |

### The allocator

The allocator reserves one arena at first use, with a region of 2 GiB for each _size class_ and the metadata after them. The classes are 16 to 128 bytes in steps of 16, then four for each doubling, up to 2^28 bytes. Anything larger is a _huge block_ with a mapping of its own.

A request takes a slot of the smallest class strictly larger than it, so at least one byte after every object belongs to no object. Every block is zeroed.

**Slot words.** Each slot has one 32-bit word outside the heap. A live slot's says its object's size and how it was allocated: `malloc`, `new` or `new[]`. A free slot's names the next one on its list. Nothing of this is kept in freed memory, where a program could overwrite it.

**The shadow.** An allocation writes the slot's color over the object and `0xFA` over the rest of its slot. A release writes `0xFD` over all of it. A large object's shadow is mapped afresh instead of written, so untouched blocks cost no memory.

**Bad releases.** The allocator checks every release. An address inside a block, or that no allocation returned, is `invalid-free`. A second release is `double-free`. The wrong kind of release is `alloc-release-mismatch`. A pointer from another allocator goes back to that one.

Design: [RFC 0036](rfcs/0036-deterministic-heap-reuse.md) §3, [RFC 0037](rfcs/0037-complete-sweep-and-colors.md) §2, [RFC 0039](rfcs/0039-cxx.md) §4.

### The quarantine and the threads' caches

A released slot joins its class's _quarantine_. Only a sweep moves it to the free list, in address order.

Each thread keeps, for each class up to 32 KiB, up to 32 free slots and up to 32 released ones, so that most calls take no lock. A release claims the slot's word with a compare-and-swap, so of two threads that race to release a block, one gets the `double-free`.

A class whose region is full takes one of 64 spare regions, unless enough was released into it to make a sweep worthwhile.

A huge block that is released loses its memory at once. Its addresses stay reserved until a sweep finds no pointer to them.

Design: [RFC 0037](rfcs/0037-complete-sweep-and-colors.md) §2.

### The pools

A slot that a typed allocation took belongs to the _pool_ of its type and class. A typed release zeroes it and puts it back for the next object of that type, at once, unless a stored pointer refers to it ([References](#references)). Any other release sends it to the quarantine, which is the only way a slot changes type.

Each thread has an _entry_ for each pool, with room for 128 free slots. In a program whose units are all fast, a take is a pop from the entry and one stored word (`__weavec_rt_take`). A give compares the slot's word with the live one it expects, stores the released one, zeroes the object and pushes (`__weavec_rt_give`). Neither needs an atomic exchange.

An empty entry is filled by half from the pool's shared list, or with fresh slots. A full one gives half back. The entries are off, and the slower paths used, when the program has a checked or verify unit, records heap stacks, prints counters, or has its own allocator (`shortPaths()`).

A `realloc` of a typed block keeps its type. The pools together hold at most the larger of the quarantine's budget and the live heap.

Design: [RFC 0045](rfcs/0045-type-stable-memory.md) §3, [RFC 0055](rfcs/0055-a-heap-for-safe-code.md).

### When to sweep

Three numbers decide: what the quarantine has gained since the last sweep, the configured size `Q` (`WEAVEC_RT_QUARANTINE`, 64 MiB), and the bytes of live blocks. A release or an allocation sweeps before it returns when

- the gain reaches the _hard_ budget, the larger of `2 Q` and half the live heap; or
- the gain reaches the _soft_ budget, the larger of `Q` and a quarter of the live heap, and the last sweep ended at least eight times its own length ago; or
- a class has no room left.

The second condition keeps sweeps to about a ninth of the run time, and lets the quarantine grow instead.

Design: [RFC 0036](rfcs/0036-deterministic-heap-reuse.md) §3.3 and amendment 10.

### The sweep

A sweep looks through the program's memory for anything that could be a pointer to a released block, and recycles the blocks for which it finds nothing. It runs on the thread that needed it, and calls nothing that could wait for a stopped thread: no allocation, no standard I/O, no dynamic loader.

1. **Stop** every other thread. On Darwin, `thread_suspend`. On Linux, a signal to each task (`SIGPWR`, or the one `WEAVEC_RT_SWEEP_SIGNAL` names), whose handler records its stack pointer and waits. If a thread does not stop within a second, the sweep gives up and recycles nothing.
2. **Mark.** Read every aligned word of the roots below, and mark each released block that a word points at or into.
3. **Recycle** the blocks without a mark.
4. **Resume** the threads.

Design: [RFC 0036](rfcs/0036-deterministic-heap-reuse.md) §3.4.

### What the sweep reads

- Each thread's registers, vector registers included, and its stack from the stack pointer up. A mapping that holds a stack pointer but is no thread's own stack, such as a pool of coroutines, is read whole.
- Every live heap block, and every slot in a pool.
- Every other readable mapping of the process, except code it cannot write, files it cannot write through, and the runtime's own data.

Released blocks are not read, so two dead blocks that point at each other do not keep each other.

On Linux a sweep that cannot read `/proc/self/maps` recycles nothing, and under `/dev` only shared memory is read, not devices. On Darwin the runtime asks each mapping which pages were written, and reads only those. It does not walk the shared cache of system libraries, but keeps a table of the writable data of the ones the process loaded.

With 64 MiB of live heap or more, up to seven worker threads help to mark.

Design: [RFC 0037](rfcs/0037-complete-sweep-and-colors.md) §1 and §3.

### ASan's interface

`weavec_asan.c` defines AddressSanitizer's public functions with ASan's signatures and meaning, over WeaveC's shadow. A program's pool allocator that poisons its free memory works as it does under ASan (`use-after-poison`), and so do the C++ library's container annotations (`container-overflow`).

What ASan does and WeaveC does not, such as leak checks and fake stacks, does nothing.

Design: [RFC 0036](rfcs/0036-deterministic-heap-reuse.md) §5, [RFC 0039](rfcs/0039-cxx.md) §5.

### One runtime per process

Every image that `weavec-cc` links depends on the shared library, so the dynamic loader loads one copy and starts it before the others. Its constructor reserves the shadow and the arena before any image registers its globals.

- On Linux it comes before the C library in the search order, so its `malloc` serves every image.
- On Darwin the arena becomes the process's default malloc zone. Blocks that the system's zones had already allocated go back to them.
- If two images bring two versions of WeaveC, the constructor stops the program.
- If the process's `malloc` is another's, which happens when an unguarded program loads a guarded library, the runtime says so once.

Design: [RFC 0038](rfcs/0038-drop-in-everywhere.md) §1.

### Reports

A failed guard writes a report on standard error and stops the program with `SIGTRAP`, or `SIGILL` on x86-64. [Reports](/reference/reports/) describes the format and every kind.

- **The access's stack** comes from the frame pointers, at most 32 frames.
- **A heap block's history** comes from two stack identifiers that each slot keeps in a side table. The stacks themselves are kept once each.
- **A local's name** comes from the frame's descriptor, whose address is at the bottom of the frame.
- **A global's name** comes from its registration.

The runtime formats a report itself, without `snprintf` or an allocation, into a buffer for each thread. Before it traps, it makes sure that the signal ends the program even if the program had blocked it.

Design: [RFC 0040](rfcs/0040-actionable-reports.md).

### Names for the frames

The runtime does not read debug information. It asks another program, started once:

- On Linux, `weavec-cc --weavec-symbolize` (`lib/Frontend/Symbolizer.cpp`), found beside the runtime.
- On Darwin, `atos`, or `weavec-cc` if that fails.

It has five seconds for each report. If it cannot run, a frame is printed as a module and an offset, which `weavec symbolize <log>` can name later.

Design: [RFC 0040](rfcs/0040-actionable-reports.md) §4.

## Linking

`addRuntimeLibraries` (`lib/Frontend/Driver.cpp`) adds the runtime, an rpath to it, and on Linux `-lpthread`, to every link of an enforcing build, before the first library of the line. A relocatable link (`-r`) gets nothing. A missing runtime is an error.

Design: [RFC 0038](rfcs/0038-drop-in-everywhere.md) §1.

### When there can be no runtime

`runtimeObstacle` reads the command line for a reason that the runtime cannot be used: `-ffreestanding`, `-nostdlib` and its relatives, a sanitizer that replaces the allocator, or a target other than 64-bit Darwin or Linux. The units are then compiled without guards, and the link says so:

```text
weavec-cc: note: building without the WeaveC runtime (<reason>): memory accesses are not guarded
```

### What the driver reads in the inputs

`checkLinkInputs` looks into the objects and archives of a link for three things:

- A definition of `malloc`. The loader would choose it over the runtime's, so the program keeps its own allocator and its heap is not tracked. The link prints a note.
- The records of safe units, which must agree on the types they share (`definition-mismatch`).
- A definition for each foreign function that safe code calls with no contract (`foreign-call`).

### The toolchain

`weavec-cc` records no path of the LLVM it was built with, so an installed tree may be moved anywhere. It finds Clang's headers and its own runtime from its own place.

`createAction` builds Clang's actions itself, so that the static analyzer is not linked in. Assembly sources use the system's assembler.

With `WEAVEC_SELF_CONTAINED` (the `release` preset), LLVM and Clang are linked in statically on Linux. On Darwin the install copies the shared libraries it needs into `lib/weavec/llvm`. `cpack` packs the tree, and `scripts/check-toolchain.py` tests an archive after unpacking and moving it.

Design: [RFC 0038](rfcs/0038-drop-in-everywhere.md) §6.

## `weavec::Core` — the library table

`lib/Core` depends only on the C++ standard library. It holds one table, [`LibrarySpec.txt`](../lib/Core/LibrarySpec.txt), and its parser.

For each function of the C library, of POSIX and of the platform, a row says which pointers the call reads or writes, and how many bytes; whether null is allowed; what it releases, reallocates or keeps; what must not overlap; how a format reads its arguments; and which checked version the runtime has. `class` rows do the same for the C++ library's types.

CMake embeds the text, and `LibrarySpec::shipped()` parses it once. How a library function behaves goes in the table, never in a comparison of a function's name. `scripts/check-hygiene.py` checks that.

## `weavec::Frontend` — Clang and LLVM integration

| Files | What they do |
| --- | --- |
| `Driver.cpp`, `ResourceDir.cpp` | `weavec-cc`: WeaveC's options, the compile in the same process, the link line, and where the toolchain's files are |
| `GuardPass.cpp`, `GuardInsert.cpp`, `GuardLibrary.cpp`, `GuardLoops.cpp`, `GuardCompares.cpp`, `GuardExpand.cpp` | The guards: [Guards and the shadow](#guards-and-the-shadow), [Removing guards](#removing-guards), [Library calls](#library-calls) |
| `GuardFrames.cpp`, `GuardGlobals.cpp` | [Stack and global objects](#stack-and-global-objects) |
| `GuardRefs.cpp` | [References](#references) |
| `GuardSafe.cpp`, `GuardTyped.cpp`, `GuardTypes.cpp`, `GuardFast.cpp`, `GuardDefine.cpp` | What safe functions compile to |
| `SafeCheck.cpp`, `SafeOwnership.cpp`, `SafeCounts.cpp`, `SafeTypes.cpp`, `SafeUndefined.cpp`, `SafeForeign.cpp`, `SafeThreads.cpp`, `SafeGlobals.cpp` | The rules of Safe C, and those that both languages share |
| `SafeCxx.cpp`, `SafeCxxFlow.cpp`, `SafeIterators.cpp`, `SafeCxxKinds.h` | The rules of Safe C++ |
| `SafeFix.cpp`, `Fixer.cpp` | The fixes that errors carry, and `weavec fix` |
| `Definitions.cpp` | What safe units record for the link, and the comparison |
| `EnforcementLedger.cpp` | The ledger, the summary line and the audit |
| `Command.cpp`, `Project.cpp`, `Check.cpp`, `Collector.cpp`, `New.cpp` | [`weavec`](#toolsweavec-cc), the command |
| `UnsafeRegions.cpp` | [Unsafe regions](#unsafe-regions) |
| `Symbolizer.cpp` | `weavec symbolize` |

## `tools/weavec-cc`

`main.cpp` calls the driver, and there is no other tool. Invoked as `weavec-c++`, a link that the build and the installation make, it is in Clang's `g++` mode. Invoked as `weavec`, another link, it runs a [command](/reference/weavec/) (`Command.cpp`).

A command that works on a project finds its units in a compile database (`Project.cpp`) and starts one `weavec-cc` for each, with the unit's flags. For `weavec check` that compile is `-fsyntax-only` with `-fweavec-check`, an internal flag: a `DiagnosticCollector` replaces Clang's printer, and the ledger receives each diagnostic as data, with the files the unit read. `Check.cpp` keeps those ledgers in the user's cache, merges what they say, and prints it.

`DriverOptions::consume` splits WeaveC's own options from Clang's. An unknown `-fweavec-*` option is an error, and everything else is Clang's. [Compiler options](/reference/cli/) describes them all, and `driverFlagsHelp` is what `--help-weavec` prints. Change both together.

When WeaveC is on, the driver defines `__WEAVEC__` and adds the directory of `weavec.h` with `-isystem`.

## Tests and gates

[Developer guide](development.md#which-test-to-write) says which kind of test to write. These are the kinds, and what each is for:

| Tests | What they check |
| --- | --- |
| `unittests/` | Every row of the library table against a table written by hand. The passes on IR text, each removal rule alone. |
| [`runtime/test/rt_test.c`](../runtime/test/rt_test.c) | The runtime from inside: the allocator, the sweep, the unwinder, the reports. Bad releases run in child processes that must die. |
| `test/Guards` | The IR the passes leave, and the exact text of every report |
| `test/Safe` | The exact text of every rule's error, and the fix it carries |
| `test/Driver` | The link line, shared libraries, the ledger, and everything else about the command |
| [`test/cases`](../test/cases/README.md) | Whole programs by feature, each bug with its correct twin. [`run-cases.py`](../scripts/run-cases.py) attributes every stop to a line and a kind, and `--asan` compares with AddressSanitizer. |
| [`test/corpus`](../test/corpus/README.md) | Real projects, built and tested with `weavec-cc`: a few on every pull request, all of them weekly, on three platforms |

`scripts/check-hygiene.py` keeps the layers apart: no library function compared by name, no corpus project named under `lib/`, no Clang in `lib/Core`, and the runtime's functions declared and exported as they should be. [`scripts/codegen-identity.py`](../scripts/codegen-identity.py) checks that `-fweavec-checks=none` gives the same bytes as Clang.

## Build structure

- The top-level `CMakeLists.txt` builds `lib/`, `tools/`, `runtime/` and, with `WEAVEC_BUILD_TESTS`, `unittests/` and `test/`.
- `cmake/WeaveCLLVM.cmake` finds LLVM and Clang, and links their static archives when `WEAVEC_SELF_CONTAINED` is on. It also puts Clang's resource directory into the build tree.
- `cmake/WeaveCHelpers.cmake` has `weavec_add_library` and `weavec_add_executable`. Only a target with `USES_LLVM` gets LLVM's include paths, and Core is not one.
- `lib/Core/CMakeLists.txt` embeds `LibrarySpec.txt` when CMake configures, so editing the table runs that step again.
- `runtime/CMakeLists.txt` builds the runtime with `-O2` and without the allocation builtins, whatever the build type, and never as LTO bitcode.
- `cmake/WeaveCInstall.cmake` installs the toolchain's tree and sets up `cpack`.
