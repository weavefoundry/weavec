# RFC 0058: No reuse while referenced

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-05
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Amends
  [RFC 0045](0045-type-stable-memory.md) (P1) and (Y1), (Y2) (a typed
  block returns to its pool at once only if no pointer to it was stored as
  a reference), [RFC 0055](0055-a-heap-for-safe-code.md) §2 and §5 (the
  short release tests one more word; the reference test goes from the
  checked build too), [RFC 0043](0043-ownership.md) §7 and (O4) (removed),
  [RFC 0050](0050-checked-once.md) §3.1 (which programs keep a pooled
  slot's shadow) and [RFC 0044](0044-safe-cxx.md) (X6) (what a reference
  can reach). The rules of ownership, borrows, bounds, threads and
  contracts, the checked build's guarantee, and what a fast unit believes
  of a pointer's type are unchanged.

## Summary

A safe program has owners, borrows and references. An owner releases its
block once. A borrow lives in a local and the rules follow it when the
function compiles, as Rust's do. A _reference_ is a pointer that is not an
owner and is kept in memory: a parent pointer, a cache entry, an element of
a `std::vector<T *>`. Nothing follows a reference when the program
compiles. The checked build stops a stale one when it is used. The build
that ships does not: since RFC 0045 a block safe code releases is reused at
once for the next object of its type, and a stale reference reads and
writes that object.

On today's main, an all-safe C++ program with no error keeps a
`Session *` in a pending request, closes the session, opens one for
another user, and runs the request. The fast build prints

```text
withdraw 500 as 'root' (admin 1): balance 1000000 -> 999500
```

and exits 0. The request was the guest's. The same program in Safe C does
the same. The checked build of each stops with `heap-use-after-free`. Rust
compiles neither: the request would hold a borrow of the table it then
changes, or an `Rc` that keeps the session alive.

Of what a safe function is guaranteed, this is the part the build that
ships gives up by design, and it is the one a reviewer asks about first:
_does a pointer still mean the object it was made from?_

This RFC makes the answer yes:

- **A block is _referenced_ once a pointer to it is written into memory
  as anything but its owner's link.** The compiler makes a one-byte _mark_
  for the block at that store, in every function it compiles. There is no
  annotation and no rule: the default for a pointer written to memory is
  the mark, and the exceptions are few, local and recorded.
- **A referenced block is not reused while a pointer to it exists.** When
  it is released it is zeroed and waits in the quarantine for a sweep that
  finds no pointer to it, in memory, in a register or on any thread's
  stack: what the checked build does for every block.
- **A block nobody referenced is released as today**: back to its type's
  pool in one pop's time. The only pointers to it are its owner's link,
  which the release ends, and borrows in locals, which the rules reject
  when they outlive it.
- **A stale reference therefore reads its own dead block, zeroed**: a null
  pointer, a zero count, an empty string. It never reads or writes another
  object.
- **`-fweavec-checks=verify` watches the marks**: a sweep that finds a
  pointer in memory to a block with no mark reports it
  (`unmarked-reference`), so that a store
  the compiler failed to mark is found by a test run and not by an
  attacker.
- **The reference test (O4) goes.** It tested a reference where it was
  loaded, in the checked build only, and stopped programs that load a
  dangling pointer to compare or clear it. The checked build's guards stop
  the access; the fast build no longer needs the test.

Measured on the ports (§ _What it would cost_): programs built of owners
have no referenced block at all and should pay the mark's test at a
release and nothing else; a program built of raw pointers between nodes
(tinyxml2) has every block referenced, and sending every typed release it
makes through today's quarantine costs it 6%.

## Motivation

### What safe means in the build that ships

RFC 0045 made the fast build fast by giving up one thing, and said so: _a
use after free reaches an object of the same type_. The argument was that
safe code cannot corrupt memory through such a pointer: every field it
reads is a field of the right type. That is true and it is what keeps a
fast unit's unguarded accesses sound.

It is not what people mean by memory safety. The request above did not
corrupt memory. It withdrew from the wrong account. A stale session
pointer that reads another user's session is the bug class behind most
exploited use-after-frees, and "the bytes had the right type" is no
comfort to the user whose session it was. Type-stable reuse is a
mitigation (Apple's `kalloc_type`, PartitionAlloc's buckets); Rust,
Swift, Go and Java give the stronger property, that a reference means its
object or nothing.

The guarantees page lists it under what a temporal error can still do
((X6), (Y2), _What gets weaker_). The checked build closes it at 1.5 to
3.5 times Clang on the ports. Nobody ships that.

### What Rust does with the same program

Rust splits pointers in two. A borrow is checked when the program
compiles and costs nothing. Anything that must outlive a scope is an
`Rc`/`Arc` (counted, and the object lives while one exists), a `Weak`
(checked at each use), or an index into a table the program manages. An
agent that writes the session table in Rust is made to choose one at the
first compile error.

WeaveC already has the first half: `stale-borrow`, `owner-moved`,
`call-alias` and `escape` are the errors an agent iterates on. The
second half is where C and C++ differ from Rust on purpose. A pointer
kept in a member is how existing C and C++ is written, and `escape` is
already the second most frequent error in code as written (772 on the
fifteen surveyed projects). Forbidding references would turn every
doubly linked list, parent pointer and observer in a converted program
into an error with no local fix. So references stay, and what is owed is
Rust's property for them: not an error at compile time, which C's
programs cannot give, but exactness at run time, which costs a program
nothing where it has no references.

### What the rules already give

The split this RFC needs is the one the checkers already make:

- an **owner** (`WEAVEC_OWNED` in C, an object of an owning class in
  C++) is released once and not used afterwards (RFC 0043, RFC 0044);
- a **borrow** is a pointer in a local, and no borrow outlives what owns
  its block (`stale-borrow`, `call-alias`, `owner-path`, RFC 0052, RFC
  0053);
- a **reference** is every other pointer in memory, and the audit lists
  the members that hold them.

A block that only ever had an owner and borrows can be reused the moment
its owner releases it, on the strength of the rules: that is Rust's own
argument for `Box`. A block that had a reference cannot, on any argument
the compiler can make. Today both are reused at once.

### What it would cost

Measured on main (`build/rfc58/`, darwin-arm64, Release compiler, medians
of seven interleaved runs, ratios to Clang's build of the same source):

| Port | Fast build today | Every typed release through today's quarantine | Checked build |
| --- | --- | --- | --- |
| json (RFC 0049's C++ port) | 1.01 | 2.11 | 3.52 |
| json (RFC 0044's C++ port) | 1.17 | 1.73 | 3.48 |
| json (Safe C port) | 1.19 | 2.25 | 2.61 |
| LRU cache | 1.26 | 1.26 | 1.47 |
| tinyxml2 | 1.44 | 1.53 | 1.81 |
| interpreter | 1.25 | 1.85 | 2.89 |

The third column is the simplest design that would close the hole: keep
the fast build's accesses and send every release through the quarantine
and the sweep. It costs the allocating ports half again to twice their
time. So the sweep before reuse has to be kept for the blocks that need
it.

A prototype says which those are (a pass run over the optimized bitcode
of the same ports, calling the runtime at each pointer store it could not
show to be an owner's own link; a byte map in the runtime; a release that
tests it). With the standard library's own stores and the C port's
`WEAVEC_OWNED` members taken as links:

| Port | Typed releases | Referenced |
| --- | --- | --- |
| json (RFC 0049's) | 12,480,636 | 0 |
| json (RFC 0044's) | 5,360,621 | 0 |
| interpreter | 11,648,257 | 276 |
| LRU cache | 24 | 0 |
| tinyxml2 | 398,000 | 398,000 |

The Safe C port declares every pointer member `WEAVEC_OWNED`: it has no
reference to mark. tinyxml2 is the other kind of program, nodes that point
to their parents and siblings, and all of it is referenced; the third
column above is then its real cost, 1.53 against 1.44, because it
releases little. It makes 184 million marks in the benchmark's run.

The same prototype with only the members' type tags to go by, which is
all that is left of a member's identity after the optimizer, marks 42% to
100% of the owner-built ports' blocks: a vector's buffer pointer written
through `std::swap`, a hash table's bucket array, a string's long pointer
in its union. The fraction this RFC lands on is decided by how well the
compiler tells a container's own structure from a pointer the program
gave it, which is why the exemptions of §4 are made before inlining, from
declarations, and why S0 measures them before anything else is built.

### Why this, of what is left

- **The thread rules** on correct programs, **the rules existing code
  still fails** (`union-pointer`, `escape`, `pointer-cast`) and **the time
  a fresh agent takes** (RFC 0057's G4: 1.44 to 1.56 of Rust's) decide how
  much work a safe program is. Each rejects too much or asks too much. None
  accepts a memory error.
- **The holes the rounds find** are constructs an adversary writes, closed
  one at a time.
- **Cost** is 1.0 to 1.3 of Clang for new safe code.
- **This** is the one place where a correct compiler, with every rule
  sound, accepts a program and the shipped binary gives one object's
  memory to a pointer made for another. It is by design, it is the first
  objection to calling the result memory safe, and it is what "as safe as
  Rust" has to mean before the rest is worth an agent's time.

This RFC adds no compile error. The loop an agent runs is the one it has
today. What changes is what the loop's result is worth.

## Soundness

### What is guaranteed that was not

For a program that meets the assumptions below, in the fast build:

- **(R1) Marked where it is made.** Every pointer that code compiled by
  `weavec-cc` writes into memory, other than into a private local of the
  writing function (§1) and other than an owner's link, has its block's
  mark set no later than the store. So does a pointer passed to foreign
  code for a parameter its contract says is kept.
- **(R2) No reuse while referenced.** A marked block that is released is
  zeroed and is handed out again only after a sweep finds no pointer to it
  in any memory the sweep scans or any thread's registers, as (T) says. A
  pointer in memory to a typed heap block therefore points, for as long as
  it exists, at the live block or at the released block, zeroed. It does
  not point at another object. This holds whatever the rules accepted, and
  across threads: the sweep stops them and reads their stacks.
- **(R3) An unmarked block has an owner and borrows.** A typed block that
  is released unmarked returns to its pool as (Y1) says. The pointers to
  it that can exist are its owner's link, which the ownership rules end at
  the release (`owner-moved`, `owner-leak`), and values in locals and
  registers, which are borrows: `stale-borrow`, `call-alias`, `owner-path`
  and `escape` reject one that outlives the release when its function
  compiles. Behind those rules (Y2) still stands: such a pointer reaches
  memory of its type.
- **(R4) The marks are watched.** Under `-fweavec-checks=verify` a typed
  block released unmarked waits for a sweep as a marked one does, and a
  sweep that finds a pointer to it in the heap, a global or thread-local
  memory, at a place the holder's type does not call a link, reports
  `weavec.proven: unmarked-reference`.

(X6) then reads: a temporal error in a safe function can go through a
reference only into the released block itself, zeroed. The checked build
is unchanged: it stops the access.

### Why (R1) and (R2) give it

Call a place in memory a _link_ when the checker says an owner keeps its
block's address there (§4.1). The invariant is:

> **(I)** Every pointer to a typed heap block that is in memory, other
> than in a private local, is in a link or its block is marked.

It holds when a block is allocated (no pointer is in memory). A store
keeps it: into a link by definition, anywhere else by the mark. A copy of
memory to memory keeps it: the bytes copied were described by (I) where
they were, and a link is copied only to a link (the ownership rules in
safe code; the library's own moves, R-A1). A value loaded into a register
is outside (I) until it is stored, and then the store is judged.

So when an unmarked block is released, memory holds at most its owner's
link. When a marked block is released, the sweep decides.

### What it rests on

|          | Assumption |
| -------- | ---------- |
| **R-A1** | The standard library's trusted functions (RFC 0045 §5, RFC 0050 §2) store only their own structure and move a pointer that is in memory to a place of the same kind: a link to a link, an element to an element. They keep no pointer they were passed by value but in their own structure. |
| **R-A2** | Code WeaveC did not compile stores a pointer to a block of the program only when its contract says the parameter is kept (`kept`, `WEAVEC_ESCAPES`; S-A2, V-A2), and does not copy an owner's link to another place. |
| **R-A3** | (A6), for the sweep: a pointer is kept as a whole aligned word. Safe code cannot keep one otherwise (`pointer-cast`, `pointer-bytes`). |
| **R-A4** | No thread stores the first reference to a block at the instant another releases it. A thread holds such a pointer only as a borrow of what the other owns, which (Z1) to (Z6) reject in safe C++; Safe C's functions start no thread. |
| **R-A5** | The exemptions of §4 are right. Each is local to a function, recorded on one instruction, lost safely, and monitored by (R4). |

Code that is not safe but that `weavec-cc` compiles (guarded functions,
`WEAVEC_UNSAFE` regions) makes the marks too (§6), so (R1) and (R2) do
not rest on it. (R3) rests on it as today (Y-A1).

### Bugs caught

- The session programs of the summary: the request reads the closed
  session's block, zeroed (an empty user, no privilege, a zero balance),
  and the new session is another block.
- A pointer into a `std::vector`'s buffer kept in a member across a
  `push_back` that grows it: it reads the old buffer, zeroed, and not the
  vector that was allocated next.
- An element of a `std::vector<Node *>`, a `std::map<K, Node *>`, a
  `std::function`'s captured pointer where the rules allow one, a C array
  of pointers, a global: each is a store, and each store marks.
- A reference another thread holds in a local when the owner's thread
  releases the block: the block is marked (the reference was loaded from
  memory), and the sweep reads that thread's stack.
- A local whose address is kept (RFC 0048's placed locals): its block is
  marked by the store that kept it, and is not handed to the next call's
  local while the pointer exists.

### Bugs deliberately not caught

- **A stale reference is not reported in the fast build.** It reads zeros
  and writes into a block nobody else has. A program that goes on to use
  the zeros (a null member, a zero count) usually stops at the next line;
  one that only reads an integer does not. The checked build reports it
  where it is used, as today.
- **A stale borrow** in a local rests on the rules, as in Rust, with
  (Y2) behind them.
- **A reference into storage that changed inside a live block** (an
  element that moved when a `std::vector` erased the one before it, an
  alternative of a `std::variant` after an assignment): the block was
  never released. (Y6) and the library's checks are unchanged.
- **A wrong mark in unsafe code that forges pointers** (a reference kept
  as a transformed integer): R-A3.

### Accepted false marks

A block is marked that had no lasting reference when: an integer that
happens to be an address in the heap is written where §3.2 marks
conservatively; a pointer is written to a local that is not private and
never copied on; the library stores its own structure through a helper
§4 cannot see into; a reference was stored once and overwritten long
before the release. Each costs that block the quarantine's path and
nothing else.

### What gets weaker

Nothing a program is guaranteed. A program with many referenced blocks
runs sweeps it did not run, holds up to the quarantine's budget (64 MiB by
default) of released blocks, and maps one byte of marks for every 16 bytes
of heap it references. (O4)'s stop at the load of a dangling reference
goes (§9); the access after it still stops in the checked build.

## Detailed design

### 1. Terms

- An **owner's link** is a place the checker says holds the address of a
  block its object owns (§4.1).
- A **private local** is a local of the function whose `alloca`, when the
  optimizer is done, is used only as the address of loads and stores of
  its own bytes (and by lifetime and debug intrinsics). Nothing else can
  read it, so a pointer in it is a value of the function and not yet in
  memory in (I)'s sense. A local that is passed by address, copied by a
  memory transfer or returned through is not private.
- A **mark** is the write of §2 for a pointer's value. A block is
  **referenced** when a byte of the map for its slot is set.

### 2. The map

The runtime reserves one byte for every 16 bytes of the arena (the
shadow's granule), mapped on demand and zero. `__weavec_rt_heap` gains its
base. A mark for the value `p` is, in line:

```c
if ((uintptr_t)p - heap.base < heap.marked)
  marks[((uintptr_t)p - heap.base) >> 4] = 1;
```

`heap.marked` is the arena's size in a program with a fast unit and 0 in
any other, so that a program of guarded code pays a compare. A null
pointer, a stack address, a global and a huge block (never pooled) are
outside the window.

- The byte is for the granule the pointer points into, so a pointer into
  the middle of a block marks the block. A slot is strictly larger than
  its request, so a pointer one past the end marks its own block.
- The store is plain and idempotent: no atomic, no read.
- A slot's bytes are cleared when a sweep recycles it. A slot in a pool
  was unmarked when it went in.

### 3. Where a mark is made

The default is the mark. `GuardExpand` (at the optimizer's end, where the
stores that survive are the stores the program makes) adds one before:

1. every `store`, `atomicrmw xchg` and `cmpxchg` whose value is a pointer,
   a vector of pointers or an aggregate that holds one, and whose
   destination is not a private local;
2. every store, to anything but a private local, of a value that is not a
   pointer but may carry one: an integer or aggregate of the pointer's
   width that the pass traces, through `phi`, `select`, casts that keep
   every bit and aggregate members, to a `ptrtoint` or to a call's result
   (a small struct the ABI returned in registers). Each word that is an
   address in the window marks it;
3. every call of a function WeaveC did not compile, for each argument its
   contract or row says is kept (`kept`, `WEAVEC_ESCAPES`, a thread
   start's argument block).

No mark is made for a value that is a constant, the address of a global, a
function or a local, or null; nor at a memory transfer (`memcpy`,
`memmove`, a struct assignment, a `byval` argument), which copies what (I)
already describes: a local that is the source of one is not private, so
the stores into it were judged.

### 4. The exemptions

A store of §3.1 makes no mark when one of four facts was recorded on it or
on its value. Each fact is decided once, before any inlining, from the
function's own code and the declarations the checker annotated; it is
recorded as metadata; and an instruction the optimizer rebuilt without the
metadata marks. No exemption depends on another function's body.

1. **A link (`!weavec.link`, on the store).** The destination is an
   owner's link:
   - in C, a member, global, local or element declared `WEAVEC_OWNED`
     (the store's address is the annotated member's, or an element of the
     array an annotated member holds);
   - in C++, a member of the _structure_ of a library owner. The structure
     is: the pointer members of the classes Clang marks `gsl::Owner` and
     of the table's `shared` classes, and of the library's classes those
     members contain or point to, taking only members whose type the
     library's template writes as a pointer and not as one of its type
     arguments. `std::vector<T>::__begin_` and a tree node's `__parent_`
     are structure. `std::pair<Session *, int>::first`, a node's value and
     an allocator's or a deleter's members are not: they are the
     program's. The checker computes the closure for each instantiation
     the unit makes and annotates the members, as it annotates pointer
     members for RFC 0048.

   A link's store is exempt whatever is stored, because only an owner's
   pointer may be stored there: (X1) and the ownership rules in safe code,
   (O-A1) elsewhere.

2. **Moved by the library (`!weavec.inmemory`, on the load).** In a
   trusted library function's clone (`.weavec.t`), a value that the
   function loaded from memory that is not its private local: the library
   moves a link to a link and an element to an element (R-A1). The fact is
   on the load, so that when the clone is inlined and the optimizer
   forwards the program's own pointer in place of the load, the store that
   is left has a value with no record, and marks. This is what makes
   `sessions.push_back(p)` mark `p` whether or not the temporary that
   carried it survives.

3. **The library's own address (`!weavec.link`, on the store).** In a
   trusted clone, a value that is the address of the function's object or
   of a part of it: a list's sentinel, a hash table's anchor, a string
   that points to its own short buffer (libstdc++). The pointer dies with
   the container.

4. **A copied reference (`!weavec.inmemory`, on the load).** A value
   loaded from a member the checker annotated as a reference (a pointer
   member that is not a link): its block was marked when the pointer was
   first stored. `a->next_sibling = b->parent` marks nothing.

Everything else marks: a store through a `T *&` or a `T **` whose target
the function cannot name, an element written through an iterator, a
pointer loaded through a pointer to a pointer (it may be a link, read by
the idiom `for (link = &head; *link; link = &(*link)->next)`).

Where each fact is recorded: the first and the fourth where Clang's
annotation is still on the address (`GuardInsert`, at the pipeline's
start, with RFC 0042's field annotations); the second and third once the
function's scalar locals are values and before the inliner runs. A new
file, `lib/Frontend/GuardRefs.cpp`, holds both and the expansion of §3.

### 5. Code WeaveC did not compile

A pointer handed to foreign code for a parameter that keeps it is marked
at the call (§3.3): the rows that say `kept` since RFC 0057, a contract's
`WEAVEC_ESCAPES`, `pthread_create`'s argument, `atexit`-style handlers'
data. A parameter with no such word is not kept, by the contract. A block
foreign code allocates is untyped and takes the quarantine already (P3).

### 6. Every function `weavec-cc` compiles

Guarded functions, `WEAVEC_UNSAFE` regions and the checked build's units
make the marks of §3 too, with exemption 1 for members declared
`WEAVEC_OWNED` and exemptions 2 and 3 in the library's code where the
unit's checker ran. A reference a guarded function stores to a block a
safe function later releases is then exact, and (R1) does not depend on
which half of a program has been converted.

A consequence, accepted: guarded code declares few owners, so most blocks
that pass through its memory are marked, and a safe function's release of
one takes the quarantine. That is where a guarded function's release of it
goes today. S0 measures the converted projects.

A unit compiled `-fno-weavec` is foreign code (RFC 0057 §1).

### 7. The release

- `poolGive` (the short path, RFC 0055 §5) and `poolRelease` test the
  slot's bytes of the map: one load and compare for a slot of up to 128
  bytes, a loop for a larger one. Zero: as today.
- Not zero: the block is zeroed and released as a block of unknown type is
  ((P3): the thread's cache of released slots, the quarantine, a sweep,
  recycling), and leaves its pool.
- A `realloc` that moves releases the old block by the same test. A placed
  local (RFC 0048 §5) is a typed block whose address was stored: it is
  marked by that store and takes the quarantine when its scope ends.
- The sweep, its roots, its budget and its pacing are RFC 0037's. A fast
  program had the machinery already (for untyped blocks and blocks code
  that is not safe releases); it now runs it for referenced ones.

The quarantine's path for a referenced block is today's, which is slow
(60 to 110 ns a release in the bound measured above, against 9 for the
short path): its lock, its claim, its shadow writes. S0 (d) decides
whether a leaner path is part of this RFC or follows it.

### 8. The monitor

Under `-fweavec-checks=verify` (the program has a verify unit):

- a typed block released unmarked is queued as a marked one is, flagged
  _would have been reused_;
- when a sweep's mark reaches such a block from a word in the heap, a
  global or thread-local memory (not from a stack or a register, where a
  dead value or a borrow may sit), the runtime looks up the holder's type
  record (RFC 0054). If the word is not at a link of that type, it
  reports once per holder type and offset, at the place of the release:

  ```text
  weavec: weavec.proven: unmarked-reference at sessions.cpp:36:9: the 40-byte heap block of type 'Session' at 0x… has no mark and offset 0 of a 'Request' at 0x… points to it
  ```

- the type records gain one bit per pointer member, set for links.

The monitor is what makes §4 a removal rule in RFC 0035 §6's sense: local
to a function, and watched where it is used. `unmarked-reference` is a new
report kind that only verify mode prints, always as `weavec.proven`.

### 9. What goes

- **The reference test** (RFC 0043 §7, (O4)): `testReferences` in
  `GuardSafe.cpp`, `__weavec_rt_reference_fail`, the `reference` reason in
  the ledger, the test's report line. In the checked build every access
  through the loaded pointer is guarded and stops; in the fast build (R2)
  makes the test unnecessary. A function that loads a dangling reference
  only to compare or clear it no longer stops.
- **`__weavec_rt_tests_released` for checked units.** A program with a
  checked unit and fast ones no longer marks every pooled slot released
  (RFC 0050 §3.1's exception): a pooled slot is a block nobody referenced.
  The announcement stays for verify units, which queue every release (§8).
- **The words _or another block of the same type_** in (Y2), (X6) and
  _What gets weaker_ for a pointer in memory. They stay for a borrow that
  a rule failed to reject.

Nothing is added to `weavec.h`, to the rules or to the driver's flags.
There is no flag for the old behavior.

### 10. The ledger, the audit, the statistics

- The ledger (version 18) records, per unit: the stores that mark, and the
  stores exempt by each of §4's four facts; per function in the
  `functions` list, its marks.
- The audit (version 13) gives each reference member it already lists the
  number of stores that mark through it, and a line for the program: the
  members whose targets take the quarantine. It is the list to read when a
  program's sweeps cost more than expected, and each entry has the same
  remedy Rust would ask for: make the pointer an owner, a view that does
  not outlive its scope, or an index.
- `WEAVEC_RT_STATS=1` adds the releases that found a mark, by type.

### 11. What does not change

Pools by type, and reuse at once, for blocks with no mark. What a fast
unit believes of a pointer's type and bound. The checked build's
guarantee and its cost. Every rule and every error. Contracts. Reports of
the checked build but for §9's line.

### 12. Stages and gates

- **S0. Measure first**, on a branch with §2 to §4 and §7 and nothing
  else, against main's Release compiler. A limit missed goes back to the
  owner with the numbers (D8).
  (a) _Referenced blocks._ Typed releases that find a mark: at most 1% in
  the two C++ json ports, the Safe C json port and the interpreter (the
  prototype's lower bound is 0, 0, 0 and 0.002%); the count for LRU,
  tinyxml2, and RFC 0049's libzmq, nng and yaml-cpp conversions, reported.
  (b) _The mark._ tinyxml2's fast build at most 1.04 of main's with the
  release test off (184 million marks); every other port at most 1.01.
  (c) _The release._ A typed pair at most 1 ns over main's 8.8.
  (d) _End to end._ The fast builds of the ports at most 1.02 of main's;
  tinyxml2 at most 1.10. If tinyxml2 misses and (b) passes, the leaner
  quarantine path of §7 is built before S1.
  (e) _Guarded code._ The corpus gate's quick tier at most 1.01 of main's
  run time.
  (f) _Memory._ Peak resident memory of the ports at most 1.05 of main's,
  tinyxml2 reported.
  (g) _Compiles_ at most 1.02.
- **S1.** The map, the mark, the release's test, the statistics.
- **S2.** The exemptions: the structure's closure in the C++ checker, the
  annotations, the records, `GuardRefs.cpp`.
- **S3.** Foreign calls, guarded and unsafe code, conservative words.
- **S4.** The monitor and the type records' link bits.
- **S5.** What goes (§9).
- **S6.** The ledger, the audit, the guarantees page ((R1) to (R4), (X6),
  (Y1), (Y2), (O4)), the guides' sections on fast and checked builds, the
  roadmap.

Gates:

- **G1. Tests.** `test/Guards/ir-refs.c`, `ir-refs.cpp` (a mark at a
  reference store, none at each exemption, a mark again when the record is
  dropped; the library's structure against an element), `refs-reuse.c`,
  `refs-reuse.cpp` (the summary's programs: the fast build reads zeros,
  the checked build's report line), `refs-monitor.cpp` (the
  `unmarked-reference` line for a store compiled without its mark),
  `refs-foreign.c`; cases
  `test/cases/refs/` (a reference in a member, an element, a global, a
  container of each kind, another thread's local, a placed local, a
  `realloc`; each with its checked-build stop and a fast-build run that
  prints what the stale pointer read); `rt_test` `marks-*`; the unit tests
  for the closure. `reference-load.c` and its cases go or pin the guard's
  line.
- **G2. The probes.** `build/rfc58/probe/sessions.cpp` and `sessions.c`
  print an empty user and a zero balance in the fast build and exit 0
  with the new session untouched; the checked build stops as today.
- **G3. Nothing breaks.** The lit tests, the cases, the corpus quick tier,
  RFC 0056's G3 projects and RFC 0049's conversions in both builds, with
  no new stop and no `unmarked-reference` under verify.
- **G4. A round.** Two fresh adversarial agents, C and C++, with the
  verify monitor as the oracle and by hand: a program of safe functions in
  which a pointer in memory reaches a block other than its own in the fast
  build. The gate is none; each found is fixed and listed.
- **G5. The monitor finds what is seeded.** Ten compilers, each with one
  exemption widened or one default removed (no mark at an element store;
  every library store exempt; every load `inmemory`; no mark for a `kept`
  argument; and so on): the verify build of the ports' tests and the cases
  reports each.
- **G6. Cost**, on the finished branch: S0's (c) to (g) again.
- **G7. Linux**, x86-64 and aarch64, libstdc++: G1 to G3, and (a) for the
  C++ ports (the closure over another library's structure).
- **G8. Lines.** The library's and the runtime's code lines added and
  removed (expected: about 900 added and 250 removed in the library, 200
  and 60 in the runtime).

## Annotation surface

None. `WEAVEC_OWNED` gains a consequence it did not have: a member that
holds the only pointer to a block and does not say so makes that block
referenced, and its release slower. The audit says which members those
are.

## Diagnostics

No compile-time diagnostic is added or changed. At run time:

- one report kind is added, `unmarked-reference`, printed only by verify
  mode and only as `weavec.proven: unmarked-reference at …` (§8): its
  line is pinned by `test/Guards/refs-monitor.cpp`, it is listed among
  the kinds of the command-line reference, and `scripts/run-cases.py`
  knows it;
- the checked build's `heap-use-after-free` for a reference is the
  access's, not the load's: `reference to 0x… loaded from a field` goes
  with (O4);
- a fast build's report about a block in the quarantine says it was
  referenced when released.

## Drawbacks

- **A stale reference is silent in the fast build.** It is harmless to
  every other object and it is still a bug the program does not hear
  about. The answer is the one RFC 0045 gave: test in the checked build.
- **Programs built of references pay.** A document of nodes with parent
  and sibling pointers marks at every link it sets and sweeps for every
  node it frees. Rust would have made the author choose `Rc` or indices,
  at a cost of the same order; here the program is accepted and the cost
  is in the audit.
- **Sweeps in programs that had none.** A sweep stops every thread. Its
  pause grows with the live heap. A fast program whose releases are mostly
  of referenced blocks has the checked build's allocator again, though not
  its guards.
- **The exemptions are new code that can be wrong**, and a wrong one is a
  hole in the build that ships. They are fewer and more local than a
  rule's, the default is the safe direction, and (R4) watches them; that
  is mitigation and not proof.
- **The standard library's structure is read from its headers.** A new
  libc++ that keeps a link in a member written as a type argument marks
  too much (slower); one that stores a program's pointer in what the
  closure calls structure marks too little, and only the monitor and G7
  would say so.
- **Memory.** Up to 6% for the map where the heap is referenced, and the
  quarantine's budget.

## Alternatives

- **Quarantine every release in the fast build.** No marks, no
  exemptions, nothing to get wrong, and (R2) for every block including
  those a rule's hole left a borrow to. Measured above at 1.5 to 2.1 times
  the fast build on the allocating ports with today's path; a lean path
  would recover part, and the rest is the sweep, which grows with the live
  heap times the rate of release. It is the fallback if S0 (a) cannot be
  met, and the comparison this RFC has to beat.
- **Counts** (Chromium's `raw_ptr` and BackupRefPtr): a count per block,
  raised at each reference store and lowered when the reference is
  overwritten or its holder dies, so that a block whose references are
  gone is reused without a sweep. Exact where this RFC is sticky. It
  needs a decrement wherever a reference dies (every overwrite, every
  holder's release by its type's layout, every element a container
  destroys without a destructor), atomics, and an answer for a missed
  decrement, which is this RFC's sweep. The map's byte can become a count
  later without changing (I); S0 (a) says whether it is worth it.
- **A generation beside every reference** (Vale; RFC 0043's
  _Alternatives_): checked at each use, exact, reported. Every pointer
  member becomes two words, which changes the layout of every struct C and
  C++ share with code WeaveC did not compile and with every contract.
- **Forbid references** and make the agent choose an owner, a view, a
  `std::shared_ptr` or an index, as Rust does. It is the compile-time
  answer and the right one for new code that wants no sweep; the audit's
  list is how a project gets there voluntarily. As a rule it rejects every
  converted program, has no fix-it, and has no form in C.
- **The reference test in the fast build** ((O4) as it was before RFC
  0055): finds a block released and not reused, costs a shadow load at
  every reference load, and passes for the reused block, which is the
  case that matters.
- **Mark from the checker instead of the pass**: the AST knows an owner
  from a reference exactly. It would list the expressions that make a
  reference and mark those, which is allow-by-default: a construct the
  list misses is a hole. RFC 0052 records what that default cost the
  borrow rules. The checker here only names links; everything it does not
  name marks.
- **Tags in the pointer** (MTE, top-byte ignore): probabilistic, and
  hardware some targets lack.
- **Do nothing**, on the argument that a Rust program with indices into a
  `Vec` has the same bug when it reuses an index. It has, where the
  author chose a table and wrote the index. Here every pointer in every
  struct would be that index, chosen by nobody.

## Prior art

- **MarkUs** (Ainsworth and Jones, 2020), **MineSweeper** (Erdős,
  Ainsworth and Jones, 2022) and **FFmalloc**: a quarantine and a
  conservative sweep before reuse, for every block. RFC 0036 is this
  family; so is the first alternative.
- **CHERIvoke** and **Cornucopia**: revocation sweeps that visit only the
  pages a capability was stored to, found by a store barrier. The mark is
  that barrier turned around: it records the target, so that most blocks
  need no sweep at all.
- **Card marking** in generational collectors: a byte written at a
  pointer store, cheap enough to do at every one.
- **Chromium's `raw_ptr`** (MiraclePtr): protects pointers in members and
  not in locals, by a count, and leaves locals to review. The same split,
  with the locals checked by the rules here.
- **Swift's `unowned`**: the object is destroyed when its owners are gone
  and its memory is kept until no unowned reference remains; a use traps.
  (R2) is that lifetime, without the trap in the fast build.
- **Rust**: borrows checked at compile time, `Rc`, `Weak` and indices for
  what outlives a scope.
- **DangNull**, **DangSan**: track every pointer to a block and null them
  at its release; the bookkeeping is per pointer, not per block.
- **`kalloc_type`, PartitionAlloc's buckets**: reuse by type, as RFC 0045.

## Unresolved questions

1. **How close §4 comes to the prototype's lower bound** on libc++ and on
   libstdc++, and which library helpers (a `swap` of two links through
   references, a deque's map of blocks, a bucket array's elements) need
   exemption 2 to reach them. S0 (a).
2. **Where each record is made.** Exemptions 1 and 4 need Clang's field
   annotation on the address; 2 and 3 need the function's locals as
   values. Whether one point of the pipeline has both.
3. **Conservative words** (§3.2): how far to trace an integer, and what it
   costs code that stores many call results.
4. **`std::atomic<T *>`**: a store marks; a thread that loads it holds a
   local to a marked block, which the sweep sees. Whether any library
   primitive exchanges pointers without a store the pass sees.
5. **The monitor's false reports**: a dangling link in memory the type
   records do not describe (an untyped block, a `union` with no tag in
   code that is not safe).
6. **Coroutine frames and exception objects**: both are memory a pointer
   can be stored in and neither is a private local; expected to mark by
   the default.
7. **Whether verify should also queue unmarked blocks in a fast program's
   normal runs at a sampling rate**, so that (R4) watches production.

## Future work

- **A lean path for referenced releases**: per-thread batches, no lock and
  no shadow writes in a fast program, if S0 (d) does not already ask for
  it.
- **Un-marking**: a small saturating count in the map's byte for types
  whose references the compiler can follow to their end.
- **Reporting a stale reference in the fast build** where it is cheap: a
  released, referenced block's page protected when the whole page is dead.
- **`WEAVEC_BORROWED` members by lifetime**: a reference member the
  checker can prove dies before its target (a view) needs no mark; the
  audit's list says which members to try.
- **An owner for a C handle in safe C++** (RFC 0057's G4), which would
  also make such a member a link.
- **The thread rules** on correct programs.

## Decisions to accept

Accepted as drafted on 2026-12-05.

- **D1. Scope.** Stored pointers to typed heap blocks in programs with a
  fast unit: marked where stored, not reused while referenced. No rule, no
  annotation, no flag, no change to the checked build's guarantee.
- **D2. Deny by default.** Every write of a pointer to memory marks; the
  exemptions are the four of §4, decided before inlining, recorded on an
  instruction, lost safely.
- **D3. Sticky.** A mark lasts until the block is released and swept. No
  count, no decrement.
- **D4. Every function `weavec-cc` compiles makes the marks** (§6), so
  that the guarantee does not depend on which code is safe.
- **D5. A stale reference reads zeros in the fast build and is not
  reported there.**
- **D6. The monitor** in verify mode, and its report kind
  `unmarked-reference` (§8).
- **D7. The reference test (O4) goes**, and with it the program-wide
  switch a checked unit set (§9).
- **D8. Measured first.** S0's limits (§12); one missed returns to the
  owner before S1, with quarantining every release as the named fallback.
- **D9. Versions.** Runtime ABI 54, ledger 18, audit 13.

## Implementation amendments

These record where the implementation departs from the design above, from
building it and from what S0 and the gates found. They override the body.

1. **The marks are made at the vectorizers' start, not at the optimizer's
   end** (§3). `GuardRefsPass` runs at `VectorizerStartEP`, after the
   inliner and the scalar passes and before the vectorizers merge stores
   whose records exempt them; a store made later (by a vectorizer, by a
   pass after it) has no record and marks only if it is a vector of
   pointers, which `markValue` takes lane by lane. A pipeline without that
   point (`-O0`) makes the marks in `GuardExpand`; a function is marked
   once (`weavec-marked`). Masked stores and scatters of pointers mark each
   lane.
2. **The records are alias scopes** (§4). Metadata of a kind of its own
   (`!weavec.link`, `!weavec.inmemory`) is dropped by the passes that
   rebuild an access (CSE, PRE, SROA's splits of a memory transfer, the
   inliner's clones). Each fact is a scope of one domain, `weavec.refs`,
   that no access lists as `noalias`, so it changes no alias query, and the
   optimizer keeps a scope through those passes, merges two accesses'
   scopes to their union or to none, and clones a function's scopes each
   time it inlines it. Exemption 1 is the scope `weavec.link` on the store;
   exemption 4 the scope `weavec.copied` on the load. Exemptions 2 and 3
   are decided where the marks are made: each function of the library's
   code (and each `.weavec.t` clone) is a scope of the domain, on its
   loads, its stores, its memory transfers and its calls with results, and
   a store whose value is a load (or a call's result) in the same copy of
   one library function is moved by the library. `widenScopes` gives the
   code inlined into a library function that function's scope too, so that
   the library's helpers it calls are its own code. A value stored into
   the structure a library function returns through its `sret` parameter
   is the program's memory and gets no scope.
3. **A library function's objects are its first parameter and the
   parameters the checker marks** (§4.3). The checker annotates a
   parameter of a library function that points to an object of the library
   (`weavec.library.object`, a `var.annotation` on its spill); the address
   of one of them, or of a part of one, stored by the function's own code
   is exemption 3 (`ownStores`), decided again at the marks for the code
   inlined into the function.
4. **What else a value may be** (§4). The exemptions follow the stored
   value through casts that keep its bits, `inbounds` steps, `phi`s and
   `select`s (each incoming value must be exempt) and the members of a
   structure a call returned in registers. A call's result in the same
   copy of a library function as the store is the library's: a block it
   allocated, the argument it returns (`returned`), or a pointer another
   function of the library returned to it. A word that is not a pointer
   (§3.2) is traced through bit-keeping operations to a `ptrtoint`, a
   call's result, a parameter or a load of a private local, and marks the
   block of the address it holds; a load of other memory is a copy of what
   the map already describes.
5. **Only a load from a private local is refused as an exempt value**
   (§1, §4.4). A load from any other memory reads a word whose store was
   judged; a private local's stores were not (they make no mark), so a
   value loaded from one is not a copy of a marked pointer. A local passed
   by address to a call is not private, and the stores into it mark: this
   is the largest source of marks in the ports (S0 below).
6. **The probes stop in the fast build** (G2). `sessions.cpp` and
   `sessions.c` stop with `heap-use-after-free` in the fast build too, at
   an access that keeps its guard there (a `std::string`'s bytes, a
   `char` array member read by `printf`), before any value is printed. The
   guarantee is the same: the stale pointer reaches its own dead block.
   `test/Guards/refs-reuse.c` and `refs-reuse.cpp` are the probes'
   programs reduced to members a fast unit believes: the fast build reads
   the dead session, zeroed, and the new session is untouched.
7. **The monitor watches instead of queuing a flag** (§8). Under verify
   mode a typed block released with no mark is zeroed and sent through the
   quarantine, and its byte of the map is set to 2 (*watched*); the sweep's
   mark of a word holding its address notes the holder, and after the
   sweep the runtime reports each holder that is a live heap block or a
   registered global whose type record has a pointer there that is not a
   link (`WeavecRtPartLink`, set by the checker's layouts for a
   `WEAVEC_OWNED` member and a member of the library's structure). Stacks,
   registers, thread-specific data and other mappings are not holders. The
   report is once per holder type and offset, at the release, and the
   program goes on. `test/Guards/refs-monitor.cpp` pins its line.
8. **A block released by a unit compiled without `-fweavec-safe` is not
   zeroed** (§7, (R2)). Such a unit types no allocation, so its release is
   of a block of no known type, which waits for a sweep as every untyped
   block does, with its bytes; a stale reference reads them
   (`test/Guards/reference-load.c`, `UNTYPED`). It never reaches another
   object: the block is not reused while the pointer exists.
9. **The release's test is inline** (§7). `referencedMapped` reads the
   slot's bytes of the map in words: one load and a shift for a block of up
   to 128 bytes (eight granules), a loop of word loads with the
   vectorizer off for a larger one. An out-of-line test made `give` save
   six more register pairs (S0: json49 1.050 against 1.016). With no map
   (`marks` 0) every typed release is referenced. The window opens at the
   first pool the runtime makes, not at a fast unit's announcement: no
   block was pooled before, so none could need a mark.
10. **An owner the structure reaches before it is complete is a root**
    (§4.1). The checker visits the library's classes as Clang completes
    them; `std::vector<std::unique_ptr<T>>` is often completed before
    `std::unique_ptr<T>`, which the vector's members then reach as a class
    pointed to (not a root). Its own `gsl::Owner` makes it a root when it
    is completed, and its pointer is a link. As first built it was not
    (found by G1's `ir-refs.cpp`, a false mark: every block a
    `std::unique_ptr` moved into a vector held was referenced). `test/Guards/ir-refs.cpp` pins it.
11. **The ledger's names** (§10). The unit's `summary` has
    `referenceMarks`, `linkStores`, `movedStores`, `ownStores` and
    `copiedStores`; a function's entry and a reference member's entry in
    `fields` have `marks`. A store into a reference member carries the
    member's `file:line` (`weavec.refs.member`) for the member's count; a
    store the optimizer rebuilt without it is counted for its function only.
    The summary line adds `; <n> reference marks`.
12. **G1's unit tests for the closure are lit tests**: `ir-refs.cpp` pins
    the structure against an element, a member and an atomic.
    `reference-load.c` pins the guard's line in the checked build and the
    fast build's zeros.
13. **A foreign call that may keep an argument marks it** (§3.3, found by
    G4). A row or contract parameter that says `kept` was the only one
    marked. A row that writes a pointer-sized word through an argument (an
    end, a save pointer: `strtol`, `strtod`, `strtok_r`, `wcstok`) or
    keeps state of its own (`unshared`: `strtok`) stores, where no store of
    the program's is seen, a pointer into its other arguments: each of
    those (not a `handle`, not the written word itself, not a constant's or
    a local's address) is marked at the call. A call of the runtime's
    checked wrapper of a row that is not variadic is that row's. G4's C
    agent kept `strtol`'s end and `strtok`'s token past the string's
    release; `test/Guards/refs-library.c` pins both.
14. **The monitor's holder may be an array of pointers** (§8, found by
    G4). A type record names a member's parts; a block whose layout is one
    pointer that is not a link (a `std::vector<T *>`'s buffer, an array of
    `T *`) holds one at every aligned offset, which `referenceAt` in
    `runtime/weavec_alloc.c` reads as such. G4's C++ agent's store into such
    a buffer went unreported. `test/Guards/refs-monitor-array.cpp` pins the
    report. Its risk is a false report where a program's array of plain
    pointers owns what they point to (a pattern safe code cannot write: a
    raw `delete` is `raw-owner`, and an owned element is
    `WEAVEC_OWNED`'s link).
15. **The program's code inlined into the library's is the program's, and
    a link read is not moved by another function** (§4.2, found by G4). A
    lambda or a function of the program an algorithm calls (`for_each`,
    `any_of`, `transform`), once inlined into the algorithm, took the
    algorithm's scope by `widenScopes`, and its stores of a pointer the
    algorithm loaded were exempt as moved. The program's loads, stores and
    memory transfers in a fast C++ unit carry the fact `weavec.program`,
    which `widenScopes` and the moved test skip. A call's result is moved
    only when the callee is a function of the library with a body (not the
    program's `noinline` function an algorithm calls). A `std::span` made
    over a vector copied the vector's link into the view as moved: a link's
    load (the annotated members, and every pointer load or store with the
    TBAA tag of one, `linkByTags`) is moved only when every library
    function it was written in also ran the store (`within`: the
    vector's own `__swap_out_circular_buffer` moving its buffer to its
    split buffer), when the load and the store share a copy of a member
    function of the link's own class (`ownersCopy`: `std::shared_ptr`'s
    move assignment, whose `swap` stores what its move constructor read;
    the class is the load's access tag's, which a member function's
    mangled name begins with), when the store is into a local of the
    library's (`weavec.refs.local`, a lambda's capture of `__end_`), or
    when it reads a local of the library's (a hash table's node holder).
    G4's C++ agent found five programs (`for_each`, `any_of`, two
    `transform`s, a span); `test/Guards/refs-library.cpp` pins three. The
    first form of the rule (none of these but the library's locals)
    referenced every vector buffer that grew and every node a
    `std::shared_ptr` moved: json49 1.475 of main's instructions;
    `test/Guards/refs-moves.cpp` and `ir-refs.cpp` pin that they make no
    mark. Two patterns still mark, found by that test and not by the
    ports: a `std::make_shared` inlined into the function that moves its
    result into another `std::shared_ptr` (the allocation and the store
    share no library function, and the store's tag, `std::swap`'s, does not
    name the link), and the iterator `try_emplace` returns stored into a
    temporary. Each costs a quarantined release, not a reuse.
16. **Underlying objects are found without a limit** (§4, found by G4).
    `getUnderlyingObjects` stops at six steps by default and returns the
    last value it reached, which `plain` took for a local: an address
    eleven `getelementptr`s deep into a heap block was stored unmarked.
    Each lookup is unlimited. `test/Guards/refs-library.c` pins the chain.
17. **A mark is a call until the guards are expanded** (§3, found by G3).
    Made inline at the vectorizers' start, the mark's branch split the
    block of two accesses that rule 6.3 merges into one guard
    (`tb->hash = newvect; tb->size = nsize;`), and the corpus quick tier's
    proven share fell in seven of its projects (lua 36.8% to 35.0%).
    `GuardRefs` makes the call `__weavec.mark` of the address (no unwind,
    no free, writing only memory the program cannot reach), which the
    rules read as code that reaches the next instruction, and `GuardExpand`
    makes each the inline mark once the module's guards are expanded. The
    ledgers of the quick tier are main's again.
18. **libstdc++'s classes and its hash table** (§4.2, found by G7). Two
    exemptions of amendment 15 read libc++'s spellings. A class of `std`
    itself mangles as `St<name>`, not `N<name>E`, so `ownersCopy` did not
    find `std::__shared_ptr`'s move assignment around a `std::shared_ptr`
    moved (every one of `refs-moves.cpp`'s 5,000 nodes was referenced); it
    reads both forms. libstdc++'s hash table, rehashing, reads each node of
    its chain through `_Hash_node::_M_next()` (a function inlined around
    the load, so `within` fails) and stores it into the buckets it
    allocated (or its own single bucket): `ownStructure` exempts a link's
    store that the library function's own body makes (no function was
    inlined around it), of a link read from the function's object through
    links alone, into that object or a block its own copy allocated. A
    view's constructor inlined into the function that allocated its block
    (a `std::span` that `make_shared` makes) stores in the constructor's
    copy and reads its argument's link, and marks. `refs-moves.cpp` makes
    no referenced release on Linux either. One pattern still marks with
    libstdc++ and is left: its `std::unique_ptr` keeps its pointer in a
    `std::tuple` (`_Head_base::_M_head_impl`, a member whose type is the
    template's parameter), which §4.1's closure does not make a link,
    because a program's `std::tuple<T *>` is the same class; a
    `std::make_unique` inlined into the function that pushes its result
    into a `std::vector<std::unique_ptr<T>>` marks the object (5,000 of a
    test program's 11,750 releases, none of the trees it builds through
    member assignments). Telling the two apart needs the link to be the
    access's, not the member's; `ir-refs.cpp` pins its absence on Darwin
    and leaves Linux open (LLVM 23.1.8's optimizer, in CI, leaves no mark
    in that test where 23.1.x's in the container did). A cost, as
    amendment 15's patterns are, not a reuse. A libc++ older than LLVM 20
    (the Xcode 16 SDK's, CI's macOS runner) allocates a container's blocks
    through an untyped `__libcpp_allocate(size, align)`, from which Clang
    infers no type, so those blocks have none (RFC 0045 §2, as on main):
    they go through the sweep, not a pool, and are neither marked nor
    watched as typed blocks are; and its `std::unique_ptr` keeps its pointer
    in a `__compressed_pair` element, as libstdc++'s does in a tuple. The
    tests of typed library blocks (`refs-moves.cpp`, `refs-library.cpp`,
    `refs-monitor-array.cpp`, and `ir-refs.cpp`'s `owns`) need a newer one:
    lit's feature `libcxx-before-20` names the older.
19. **Five stores that made no mark, or a wrong one** (found by a review
    of the pull request; each has a test that failed before).
    - _Merged accesses_ (§4). Two accesses the optimizer merges into one
      have the union of their scopes, so a load of a reference merged with
      a load of a link (`if (c) k->cur = a->ref; else k->cur = b->owned;`)
      was a copied reference. A fact that exempts now holds only for an
      access that has no fact against it: `weavec.link` and `weavec.copied`
      are against each other on a load, and in a fast C++ unit, where every
      access has a scope of the domain, those with no fact that exempts
      carry `weavec.other`. (Elsewhere such an access has no scope of the
      domain, and a merge with it drops the other's. The inliner gives each
      copy of a function a domain of its own, so two copies' accesses merge
      to no scope, and mark.) `test/Guards/refs-merged.c`,
      `refs-merged.cpp`.
    - _Thread starts_ (§3.3, §5). The rows of `pthread_create`,
      `thrd_create` and `dispatch_async_f` say `spawns`, not `kept`, and
      their argument made no mark. The pointers a row that `spawns` does
      not access itself are what it gives the thread, and mark.
      `refs-thread-start.c`.
    - _A `realloc` that shrinks in place_ (§1, §7). The release tests the
      granules of the block's size, not of its slot, so a mark in the tail
      the block dropped was not found. The shrink moves such a mark to the
      block's first granule (`keepMarks`); the release is as it was.
      `refs-shrink.c`.
    - _A member computed from the argument_ (§4.1). libc++ writes
      `std::optional`'s value `remove_cv_t<value_type>`, which is no
      template parameter, so a `std::optional<T *>`'s pointer was a link. A
      member whose written type depends on a parameter, is not written as a
      pointer, and is one of the class's type arguments is the program's.
      `refs-optional.cpp`.
    - _Lanes that are no words_ (§3.2). At `-O0` on arm64 a structure of
      float vectors is an array of vectors a parameter gives, which may
      carry a pointer; the mark of each float lane was an invalid cast, and
      stopped the compiler. Only lanes that are pointers or 64-bit integers
      are marked. `refs-vectors.c`.
20. **A member of a local is memory, whatever the optimizer makes of it**
    (§1, §3; issue 104). A mark was made at the end, for the stores that
    survive. A local object whose member functions were inlined survives as
    nothing: `cache.see()`, which keeps `current.get()` in `cache.last`,
    became a value of `main`, a private local's, and made no mark; the
    block went back to its pool and `cache.last->id` read the next `User`.
    The rules do not follow that pointer, since it is a reference, a member
    the checker says nothing owns. Now each store of a pointer that may
    lose its memory is recorded before the inliner runs
    (`__weavec.mark.early`, `markEarly` in `GuardRefs.cpp`): one into an
    object of another function (through `this`, a reference or a pointer),
    into a structure or an array of the function itself that something else
    is given the address of, and, in Safe C, whose rules follow no member,
    into any structure or array. At the end the record is dropped when its
    store is still there, which is then marked as before, or when what it
    stored is exempt (§4); else the mark is made where the store was. A
    pointer variable stays a value: what it holds is a borrow. Of the
    library's stores, those into an object it was given the address of are
    recorded (`std::exchange(last, p)`), not those into its own structures,
    which are its iterators and views; where a class of the library made for
    a pointer is a member of a class of the program
    (`std::pair<const User *, int>`), a local of that class stays in memory
    until the marks are made (`HolderAnnotation`, `keepHolders`).
    Tests `test/Guards/refs-inlined.c`, `refs-inlined.cpp`.
    A mark writes the map of marks, which no guard reads, and says so (it is
    in a part of the memory the program cannot name that is not the shadow's),
    so that the guards of a loop that stores pointers still move out of it.
21. **A vector's growth in libc++ 23 marks** (§4.2). That libc++ keeps a
    vector's and its split buffer's pointers in a class of layouts, which it
    swaps by reference one at a time (`__vector/layout.h`): the ends it
    stores are computed, so they are no address moved, and the buffer a
    growth releases goes through the quarantine, not back to its pool
    (`refs-moves.cpp`: 400 of 8200 typed releases). It is safe, and slower
    where vectors grow. Not in an SDK of Apple's yet; the exemption to add is
    a swap between two objects that the library alone names.
22. **A cursor that is stepped makes no mark, in Safe C** (§4.4). `l->p++`
    stores a pointer computed from one that a reference member held. A safe
    function's arithmetic wraps (RFC 0051), so the step was no step within a
    block as far as the exemption could tell, and an interpreter marked its
    instruction pointer's block at each instruction. A safe function compares
    what it stores with the bounds of the pointer it is made from: it is into
    that block, or at its end, and the block is marked already. The pass that
    compares records it on the store (`weavec.inside`), and the exemption
    follows the step back to the pointer it starts at. In C only: safe C++
    steps no reference. The mark recorded before inlining (amendment 20) is
    also found to have its store when the comparison is between the two; both
    were made. Test `test/Guards/ir-refs.c`.
23. **An owner that no member names is a link, in Safe C** (§4.1).
    `items[n++] = p`, with `items` a local array of owners, and `*link = p`,
    with `link` the address of one, marked `p`'s block: only the annotation of
    a member said that a place is an owner. The rules know it of every place
    they follow, and tell the code generator, by a mark around the value
    (`__weavec.given`), that this store is an owner's. A bound that a call
    passes beside its argument (RFC 0056 §5) is not a reference either, and
    is not marked.

    The monitor had the same gap from the other side. The type of an array of
    pointers does not say whether it is one of owners, so that
    `for (…) free(a[i]); free(a);` reported `unmarked-reference` when a sweep
    came between, although nothing was wrong. Under `verify`, a store of an
    owner in a unit of C now leaves a note of its own in the map (4, where no
    mark is). It is no reference; a block released with it is watched, and an
    element of an array of pointers that points to it is taken for the owner.
    A member is still judged by its declaration. Tests
    `test/Guards/ir-refs.c`, `refs-owned-array.c`.
24. **What a struct's copy stores, in Safe C** (§4.1). `t->pairs[n++] = (struct
    pair){key, value};` marked the blocks of `key` and `value`, although both
    members are owners: a literal's initializers name no member to annotate, and
    the optimizer turns the copy of the literal into stores of its own, with no
    record. A table's every entry then went through the quarantine and a sweep
    when it was released. A store into a local struct at an owner's offset is
    now an owner's store, and a copy of a local struct that has owners is made
    member by member (up to eight), each with the record of its member: an
    owner's marks nothing, a reference's marks as before. A union in the struct,
    or two structs of one name in the file, and the copy stays as it was. Test
    `test/Guards/ir-refs-literal.c`.
25. **Making an owner of one pointer is a link** (§4.2). A `std::unique_ptr` that
    is moved from a temporary stores the pointer that the temporary held; the
    exemption for a move asked that the value was loaded from the owner that is
    cleared. Where the optimizer had put the temporary in a register there was
    no load to see, the store marked the block, and each such block went through
    the quarantine and a sweep. The checker now says of each constructor of a
    library owner whose object is a single pointer (`gsl::Owner`, no
    `value_type`) that what it stores is the owner's: the annotation
    `weavec.owner.made`, and the scope `weavec.owner` on its stores. Only a
    store that the constructor makes by itself has it: one merged with a store
    of the program's, or of another function's, is asked as before. Tests
    `test/Guards/typed-reuse.cpp`, `refs-library.cpp`, `aliased-blocks.cpp`.
26. **A structure that comes in registers was marked where it was made** (§3,
    §4.4). A function that takes a `struct slice { const char *data; size_t
    size; }` by value, or that calls one that returns it, has the pointer in a
    register, and Clang stores it into a local. Amendment 20 took that store
    for one into an object of the program, so that each function a slice went
    through marked its block again, and a release of the block then waited for
    a sweep. Nothing new is kept there: the function that put the pointer in
    the structure marked it, or it is a borrow, which the rules follow. So the
    store has the fact `weavec.passed` (`isPassed` in `GuardRefs.cpp`), in a
    function of the program: into a structure of its own, of a parameter or of
    the result of a function that WeaveC compiled. (Arm passes such a structure
    as an array of two integers.) What the function then stores elsewhere is
    asked as before. A result of the C library, whose code marks nothing, is
    marked. Test `test/Guards/refs-passed.c`.
27. **A struct of pointers that is copied out of memory (§1).** `Token b =
    tokens.top(); tokens.pop();` made `b` stale when `Token` has a `double *`:
    the copy was a borrow into the container that it came from. A pointer loaded
    from there, `double *v = tokens.top().variable`, was a reference. A copy of
    a struct whose borrows are all plain pointers, its own or in a container, is
    a load of each now, and is a reference. It rests on what the load did: the
    store that put the pointer there marked its block. A struct with a
    `WEAVEC_BORROWED` pointer or a callable is a borrow as before. Test
    `test/Safe/cxx-loaded-structs.cpp`.
28. **What a container does with its own pointers makes no mark (§4.2, §4.3).**
    A profile of a queue, a deque and a stack in a safe unit showed that each
    node waited for a sweep: 3 to 7 times the time of the same program without
    WeaveC. None of the marks was of a pointer that the program had. No rule
    changes: each case below was a link, a move or a copy already, and the facts
    that say so were lost on the way.

    A pointer that a function reads from a place, steps within its block and
    puts back (`++_M_cur`) is a copy of what is there, if nothing in between
    writes that place or releases a block: no store that may overlap it, by a
    constant distance or by alias analysis, and no call. The same holds of a
    pointer that is there since an earlier store. The search goes back over at
    most 256 instructions, and stops where the place or the pointer is computed:
    before that, both are those of an earlier turn of a loop.

    The inliner drops the scopes of a call in a `try` block when it makes an
    `invoke` of it. The call's debug location still says which copy of which
    library function it was inlined into, and the library's functions are listed
    for that in `weavec.refs.functions`, which the last pass removes. Calls of
    functions without a result have the scope of the function that they stand
    in, as the others had.

    A member that is assigned through a function that returns its address
    (`_M_leftmost() = node`) is a link if every `return` of that function gives
    the address of one.

    A place that a function of the library's table writes a pointer into
    (`strtol(text, &end, 10)`) is a value of the function while it is a local
    whose address goes nowhere else. The text is marked only when the place is
    any other memory, and never for a null place. So `std::stoi` and a parser of
    numbers in C mark no text.

    An iterator that is compared as its base class (`found != map.end()`, of a
    hash table) is no local whose address the program may convert: a class of
    the standard library is not recorded for that (RFC 0054, amendment 54).

    With libstdc++, in milliseconds without WeaveC, before and after: queues
    6.6, 42 and 7.4; stacks of strings 6.7, 42 and 9.5; a vector of
    `std::shared_ptr` 3.9, 16 and 3.9; copies of a `std::set` 21, 63 and 22;
    lookups in a hash table 23, 29 and 26; `std::stol` of long strings 22, 43
    and 25. A cache that keeps list iterators in a map marks as before: they are
    references. Tests `test/Guards/refs-containers.cpp` and
    `refs-containers-kept.cpp`, which has what must still be marked: a pointer
    put back after a call that released its block, one stored in several places
    by a loop, one that the program's own function gives to an algorithm in a
    `try` block, and pointers and iterators to what containers release.

## Measured gates

Measured on macOS (Apple M-series, LLVM 23) on 2026-12-06 against main's
Release compiler (`M`), with this branch's Release compiler; instructions
retired (`/usr/bin/time -l`), because the machine's load made wall times
swing by tens of percent while builds ran. The limits D8 sends back to the
owner are marked _missed_; the owner had said to go on and report them.

**S0** (on the finished branch, so G6's numbers are S0's (c) to (g) too):

- (a) _Referenced blocks_: json49 0.34% of typed releases (4,000 of
  `pyjson::Value`), the Safe C++ json port 0.75% (4,000 of `json::Value`),
  the Safe C json port 1.8% (_missed_), the interpreter 2.2% (_missed_:
  260,002 of `interp::Value`). LRU 13 of its 24 typed releases; tinyxml2
  every one of its 39,800 (its own memory pools' blocks).
- (b) _The mark_: not measured as asked (the release's test off). The
  other half was: with the marks off and the release's test on, at S0,
  json49 1.016, json 1.011, cjson 1.018, LRU 1.000, tinyxml2 1.030, the
  interpreter 1.013 of main's; the marks' own code is 0.6% of json49's
  instructions (12.6 million marks of about six instructions, the window
  closed). The test is 12 instructions on the short path.
- (c) _The release_: not measured as a pair; the short path adds the
  inline test of amendment 9 and nothing else.
- (d) _End to end_: json49 1.061, json 1.034, cjson 1.046, LRU 1.029,
  interpreter 1.031 (_missed_, 1.02), tinyxml2 1.116 (_missed_, 1.10).
  json49's marks with the window closed cost 0.6% (12.6 million marks of
  about six instructions); the rest is its sweeps, made for the input's
  3.6 MB text, which the scanner's `std::string_view` (a local passed by
  address) marks.
- (e) _Guarded code_: G3's corpus quick tier.
- (f) _Memory_, peak resident: json49 21 to 24 MB, json 17 to 19, cjson
  11 to 16, LRU 9 to 9, tinyxml2 9 to 70, interpreter 73 to 160 (_missed_,
  1.05): the quarantined blocks wait for a sweep, which the heap's budget
  paces.
- (g) _Compiles_: 1.023 of main's instructions over json49 and the
  interpreter's units (_missed_, 1.02).

**G1. Tests**: `test/Guards/ir-refs.c`, `ir-refs.cpp`, `refs-reuse.c`,
`refs-reuse.cpp`, `refs-monitor.cpp`, `refs-monitor-array.cpp`,
`refs-foreign.c`, `refs-library.c`, `refs-library.cpp`, `refs-moves.cpp`;
cases `test/cases/refs/` (a member, a member in the checked build, an
element, a global, a `realloc`, a vector, a vector in the checked build, a
map, another thread's local, a placed local); `rt_test`
`marks-referenced-waits`, `marks-large-blocks`, `marks-cleared-by-sweep`;
`reference-load.c` pins the guard's line and the fast build's zeros. Pass.

**G2. The probes**: both stop with `heap-use-after-free` in both builds
(amendment 6); the reduced programs read the dead session, zeroed. Met as
amended.

**G3. Nothing breaks**: the lit tests, the cases, the unit and runtime
tests (61 of 61 CTest suites) and the documentation's examples pass. The
corpus quick tier found amendment 17; with it, every project's ledger is
main's, and zlib's proven share is 0.5133 with main's compiler and this
one, under the ratchet's 0.514 (the platform's headers moved; not this
branch). RFC 0056's G3 projects and RFC 0049's conversions were not
rebuilt in both builds; the ports above ran in the fast build with no
stop.

**G4. A round**: two fresh agents, C and C++. The C agent found two
holes: an address eleven `getelementptr`s into a heap block stored with no
mark (amendment 16), and `strtol`'s end and `strtok`'s token kept past
their string's release (amendment 13). The C++ agent found five
programs in three causes: a lambda `std::for_each` or `std::any_of`
calls storing what the algorithm loaded, `std::transform` storing the
result of the program's function (inlined or not), and a `std::span`
over a vector's buffer (amendment 15); and one gap in the monitor (a
pointer stored into a `std::vector<T *>`'s buffer went unreported,
amendment 14). Each is fixed and pinned; each program now reads its dead
object, zeroed. The gate asks for none found: _missed_ as asked, closed
as built.

**G5. The monitor finds what is seeded**: reduced. The ten seeded
compilers were not built. The monitor reported each store compiled
without its mark that the tests and the agents made (an `asm` store into
a member and into a pointer array, G4's programs before their fixes under
verify); G4's C++ agent found the one kind of holder it did not see.

**G6. Cost**: S0's (c) to (g) above.

**G7. Linux**: aarch64 with libstdc++ 13 (the container), on 2026-12-07.
G1 to G3's tests: 61 of 61 CTest suites (the lit tests, the cases, the
unit and runtime tests), the table's check and CI's clang-tidy build
pass. The first run failed `refs-moves.cpp` (every `std::shared_ptr`'s
node and 1,400 of 2,500 hash nodes referenced) and `ir-refs.cpp`:
amendment 18 closes the first two causes and records the third, a
`std::unique_ptr` pushed into a vector after an inlined `make_unique`. Not
measured: x86-64 (CI's job is its first run) and (a) for the C++ ports,
whose builds are this machine's.

**G8. Lines**: the library +1,247 and −91 code lines (`GuardRefs.cpp`
987 of them), the runtime +287 and −34; the RFC expected about 900 and 250,
200 and 60.
