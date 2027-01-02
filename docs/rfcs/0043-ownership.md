# RFC 0043: Ownership

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-11-11
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Adds rules to the safe functions of
  [RFC 0041](0041-safe-c.md) and [RFC 0042](0042-typed-memory.md), and
  carries out what RFC 0042 deferred under _Alternatives_ ("ownership
  checked at compile time") and _Future work_. Supersedes RFC 0041 §1 and
  RFC 0042 §1 (the tiers: one safe tier in place of safe and typed; the
  flag `-fweavec-typed` is removed), RFC 0041 §6 and RFC 0042's "no report
  of a use after free" in part (a reference is checked when it is loaded),
  and the guide's statement that ownership is not checked. Amends the
  library table (owner results), the enforcement ledger and the audit, the
  driver's flags, `weavec.h` and the runtime ABI. Removes no guard, no
  quarantine and no sweep.

This RFC was written at the request of the project owner on 2026-11-11,
who asked again for the single change that would do most to make an AI
rewrite into C or C++ as attractive as an AI rewrite into Rust, "being
able to iterate with memory-based compiler errors", to be implemented
next, with breaking changes and the removal of old code welcome. The
measurements in _Motivation_ were taken on main at v0.23.0 (`eca6698f`).

The owner accepted the design as drafted on 2026-11-11, before any of it
was built, and with it the three decisions that were theirs to make:
ownership is mandatory in safe units, so existing typed units stop
compiling until their owners are declared; the rules are not load-bearing
at run time, so this RFC makes nothing faster; and the safe and typed
tiers become one. The thresholds of §14 and the _Unresolved questions_
are still open, and S0 is where they are settled.

## Summary

RFC 0041 and RFC 0042 gave C half of Rust's loop. A safe function that
indexes past a buffer, forges a pointer or breaks a bound is rejected when
it compiles or stopped by one comparison when it runs, at 1.1 to 1.9 times
the reference build. The other half is missing. A safe function that reads
a block after releasing it, releases it twice, forgets to release it, or
keeps a pointer into an array across the call that reallocates it compiles
without a word. The runtime keeps each of those from touching another
object, which is memory safety; it is not an error an agent can read, fix
and compile again. Those errors are the ones Rust is known for, and
ownership is the part of a C program an agent gets wrong most easily,
because in C it writes every release by hand.

This RFC makes ownership part of Safe C. A pointer declared
**`WEAVEC_OWNED`** is the one pointer responsible for releasing its block.
The checker follows each owner through the function that holds it, and
rejects, with the rule and the fix:

- a use of an owner after it was moved or released, a second release
  included (`owner-moved`);
- a path on which an owner is dropped while it may still hold a block: a
  leak (`owner-leak`);
- a pointer taken from inside what an owner owns and used after the owner
  was released or replaced, by the function or by a call that could do it:
  the stale pointer into a grown vector (`stale-borrow`);
- and the few constructs that would make those three unsound
  (`owner-source`, `owner-path`, `owner-slot`, `call-alias`).

A pointer field that is not an owner is a **reference**: a back pointer, a
cursor into someone else's buffer, a cache entry. No rule follows it; it is
tested, when a safe function loads it, not to point into a released block,
and the program stops with `heap-use-after-free` if it does.

The rules are local to a function, written to be satisfied by rewriting,
never by proof, and they are **not** load-bearing for memory safety:
nothing the runtime does today is removed on their strength. A hole in a
rule is a missed diagnostic, and the sweep still confines what it missed.
That is the difference from RFCs 0001 to 0034, and it is deliberate.

Two cleanups come with it. The two safe tiers become one: `-fweavec-safe`
and `WEAVEC_SAFE` mean what `-fweavec-typed` meant, plus ownership, and the
tier of RFC 0041 that kept guards on loaded pointers is deleted. And every
rule can be read from the compiler: `weavec-cc --weavec-explain <rule>`
prints it with a rejected example and its rewrite, as `rustc --explain`
does, because no model was trained on this dialect.

Expected result (gates, §14): of a frozen set of temporal bugs seeded into
the converted projects, at least 90% of those in safe functions stop the
compile, where none does today; the conversions and a new port take a
comparable number of rounds; and the benchmarks do not move.

## Motivation

### What an agent can iterate on today

| A bug an agent writes | Rust | Safe C today (RFC 0042) | This RFC |
| --- | --- | --- | --- |
| An index past a buffer | panic when it runs | trap when it runs (one comparison) | unchanged |
| A pointer stored with the wrong type or bound | compile error | compile error | unchanged |
| A block read after its release, through its pointer or a copy | compile error | compiles; reads the released block, no report | compile error |
| A pointer into a container, used after the container grew | compile error | compiles; reads the released block, no report | compile error |
| A block released twice | cannot be written | compiles; `double-free` when it runs, if the optimizer left the calls | compile error |
| A block never released on an error path | cannot be written by default (`Drop`) | compiles; never reported | compile error |
| A back pointer or cache entry to a block its owner released | does not compile; restructured (`Rc`/`Weak`, an index) | compiles; reads the released block, no report | trap when the pointer is loaded |
| A data race | compile error | not caught | not caught |

The guide says so in one line: "Ownership is not checked when the program
compiles: release each block once."

### Measured

A probe of six functions, each with one temporal bug an agent could
plausibly write, compiled as a typed unit (darwin-arm64, 2026-11-11, the
`dev` build of `eca6698f`; kept in `build/rfc43/probe/temporal.c`):

| Bug | Compile, `-fweavec-typed` | Run, `-O2` | Run, `-O0` | Run, `-O2 -fweavec-safe-checks=full` |
| --- | --- | --- | --- | --- |
| 1. `free(it); return it->v;` | accepted | exit 0; prints 18137304 (the function compiles to `ret i32 undef`) | exit 0; prints the stale value | `heap-use-after-free` |
| 2. the same through `alias = it` | accepted | as 1 | as 1 | `heap-use-after-free` |
| 3. `free(it); free(it);` | accepted | exit 0, no report (the optimizer removed the allocation and both calls) | `double-free` | `double-free` |
| 4. an early return without `free(it)`, and `it->name` never released | accepted | nothing | nothing | nothing |
| 5. `first = &l->items[0]`, `realloc(l->items, …)`, `(*first)->v` | accepted | exit 0; prints the stale value | as `-O2` | `heap-use-after-free` |
| 6. `c->last = it; free(it);` then `c->last->v` in another typed function | accepted | exit 0; prints 8, a value never stored in that field | exit 0; prints the stale value | `heap-use-after-free` |

No bug stops the compile. In the build a project ships, all six run to a
clean exit: three print a value the program never computed, one a stale
one, one leaks, and the double free is optimized away. The mode that
reports five of them costs what guarded code costs, needs a test that
reaches the bug, and never reports the leak. Under
`-fweavec-checks=verify` bugs 1, 2, 5 and 6 are `weavec.proven` reports:
the monitors exist, which is what lets this RFC test its own rules (§11).

Three more measurements say what is missing is a declaration, not an
analysis:

- **Clang's static analyzer** (`clang --analyze`, the `unix.Malloc`
  checker) reports all six on that file, as warnings, because every
  allocation and release is in sight. On four of the same bugs written
  against a constructor and a destructor declared in a header and defined
  in another file (`build/rfc43/probe/u.c`), it reports **none of four**.
  With `ownership_returns` and `ownership_takes` attributes on the two
  declarations (`u2.c`) it reports three of four; it has no way to say
  that a field owns, so the fourth (a struct keeping a pointer the caller
  then frees) passes. Ownership has to be in the signatures.
- **Clang 23.1's lifetime-safety analysis** has an experimental C mode
  (`-Xclang -fexperimental-lifetime-safety-c -Wlifetime-safety`). On the
  probe it reports nothing; on a file with stack errors (`s.c`) it reports
  a returned stack address and a use after scope, and not
  `free(p); return *p;`. It covers the stack, which RFC 0041 already
  settles by heap placement, and not the heap.
- **The conversions.** A textual count of calls to `free`, `realloc` and
  each project's wrappers in the typed conversions of RFC 0042 (kept in
  `build/rfc43/baseline/`; S0 recounts by hand): cJSON 21, sds 41, zlib
  41, tinyexpr 36, bzip2 18, inih 3, the `lzw` port 3, jsmn and
  http-parser none. About 160 release sites, in code that was converted
  to be safe, that nothing checks when it compiles. In RFC 0042's port
  (gate T7) the Rust agent wrote no release at all; the C agent wrote
  each by hand.

### Why "the temporal half is already done" is not enough

RFC 0041 argued that the sweep makes a borrow checker unnecessary: with no
reuse while a pointer exists, a dangling pointer cannot reach another
object. That is true and stays true. It answers "is the program memory
safe", not "does the compiler tell the agent what it got wrong":

1. **Nothing to iterate on.** The agent's bug compiles, runs and prints a
   wrong answer. Finding it takes a test that reaches it and a mode that
   costs twice the run time; in Rust it takes one compile.
2. **Three classes are never errors.** A leak is never reported. A double
   free is reported when it runs, unless the optimizer removed it. A use
   after free in safe code is reported only under `full`.
3. **The run-time cost cannot fall while the runtime is the only thing
   that knows.** The allocator's quarantine and sweep are 0.25 to 0.31 of
   the reference's time on the two conversions that allocate (RFC 0042,
   _Motivation_). They can be skipped only for blocks something else has
   shown unreferenced. This RFC does not skip them (_Future work_); it
   builds what that would rest on and the monitors to measure it.

### Why this is not RFCs 0001 to 0029 again

Those RFCs inferred ownership in C nobody was allowed to change, and RFCs
0030 to 0034 then removed run-time checks where the inference claimed a
proof. RFC 0030 records the result of the first (150 of 1,619 definitions
after nine RFCs); the assessment before RFC 0035 found three classes of
wrong proof in the second. Three things differ here:

- **Declared, not inferred.** A signature and a field say which pointers
  own. The checker never guesses a function's contract from its body.
- **Rules that reject.** Code that does not fit is rewritten, or kept in
  a `WEAVEC_GUARDED` helper the audit lists. RFC 0041 and RFC 0042 showed
  agents converge on rules of this kind in one to four rounds.
- **Nothing rests on them at run time.** This is the one that matters.
  Every block still passes through the quarantine and the sweep, so
  (M3) of RFC 0042 holds whether or not the rules are right.

## Soundness

### Owners, borrows and references

In a safe function every pointer to heap memory is one of three things:

- An **owner**: a place declared `WEAVEC_OWNED` (a local, a parameter, a
  result, a field, an element), or a local that holds an owner's value
  (§2). It is responsible for releasing the block.
- A **borrow**: a pointer the function derived from an owner or from a
  parameter, kept in a local or passed down. Its validity is decided when
  the function compiles.
- A **reference**: a pointer loaded from a place that is not an owner (a
  field without the annotation, a global). Nothing is decided about it
  when the function compiles; it is checked when it is loaded.

Typed memory (RFC 0042, (W1) to (W4)) gains one clause:

- **(W5) Owned.** A place declared `WEAVEC_OWNED` holds null or a pointer
  into a live heap block that no other owner holds.

### The guarantee

For a program that meets RFC 0042's preconditions and O-A1 to O-A3 below:

- **(O1) One release.** Every release in a safe function consumes an
  owner: the function holds the owner, has not moved or released it on
  any path that reaches the call, and cannot use it afterwards. A safe
  function does not release a block it borrowed or loaded as a reference.
- **(O2) No use of what an owner no longer holds.** A safe function does
  not use an owner after moving or releasing it, and does not use a borrow
  after the owner it was taken from, or any owner above that one, was
  moved, released or replaced, by the function itself or by a call it
  made that could do so (§5).
- **(O3) No owner dropped.** On every path, a safe function moves or
  releases each owner it names (§4) before the owner goes out of scope,
  is assigned over, or the function returns; or the owner is null there.
- **(O4) References are checked when loaded.** A pointer a safe function
  loads from a place that is not an owner is tested, before the function
  first accesses memory through it or passes it on, not to point into a
  released heap block (`heap-use-after-free`).
- **(O5) What is left.** A use after free in a safe function can then go
  only through a pointer that was live when a safe function loaded it as
  a reference (or received it from code that is not safe, or read it in
  place below a global owner) and whose block was released while that
  function, or one it called, still used it. (M3) confines it to the
  released block, as today.

(O1) to (O3) are facts about the source. They hold in whatever build the
program ships in, by whatever compiler, as long as the code that compiled
is the code that is built. (O4), (M1) to (M4) and every spatial check need
`weavec-cc`.

### What gets weaker

Nothing. No guard that exists today is removed, no block skips the
quarantine, and the sweep runs as it does. A typed unit of RFC 0042 that
compiles under this RFC runs the same checks plus (O4)'s.

What changes for existing code is that less of it compiles: a safe unit
must declare its owners (_Accepted rejections_).

### Accepted false traps

One. A safe function that loads a reference to a released block and does
more with it than compare or copy it stops ((O4)), even if no code would
have dereferenced it: a dangling pointer passed to a callee that only
uses it as a key. C leaves the value of such a pointer indeterminate; the
fix is to clear the reference when its block is released, or to keep the
key as an integer. _Unresolved question_ 3 asks whether the exemption is
drawn in the right place.

### Bugs caught

```c
/* weavec-cc -fweavec-safe */
#include <weavec.h>
#include <stdlib.h>

struct item { char *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) name; size_t cap; int v; };
struct list { struct item *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) items; size_t n; };
struct cache { struct item *last; };          /* a reference */

struct item *WEAVEC_OWNED item_new(int v);
void item_free(struct item *WEAVEC_OWNED it);

int after(void) {
  struct item *it = item_new(1);              /* 'it' is an owner */
  if (it == NULL) return -1;
  item_free(it);
  return it->v;       /* error: 'it' is used after it was moved to
                         'item_free' [weavec-safe:owner-moved] */
}

int leak(int c) {
  struct item *it = item_new(4);
  if (c > 100) return -2;  /* error: returning while 'it' may still own
                              its block [weavec-safe:owner-leak] */
  item_free(it);
  return 0;
}

void drop(struct item *WEAVEC_OWNED it) {
  free(it);           /* error: 'it->name' may still own its block when
                         'it' is released [weavec-safe:owner-leak] */
}

int grow(struct list *l, struct item *WEAVEC_OWNED it) {
  struct item **first = &l->items[0];         /* a borrow below l->items */
  struct item *WEAVEC_OWNED *bigger = realloc(l->items, (l->n + 1) * sizeof *bigger);
  if (bigger == NULL) { item_free(it); return -1; }
  bigger[l->n] = it;
  l->items = bigger;
  l->n = l->n + 1;
  return (*first)->v; /* error: 'first' points into what 'l->items' owned
                         before 'realloc' released it
                         [weavec-safe:stale-borrow] */
}

void remember(struct cache *c) {
  struct item *it = item_new(6);
  c->last = it;       /* a reference to the block; 'it' still owns it */
  item_free(it);
}
int recall(struct cache *c) {
  return c->last->v;  /* runs: heap-use-after-free when 'c->last' is
                         loaded, in every check mode */
}
```

### Bugs deliberately not caught

- **A reference released under a running function.** A safe function
  loads a reference, the test of (O4) passes, and the block is released
  before the function's last use of it: by a call it makes, through the
  block's owner. The use reads the released block's own bytes ((M3)), as
  every use after free in typed code does today. `full` and `verify`
  report it.
- **A leak through a place the function does not name.** An assignment
  over an element at an index, or through a pointer to an owner the
  function did not name (`*pp`), is not checked for the block it may
  overwrite, and the release of an array of owners is not checked for the
  elements it still holds (§4). A cycle of owners, a block whose owner is
  alive at `exit`, and an owner held by code that is not safe are not
  reported either.
- **Shared ownership.** A block with several holders and a count is not
  modeled. Its holders are references, and its retain and release are
  guarded helpers (_Future work_).
- **Data races.** A thread that moves, releases or replaces an owner
  another thread is using (O-A3).
- **Owners broken by code that is not safe** (O-A1), on paths no test
  runs under `full` or `verify`.
- Everything RFC 0042 lists that is not temporal.

### Accepted rejections

A safe function rejects correct C that:

- releases a block through a pointer that is not its owner: unlinking a
  node of a doubly linked list from a pointer to the node alone, a `free`
  of a `prev` or a `parent`;
- owns conditionally: a field that is released unless a flag says the
  block belongs to someone else (cJSON's `cJSON_IsReference` and
  `cJSON_StringIsConst`), a parameter the function takes on success and
  leaves with the caller on failure;
- passes one call a structure it may change and a pointer into the same
  structure (`list_insert_after(list, node, new)`);
- keeps a pointer into a structure across a call that takes the
  structure as non-`const`, even when the call releases nothing: the
  pointer is taken again after the call, or the callee's parameter
  becomes `const`;
- copies a struct that holds owners and goes on using both copies;
- stores a string literal, or the address of a local or a global, in an
  owner.

Each is rewritten (the guide gives the accepted form, §12), or kept in a
`WEAVEC_GUARDED` helper that the audit lists. Gates G3 and G4 measure the
price in functions, lines and rounds, and S0 measures it on paper before
anything is built.

### Assumptions

T-A1 to T-A4 of RFC 0042 hold, with (W5) part of what T-A1 trusts code
that is not safe to keep. Owners add:

| | Assumption |
| --- | --- |
| **O-A1** | Code that is not safe (guarded and unsafe functions, code WeaveC did not compile) honors the declarations safe code sees: a `WEAVEC_OWNED` result is a block no other owner holds, a `WEAVEC_OWNED` parameter is released or kept in an owner, a parameter that is not `WEAVEC_OWNED` is not released, and owners reached through a pointer to `const` are not moved, released or replaced. |
| **O-A2** | The arguments with which code that is not safe calls a safe function do not overlap in the way rule `call-alias` forbids. |
| **O-A3** | No other thread, and no signal handler, moves, releases or replaces an owner while a safe function uses it or a borrow below it. |

## Detailed design

### 1. One safe tier

Ownership is stated over typed memory: a loaded owner is believed, as a
loaded bound is. Stating it for the tier of RFC 0041 as well, where every
loaded pointer is guarded because nothing is believed, would add a fourth
kind of function and nothing a user wants. The tiers become three:

| Tier | How | Compile time | Run time |
| --- | --- | --- | --- |
| **Safe** | `-fweavec-safe` for a unit, `WEAVEC_SAFE` on a definition | the rules of RFC 0041, RFC 0042 and §3 | RFC 0042's: comparisons against bounds, the shadow at entries from code that is not safe and where a bound is unknown; and (O4)'s test |
| **Guarded** | the default; `WEAVEC_GUARDED` in a safe unit | none | guards |
| **Unsafe** | `WEAVEC_UNSAFE` | none | none |

- `-fweavec-safe` means what `-fweavec-typed` meant. `-fweavec-typed` is
  removed; the driver rejects it with a message that names
  `-fweavec-safe`.
- `WEAVEC_SAFE` on a definition in a unit without the flag makes that one
  function safe in this sense. It trusts the rest of its unit as RFC 0042
  T-A1 says; RFC 0042 rejected that default as "silently weakening
  programs mid-conversion", and the answer is the one its guide already
  gives: convert under `-fweavec-safe-checks=full`, which keeps every
  guard, and read the audit. The held-out conversions and the port of RFC
  0042 went straight to typed C in three to four rounds; nobody needed
  the step between.
- The code of the deleted tier goes: the paths of `GuardSafe.cpp` and
  `SafeCheck.cpp` that are taken only when a safe function is not typed,
  their tests, and the "typed function" vocabulary in the documentation,
  the ledger (`tier` is `safe`, `guarded` or `unsafe`) and the summary
  line. "Typed memory" stays the name of the invariant.
- `-fweavec-safe-checks=bounds|full` and `-fweavec-checks=verify` are
  unchanged.

`weavec-c++` rejects the flag as before (§13).

### 2. Owners

`WEAVEC_OWNED` goes after the `*` of a pointer type, like the bounds
annotations, on a field, a parameter, a function's result, a local, a
global, or the element type of an array of pointers:

```c
struct vec { int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data; size_t len, cap; };
struct vec *WEAVEC_OWNED vec_new(void);
void vec_free(struct vec *WEAVEC_OWNED v);
int vec_take(struct vec *v, int *WEAVEC_OWNED *out);   /* writes an owner */
```

- **A result** marked `WEAVEC_OWNED` gives the caller a block to release.
- **A parameter** marked `WEAVEC_OWNED` takes the block: the caller's
  owner is moved, and the callee holds an owner it must move or release.
  A parameter without it is borrowed for the call, as RFC 0041 §5 says;
  `WEAVEC_ESCAPES` keeps its meaning (the callee keeps a _reference_).
- **A field or an element** marked `WEAVEC_OWNED` owns: releasing the
  struct or the array without first moving or releasing it is a leak.
- **A local** is an owner when it is declared `WEAVEC_OWNED`, or when its
  initializer, or the first value assigned to it, is an owner's value
  that can go nowhere else: the result of a call that returns an owner.
  `struct item *it = item_new(1);` needs no annotation. A local that
  takes a block _out of a place_ says so:
  `struct node *WEAVEC_OWNED n = *pp;` moves; `struct node *n = *pp;`
  borrows. A local is an owner or not for its whole scope.
- **The library table** says which calls make and take owners: a result
  flag `owned` on the allocation family (`malloc`, `calloc`,
  `aligned_alloc`, `strdup`, `strndup`, `realpath` with a null buffer and
  their kin), the existing parameter flags `release` (consumes an owner)
  and `realloc` (§8), and a parameter flag `owner` for a pointer to a
  place the call stores an owner in (`asprintf`, `getline`,
  `posix_memalign`).
- **Arithmetic on an owner** gives a borrow. `p++` on an owner is
  rejected (`owner-source`): an owner keeps pointing where its block can
  be released from.
- A fresh block is zero (RFC 0042 §2), so its owners are null; a local
  that holds pointers is zeroed too. Null is an owner that owns nothing,
  and `free(NULL)` consumes it.

A struct that holds owners (in its fields, or in structs inside it) is
moved when it is copied: `*a = *b` moves each owner of `*b`, and
`memcpy` between two such objects is rejected (`owner-source`).

### 3. The rules

Each has a stable identifier, a fix note, tests under `test/Safe/` and a
page `--weavec-explain` prints (§12).

| Id | Rule |
| --- | --- |
| `owner-moved` | An owner is not used after it was moved (passed to a `WEAVEC_OWNED` parameter, returned, stored in another owner) or released, on any path that reaches the use: not read, not passed, not released again. A struct is not passed to a call, returned, or left behind at a return while an owner in it that the function names is moved and not yet assigned. Assigning to a moved owner (`p = NULL` included) makes it usable again. |
| `owner-leak` | An owner the function names holds no block when it is dropped: when its scope ends or the function returns, when it is assigned over, when the struct that holds it is released or overwritten, and when a call's `WEAVEC_OWNED` result is discarded or goes to a place that is not an owner. "Holds no block" is decided by the function: the owner was moved or released on every path, or a test on the path showed it null. Calls that do not return (`exit`, `abort`) drop nothing. |
| `owner-source` | Only an owner's value goes into an owner. A borrow, a reference, the address of a local or a global, a string literal and the result of pointer arithmetic are not stored in an owner, passed for a `WEAVEC_OWNED` parameter or returned as a `WEAVEC_OWNED` result; one assignment moves from one named owner (not from `c ? a : b`); a struct that holds owners is not copied by `memcpy`. |
| `owner-path` | An owner is moved, released or replaced only along the path that owns it: from a local owner, or from a parameter that is not a pointer to `const`, through owners. Not through a pointer to `const`, not through a reference, and not below a global owner read in place (move the global into a local, use it, and move it back). |
| `owner-slot` | An owner the function does not name exactly (an element at an index, `*pp`, a field reached through a borrow of unknown origin) is moved out of, or released, only in a statement followed at once by an assignment to the same place: `free(a[i]); a[i] = NULL;`, `struct node *WEAVEC_OWNED n = *pp; *pp = n->next;`, `x = a[--n]; a[n] = NULL;`. |
| `stale-borrow` | A borrow is not used after an owner it was taken below was moved, released or replaced by the function, nor after a call that could have done so (§5). Taking the pointer again after the call makes it usable. |
| `call-alias` | In one call, an argument through which the callee could change owners (§5) does not point to the same object as another pointer argument, nor above or below it, as far as the function knows where both came from. |

The rules `escape`, `field-address`, `counted-pair` and the others of RFC
0041 and RFC 0042 are unchanged. `counted-pair` and `owner-slot` use the
same notion of adjacent statements.

Where paths join, an owner that holds a block on one and was moved on
another is _partly moved_: a later use is `owner-moved`, and reaching the
end of its scope is `owner-leak`. Each error's notes name both paths.

The common C shapes fall out of these without a rule of their own:

- **`goto fail`.** Locals are zero when declared, so every owner at the
  label is null or holds its block, and the label releases each. An owner
  that was moved earlier is assigned `NULL` after the move, as careful C
  already does.
- **A constructor** allocates into a local, fills it, and returns it; on
  a failure halfway it releases what it built.
- **A destructor** takes its argument `WEAVEC_OWNED`, releases each owner
  field, then the struct. Forgetting a field is `owner-leak` at the
  struct's release.
- **A setter** (`p->name = strdup(s)`) releases the old block first, or
  is an `owner-leak`: the bug it usually is.
- **An initializer of caller-provided storage** (`vec_init(&v)`) assigns
  to owners that may hold a block as far as it knows; it releases them
  first (a `free` of null, since the storage is zero), or the function
  returns the struct instead.

### 4. The places a function names, and the ones it does not

The checker keeps a state (_null_, _holds_, _moved_, _partly moved_) for
each owner the function **names exactly**: a local or a parameter, and a
path of field selections and of dereferences of owners from one
(`it->name`, `c.buf`, `p->left->key`), with no index and no pointer whose
origin the function does not know. An implementation limit on the length
of a path (four selections, S0 confirms) turns longer ones into the other
kind.

On entry, an owner below a parameter _holds_ (it may be null; the
function has not been told). The function may move such an owner out and
put another in; rule `owner-moved` makes it whole again before any call
that could see it and before it returns.

Every other owner (an element `a[i]`, `*pp`, a field of a struct reached
by a pointer the function did not name) has no state. Rule `owner-slot`
keeps (W5) true of it at every statement boundary instead: it is moved
out of only together with its reassignment. An assignment _into_ such a
place is accepted without knowing what it held; that is the leak this RFC
does not see, and the price of writing `v->data[v->len++] = it` without
ceremony.

### 5. Borrows, and what ends them

A borrow remembers the owners it was taken below: `s = v->data` below
`v->data`; `n = t->root->left` below `t->root` and `t->root->left`; the
result of a call that took a `lifetimebound` argument, somewhere below
that argument. A borrow from a parameter that passes through no owner
(`p`, `&p->field`) is below none and lasts for the call, as today. A
pointer taken through a reference, or below a global owner read in place,
is a reference: these rules say nothing of it.

A borrow ends when:

1. **the function moves, releases or replaces an owner it is below**
   (`free(v->data)`, `v->data = d`, `realloc(v->data, …)` succeeding);
2. **the function moves out of, releases or replaces an owner it does not
   name exactly** (rule `owner-slot`): every borrow below the same local
   or parameter ends, except the pointer the place was reached through
   and those above it. The checker cannot tell `a[i]` from `a[j]`;
3. **the function makes a call that could change an owner it is below.**
   A call can change the owners in and below what an argument points to
   when the parameter is a pointer to a type that is not `const` and that
   holds an owner (in a field, or below one), or is a pointer to an
   owner. It can change nothing through a pointer to `const`, through a
   pointer to a type that holds no owner (a `char *` buffer, an `int *`),
   or through an argument that is not a pointer. A call to a function of
   the library table changes owners only as its row says. An indirect
   call is judged by the function pointer's type.

Using a borrow after it ended is `stale-borrow`, with a note at what
ended it. Assigning the local again starts a new borrow.

This is why `const` matters and why rule `owner-path` exists. A callee
handed `const struct tree *` cannot release a node, so a caller's pointer
into the tree survives the call; and no safe function changes owners
through a reference, so a callee that was not handed the tree at all
cannot reach it to change it. Together with `call-alias`, which makes a
callee's parameters distinct as far as owners go, that is what makes (O2)
a statement about the whole call tree and not only about one function.

`call-alias` is checked where the function knows both arguments' origins:
the same local, parameter or owner, one above the other. Arguments of
types that hold no owner are never in conflict (`memmove(b, b + 1, n)` is
not this rule's business), and a reference is not compared with anything.

### 6. Calls into and out of safe code

- **A safe callee** believes its parameters: a `WEAVEC_OWNED` parameter
  is a block it now owns, and the others stay valid for the call.
- **Code that is not safe** calling a safe function is trusted for the
  ownership of what it passes (O-A1, O-A2). The entry's checks against
  the shadow (RFC 0042 §6) still run, so an argument that points into a
  released block is stopped there.
- **A safe function calling code that is not safe** believes the
  declaration it sees: its `WEAVEC_OWNED` annotations, its `const`. A
  declaration without annotations borrows everything and returns
  references, which is what C that knows nothing of owners does.
- **Function pointers** carry the annotations in their type
  (`void (*release)(void *WEAVEC_OWNED)`), and converting between
  function pointer types that differ in them is `pointer-cast`.

### 7. References

A pointer field without `WEAVEC_OWNED` (and without `WEAVEC_BORROWED`,
which is a borrow kept in a local struct) is a reference. Storing one is
always allowed: `c->last = it` leaves `it` the owner and makes `c->last`
a second pointer the rules do not follow. `WEAVEC_ESCAPES` on a parameter
says the callee does that with its argument.

When a safe function loads a pointer from such a field, and uses it for
anything but a comparison or a copy into another reference, the pass
tests the shadow byte of the address it holds: if it says _released heap
block_ (`WeavecRtShadowHeapFreed`), the program stops with
`heap-use-after-free`. The test is exact for the heap: a released block
is not reused while something refers to it, so its shadow still says
released whenever the reference is loaded. A null pointer, a pointer one
past the end of a live block (it lies in the block's own slot), and a
pointer into memory the runtime does not track pass.

The test is one shadow load and a compare for each load of a reference
field that is used, not for each access through it. It restores, for
every check mode, most of what RFC 0042 gave up ("no report of a use
after free"), at a small fraction of the cost of the guards RFC 0042
removed, because owners need none: in zlib's `deflate_state`, `window`,
`prev`, `head` and `pending_buf` are owners, and `strm`, `pending_out`
and the caller's `next_in` are references loaded a few times a call.
Gate G7 bounds the cost.

A pointer loaded from a place no declaration bounds (`*pp`, an element of
an array of pointers outside a struct) keeps its guard, as today
(`typed-unbounded`), which already covers it.

### 8. `realloc`

`d = realloc(p, n)` consumes `p` if and only if `d` is not null. The
checker keeps that: after the call `p` is _moved if `d`_; the branch of a
test of `d` where it is null has `p` holding its block again, and the
other has it moved. Using `p` before `d` was tested is `owner-moved`, and
`p = realloc(p, n)` is `owner-leak` (the classic one: on failure the
block is lost). `reallocf` and `reallocarray` follow their rows.

The pair RFC 0042 requires composes with it:

```c
int *d = realloc(v->data, cap * sizeof *d);
if (d == NULL) return -1;     /* v->data still owns its block */
v->data = d;                  /* was moved by realloc; now owns d */
v->cap = cap;
```

### 9. Globals

A global may be an owner or hold owners. No function has it to itself,
so it is not a place a function names: rule `owner-path` has safe code
move it into a local (`struct state *WEAVEC_OWNED s = g; g = NULL;`), use
it, and move it back, and while it is out a callee that looks finds null.
Read in place, what it points to is a reference: usable, checked when
loaded, with no claim (O5). The audit lists global owners read in place.

### 10. How it is checked

- **Where.** A new file, `lib/Frontend/SafeOwnership.cpp`, called by the
  checker for each safe function after the existing rules, on Clang's
  `CFG` (`clangAnalysis`, a library WeaveC does not link today) built
  with scope ends.
- **What.** One forward dataflow pass to a fixed point, in reverse
  post-order. The state is a map from named owner places to their state,
  with `realloc`'s condition; and, for each local pointer, the owners it
  is below or that it has ended (and where). Joins are pointwise. Branch
  conditions refine null tests of owners and of `realloc`'s result
  (`p`, `!p`, `p == NULL`, `p != NULL`).
- **Errors** are reported in a final pass over the converged states, once
  per place and rule, at the first use in source order, with a note at
  the move, release or call that caused it and the fix. An expression the
  checker does not model for owners (a comma expression, a statement
  expression, an owner through `?:`) is rejected as `owner-source` with a
  note, not guessed at.
- **Nothing reaches the passes** but two bits: the `weavec.field`
  annotation's flags (RFC 0042 amendment 5) gain _owner_, and the bounds
  table gains _owned_ for parameters and results (for the ledger). The
  pass's only new code is the test of §7.
- **Clang's own lifetime-safety analysis** is not used: its fact
  generator is internal, its C mode does not model `free`, and its
  origins are C++ ones. Its structure (loans, origins, a liveness pass)
  is the model for this file, and S0 looks again at reusing it.
- **Budget.** About 2,200 lines for the checker, 150 for the pass, the
  table and the driver, 150 for the ledger and the audit, less what §1
  deletes (S0 measures; about 300). The library's limit becomes 16,500
  (14,200 today, full); the runtime's stays 10,500.

### 11. `verify`, the ledger and the audit

- **The monitors already exist.** `-fweavec-checks=verify` keeps every
  guard a safe function dropped as a monitor, and
  `-fweavec-safe-checks=full` keeps them as guards. A use after free
  through an owner or a borrow that the rules should have rejected is
  therefore a `weavec.proven` report in a test run, today (bugs 1, 2 and
  5 of the probe). Gate G8 runs the seeded bugs that compile under
  `verify`: one that reports through an owner or a borrow is a hole in a
  rule, found by the runtime, and fixed before the RFC is Implemented.
- **The ledger** (version 6): `tier` values as §1; a `fields` list of
  each pointer field of the structs the unit defines, with its kind
  (`owner`, `reference`, `borrowed`); the reason `reference` for the test
  of §7. The summary line gains the counts of owner and reference fields.
- **The audit** (`weavec-audit` version 2) adds what the ownership
  guarantee rests on, to be read as RFC 0042's list is: the reference
  fields, the global owners read in place, and each function that is not
  safe and has a `WEAVEC_OWNED` parameter or result (the helpers (O-A1)
  trusts).

### 12. The loop: explanations, and the guide

A model writes Rust from what it was trained on. It writes this dialect
from what the compiler tells it, so the compiler has to carry the manual.

- **`weavec-cc --weavec-explain <rule>`** prints a rule's page: what it
  rejects, why, a rejected example and its accepted rewrite, and the
  shapes that usually trip it. `--weavec-explain all` prints every page
  (the brief an agent reads once before a conversion), and
  `--weavec-explain` alone lists the rules. Every rule of RFC 0041, RFC
  0042 and this RFC has a page.
- **One source.** The pages live in `resources/safe-c/rules.md`, one
  section per rule; CMake embeds the file in the compiler as it embeds
  the library table, the documentation site renders it as the rules
  reference, and `docs/scripts/check-examples.py` compiles every example
  in it and checks that the rejected ones fail with the rule they name.
- **The first error of a compile** carries one extra note:
  `note: 'weavec-cc --weavec-explain owner-moved' explains this rule`.
- **The guide** (`docs/pages/guides/safe-c.md`) is rewritten around one
  tier, with an ownership section and the building blocks an agent
  starts from, each of which compiles: a vector of values and a vector
  of owners (push, pop, swap-remove), a string builder, a tree with
  owned children and a reference to the parent, a singly linked list
  edited through `struct node *WEAVEC_OWNED *`, a hash map with owned
  chains, an LRU cache (owned by the map, ordered by references), a
  constructor and destructor pair with `goto fail`.
- `guarantees.md` gains (W5), (O1) to (O5) and O-A1 to O-A3; `cli.md`
  the flag changes, `--weavec-explain` and the report line of §7;
  `docs/annotations.md` the macro.

### 13. C++

Not in this RFC, and nearer after it. A safe C++ needs exactly these
three kinds: `std::unique_ptr` and containers are owners, references and
`std::span` are borrows, raw pointers kept in members are references.
`stale-borrow` with a container's non-`const` member functions as the
calls that end borrows is iterator invalidation. The C rules are the
smaller language to get them right on; the C++ RFC should be written
against them.

### 14. Stages and gates

- **S0 On paper, and probes.** The rules applied by hand to the typed
  conversions of cJSON, sds and zlib's `deflate.c` and to the `lzw` port
  (`build/rfc43/baseline/`): every pointer field classed owner, reference
  or borrowed, every release site and every rejection recorded by rule. A
  throwaway dataflow over Clang's CFG for `owner-moved` and `owner-leak`
  on the probe, to confirm the CFG gives what §10 needs. The seeded-bug
  set for G2, two held-out projects with at least 50 release sites
  between them, and a port whose data structure has real ownership (an
  LRU cache or a B-tree, from a language that is not C or Rust) are
  chosen and frozen. The lines §1 deletes are counted. Thresholds below
  are confirmed or changed here.
- **S1 One safe tier** (§1), so that what follows lands on one.
- **S2 Owners**: the annotation, the table's flags, states of locals and
  parameters; `owner-moved`, `owner-leak`, `owner-source`; `realloc`.
- **S3 Fields and slots**: named places, structs made whole before calls
  and returns, `owner-slot`, `owner-path`, globals.
- **S4 Borrows**: what each is below, what ends it, `stale-borrow`,
  `call-alias`.
- **S5 References**: the test of §7, the ledger and the audit.
- **S6 Explanations and the guide** (§12), `guarantees.md`, `cli.md`.
- **S7 Conversions, the held-out projects, the port and the seeded
  bugs**, by agents; the gates on darwin-arm64, linux-aarch64 and
  linux-x86_64.

The gates:

- **G1 Rules.** Each rule has accepted and rejected tests, a fix note
  and an explanation whose examples are checked.
- **G2 Seeded bugs.** The measure of the owner's goal. A frozen set of at
  least 80 temporal bugs, seeded one at a time into the converted
  projects and the port by a script and by an agent asked for plausible
  mistakes, in these classes: a release removed on one path; a release
  duplicated; a use moved after a release; a member's release removed; an
  owner assigned over; a borrow kept across a release, a `realloc` and a
  call that reallocates; a released pointer returned or stored. Of the
  bugs inside safe functions on owners and borrows, at least 90% stop the
  compile with the right rule. Of the rest, each is reported at run time
  by (O4) or by the project's tests under `full`, or is listed with the
  reason. Today: none stops the compile.
- **G3 Conversion.** The eight conversions of RFC 0042 and its port
  compile under this RFC after an agent given only the guide and
  `--weavec-explain` adds ownership; their tests pass in the three check
  modes. Each keeps at least 90% of its functions safe, and changes at
  most 5 points more of its project's lines. Recorded: rounds, errors by
  rule, and each rejection the agent classed as a real defect, a rewrite,
  or a helper.
- **G4 Held-out.** The two new projects, from the original: at least 80%
  of functions safe, tests pass.
- **G5 The port, against Rust again.** One protocol, safe C and Rust,
  from the same specification and tests. Safe C: at least 95% of
  functions safe; tests pass in the three modes with no temporal report.
  Recorded and compared: rounds, time, lines, the benchmark (within 1.25
  times the Rust port, as RFC 0042 T7), and the reference fields the C
  port needed where the Rust port needed `Rc`, an index or `unsafe`.
- **G6 Defects found.** Every `owner-leak`, `owner-moved` and
  `stale-borrow` error of the first round of G3 and G4 that the agent
  classes as a defect in the original project is reproduced (a leak under
  a leak checker, a use after free under `full`) and recorded. The count
  may be zero; it is reported either way.
- **G7 Cost.** The conversions' benchmarks within 3% of RFC 0042's T
  column, each; `-fsyntax-only` on each conversion at most 10% slower
  than without the ownership pass.
- **G8 Verify.** No `weavec.proven` in the conversions' tests, and none
  through an owner or a borrow among the seeded bugs that compile.
- **G9 No change elsewhere.** A unit with no safe function guards and
  proves the same accesses as on main; the corpus gate's results do not
  change.
- **H1 Hygiene.** The library within 16,500 lines, the runtime within
  10,500.

## Annotation surface

`weavec.h` becomes version 3.0.

- **New: `WEAVEC_OWNED`**, after the `*` of a pointer type. It expands to
  `[[clang::annotate_type("weavec.owned")]]` under Clang (through
  `WEAVEC_TYPE_ANNOTATE_`, so a build that must not see `[[…]]` can
  define it away) and to nothing elsewhere: owned C is plain C. The
  spelling lives in `weavec.h` and as `OwnedAnnotation` in
  `include/weavec/Frontend/SafeCheck.h`.
- **Changed: `WEAVEC_SAFE`** and `-fweavec-safe` name the one safe tier
  (§1). On a declaration, `WEAVEC_SAFE` keeps RFC 0042's meaning (a safe
  unit defines the function), in any unit with a safe function.
- **Unchanged in spelling, sharper in meaning:** `WEAVEC_ESCAPES` (the
  callee keeps a reference to the argument), `WEAVEC_BORROWED` (a borrow
  kept in a local struct), `WEAVEC_LIFETIMEBOUND` (the result is a borrow
  below the argument).

No annotation is added for references: a pointer field is one unless it
says otherwise, and the audit lists them.

## Diagnostics

**Compile-time errors**, in the form of RFC 0041, each pinned by a
`test/Safe/` test:

```
item.c:13:10: error: 'it' is used after it was moved to 'item_free' [weavec-safe:owner-moved]
item.c:12:3: note: moved here; use it before this call, or keep what you need from it in a local first
item.c:13:10: note: 'weavec-cc --weavec-explain owner-moved' explains this rule

item.c:18:16: error: returning while 'it' may still own its block [weavec-safe:owner-leak]
item.c:17:21: note: 'it' has owned the result of 'item_new' since here; release it (a function taking 'struct item *WEAVEC_OWNED'), return it as a 'WEAVEC_OWNED' result, or store it in an owner before this return

item.c:24:3: error: 'it->name' may still own its block when 'it' is released [weavec-safe:owner-leak]
item.c:24:3: note: release 'it->name' first: 'free(it->name);'

list.c:35:11: error: 'first' points into what 'l->items' owned before 'realloc' released it [weavec-safe:stale-borrow]
list.c:29:28: note: released here when the result is not null; take the pointer again afterwards: 'first = &l->items[0];'

tree.c:41:14: error: 'n' was taken from 'tree' before the call to 'tree_insert', which may release or replace what 'tree' owns [weavec-safe:stale-borrow]
tree.c:40:3: note: take 'n' again after the call, or declare the parameter 'const struct tree *' if 'tree_insert' changes no owner

cache.c:9:13: error: 'item_new' returns an owner and 'c->last' is not one: the block would have no owner [weavec-safe:owner-leak]
cache.c:9:13: note: declare the field 'struct item *WEAVEC_OWNED last', or keep the result in a local owner and store a reference to it

set.c:7:15: error: 'p->name' is an owner and 's' is borrowed for this call [weavec-safe:owner-source]
set.c:7:15: note: store a copy the struct can own ('strdup(s)'), or take the string as 'char *WEAVEC_OWNED s'

dll.c:22:3: error: 'node->prev->next' is reached through the reference 'prev' and cannot be replaced from here [weavec-safe:owner-path]
dll.c:22:3: note: change an owner from the pointer that owns it: walk to the node from the list's head, or keep this function WEAVEC_GUARDED

vec.c:30:21: error: 'v->items[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]
vec.c:30:21: note: assign the element in the next statement: 'v->items[i] = NULL;'

list.c:50:3: error: 'at' points into 'list', which 'list_insert_after' may change through its first argument [weavec-safe:call-alias]
list.c:50:3: note: pass only the pointer the callee changes, or make the other parameter 'const'
```

**Run-time report kinds.** None is new. `heap-use-after-free` gains one
access wording, for the test of §7:

`weavec: heap-use-after-free at <file>:<line>:<col>: reference to <address> loaded from a field`

followed by the stack and the released block's paragraph as for any other
`heap-use-after-free`. A `test/Guards/reference-load.c` pins the line;
`cli.md` describes it; `scripts/run-cases.py` already knows the kind.

```c
struct cache { struct item *last; };
int recall(struct cache *c) { return c->last->v; }  /* c->last released */
```

The test's slow path is a new runtime entry point
(`__weavec_rt_reference_fail`), declared in `weavec_rt.h` and listed in
`weavec_rt.exports`; the runtime ABI becomes 43.

## Drawbacks

- **Existing safe code stops compiling.** Every typed unit written
  against RFC 0042 needs its owners declared before it builds again.
  That is the point, and before 1.0 it is affordable, but it is the
  largest break since RFC 0035.
- **More C is rejected.** Conditional ownership, release through a back
  pointer and a container passed with a pointer into it are common in
  libraries that exist. Each becomes a rewrite or a guarded helper, and
  G3's thresholds may not hold for cJSON and sds.
- **A flow-sensitive checker.** RFC 0041's rules reject constructs; these
  follow state along paths. That is where RFCs 0001 to 0029 grew without
  bound. The limits here are that nothing is inferred across functions,
  nothing is proved about values other than null tests, and an expression
  the checker does not model is rejected, not approximated.
- **`const` starts to matter.** A callee that only reads but does not say
  `const` ends its callers' borrows. The fix improves the code, and
  cascades through signatures the way `&` and `&mut` do.
- **A second way to stop when loading a pointer.** A program that keeps a
  dangling reference and uses it for something the test does not exempt
  (it passes the pointer to a function that only compares it) stops
  where it ran before.
- **Leaks through elements are still silent**, which is where a vector of
  owners leaks. (No more: amendment 238.)
- **About 2,300 more library lines**, a third budget increase in three
  RFCs, and a new Clang library to link.
- **No speed.** This RFC makes nothing faster.

## Alternatives

- **Do nothing; the sweep is the temporal story.** Memory safe, and
  silent. It leaves the half of Rust's loop that people mean when they
  say "the borrow checker" to tests the agent has to think of.
- **Make release optional: a collector.** The sweep already marks
  everything reachable; typed C with `free` as a hint is Go's model, and
  removes use after free, double free and leaks as classes. It gives up
  what makes C the alternative to Rust rather than to Go (no collector,
  memory released when the program says), makes safe C wrong under every
  other compiler, and gives the agent no error to read.
- **Infer ownership** (RFCs 0001 to 0029; the Clang static analyzer; GCC's
  `-fanalyzer`). Measured above: none of four across a file boundary,
  three of four once two declarations carry attributes. Warnings from a
  path-sensitive search are useful and are not a contract: there is no
  rule to write code against and no statement of what a clean run means.
- **Build on Clang's lifetime-safety analysis.** Measured above: in C it
  covers the stack. It will grow, and S0 looks at it again; today its
  facts cannot be extended from outside Clang.
- **Rust's model in full**: lifetime parameters on types and functions,
  shared and unique borrows that can be stored. It would make references
  static too. It needs syntax C does not have, and it is the part of Rust
  agents and people spend their rounds on; RFC 0041's lesson from Cyclone
  ("keep the lifetime system tiny") stands. Here a borrow lives in a
  local or goes down a call, and a pointer kept in memory is an owner or
  a reference the runtime checks. If conversions show what one more
  lifetime would buy, it is added then (_Future work_).
- **Ownership as warnings.** No break, and no guarantee: (O1) to (O3)
  could not be stated, and nothing later could rest on them.
- **Optional ownership**: check a pointer only once it is declared an
  owner, and let safe code release anything else. Existing typed units
  would keep compiling. But the first store of an allocation into an
  unannotated field would end the checking silently, which is where most
  blocks go; the checker would be a lint that looks like a rule.
- **Skip the quarantine for blocks an owner releases, now.** This is the
  speed the rules could buy: the allocator's floor on programs that
  allocate. It would make the rules load-bearing for memory safety on the
  day they are written. RFCs 0030 to 0034 did that with an analysis and
  the assessment found wrong proofs. First the rules, with `verify`
  watching them on real conversions; then an RFC that spends them.
- **Checks instead of rules for references**: a generation number beside
  every reference (Vale), or a count in every block. Exact, and several
  instructions and a word per pointer. The sweep already keeps a released
  block's shadow truthful for as long as anything refers to it, so one
  shadow byte at the load gives the same answer.
- **Safe C++ next.** Most code that considers Rust is C++, and C++ has
  the containers. A safe C++ would need owners, borrows and references
  on its first day (§13) and would have to design them among templates,
  temporaries and the standard library's headers. Designing them in C
  first is cheaper and the result carries over.
- **The cost work RFC 0042 names next** (comparisons as loop ranges,
  typed callbacks and `void *`, the allocator). Each moves a number that
  is already near where it needs to be (1.45 times the reference, 1.18
  times Rust on the port). None changes what an agent sees when it
  compiles a mistake. They remain the next items after this one.
- **Release inserted by the compiler** at the end of an owner's scope
  (`__attribute__((cleanup))`, C2y's `defer`). Fewer errors to fix, but
  hidden calls that other compilers would not make, and destructors that
  are functions of the program's own, which the compiler would have to be
  told. An error with the missing call in its note costs the agent one
  round and keeps the program plain C.

## Prior art

- **Rust**: ownership and moves; borrows that conflict when one place is
  a prefix of another, and that end at the last use (non-lexical
  lifetimes); `Option::take` and `mem::replace` for moving out of a place
  that must stay valid; partial moves out of a struct. Taken: all of
  these as rules `owner-moved`, `stale-borrow`, `owner-slot` and the
  named places of §4. Not taken: lifetime parameters, borrows stored in
  the heap, `Send` and `Sync`.
- **The C++ Core Guidelines' lifetime profile** (Sutter, 2015 to 2019):
  Owners and Pointers, and a Pointer derived from an Owner invalidated by
  any non-`const` use of the Owner. That is rule 3 of §5, with `const`
  playing the same part. It warned; with typed memory beneath it the same
  rule can be an error.
- **Clang's lifetime-safety analysis** (2025 onward): origins and loans
  propagated over the CFG, modeled on Polonius. The structure §10
  follows.
- **Clang's `-Wconsumed`** (typestate for C++ classes: `consumable`,
  `callable_when`, `set_typestate`) and the analyzer's `ownership_returns`,
  `ownership_takes` and `ownership_holds`: typestate and ownership
  declared in signatures, the first as warnings on classes only, the
  second for a path-sensitive checker. WeaveC may read the second as
  aliases on declarations it cannot change (_Unresolved questions_).
- **Cyclone** (2002): unique pointers consumed by use, with an explicit
  swap to move out of a place that must stay valid, beside regions. Its
  unique pointers were the usable part; its regions the burden.
  **Vault** and typestate (Strom and Yemini, 1986): states of a resource
  checked along paths.
- **Hylo** (Val) and **Swift**'s `borrowing` and `consuming` parameters
  and its exclusivity rule: borrows that are never stored, only passed
  down, which makes lifetimes unnecessary. `call-alias` is Swift's "law
  of exclusivity" restricted to what owns. **Austral**: linear types with
  a borrow checker small enough to state in a page, the design goal here.
- **Vale**'s generational references and **CETS** (Nagarakatte et al.,
  2010): a liveness check where a non-owning pointer is used. (O4) is
  that check, at the load, paid for by the sweep instead of a key per
  pointer.
- **MarkUs** and RFC 0036: quarantine until unreferenced, the net under
  all of it.

## Unresolved questions

1. **Do the rules fit C that exists?** cJSON owns by flag, sds hands out
   a pointer into its block, zlib's state and stream point at each other.
   S0 applies the rules to each on paper; G3's 90% and 5 points are
   guesses until then.
2. **Ownership by outcome.** A function that takes its argument only
   when it succeeds, and an out-parameter that is set only on success,
   are rejected or cost a `free` of null. RFC 0010 went down this road;
   how often conversions meet it decides whether a result-conditional
   form is worth one annotation.
3. **False stops from the reference test.** It exempts comparisons and
   copies. Is that the right line, or do conversions pass dangling
   references to functions that never dereference them?
4. **`const`.** How many `stale-borrow` errors in the first round are
   only a missing `const` on a callee, and should the error offer the
   fix-it?
5. **Inferred owner locals.** A local initialized from an owner's call
   is an owner without saying so. Is that clearer than requiring the
   annotation everywhere, for a reader and for an agent?
6. **Path length and precision.** Are four selections enough, and how
   often does rule 2 of §5 (an unnamed owner ends every borrow below the
   same root) force a pointer to be taken again?
7. **Allocation hooks and `void *` contexts.** cJSON calls
   `global_hooks.deallocate`; a function pointer's type can say
   `WEAVEC_OWNED`, but an owner passed as a `void *` callback context is
   still RFC 0042's open question 6.
8. **Reading Clang's `ownership_*` attributes** and GCC's
   `malloc(deallocator)` as aliases on system and third-party headers.
9. **The merge of tiers.** Does anything use `-fweavec-safe` without
   `-fweavec-typed` and want to stay there? Nothing known.
10. **Compile time** of the dataflow on functions the size of zlib's
    `inflate`.
11. **The seeded-bug set**: how to keep it honest (frozen before S2,
    scripted where possible, classes weighted as bugs occur in the wild
    rather than as the rules catch them).

## Future work

- **Release without the quarantine.** A block released through an owner
  that no reference was ever taken to can be reused at once. With owners
  checked and `verify` monitoring each such release against the next
  sweep, an RFC can measure how often that holds and then spend it: the
  allocator's floor (0.25 to 0.31 of the reference's time where programs
  allocate) is the largest cost Safe C has left.
- **Safe C++** on owners, borrows and references (§13).
- **Shared ownership**: counted owners, checked like owners with a
  retain that makes one.
- **One more lifetime**: a reference field tied to an owner beside it
  (an arena and what was allocated from it), if conversions need it.
- **A leak report at exit**, from the sweep's mark, for the leaks §4
  does not see.
- **Other resources**: descriptors and locks as owners (`FILE *` is one since
  amendment 165), by
  rows of the library table.
- **Fix-its** for the notes that name the missing statement, and
  `defer` when C has it.
- **Data races**, and the cost items RFC 0042 lists.

## Implementation amendments

These record where the implementation departs from the design above, from
S0's paper review of cJSON, sds, zlib and the `lzw` port (its findings M1
to M20, kept in `build/rfc43/s0/`), from building it, and from what the
conversion agents reported (S7). They override the body.

1. **One tier, as built (§1).** Every C unit the checker runs on gets RFC
   0042's field annotations; they are removed before the optimizer runs, so
   guarded code compiles as before (gate G9). A unit registers the program's
   typed defaults (no allocation stacks) only when it defines a safe
   function. The ledger's removal reason stays `typed`; there is no `safe`
   reason any more. RFC 0041's tier was not a separate body of code: its
   differences were branches on the unit's flag, which are gone.
2. **Owner locals (§2).** A local is an owner when declared one, when a
   call that returns an owner is assigned to it anywhere in the function
   (`char *p = NULL; ... p = malloc(n);`, S0's M12), or when its address is
   passed where a call stores an owner (`getline(&line, ...)`); but a local
   whose initializer is something else (`char *b = stack_buffer;`) is a
   borrow, and an allocation assigned to it later is `owner-leak` ("it
   started as one").
3. **The library table (§2).** The result flag is spelled `ptr:owned`. The
   `owner` parameter flag distinguishes, by the parameter's access, a call
   that replaces what was there (`w`: `asprintf`, which drops it) from one
   that reallocates it (`rw`: `getline`).
4. **Places through borrows (§4, §5).** A path through a local borrow is not
   named: moving an owner out through one is `owner-slot`. Whether it may
   change owners at all (`owner-path`) is decided by where the borrow comes
   from: one assigned only from parameters, owners and addresses reached
   through them (or a `?:` of such) may; one assigned a reference may not.
   A pointer read from a reference field is a reference: nothing the
   function does to its own owners ends it.
5. **A call's argument (§5; S0's M2).** Owners below what a call may change
   (a pointer to non-`const` memory that holds owners) may hold blocks after
   it: the caller keeps answering for them. A new parameter annotation,
   **`WEAVEC_DROPS`**, says the opposite of a destructor of a struct the
   caller keeps (`void vec_free(struct vec *WEAVEC_DROPS v)`): after the call
   those owners are null, and the function is checked to leave them null at
   every return. An early design that forgot the owners after any such call
   (S0's choice "unchecked") was built first and dropped: the conversions
   showed every caller's missing destructor call compiling silently. A call
   given a reference where it may change owners below it is `owner-path`
   (S0's M6).
6. **Fresh blocks (§2; S0's M15).** Besides the library's allocations, an
   owned `void *` result (a program's allocator, an allocation hook) and an
   owned result of a function declared `__attribute__((malloc))` have null
   owners.
7. **Null tests (§10).** A test of an owner that took a place's block, found
   null, shows that the place held null (`n = l->head; if (!n) return;`). A
   branch the owner's known state rules out is not taken. The exit is
   reached along each edge, so a loop's test that leaves the function
   refines what it tested.
8. **More rejected forms, found by the conversions.** An owner moved to a
   call and passed to it again (`s = sdscatsds(s, s)`, upstream's use after
   free) is `owner-moved`; a pointer to owners passed where the parameter
   says neither `T *WEAVEC_OWNED *` nor `T *const *` is `owner-source`
   (S0's M9); a byte copy of memory that holds owners is `owner-source`, a
   fill with zero assigns them null after checking them; a struct copied
   from below a pointer to `const` is `owner-path`.
9. **What a `lifetimebound` call returns (§5)** is reached through that
   argument, for `owner-path` and `owner-slot`: an accessor that returns a
   pointer into its argument (zlib's state of a stream) needs no guarded
   helper. An owner field returned where the result is not an owner is a
   borrow, not a leak; a local owner returned so is `owner-leak`, at the
   return.
10. **Errors.** One error per move: after reporting a use, the place is
    quiet. Distinct ownership errors at one place (two owners leaked at one
    return) are each reported; other rules keep one error per place. A leak
    of an owner last stored where it is only a reference says so in its
    note. `call-alias` is reported once per call.
11. **References (§7).** The test exempts uses that are comparisons, copies
    into memory, and the bounds the pass built and did not use; fields of
    function pointers and of unsized `void` are not tested. A null
    reference's own field is read in its place, so the shadow of null is
    never read. The ledger row is `guarded` with the reason `reference`.
12. **The CFG (§10).** Clang's CFG with every expression an element and the
    ends of locals' lifetimes; a function whose dataflow does not settle in
    64 visits per block is not checked (none in the conversions); its
    ledger tier is `unsettled` (amendment 17). Clang's `clangAnalysis`
    library is linked.
13. **Measurement switches.** `-mllvm -weavec-reference-tests=0` and
    `-mllvm -weavec-ownership-rules=0` turn the tests and the rules off, for
    gate G7 only; they are not documented for users.
14. **Not built, from S0.** M1 (owners below a parameter that an init
    function fills, unset on entry: `WEAVEC_INIT`), M3 (ownership by
    outcome: a parameter taken only when the call succeeds), M4 (ownership
    by flag: cJSON's `IsReference`), M5 (an owner that points inside its
    block: sds's header), M7 (an unannotated pointer result below a
    parameter's owner), M8 (tests of references loaded from arrays of
    pointers), M10 (allocator families), M11 (annotations inherited from a
    header declaration), M13 (an owners-only `const`). Each costs the
    conversions a guarded helper where they meet it; each is _Future work_.
    Owners in a fixed array inside a struct are not checked when the struct
    is released.
15. **Budgets (H1).** The library's limit is 17,500 lines (17,487 used): the checker is about
    2,600 (the body estimated 2,200), the pass's test, the ledger, the
    audit and `--weavec-explain` about 300, and the tier merge deleted less
    than the body expected (amendment 1). The runtime stays within 10,500.
16. **From the held-out conversions (G4).** A pointer parameter the body
    assigns is a borrow from the start, which begins as the caller's
    pointer (§5), not the caller's pointer throughout: `node = node->parent;
    free(node->name)` was accepted and is now rejected (`owner-path`), as it
    was through a local. Also fixed:
    - a struct declared from a call (`struct s v = make();`) took
      `owner-leak` for its own declaration;
    - a struct whose owner moved inside a loop took `owner-leak` at the next
      iteration's assignment: the join read a field's unrecorded state after
      merging its struct's;
    - two false traps of typed memory (RFC 0042 §6). The bounds were paired
      with the IR's arguments, which hold the hidden result pointer of a
      function that returns a large struct; they are now paired by the
      source's parameters. Where the ABI splits a parameter into several
      (a 16-byte struct in two registers on x86-64), no argument is
      paired (amendment 17).
    - A null `_OR_NULL` argument, or an empty range at the end of its
      object, was outside the caller's check when the count was the
      constant 0.
17. **From the review of the implementation.**
    - Where no argument can be paired with a parameter (amendment 16), a
      result whose bound names a parameter had empty bounds, so every
      access through it trapped. A call whose arguments cannot be paired
      now gives its result no bounds (its accesses keep their guards), and
      such a function is not split into an entry and a body. Pairing
      compares counts only: an empty struct parameter, which the ABI drops,
      beside a split one would pair wrongly; no conversion has one, and
      pairing by Clang's own argument mapping is _Future work_.
    - The fields' implicit annotations (RFC 0042 §5) are added only where
      the guard passes run and remove them: a 64-bit unit whose checks are
      not `none`. Before, every C unit got them, and a unit without the
      passes kept them in its code.
    - A function whose dataflow does not settle (amendment 12) is in the
      ledger with the tier `unsettled`, so the audit lists it with the code
      safe functions trust, instead of as safe.
    - The audit lists a field once, however many units' ledgers name it,
      and two different errors of ownership's rules at one place are both
      reported (other rules still report one error per place).
18. **From programs written for it (issues 94, 97 and 112 to 115, and ten
    containers written as a C programmer writes them).**
    - **Arrays of structs (§4).** The fields of the block of an array (a
      pointer with a declared bound, or one the function indexes) are not
      those of its first element. Releasing such a block is `owner-leak` only
      when its elements may own blocks and the function gives up the owners
      of none of them: no loop releases or moves one, and no call that could
      have was made. A loop that releases some elements and not all is still
      a leak the rules do not see.
    - **Null owners (§3).** Where paths join, the fields below an owner that
      is null, moved or released on one path take their state from the other
      path: `if (it) free(it->name); free(it);`. So do those below a
      parameter a test found null.
    - **Pointers to owners (§6).** `f(&p)`, for a parameter `T *WEAVEC_OWNED
      *`, lends the owner: `p` may hold a block before the call and after it,
      and is not moved or released before it. The callee is checked not to
      store over what it finds. Only a table row may say that a call drops
      what was there (`asprintf`).
    - **Structs that hold owners (§2)** were moved by an assignment from a
      named place, and by nothing else that copies them. Now every copy moves
      them: an initializer, a compound literal, an argument and a result by
      value, each field with the state it had; a tagged union's owners, all
      of its members' (storing the tag, or the struct, assigns them); and a
      fixed array of owners, as one place that a store of the struct assigns.
      From a place with no name, the owners of a struct are moved out as one
      owner is (`owner-slot`): `struct item it = v->at[i];` is followed by an
      assignment of `v->at[i]` or of each of its owners. A function that
      copies a struct and nothing else is checked (it was not), an owner is
      not stored where the function cannot say what owns the place
      (`get(l)->name = p`), and a struct a call returns is kept.
    - **owner-slot (§4).** "At once" is a run of statements that only release
      blocks and assign values, reading no place that could be the slot:
      `free(a[i].k); free(a[i].v); a[i].k = NULL; a[i].v = NULL;`.
    - **A loop that releases an array (§4).** `for (i = 0; i < n; i++)
      free(a[i].name); free(a);` leaves each element dangling only until the
      array goes, and nothing reads it in between: the loop's body only
      releases blocks, each at most once and at the loop's own index, the
      index is stepped once an iteration, and the next statement (after more
      loops of the kind, over other fields) releases the array.
    - **Two ways to one place (§4).** With `it` taken from `b->it`,
      `it->name` is `b->it->name`, and `a[i].name` may be `a->name`. An owner
      the function names and has given up is `owner-moved` when it reads,
      copies or passes on a place without a name that may be it: one in the
      same block or, below a borrow that walked, anywhere below, with the
      same members. A store or a call through such a place takes back what
      the flow knew of the owners it may set, so that a branch is not taken
      to be impossible, nor a block's owners to be null, by what was stored
      before.
    - **A borrow follows its block (§5, rule 1).** An owner moved from one
      place the function names to another ends no borrow of its block or of
      what is below it: `T *last = n; q->head = n; q->tail = last;`. Its
      anchors are the new owner's. Moved anywhere else (a call, a result, a
      place with no name), it ends them as before.
    - **What a `lifetimebound` call returns (amendment 9)** may be kept in a
      local: `struct entry *e = map_find(m, key); free(e->value); e->value =
      copy;`, if the parameter is not a pointer to `const`.
    - **Values.** `(f(), p)`, `({ …; p; })` and `a = b = p` have the origin of
      the value they give; a borrow made from the first was not followed, and
      the last left two owners.
19. **From a trial of Safe C (a program written for it by an agent).**
    - **What a function of the unit leaves in owners.** §2 decides each rule
      inside one function, from declarations. One fact now comes from another
      function's body: which owners in the block, or in the struct, that a
      function returns are null at every return. It is computed by the
      same dataflow, run on the callee without reporting, only for a safe
      function defined in the unit that no other definition may replace; a
      function that calls itself, a chain more than eight calls deep, or a
      flow that does not settle says nothing. A caller of a constructor sets
      the fields it left null (`struct node *n = new_node(); n->name =
      strdup(s);`), whose old values it had to release.
    - **`c ? f() : g()`**, whose arms are each an owned result or null, is an
      owned result. Any other owner through `?:` is still `owner-source`.
    - **A borrow of a place the function names is that place.** After
      `struct list *l = context;` or `struct item *it = b->it;`, `it->name`
      is `b->it->name`: it may be released and assigned later, a call that
      takes `it` changes what is below `b->it`, and errors say both names. It
      stops being so where paths give the borrow different values, where it
      is stepped or its address is taken, and where it ends or its block
      moves. A `void *` parameter is seen as another type only if the
      function reads it once.
    - **Parameters given another value (§5)** were those assigned. One that
      is stepped (`it++`, `it += n`), or whose address is passed on, is now
      too: `free(it->name); it++; it->name = NULL;` left the first element
      with a released pointer, and was accepted. What was known of the owners
      below a borrow is forgotten when it is given another value.
    - **owner-slot's fix (RFC 0049)** is certain: the assignment, right after
      the statement. It is not proposed where naming the place again would
      repeat an effect other than `--n`, nor for `realloc`, whose slot still
      owns the block if it fails.
20. **A library function that returns its argument (§2).** `strcpy(p, s)` is
    `p`, so `char *copy = strcpy(malloc(n), s);`, the usual way C copies a
    string, gives `copy` the block, and `return memcpy(copy, s, n);` moves
    it, as `return copy ? memcpy(copy, s, n) : NULL;` does: a `?:` that is
    null when `copy` is, and `copy` otherwise, is `copy`. The table says so with `ptr:is(aN)`, which `memcpy`, `memmove`,
    `memset`, `strcpy`, `strncpy`, `strcat`, `strncat` and their wide forms
    have. `ptr:of(aN)` (RFC 0041 amendment 21) says less, that the result
    points somewhere into what the argument does, which is a borrow. Before,
    the first was `owner-leak` and the second returned a borrow. Test:
    `test/Safe/owner-result-argument.c`.
21. **Borrows in local structs (§5).** A block kept in a `WEAVEC_BORROWED`
    field of a local struct could be freed and the struct used. The flow now
    has a borrow for each such field, by its place (one for all the elements of
    an array, and one for a whole struct a call returned or stored in), which
    the same events end, move to a new owner and join. Reading the field,
    copying or passing the struct and passing its address are its uses. A call
    given the address of one that is not `const`, and a pointer for a
    `WEAVEC_ESCAPES` parameter, may store that pointer in it, and is taken to
    give it a new value first (`cursor_init(&c, text)`); an assignment, `memset`
    and a library call that stores a pointer do give it one. A struct whose
    address is kept anywhere else is not followed. What a function returns from
    an owner's field without `WEAVEC_LIFETIMEBOUND` is a reference, in a struct
    as alone.
22. **What an unnamed change ends (§5 rule 2).** A change of an owner that the
    function does not name exactly (`tail->next = n`) ended every borrow with a
    root in common, so that of two lists in one struct an append through the tail
    of one ended the tail of the other. It now ends the borrows that may point
    at or below where the change is: below the places that what it goes through
    points to. A borrow that on some path has only roots (it points into memory
    that no owner the function knows of holds) is still ended by them, and so is
    every borrow with a root in common where the change goes through such a one.
    Where nothing says more than the variable (`(*dir)->child`, with a `dir` that
    steps), a borrow read from another field of the same struct stays: the borrow
    keeps the place it was read from while the variable has the same value and
    only owners lead there. Test: `test/Safe/ownership-apart.c`.
23. **Owners below the first level (§4).** `WEAVEC_OWNED` was compared only
    where the pointer itself is an owner, so `drop(p, n)` with a `T *WEAVEC_OWNED
    *` parameter took a `T **` of references and released them. An assignment, an
    initializer, an argument and a returned value now agree on every level below
    the first, or are `owner-source`. A level that the destination has `const`
    (`T *const *`) is not compared: it is only read. A `void *` says nothing, and
    the pointers of a global's initializer, which can name no block, are not
    looked at. A local
    that does not say takes the type of what it is given (`struct entry **p =
    list;`), and one that is only given an allocation that of where it goes
    (`items = realloc(list->items, n); … list->items = items;`), so that what is
    stored and released through it is checked as through the original. The
    address of a local that is an owner (§2) points to an owner, declared or
    not. A function given to a function pointer (`ops.done = entry_free`, in a
    function or a global's initializer; `free` too, whose row says it releases)
    takes and returns owners as the pointer's type says, on every level. (§6
    called this `pointer-cast` and nothing checked it: to C the two types are
    one, and no cast is there.) The fix is `WEAVEC_OWNED` on the declaration that lacks it, that many
    pointers down. Tests: `test/Safe/owner-elements.c`,
    `test/Safe/fix-owner-elements.c`, `test/Safe/owner-functions.c`.
24. **An owner stored in a place points into it (§3, §5).** `l->head = n;
    n->value = v;`, `v->data = g; g[i] = 0;`: C code stores a block and goes
    on using the local. It was `owner-moved`, though the block is where it
    was and the function knows its owner. From the store on, the local is a
    borrow of the place it was stored in, as `n = l->head` would make it: it
    reads and writes through it, steps it, and gives it to a parameter that
    borrows. It ends with that place's block (`stale-borrow`), and may not be
    given up a second time (`owner-moved`). A local given to a call, returned
    or released is gone as before, and so is one that is stored on one path
    and given away on another. A local whose address is taken is not followed.
    Test `test/Safe/ownership-stored.c`.
25. **A function that initializes a struct (§3, `owner-leak`).** `void
    stack_init(struct stack *s) { s->data = NULL; s->len = s->cap = 0; }` was
    an error, since `s->data` might own a block; every C library has such
    functions. A function initializes the struct a parameter points to if it
    clears it (`memset`, `*s = (struct stack){0}`) or assigns each of its
    members, and an owner in it that the function has not read yet is then
    set without a question. What the struct held is the caller's to know: a
    caller in the same file is told if it may own a block (`owner-leak`, at
    the call), and a function that only hands its parameter on initializes it
    too. A caller in another file is not told: the block is leaked, which is
    no error of memory. A function that assigns some members and not all of
    them is held to the rule as before (`p->name = strdup(n);`). Test
    `test/Safe/ownership-initialize.c`.
26. **What a call leaves, by its result (§3, `owner-leak`).** After `if
    (parse(&r, text) != 0) return 1;`, `r` was said to leak what it may own,
    though `parse` leaves nothing in it when it fails. A safe function's
    summary (amendment 19) now says, for a negative, a zero (or false, or
    null) and a positive result, which owners below each pointer parameter
    are null when it returns one. The caller in the same file knows what is
    null whatever the call returned, and a test of the result (`f(&r)`,
    `!f(&r)`, a comparison with a constant, or of a local the result was put
    in) says it for the rest. Where the function returns a condition
    (`return s->data ? 0 : -1;`) the condition says which owners are null. A
    parameter that is assigned or whose address is taken has none of this,
    nor has a function that is not in the file or that recurses into itself.
    Test `test/Safe/ownership-outcome.c`.
27. **A block given through a reference (`owner-path`).** `l->tail->next = n;`
    was rejected, as an owner is replaced only from the pointer that owns it.
    The rule is there so that a caller knows which of its borrows a call may
    end, and a store ends none: what the owner held is then owned by nothing
    and released by nothing, a leak, not a use after free. A block may
    therefore be stored in an owner reached through a reference (not null, and
    not a move out of it, a release or a `realloc`, which stay errors). As
    for every owner the function does not name exactly, a block it held is not
    reported. For the same reason a store in an element (`a[i] = p;`), or in
    any owner the function does not name exactly, ends no borrow (§5 rule 2):
    a borrow of the block that was there still points to it. A move out of
    such an owner ends them as before, except one to another element of the
    same array (`a[i + 1] = a[i];`), whose block stays the array's. Test
    `test/Safe/ownership-append.c`.
28. **Views through a pointer (amendment 21).** A local struct whose address
    was in a local pointer (`struct lexer *p = &l;`) was not followed at all:
    `free(text); return *p->at;` was accepted. It is now followed wherever its
    address goes, and what a local pointer reaches is what it points to: that
    struct, or, where it may be one of several or an element of an array, each
    of them, in which a store adds and replaces nothing. A call given the
    address of a struct with more than one `WEAVEC_BORROWED` field may copy
    one to another (RFC 0041 amendment 30), so each then holds what all did.
    Tests `test/Safe/borrowed-through.c`, `borrowed-within.c`.
29. **Elements move with `memmove` (`owner-source`, `owner-slot`).** C closes
    or opens a gap in an array with `memmove(&a[i], &a[i + 1], (n - i - 1) *
    sizeof *a)`, which was rejected as a byte copy of owners, with a note that
    did not say how to write it. In a safe function a `memmove` whose
    destination and source are in one array of owners (one pointer or array,
    named the same way with no side effects, and offsets in elements) and
    whose size is a number of whole elements moves them: the compiler clears
    what the call leaves of its source (`__weavec.moved`, expanded in
    `GuardTypes.cpp`), so that no block has two owners. As for a tagged
    union's tag (RFC 0054 §3.3), only code that reads what a move left can
    tell. The first element that is written may have given its owners up in the
    statements before (`free(a[i].name); memmove(&a[i], &a[i + 1], …); n--;`).
    When `i` was the last one there is nothing to move, and the compiler clears
    that element too. Between two arrays, and for
    `memcpy`, the source would lose what the program may go on reading, and
    the error stays.

    Two errors in what may follow a move out of a slot are corrected. An
    assignment of the whole element is one of its owner too (`free(a[i].name);
    n--; a[i] = a[n];`). And the value assigned does not read the slot, or
    give a call what the slot is reached from (`free(a[i]); a[i] =
    strdup(a[i]);` was accepted). Test `test/Safe/ownership-elements.c`.
30. **An assignment's value is the owner it was given (§3).** `head = tail =
    n;`, where `tail` is a borrow, was `owner-source`, as if `head` took the
    borrow. It takes `n`, and `tail` follows the block to `head`. Test
    `test/Safe/ownership-chained.c`.
31. **An owner that takes its block later (`owner-slot`).** C takes a node out
    of a list through the address of the link to it: `T *e = *p; if (…) { *p =
    e->next; … free(e); }`. With `e` an owner, reading `*p` moved the block
    and the next statement had to assign `*p`; with `e` a borrow, nothing
    owned the block at the `free`. Where a later statement of the block
    assigns the same place, reached through owners alone from a local that
    has not changed, `T *WEAVEC_OWNED e = *p;` leaves the block with the place
    and `e` borrows it, as an owner that was stored somewhere does (amendment
    24). The assignment gives the block to `e`: the place no longer has it,
    and every other borrow of it ends. Until then, giving `e` up is an error
    (`owner-moved`: `*p` still owns the block), and whatever may change the
    place ends the borrow, after which the assignment gives `e` nothing. Test
    `test/Safe/ownership-unlink.c`.
32. **A local that is found or made (§2).** `T *n = find(t, k); if (!n) n =
    malloc(…);` was an error, as `n` started as a borrow. A local with no
    annotation that starts as what a place holds or a call returned, and is
    given a new block later, is a borrow until then and owns the block from
    there on; one that starts null may be given a borrow in the same way.
    Where the paths meet, the block must have an owner on each (it was stored
    in the table) or be `n`'s on each. A local that starts as the address of
    an object (`char *b = buffer;`) or a literal stays a borrow, with the
    error it had. Test `test/Safe/ownership-found.c`.
33. **What a pointer to an owner leads to ends with a call (§5 rule 3).** In
    `p = &t->head; n = *p; clear(t); n->count` the borrow `n` was kept: it is
    below an owner that the function knows by a reference alone, and a call
    ended only the borrows of owners it could name. A call that may change
    what its argument owns now ends every borrow below such an owner that was
    reached from the same variable; `p` itself stays, as the place is not
    released. Test `test/Safe/ownership-behind.c`.
34. **A local takes the block of the place it was read from (§2,
    `owner-source`).** `n = l->head; l->head = n->next; free(n);` is how C
    pops a list, and `n` had to be `WEAVEC_OWNED`. A pointer local with no
    annotation, whose address nothing takes, that is read from an owner's
    place and that the function gives up (releases, passes to an owner's
    parameter, stores in an owner, returns as one) only after it has assigned
    that place, is an owner that borrows for now, as in amendment 32. Its
    borrow remembers the place. When the place is assigned, the block is the
    local's: the place no longer has it, which is no leak, every other borrow
    ends, and the value may be read from the block by either name
    (`l->head = l->head->next;`). The place is one reached through owners
    alone, a global or a member of one, or an element of an array
    (`t->slots[i]`) written the same way both times in a block of statements
    that changes nothing its index reads. The local forgets the place when
    the place is moved from or passed where it may change, and where paths
    meet that do not agree on it. As no function has a global to itself (§9),
    a call of the program ends what is known of one, and so does an
    assignment of a place that may be the same global by a pointer. A test that
    finds the local null says it owns nothing. A block given on before its
    place is assigned (`n->next = cur; l->head = n;`) is accepted where the
    next statement assigns the place a plain value: no call and no path comes
    between the two owners of one block. A local that is given up before its
    place is assigned is an owner from the start (amendment 38). An owner local also stops being taken for a place
    that a store through a pointer may have changed, unless its address was
    taken. Test `test/Safe/ownership-plain.c`.
35. **The node before (§2).** `prev` and `cur` walk a list, and `if (prev)
    prev->next = cur->next; else l->head = cur->next; free(cur);` takes a node
    out. For a local of amendment 34 that is also given its own link
    (`cur = cur->next`), and the one other local that is given `cur`, the
    flow keeps two facts: where `prev` is null, `cur` was read from the place
    the walk started at; where it is not, from the link of `*prev`. `prev =
    NULL` beside `cur = l->head` starts the first, `prev = cur; cur =
    cur->next;` the second, anything else that changes either local ends
    both, and where paths meet each fact holds if it holds on each path that
    reaches its case. A test of `prev` chooses the fact, and the assignment
    gives `cur` its block as in amendment 34. Sorted insertion (`n->next =
    cur; if (prev) prev->next = n; else l->head = n;`) gives the block on in
    the same way, if both branches assign the place that has it. Test
    `test/Safe/ownership-plain.c`.
36. **`x = realloc(x, n)` (§3, `owner-leak`).** Where it fails, nothing owns
    the block that `x` had. That is an error only if the program goes on: it
    is none where the next statement tests `x` for null and its branch ends
    the program, by a call of a function that does not return, or of one in
    the file that ends the program whatever it does. Where the branch leaves
    the function or a loop, the error has a likely fix, which puts the result
    in a local, tests that, and then assigns it. Test
    `test/Safe/realloc-in-place.c`.
37. **A function that sets the owner it is given a pointer to (§3,
    `owner-leak`).** `int read_name(FILE *f, char *WEAVEC_OWNED *out)` ends
    with `*out = name;`, which was an error, since `*out` might own a block.
    As in amendment 25, a function whose first use of what the parameter
    points to is a store into it (a test of the pointer itself is no use)
    stores without a question, and so does one that hands the pointer on to
    such a function; a second store on one path is an error as before, and
    so is a function that stores nothing but null, which only loses a block. A
    caller in the same file is told if its owner may have a block ("'s' is
    replaced by 'read_name'"). The outcomes of amendment 26 now include that
    owner, and say besides which owners the function has not touched when it
    returns a negative, a zero or a positive result: those are null if they
    were before the call, so that `if (read_name(f, &s) < 0) return 1;` leaks
    nothing. A parameter that the function copies is not known to be
    untouched. A local that only counts up from a constant is not negative
    where it is returned. Test `test/Safe/ownership-out.c`.

38. **What a local does says whether it owns (§2).** §2 let a local be an
    owner without an annotation where its first value is a call that returns
    one, and asked for `WEAVEC_OWNED` where it takes a block out of a place:
    `n = l->head; while (n) { next = n->next; free(n); n = next; } l->head =
    NULL;` needed two. Nothing outside the function reads a local's
    annotation, and the function says what it would: a pointer local whose
    address nothing takes, that is read from an owner's place, and that the
    function releases, gives to an owner's parameter, stores in an owner
    (another such local too) or returns as one, is an owner, for its whole
    scope, as if it were written. Before, each such program was an error,
    `owner-source` at the release, so that nothing that compiled changes. A
    program that forgets to clear the place gets the error at the place
    (`owner-slot`), with the fix there. A local that gives its block to a
    place and has it back later (`l->head = n; … l->head = n->next;
    free(n);`) borrows the block of that place in between, as in amendment
    34, and so does one that is copied from it (`n = next;`). `weavec fix`
    writes the annotation on no local. Two rules follow what such loops do.
    What is known of the owners below a block goes with it when it moves
    (`l->head = n; n->name = strdup(s);`: the name was null and still is). And
    a loop over an array may take each element out into a local, with no
    store of null, where the array is released next: the loop's body names
    the array once, calls only what releases a block, and has no `return`,
    `goto` or `break`. The amendment also closes a hole: a local found null
    said that the place it took its block from held null, and after a loop's
    `n = next;` that is not so, so that a function that freed a list and left
    its head pointing to it was accepted. The two paths' places must agree
    now. A global, or an element of an array, must be assigned in the next
    statement once its block is taken (`owner-slot`), because any call may
    read it. A loop that only releases blocks may come in between now, so
    that a global list is freed as any other. What runs before the
    assignment is looked at wherever it stands: `if (take(vm.objects))
    look();`, with `vm.objects = NULL;` after the `if`, was accepted, and
    `look` read the released block. Tests `test/Safe/ownership-inferred.c`,
    `ownership-global-slot.c`. A local whose address a call was given
    (`queue_init(&q);`) is followed as a global is: until the next call.

39. **A function that changes no owner (§5 rule 3).** A call given a pointer to
    what is not `const` was taken to change every owner below it, and C often
    omits a `const`, or cannot write one: a `visit` that marks the nodes of a
    graph changes them, and none of their owners. `visit(t->deps[i])` was
    `owner-path`, with nothing to write that says otherwise. For a safe
    function of the same file the rules now read the body: the owners it
    assigns, moves or releases and the structs with owners it copies,
    anywhere in it; what it gives to other functions of the file, to a fixed
    point; and, of each, the parameters that lead there through its locals. A
    parameter that leads to none is as one that points to `const`. What the
    reading cannot follow (a function of another file or a function pointer
    that is given such a pointer, a global's owner, a pointer whose address is
    taken) changes every one. Amendments 23 to 26 read a callee's body the same
    way. Test `test/Safe/ownership-changes.c`.

40. **Loops that shift an array (§3, `owner-slot`).** `for (j = n; j > i; j--)
    a[j] = a[j - 1]; a[i] = x;` was an error, as the next statement does not
    assign `a[j - 1]`: the next turn does. A loop is a shift if it assigns one
    element of an array from the one beside it, and steps the index, once a
    turn, so that the next turn assigns the element that this one read. The
    last one is then the only one that is there twice, and the statement
    after the loop has to assign it, before anything else but steps of
    counters: by the loop's index as it was left (`a[j] = x;`), or, where the
    condition is one comparison and nothing breaks out, by what the condition
    says the index is (`a[i] = x;`, `a[--n] = NULL;`). In between, the loop
    may shift other arrays beside this one, break out before the move, and
    give the elements to the library's functions that read; a function of the
    program might release one that is there twice, and so might anything else,
    and the slot is then an error as before. Its fix clears the element in
    the loop, and is likely where the loop reads no other element. Tests
    `test/Safe/ownership-shift.c`, `test/Driver/safe-fix-shift.c`.

41. **Loops that start with a slot (§3, `owner-slot`, `owner-moved`).**
    `for (T *e = m->slots[i], *next; e; e = next)` moves the slot's block into
    `e` where no statement can follow, so it was always an error. If the
    loop's condition is that the local is not null, its body runs unless the
    slot held null, and the slot may be assigned first in the body. Of a
    declaration of several variables, what it goes on with must not read the
    slot; the next statement assigns it as for one variable. Two holes were
    closed beside it. A local found null says that the place it took its block
    from held null; at the end of a loop that walked on, it was still taken to
    say so, and `l->head` could be left moved by the function that released
    the whole list. The local now says it only where every path took the same
    block from the same place. And a function whose only owners were the
    elements of an array inside a struct was not checked, so that it could
    store a borrow there. Tests `test/Safe/ownership-walk.c`,
    `ownership-elements-only.c`.
42. **Results that are the callee's locals (amendment 26).** What a call leaves
    below its argument, by its result, was read at the callee's end, where the
    local that `return n;` names is gone and counts as null. A `pop` that
    returns a node was taken never to, so that under `if ((n = pop(q)))` the
    rest of the queue was believed empty: a leak was not seen, nor anything
    under a test of `q->head`. It is now read before the `return`, which also
    says that the queue is empty where `pop` returns null: `while ((n =
    pop(q))) node_free(n);` leaves an empty queue. Test
    `test/Safe/ownership-outcomes.c`.
43. **What a local without an annotation says (amendments 34 and 38).** Of `m =
    q->head; if (!m) return NULL;` only the local was known to be null. While
    `q->head` still holds what `m` was read from, it is null too, and a caller
    learns that `pop` found the queue empty. An assignment above the read
    (`t->right = remove(t->right, k);`, in another branch) no longer counts as
    the one that takes the block out of the place, so that `r = t->right;
    free(t); return r;` is accepted in the same function. The elements of an
    array of pointers may move beside a borrow of one, as those of an array
    of structs may. Two holes were closed. A local that was lent the block on
    one path only (`n = l->head; if (c) n = NULL; l->head = x;`) took it on
    both, and the block of the other path was leaked. And a function that
    names no owner but returns one was not checked, so that `return q->head;`
    was accepted where the function returns an owner. Tests
    `test/Safe/ownership-inferred.c`, `ownership-returned.c`.
44. **The first member, and the last element.** `return &c->base;`, where
    `base` is the first member of what the owner `c` points to, returns the
    block, as `return (struct shape *)c;` did: a constructor in C's style of
    inheritance. It is read so where an owner may be taken (a result, a local,
    a store into an owner, an argument that is taken). And `root = a[0]; last =
    a[n - 1]; a[0] = last; a[n - 1] = NULL;`, the pop of a priority queue, is
    accepted: with one element left both locals are one block, so `last` points
    below what `root` owns from then on, and ends with it. The index of an
    element that a local borrows (amendment 34) has to stay as it is only until
    the statement that gives the block up. A change after it is no error, and
    one on a path that did not reach that statement makes the function forget
    which element it was. Tests `test/Safe/ownership-embedded.c`,
    `ownership-inferred.c`, `ownership-plain.c`.
45. **What a call returns, given to another (§5 rule 3, `owner-path`).**
    `set(find(t, 1), "x")` was not followed: `find`'s result, below what `t`
    owns, was given to a function that may change it, and a borrow of the old
    name lived on, whether `find` marks its parameter `WEAVEC_LIFETIMEBOUND` or
    not. Marked, the call may now change what the argument reaches, as if it
    were given that; not marked, the result is a reference, as when a local
    holds it first, if `find`'s body shows that it is below its parameter. Each
    arm of a `?:` is read so. (A function that returns no such pointer, as one
    that gives the address of a global, is read as before.) Test
    `test/Safe/owner-path-found.c`.
46. **Pointers that a callee only names (`call-alias`).** A callee's body is
    checked as if its parameters were apart, so a call may not be given a
    pointer into what it changes. Two callees need no such promise. One of this
    file that only compares the pointer, or stores it in a member, reads nothing
    through it: `take(l, l->tail)`, which looks for the link that holds the node
    from the head on, is accepted. And a `WEAVEC_GUARDED` one is not checked by
    the rules at all, but when it runs, so that a list which takes its nodes out
    in constant time needs one guarded function and no change at its calls. What
    the caller took from there before the call still ends with it. The note no
    longer says that `const` on the other parameter helps. Test
    `test/Safe/ownership-alias-names.c`.
47. **Released before the place is assigned (amendment 34).** `n = t->child[i];
    … free(n); t->child[i] = NULL;` releases the block through the local that
    borrows it. The local takes the block at the call, as it would take it at
    the assignment, if the next statement is that assignment: nothing can read
    the place in between. And `free(t);` releases the array `t->child` with
    the struct it is in: after a loop over it that releases each element it
    counts as `free(a);` does (amendment 40). Test
    `test/Safe/ownership-release-first.c`.
48. **A list taken out first (amendments 34 and 38).** `e = l->head; l->head =
    NULL; while (e) { next = e->next; free(e); e = next; }`: `e` has the block
    from the second statement on, so what it is given after that, `next`, is
    given to an owner and is one too. (Where the place is cleared at the end,
    as before, both borrow.) And a slot that a loop starts from may be cleared
    after a loop that gives its blocks to a function of the program, not only
    to `free`, unless the slot is in a global, which that function may see.
    Test `test/Safe/ownership-stolen.c`.
49. **Links the function knows nothing of (§5, `owner-leak`).** `void
    push(struct list *l, struct node *WEAVEC_OWNED n) { n->next = l->head;
    l->head = n; }` is how C prepends, and `last->next = n;`, `item->child =
    n;` how it appends and hangs one node under another. Nothing in such a
    function says whether the link owns a block already, and it nearly always
    does not: a node on its own has no next one. The error asked for `if
    (n->next) abort();` before it, which is what the compiler now does by
    itself: a plain assignment through a pointer (`p->m = …`) to a *link*, a
    member that owns a struct of the kind it is in, is accepted where the
    function does not know the member's state, and the member is compared with
    null before the store (`__weavec.starts`, one load and one comparison). A
    program whose link still owns a block stops with `owner-leak` in place of
    losing it: safe code clears what it moves, so a link that is not null owns
    one. Where the function knows that it does (it put a block there, tested
    the member, or has the node as the result of a function of the file that
    does not leave it null) and in `n->next = n->next->next;` the error stays, and so it
    does for a caller in the file that gives an owner parameter a node whose
    link it knows to own one. What else a struct owns (`n->name = strdup(s);`,
    `l->head = n;`) is assigned over as before: there the forgotten `free` is
    the common mistake, and it is found when the code compiles. Tests
    `test/Safe/ownership-links.c`, `test/Guards/link-owner.c`.
50. **Used after a function linked it in (amendment 24).** After `l->head = n;`
    the local `n` points into the list. After `push(l, n);` it does too, when
    the body of `push` is in the file and shows that on every path the block is
    below another parameter or a global when it returns, and that nothing has
    released it since it was put there. The local borrows what that argument
    points to, and a call that may change it (`clear(l)`) ends the borrow. A
    function that keeps the block with some results and not with others (`if
    (push(l, n) < 0) return NULL; n->v = 1;`) gives the borrow where a test of
    its result has shown one of the former, as amendment 26 does for the
    owners it leaves null. Test `test/Safe/ownership-links.c`.
51. **The address of an owner in a struct (RFC 0042 amendment 31).** A call
    given `&l->head` for a `T *WEAVEC_OWNED *` parameter takes the owner over
    and leaves another block or none there, as with `&local`: borrows into
    what it held end, a path through a reference or a pointer to `const` is
    `owner-path`, and `call-alias` counts it as an argument through which
    owners change, beside any other that reaches the same owner. (Two
    elements, `swap(&a[i], &a[j])`, are apart as far as their names say. Where
    they are one, a callee that releases what both hold before it assigns
    either is stopped when it runs.) And what a callee's result says of the owners below its argument
    (amendment 26) is taken for each way into its `return` by itself: `struct
    node *n = *head; if (n) { *head = n->next; n->next = NULL; } return n;`
    leaves the list empty where it returns null, as the form with two returns
    does. Test `test/Safe/ownership-slots.c`.
52. **A gap that a loop moves through an array (amendment 40, §3
    `owner-slot`).** The sift of a binary heap, `a[i] = a[p]; i = p;`, and an
    insertion sort whose comparison is the program's leave one element twice,
    `a[i]`, at the head of the loop and after it. That is accepted where the
    statement after each move sets the index, a local integer whose address
    is not taken, to the index moved from (as the same expression, by the same
    operator, `i /= 2`, or by the same sum, `--i`), or the `for`'s step does
    and the loop has no `continue`; the index changes nowhere else in the
    loop; the loop has no `return` or `goto`, assigns no element otherwise,
    and names `a[i]` and the array itself nowhere; and the statement after the
    loop fills `a[i]`, as amendment 40 says. Between a move and its step only
    numbers may be stored, into `a[i]` or elsewhere (`a[i]->at = i;`). A
    function that the loop calls is given nothing through which it may change
    an owner; if the array is reached from a global, it is one of the
    library's. This is also how such a function, `less(x, a[j - 1])`, is
    accepted in a shift by one. `x = a[i]; j = i;` before the loop takes the
    element that the loop fills first. Reading another element is fine: one
    of them is the block that is there twice, and nothing releases it in the
    loop.

    And a borrow of a struct with owners, `struct entry *e = m->entries;`,
    does not end where the owners of an entry are moved or replaced, unless a
    block that they lead to can hold such a struct: `t = *a; *a = *b; *b = t;`
    for two entries. Test `test/Safe/ownership-heap.c`.
53. **What a `const` parameter promises (§5 rule 3, §3 `owner-path`).** A call
    given a `const struct list *` ends no borrow into the list, as its callee
    changes none of its owners. But C converts the pointer to one without
    `const` with a warning, or by a cast, and `const` says nothing of the
    nodes: `void f(const struct list *l) { clear(l->head); }` was accepted,
    and a caller that held a node read it after its release. A function now
    gives what it reached through a pointer to `const` only to a parameter
    that is one too, or that changes no owner (amendment 39), and does not
    make another pointer of it, unless it returns it: a `find` that takes the
    list `const` and returns a node is one that the caller may change as it
    may the list. The same hole was open for a `void *` parameter, which
    names no owner: a call given a pointer to memory with owners through one
    is a call that may change them, except of the library's functions that
    read or write bytes. (A callback's context that the library passes on is
    such a parameter.) Test `test/Safe/ownership-const.c`.
54. **A mapping is an owner (§2, §4).** `mmap`'s result was a plain pointer
    while `munmap` released its argument, so that no safe function could
    release what it mapped, and a mapping that was not released was no error.
    A row of the library table now says what releases an owned result:
    `ptr:owned(munmap)`. Such a block goes back to that function alone, and a
    block of the other rows to `free` and what reallocates: the other way
    round is `owner-source`, where the function shows where the block is from
    (one that holds a block of either, on different paths, is the program's
    to tell apart). What the block holds is not known, so it is no fresh
    allocation. An owner compared equal to a constant number made a pointer
    (`MAP_FAILED`, which is `(void *)-1`) holds no block on that path; one
    that is not equal to it may still be null. At run time `munmap` of the
    heap's memory is `invalid-free`: the pages would be mapped again under
    the allocator. Tests `test/Safe/ownership-mapping.c`,
    `test/Guards/munmap-heap.c`.
60. **A link looked at after it was stored (§5 rule 1).** To take a node out of
    a list linked both ways, C writes `p->next = n->next; if (n->next)
    n->next->prev = p;`. The block of `n->next` has moved to `p->next`, and the
    member still points to it. Until something else happens to an owner (a
    call, a store, a move, a release), a member whose block was just stored in
    another place may be compared, tested, and followed to a member that is no
    owner. Its value may not be kept, and no owner is reached through it: use
    its new place for that. Test `test/Safe/ownership-relinked.c`.
70. **A node taken out through the link back (§5 rule 1, `owner-leak`,
    `owner-path`).** `if (n->prev) n->prev->next = n->next; else l->head =
    n->next;` takes `n` out of a list in constant time. No rule could accept it:
    that `n->prev->next` is `n` is what the program keeps true, not what a type
    says. So the program tests it. Where a function assigns `n->next`, a link of
    `n`, to a place `P` that owns a node of the same kind, `n` is a parameter or
    a local that borrows, and

    - `P` is reached through `n`, or the function frees, returns or stores `n`
      later, and
    - the function does not know what `P` owns, or where `n` is,

    the compiler compares `P` with `n` first, and the program stops with
    `owner-leak` if they differ. From there on `n` owns its block, as a local
    does under amendment 34: it is released, returned or stored once, and a path
    that does none is an error. Where the function knows that `P` owns another
    node (it read `n` from another place), the assignment is the error it was.

    A caller in the same file knows what the function did with the node. It may
    pass a node that it reached through the list itself (`list_remove(l,
    l->tail)`), which `call-alias` and `owner-path` reject otherwise. If the
    function released the node or stored it, the caller's local that pointed to
    it ends there, and so does every borrow that may be of what such a node
    owns: which node went is not known. A caller in another file, and a pointer
    kept in memory, have a reference, and read the dead block after the call,
    cleared.
    Tests `test/Safe/ownership-both-ways.c`, `test/Guards/unlink-owner.c`.
71. **`weavec_leak` (§3 `owner-leak`).** C programs have blocks that nobody
    frees: settings, tables, and places that hold a literal at one time and a
    copy at another (most of what `weavec fix` leaves in tree 2.3.2's `color.c`).
    A leak harms no memory, but one that is not said is what `owner-leak` is
    for. `weavec.h` 3.7 has `weavec_leak(p)`, a function that takes `p` as
    `WEAVEC_OWNED` and returns it as a plain pointer of the same type. The rules
    need nothing for it. The error for a block given to a place that is no owner
    names it. In C++, use an object with static storage. Test
    `test/Safe/leak.c`.
72. **A node left to the caller, and links read first (§5 rule 1,
    `owner-leak`).** Two more forms of amendment 70.

    - `detach(l, n); attach(l, n);`: a function takes a node out and leaves it.
      If it is `static`, nothing but calls names it, and it takes the node out on
      every path (but one where the node is null), then the node's block is its
      caller's: the argument, a local or a parameter that borrows, owns the block
      after the call, with the states that the function leaves the node's owners
      in (null, moved or unknown). An argument that is no such variable is an
      error, since nothing would own the block. In any other function, a node
      taken out and left stays a leak, and the note says so.
    - `struct node *prev = n->prev, *next = n->next; … l->head = next;`: a local
      that was initialized with the link and is assigned nowhere else is the
      link. The comparison is the same.

    Tests `test/Safe/ownership-both-ways.c`, `test/Guards/unlink-owner.c`,
    `test/Safe/ownership-relinked.c`.
73. **A cursor in a loop (§5 rule 1, `stale-borrow`).** `link = &s->sleeping;
    while (*link) { t = *link; … link = &t->next; }` walks on from
    `s->sleeping`, however far it has gone. It was recorded as a borrow below
    `link` itself, which any call given a part of `s` ended: a node could not be
    given to `enqueue(&s->ready, t)` on the way. A borrow now says where it
    walks on from, if that is one owner on every path (`BorrowState::walks`):
    what is done to another member of the struct leaves it, and what is done to
    that owner, or to where its block went (`s->ready = s->sleeping;`), ends it.
    Test `test/Safe/ownership-cursor.c`.
74. **A `realloc` that failed (amendment 37).** `items = realloc(b->items, n);
    if (!items) return -1;` leaves `b->items` as it was, so a caller that has
    just made `b` knows that it is null there. A function that only looks at an
    owner leaves it as it was, too. Test `test/Safe/ownership-grow.c`.
75. **Taken only with some results (§3 `owner-leak`).** In C, a function that
    stores a block mostly leaves it to its caller when it fails: `if
    (row_add(row, cell) != 0) free(cell);`. Its parameter was an owner that some
    path did not release, which was an error, whose only fix was to release it
    there and to change every caller. A `static` function that nothing but
    calls names may now do so, if the sign of its result (negative, zero or
    positive; false or true; null or not) says which: with each result, every
    path either took the block, or left it. After a call, the argument's block
    is moved with the results that took it, is still the caller's with the
    others (and what it owns is as it was, if the function left that alone),
    and may be either until the result is tested: a caller that ignores the
    result has a leak. An argument that is no variable (`row_add(row,
    copy(s))`) is an error, since nothing would own the block then.

    Two cases keep the old rule. For a function that other files call, its
    declaration alone says what it takes; the note says what `static` would do.
    And if no caller gives the variable up after the call, the function is what
    leaks, and it is told to release the block, as `weavec fix` writes. Test
    `test/Safe/ownership-unless.c`.
76. **A rotation (amendment 34).** `x = y->left; t = x->right; x->right = y;
    y->left = t;`: `y` is given to a block that it owns. `x` borrows that
    block, and the next statement assigns the place it was read from, so `x`
    takes it first. If another statement comes between, the error stays. Test
    `test/Safe/ownership-rotate.c`.
77. **A local that outlives where it was read (amendment 32).** `right =
    root->right; free(root); right = take_min(right, &min);`: a local that is
    given a block later borrows until then, and `root->right` was said to be
    lost with `root`. If the statements that follow release the block it was
    read from, the local takes the member's block at once, as it does if it is
    given nothing later. Test `test/Safe/ownership-rotate.c`.
78. **An element's block that grows (§3 `owner-slot`).** `char *grown =
    realloc(lines[i].text, n); if (!grown) return -1; … lines[i].text =
    grown;`: the function does not name the place exactly, so the statement
    after the `realloc` had to assign it, which no program that tests the
    result can do. It may now be assigned later in the same list of statements,
    if the function leaves where the result is null and nothing between names
    the member, or calls more than the library. Test
    `test/Safe/ownership-rehash.c`.
79. **A table that grows (amendment 38).** `for (i = 0; i < m->cap; i++) {
    struct slot *old = &m->slots[i]; if (!old->used) continue; … *to = *old; }
    free(m->slots);`: the elements may be moved through a pointer to one, by
    a loop that moves each once, reads none of it after that, calls nothing that
    changes an owner, and has no other way out. The array is released right
    after the loop, so that nothing sees the pointers it still holds. Test
    `test/Safe/ownership-rehash.c`.
80. **Two elements of one array (§5 rule 2).** An element is a place the
    function does not name, so that giving up one ended every borrow below the
    array: `y = x->kids[i]; z = x->kids[i + 1]; x->kids[i + 1] = NULL;` ended
    `y`, as the nodes of every B-tree are merged. A borrow of an element's
    block now remembers the element as written, and stays where another one is
    given up whose index differs from its own by a constant other than zero, or
    where what is given up is below the block of such a one: no two owners hold
    one block. It forgets the element when something that its text names is
    assigned or declared again, when an element of that array is moved within
    it, when a call is given a struct or an array of pointers that it may
    change (`qsort`, `memmove`, a function of the program), when the block is
    given to another owner, and where two paths join with two of them. An
    element counts only when it is reached from a local whose address is not
    taken, through owners and arrays, and its index is made of such locals and
    constants: a member in the index is one that a call may change. An array
    below a block of another element is not the array that element is in, so
    that shifting the child's own children leaves the parent's as they are.
    Test `test/Safe/ownership-other-element.c`.
90. **A function that returns a link (§5, `field-address`).** `struct entry
    **find(struct table *t, const char *key)`, which returns the address of the
    pointer to an entry, or of the null at the end of its chain, is how C looks
    up, inserts and removes with one function. A field's address could not leave
    its function. It may be returned now where the declaration says what is
    there, `struct entry *WEAVEC_OWNED *find(struct table *t
    WEAVEC_LIFETIMEBOUND, …)`: of the pointer exactly what each field or element
    it may be the address of says, none of which names a count, and which
    parameters it is reached through. A caller already follows such a result: it
    is below what `t` owns, so that `*link = e->next` takes `e` out, `*link = e`
    puts it in, and a call that may change `t` ends the borrow. `weavec fix`
    writes both. Tests `test/Safe/returned-link.c`,
    `test/Driver/safe-fix-link.c`.
91. **A call changes the members its callee changes (§5, amendment 39).**
    `record(s, key)`, which adds to `s->log`, ended every borrow of what `s`
    owns, the entry taken from `s->table` too. The body of a function of the
    file says through which members of what a parameter points to it moves,
    releases or replaces owners, itself or by its calls, and which the result it
    returns is below: only borrows below those members end. A way that goes
    through a reference, a union or a pointer the function steps leads anywhere,
    and a function whose body the file does not have changes everything, as
    before. Rust has this for the fields a function names itself, not across a
    call. Test `test/Safe/ownership-members.c`.
92. **A small array, or a block (§2).** `char small[64], *p = small; if (n >
    sizeof small) p = malloc(n); … if (p != small) free(p);` was an error, since
    a local that starts as a borrow does not own what it is given later. A local
    with no annotation that is only given the address of one array of the
    function's own, null, and blocks, is an owner that holds a block or points
    to that array. Comparing it with the array says which; giving it up where it
    may be the array is `owner-source`. Test
    `test/Safe/ownership-small-buffer.c`.
93. **A function that only returns null.** `static void *fail(struct parser *p,
    …) { …; return NULL; }`, whose callers write `return fail(p, …);`, returns
    an owner as its callers do, and a call for what else it does left that
    result nowhere, an `owner-leak`. If the body of a function of the file
    returns nothing but null, there is nothing to leak. Test
    `test/Safe/only-null.c`.
94. **A pointer that steps along an array of owners (amendment 38).** `for
    (char **p = v; *p; p++) free(*p); free(v);` was an error where the same loop
    with an index was not: in its second round `*p` could be the first element,
    released in the first. A local that starts at one place and only steps
    forward is past the element it pointed to, and the loop releases each
    element once, before the array. `free(*p++)` reads the place it steps from,
    and the loop's last statement may be the step. Test
    `test/Safe/ownership-stepped.c`.
95. **The first node, taken out by a call (amendment 72).** In `while
    (l->head) { struct node *n = l->head; unlink_node(l, n); free(n); }` the
    local `n` was the head's owner from the start, since the function frees it,
    and so the call was given a list whose head had moved. Where a call takes
    the block of a local out of its place and leaves it to the caller, the local
    borrows until then. Test `test/Safe/ownership-unlinked-first.c`.
96. **What an init function sets (amendment 25).** `chunk_init(c)` was no
    start of a struct where one of its members is set by another init
    (`array_init(&c->constants);`), by a function it hands the struct to
    (`reset(vm);`), or not at all, as a buffer is left (`char line[256];`), and
    each owner that it cleared was reported. Such members now count as set; an
    array of owners has to be set. What an init of another file leaves in a
    member is as null as it was: a leak is not reported where it is not. Test
    `test/Safe/ownership-initialize-parts.c`.
97. **A local array of owners (§2).** `char **lines = malloc(…)`, whose
    elements the function frees, had to be declared `char *WEAVEC_OWNED *lines`,
    while a local pointer has needed nothing since amendment 34. Now a local
    `T **` or `T *[N]` whose elements the function gives up (to a row's `owner`
    argument or a `WEAVEC_OWNED` parameter, at once or through a local that
    takes only that value) has that type from the start, and so do the locals
    it is copied to and from (`grown = realloc(a, n); a = grown;`)
    (`lib/Frontend/SafeElements.cpp`). Nothing accepted before changes: such a
    release was `owner-source`. An array of pointers to `const`, a parameter
    and a field are not touched: a field says what it owns, and is read by
    other functions. An array in the frame may still hold what it released when
    nothing names it after the loop and its address went only to calls
    (`endsUnread`); it ends there. Test `test/Safe/ownership-local-arrays.c`.
100. **A parameter that is taken and kept, across files (amendment 50).** What
    a function does with the block it takes is read from its body, which
    another file does not see: after `append(parent, b)` there, `b` was moved
    and `return b;` was an error, though this is how every tree is built. A
    parameter `T *WEAVEC_OWNED WEAVEC_ESCAPES` says it: the function takes the
    block, and the block is below another argument when it returns. The
    caller's local then borrows from every other argument that can hold the
    block (a pointer to a struct or to an owner, not to `const`). The file
    that defines the function is checked for it (`escape`): with every result,
    on every path, the block is below another parameter. One that releases it
    on some path, keeps it in a global, or takes it with some results only, is
    an error there. The two annotations are in either order, and files that do
    not agree on them are a `definition-mismatch`. Tests
    `test/Safe/ownership-declared-kept.c`, `test/Driver/definitions-kept.c`,
    `test/Driver/safe-fix-kept.c`.
101. **Null, and what a local holds then (§4, amendment 34).** `free(text);
    return text ? 0 : -1;`: a comparison of a pointer with null reads nothing
    through it, and is accepted whatever became of the block. `data = b->data;
    if (!data) data = strdup(""); b->data = NULL; return data;`: on the path
    that made the string, `b->data` is null; so the assignment gives the local
    the block that it borrowed on the other one, and it owns what it holds on
    both. Tests `test/Safe/ownership-null-tests.c`,
    `test/Safe/ownership-or-made.c`.
102. **The nodes above a node that a function made (amendment 91).** `item =
    add(list); parse(item); list->type = 1;`: both point below what `list`
    was given, so that the call through `item` ended `list`. A function of the
    file whose every result is null, what one parameter points to, or a block
    which that leads to through owners, says so in its summary, and a local
    given the result knows that the argument is above it. A call that changes
    what is below `item` releases no node above. It is forgotten where either
    local is assigned, where an owner is stored or moved, and at a call that
    changes owners through anything else. What only a `WEAVEC_LIFETIMEBOUND`
    says (it may return `p->parent`) does not count. Test
    `test/Safe/ownership-above.c`.
103. **Two arguments, by the members the callee names (amendments 44, 91).**
    `add_thread(&m, &m.lists[i], …)` was `call-alias`: both arguments reach
    `m`. A function of the file, and those of the file it gives the parameter
    to, name members of it (`m->length`, `m->prog`); where they do nothing
    else with it, and none of these members is, or leads to, what the other
    argument reaches, the two are apart. An element of an array counts as any
    of its elements (`&w->entries[i]` and `&w->out` are apart), and a local
    given `&m.lists[i]` reaches that array and nothing beside it. Test
    `test/Safe/ownership-members-named.c`.
104. **An array of owners that another function empties (amendment 64).** `for
    (i = 0; i < l->count; i++) free(l->items[i].name);` in `clear(l)`, then
    `free(l->items);`: that `items` is an array was read from the uses in the
    function that releases it. Those of the whole file count, for a member.
    Test `test/Safe/ownership-cleared-array.c`.
105. **A struct made to search with (§2).** `struct entry key = {.name =
    name}; found = bsearch(&key, …);`, where `name` is a parameter that the
    function only borrows and `struct entry` owns its name. A local struct
    whose owners are only ever given null, literals and pointers that a
    parameter was given, and which is used in no other way than through its
    members that are no owners, and by its address where a function takes a
    `const` struct, does not return a pointer into it and does not keep one,
    owns nothing: its members are borrows that last as long as the call.
    Nothing can release, move or keep what they hold. Test
    `test/Safe/ownership-search-key.c`.
106. **A copy after the tag was tested (§3; RFC 0054).** `if (v->type == TEXT)
    return text(v->as.s); return *v;`. A tagged union holds an owner only
    where its tag has a value that the owner's member is for, so a copy of the
    struct where the tests just before say that it has none of them copies no
    owner: it moves nothing, needs no way to `*v` that owns, and what takes it
    owns nothing there. The tests are comparisons of the tag of the same
    lvalue with constants, joined by `&&`, `||` and `!`: of an `if` that the
    copy is in, of an `if` before it that is left where it holds, or the
    labels of a `switch` on the tag that nothing falls into. Between them and
    the copy stand only such tests and declarations, so nothing changed the
    struct (`lib/Frontend/SafeTags.cpp`). Test `test/Safe/ownership-by-tag.c`.
107. **One leak is one error (§5, amendments 24 and 50).** A function of the file
    that loses the block it is given on one path (`if (!item) return false;` is
    right, a list whose last node is not known is a leak) was then said to keep
    it nowhere, so that every caller that used the node after it had an error
    of its own, for a mistake that is not there. A path on which the block is
    lost is the function's error, and its callers go by the others. Where some
    ways to the end of a function or a scope lose the block and others do not,
    the error says which: "returning while 'item' may still own its block, when
    'child->prev' is null". It is the test on whose one side alone every way
    loses it, and nothing is said where there is none. And what a function
    keeps below an argument that is null (`suffix(last, n);` the first time
    round a loop, where the callee stops) or that leads through a reference
    (`last = a->prev;`) is a borrow as it is after `last->next = n;`: no owner
    here ends it, and RFC 0062 (amendment 2) keeps its block. Test
    `test/Safe/ownership-one-leak.c`.
108. **A list built in a loop (§5, `owner-leak`).** `for (i = 0; i < n; i++) {
    …; if (!tail) head = node; else tail->next = node; tail = node; }` is how C
    builds a list in order, and `if (i == 0)`, `if (first)`, `if (!l.count)`
    are the same. `head = node;` runs once, and the state at the head of the
    loop, which joins the turns, says that `head` may own by then. The
    assignment is accepted when (a) nothing but it assigns that owner in the
    loop, (b) the owner owns nothing where the loop is entered, and (c) one of
    the tests that it is under does not hold again once it ran: the tested
    local, or member of a local or a parameter, is zero (or, for a flag, is
    not), every change of it in the loop makes it otherwise (`tail = node;`,
    where `head = node;` is the assignment; `i++`; `first = 0;`), and one such
    change follows the assignment on every way to the next turn. A counter that
    is stepped is not also set, and is at least 32 bits wide. A local whose
    address is taken, a member of the same name that is assigned through
    another pointer and a call that is given the struct leave the rule as it
    was. A link of which nothing is known where the loop is entered is compared
    with null when the program runs (amendment 49). What the rule could miss, a
    counter of 32 bits that comes round again, is a leak and nothing else.
    Test `test/Safe/ownership-built-list.c`.
109. **A walker, and the node it left (amendments 34 and 38).** `while (p) {
    n = p; p = p->next; free(n); }` is as common as `next = p->next;`, and
    neither local was found to be an owner: `n` is read from a local, and `p`
    is given up only to `n`. Both are, for their whole scope, if `n` is given
    nothing but `p` (and null), the statement after each such assignment
    moves `p` on to `p->next` or `n->next`, `n` is given up, and `p` is given
    nothing but owners' places, what calls return as owners, null and those
    links. Test `test/Safe/ownership-sorted.c`.
110. **The first node, told by its place (amendment 35).** `if (cur ==
    l->head)` says what `if (!prev)` does: the comparison with the place the
    walk started at chooses between the two facts, in a test and in the
    `if` that follows `n->next = cur;`. `prev = cur = l->head` starts a walk
    in which `prev` is never null, so that where `cur` is the first node
    `prev` is it too: only that comparison, no test of `prev`, tells the two
    apart then. An assignment that gives the block on to `n->next` compares
    a link of which nothing is known with null (amendment 49). Test
    `test/Safe/ownership-sorted.c`.
111. **Calls that change no global (§5 rule 3).** Any call of the program
    ended what the function knew of a global list's place (`p` is read from
    `head`), `n = make_node(v)` among them. One that the unit defines does
    not, if neither it nor what it calls (a) changes an owner that it reached
    but through its parameters (amendment 39), (b) calls what the unit does
    not define and the library table does not have, or gives a library
    function a function, or (c) gives a global pointer another value or takes
    its address; and each argument through which it changes an owner is a
    local that owns. Where a call did end it, the note names the call. Test
    `test/Safe/ownership-sorted.c`.
112. **A block whose links its callers know (§5, `owner-leak`).** `static void
    drop(struct node *WEAVEC_OWNED n) { free(n->name); free(n); }` said
    nothing of `n->next`, and was rejected although each caller clears the
    link first. Where every use of a function is a call in the file, the
    calls are read: an owner in the block, which the function never looks at,
    is no error at its `free` if each call gives a block whose member is null
    (or none). Where one does not, the error stays, and its note names that
    call. Test `test/Safe/ownership-node-free.c`.
113. **A local that says it owns (amendments 34 and 38).** `struct node
    *WEAVEC_OWNED next = cur->next;` was a move at once, so that writing the
    annotation on the locals of a list that compiled without it made errors.
    Both readings of such a local are sound: that it takes the block where it
    is initialized, and that it borrows until the place it was read from is
    assigned, as one with no annotation does. The function is read both ways
    and keeps the first, unless that one has errors and the second fewer. The
    choice is one for the function, made once. Same test.
114. **An owner that `?:` chooses (§5 rule 2).** `tail->next = a ? a : b;`,
    `whole = whole ? join(whole, one) : one;`, `return a ? a : b;` and `a ?:
    b` are read as the `if` that they stand for: each arm is stored, or
    returned, in the state at its own end, and the states are joined. Only an
    assignment to a place whose expression has a side effect, and a `?:`
    inside an argument, still choose between owners with one state for both.
    What an owner and a borrow make together is said where it is used: `'n'
    owns its block on some paths that lead here and only borrows one on
    others`. Test `test/Safe/ownership-merge.c`.
115. **Two owners of which one is null (§5 rule 5).** After `while (a &&
    b)`, one of them is null, and `return a ? a : b;` leaves neither. The
    dataflow keeps the pairs of locals of which at most one owns a block: a
    pair starts where a condition, or the join of two paths, shows it, and
    ends where either is given another value, or its address was taken and a
    call or a store through memory may do so. Same test.
116. **The node above (§5 rule 3).** After `tail->next = b;`, the local
    `tail` is in the block above `b`'s, and an assignment that ends the
    borrows from what `b` owns does not end `tail`. It is known until a call,
    or a store of a pointer that may link the nodes the other way. Same test.
117. **A node that is released with its link (amendment 49).** `void
    node_free(struct node *WEAVEC_OWNED n) { free(n->name); free(n); }`, which
    other files call, knows nothing of `n->next`. As for a link that is
    assigned over, the compiler compares it with null when the program runs,
    and `free(n)` stops with `owner-leak` (`'n' is released while 'n->next'
    owns a block`) instead of losing the rest of the list. It is so for the
    links of a parameter that is an owner, and of what a function of another
    file returned; what else the node owns stays an error, a caller in the
    file that gives a link it knows to own a block is one too, and so is a
    static function (amendment 112). Tests `test/Safe/ownership-node-free.c`,
    `test/Guards/release-owner-link.c`.
118. **A result that lost its const (amendment 53).** `struct node *find(const
    struct node *n, int value)` returns a pointer into what it was given, as
    `strchr` does. A caller whose own `n` is `const` could release what the
    node owns through the result, and its caller, which goes by that `const`,
    still held it. A result through which owners can change is as `const` as
    the argument it points into: the parameter that says
    `WEAVEC_LIFETIMEBOUND` (or whose body says so, amendment 24 of RFC 0041),
    or else one whose type leads to the result's, unless a parameter without
    `const` leads there too. The function may read through the result, compare
    it and make it a pointer to `const`; any other use is `owner-path` at the
    call. Test `test/Safe/ownership-const-results.c`.
119. **One error for a local that owns on some paths only (amendment 114).**
    After it, the function has none about what the local's block owns, what
    points into it or where the local ends: they followed from the first.
120. **A node in the place of another (amendment 70; the cJSON trial).**
    `r->next = old->next; … old->prev->next = r; free(old);` was read as
    taking `old` out of `r->next`, and a correct program stopped with
    `owner-leak`. A function that gives `r` the link of `old` and then puts
    `r` in a place other than that link replaces `old`: the first store moves
    the rest of the list, and each store of `r` takes `old` out of the place it
    is assigned to, which the program compares (`l->head = r`, `*at = r`,
    `old->prev->next = r`, `r->prev->next = r`). From there on `r` points to a
    node of the list, and `old` owns the one that left. A tree's node passes on
    both links. With `struct node *old = *at;`, `old->next` may be read by `r`
    and cleared after `*at = r;`. `r->next = at->next; at->next = r;` is an
    insertion, as before. Tests `test/Safe/ownership-replace.c`,
    `test/Guards/replaced-node.c`.
121. **A test of a copy (amendments 34 and 49).** `c = a->child; if (c == NULL)
    a->child = i;` was `owner-leak` where the compiler cannot compare the place
    with null as the program runs: a member of a tagged union, or a `char *`.
    A local read from an owner's place holds what it does until something is
    stored in memory or a call may do so; until then a null test of the one is
    a test of the other. Test `test/Safe/ownership-copied-test.c`.
122. **A constant with no owners.** A copy of a `const` struct whose initializer
    gives no owner a block (`static const struct s empty = {NULL, 0};`) moves
    nothing out of it. Test `test/Safe/ownership-copied-test.c`.
123. **Paths that a test keeps apart.** `if (n > sizeof small) { buf =
    malloc(n); heap = true; } … if (heap) free(buf);` was two errors: the flow
    joined the paths, and nothing said that `heap` and the block go together.
    In C this is how a program writes what Rust's drop flags do. Where the
    joined paths leave an error, the function is looked at again with its paths
    kept apart by
    - the numbers that its flags hold: local integers whose address is not taken,
      which the function assigns constants and compares;
    - the answers of the tests that it makes more than once: a comparison, or a
      value, of locals, members and constants, up to `!` and the order of the
      operands. An answer lasts until something the test reads may have
      changed: a local is assigned, a member of that name is, whatever object
      it is in, or a call may have.

    A branch that contradicts them is not on the path. The second reading is
    taken if it leaves fewer errors, and if the checks that the compiler adds
    (amendments 49 and 70) are the same on each path. A function with more than
    24 combinations at one place keeps the first. What callers are told of a
    function is what its joined paths say. A node may then be taken out of a
    list in the order that suits the program: `if (n != p->child) n->prev->next =
    n->next; if (n->next) n->next->prev = n->prev; if (n == p->child) p->child =
    n->next;`. Tests `test/Safe/ownership-flags.c`,
    `ownership-flags-errors.c`, `test/Guards/flags.c`.
124. **Below a local, by what was read and what is declared (amendment 102).**
    `inner = outer->child; change(inner); change(outer);` was refused: the
    call through `inner` ended `outer`. A local given what is read below
    another through owners knows that the other is above it, and so does one
    given the result of a function of another file that marks one parameter
    `WEAVEC_LIFETIMEBOUND`: `cfg = add(root); net = add(cfg); add(net);
    add(cfg);`. This changes the last sentence but one of amendment 102. A
    function that says so and returns `p->parent` makes a change that no rule
    follows: RFC 0062 keeps the block that the caller borrows. The error for
    a local that is above, or beside, what was changed no longer says that it
    was taken from it. Test `test/Safe/ownership-reborrowed.c`.
125. **What was no owner leaks nothing (§3).** `struct out o = { buffer, n, 1
    };`, where `buffer` is only borrowed and the member owns, is
    `owner-source`; that `o.buffer` is not released was a second error, whose
    fix released a block of the caller's once the first was fixed another
    way. A place given what is no block is not known to leak. Test
    `test/Driver/safe-fix-lent.c`.
126. **The node given at the end of each turn (amendment 109).** `for (p =
    node = head; p; node = p) { p = p->next; free(node); }` is that walk
    turned round: the node is given to the second local before the loop, and
    again at the end of each turn, and the walker steps first in the next one.
    Both are owners as there: the walker steps right after each time that the
    node is given, with at most a loop's condition between. `p = node = head`
    and `p = node` before the first step say what `node = p` does. Where the
    walker is null, so is the node that was just given its value. Test
    `test/Safe/ownership-trailing.c`.
127. **Through what a call returns (§5).** `record(e)->text = strdup(s);` was
    `owner-path`, where `struct edit *n = record(e); n->text = strdup(s);` is
    accepted: the first is now that. The call's result is taken to be given to
    a local that nothing else names, which borrows from what such a local
    would, up to the assignment. A place that no rule follows (`(c ? a : b)->x
    = p`) is still the error, and `p` has no second one about where its block
    goes. Test `test/Safe/ownership-through-result.c`.
128. **One error where an owner is given a borrow.** `it->name = name;` and
    `return name;`, of a parameter `name` that is borrowed, were `escape` and
    `owner-source` together, with two fixes that say different things. Where the
    place, the parameter or the result is `WEAVEC_OWNED`, only `owner-source`
    is reported: an owner in its place is the way out, and `WEAVEC_ESCAPES`
    alone never was. (The address of a local is still `escape`, at a `return`.)
129. **What comes between the loop and the array's release.** Amendment 21's
    `for (i = 0; i < n; i++) free(a->v[i]); free(a);` may have other releases,
    and assignments of constants to members (`free(a->name); a->n = 0;`), in
    between, as long as they name neither the array nor what it is reached
    through. A function that is called there cannot reach another object by
    what the elements still hold: they are places that gave their block up
    ([RFC 0062](0062-changes-no-rule-follows.md) §5). Test
    `test/Safe/ownership-arrays.c`.
130. **A comparison finds the place that owns a block (§3).** `for (i = 0; i <
    d->n; i++) if (d->at[i] == n) { d->at[i] = d->at[--d->n]; d->at[d->n] =
    NULL; free(n); return; }` is how C takes a node out of an array, and `n`,
    a parameter, had no place that lent it its block. Where `d->at[i] == n`
    holds, it has one: `n` borrows what `d->at[i]` owns until that is assigned,
    as a local that was read from it does (amendment 34). The function must
    then empty the place or give `n` up, or the comparison says nothing; a
    member that amendments 70 and 120 follow is left to them. Between the two
    nothing may change which element is meant: a step of `i`, another
    element's assignment, or a call that is given the array, other than one
    that is only given `n` itself. An array behind a reference (`d = n->up;`)
    is one too, until anything is assigned through a pointer or a function of
    the program is called.
131. **The last element fills the gap, or the rest move up (§3).** `a[i] = a[n -
    1]; a[--n] = NULL;`, `n--; a[i] = a[n]; a[n] = NULL;` and `memmove(&a[i],
    &a[i + 1], …)` write over the slot whose block a local borrows: the local
    owns it from there. The slot that was read from must be emptied by the
    statement after, as in amendment 31, unless `memmove` closed the gap.
132. **What a caller knows of a pointer that a function took out (§5).** After
    `drop(d, n)`, whose body releases the block of `n`, `n` was not followed
    in the caller if it was a parameter there: its use compiled. It ends as a
    local does, and with it each local that is a copy of it (`m = n;`). And
    the summary of a function of the file says more, by the sign of its
    result: `n` was released, or is below another argument or a global
    (`move(d, to, n)`), or was left where it was. `if (drop(d, n)) return;
    use(n);` and a use after `move` are accepted, up to the next call or store
    that may change either place. Tests `test/Safe/ownership-found-in-array.c`
    and `test/Convert/file-tree.c`.
133. **A walk that keeps the node before (§3).** `parent = NULL; at = t->root;
    while (at) { parent = at; at = …; } … if (!parent) t->root = z;` is the
    insert of every search tree, and of a list that keeps no tail. `t->root`
    was said to be lost: nothing told that it is null where `parent` is. Where
    one local starts null and the other at an owner's place, and the walker
    moves on only after `parent = at;`, the place is null if the walk ended
    with `parent` null. The fact is dropped when the place may be assigned, or
    a call may change it.
134. **A hole filled later (amendment 76).** `x->right = y->left; … if
    (!x->up) t->root = y; else …; y->left = x;` is a rotation in a tree with
    links to the parent. `y` was stored while `y->left` was moved out, which
    was an error (`owner-moved`). It is none if a statement that every path
    runs next assigns that link, and nothing between reads it, calls the
    program or leaves the function. Where only some paths moved the link out,
    the assignment is one over what it may hold (`owner-leak`). A function of
    the file that leaves the block of a parameter below a reference
    (`x->parent->left = y;`) keeps it for its callers, as amendment 91 has it
    for a named place.
135. **A call that moves and releases nothing (§5).** After `reverse(l)`,
    `swap(a, b)` or `rotate_left(t, z)` a local that was read from `l`, `a` or
    `t` was `stale-borrow`, as the call may change what those own. If neither
    the function nor any that it calls releases a block, by the table or
    through a function whose body the file does not have, and it changes no
    owner but below what it is given, and returns no pointer, the block is
    still there: the local borrows from what it did, or from anything the call
    was given. A later call that releases below one of these ends it. Tests
    `test/Safe/ownership-walked-parent.c` and `test/Convert/red-black-tree.c`.
136. **What leaves an array that has a count (§3).** `return l->a[--l->n];` and
    `free(l->a[i]); l->a[i] = l->a[--l->n];` are how C takes an element out of
    an array, and nothing in them is wrong: the count says that the slot past
    the end holds nothing. Both were `owner-slot`, and clearing the slot by
    hand is where a bug comes from (`l->a[i] = l->a[l->n]; l->a[l->n] = NULL;`
    loses nothing, the same with `l->a[0] = last` first and the array of one
    does). In C, the compiler now clears the element itself, where:
    - the function lowers a count that the array is known by (`n--`, `--n`,
      `n = w` after a loop that kept some, a variable of the index that only
      goes down), or releases the array;
    - nothing reads that element again before it is assigned;
    - an element that goes to another place of the array, once or always to
      the same one, is the last: its index is made from the count (`a[i] =
      a[1]; n--;` says nothing of where `a[1]` was);
    - the function puts no null of its own in the array, in the same loop or
      after: such a function says what it clears, and is held to it.

    There are two forms. An element that is **read** out (`return a[--n];`,
    `x = a[i];`, `a[w++] = a[r];`) is null right after the load, before
    anything else, so that a store that follows into the same element (`w` is
    `r` until the first one is left out) stands. An element that fills one
    whose block was just released or taken (`a[i] = a[--n];`) is null after
    that **store**: if both are one element, it is null at the end, as the
    array then holds one less. `root = a[0]; last = a[n - 1]; a[0] = last;
    n--;` is the second form, with the store some statements later. A struct is
    cleared as a whole. A loop that shifts the elements (`a[j] = a[j + 1]`,
    and the `a[j + 1] = a[j]` of an insertion sort) needs no assignment for
    the element it began with, which its first turn fills, nor for the last.

    The rule adds one store where the program had none, to an element that the
    function has just read or written. It is `__weavec.taken` around the
    element until `GuardInsert` (`lib/Frontend/GuardTypes.cpp`). A function
    with no count at hand (`free(b->items[i]);` and nothing else) is still
    `owner-slot`, as is one that takes the element of a pointer parameter and
    returns the new count. `a[i] = a[i];` assigns nothing: a local that was
    read from `a[i]` borrows still, where it was an owner before, and the
    block had two. Tests `test/Safe/ownership-taken-element.c`,
    `test/Guards/taken-element.c` and `test/Convert/array-list.c`.
205. **A link that was taken.** `struct node *next = n->next; n->next = NULL;`
     makes `next` the owner of the rest of the list, as Rust's `take()` does,
     and what is left of the unlinking (`next->prev = n->prev`, `n->prev->next =
     next`) gives it on. It was a borrow of a walk before, whose place had just
     lost its block, and an error. Test `test/Safe/ownership-take-link.c`.
206. **Calls that release nothing, and locals that nothing reads.** A function
     of the system that is given only numbers (`toupper(c)`) releases nothing of
     the program, and neither does `realloc` with a constant null pointer: no
     borrow ends at them. A local whose address was only lent to a call, also
     through `i == 0 ? &first : &second`, is read by nothing after the call, and
     needs no null when its block has moved out. Tests
     `test/Safe/ownership-given-numbers.c`,
     `test/Safe/ownership-choice-of-locals.c`.
207. **A function that takes one element.** `put(c->args[3], take(c, 4))` was an
     error, and so was `take(c, 4)` after a local read from `c->args[3]`: a call
     was taken to change any element of an array of owners. What a function of
     the file changes now says so where it is one element, at the value of a
     parameter that the function never changes (`c->args[i] = NULL;`), and
     nothing else: a caller's borrow of an element at another index stays. The
     two indexes have to differ for sure (`3` and `4`, `i` and `i + 1`), and the
     parameter has at least 32 bits, since `take(c, 257)` with an `unsigned
     char` is element 1. Test `test/Safe/ownership-take-element.c`.
208. **What a call that empties a struct leaves.** After `queue_purge(&c->rx)`,
     with a parameter that says `WEAVEC_DROPS`, every borrow that the function
     held of anything of `c`'s types ended, also one of `c->tx`, which the call
     does not reach: that the owners below the parameter are gone was a reason
     to believe nothing of the arguments' types. But the callee's body is
     checked to leave null where it released, so a pointer to the struct finds
     null there and is no stale borrow; only what pointed to what was released
     is. A call that says `WEAVEC_DROPS` is read by its arguments as any other
     is (amendment 167). Test `test/Safe/ownership-drops-beside.c`.
209. **Released if it was found.** A `static` function that looks for its
     argument in a list, takes it out and frees it released it for its callers
     only where its paths were read apart. Read together, the block of `c` was
     still in the list on the path that did not find it, `free(c)` was an error
     of that reading alone, and the summary said that nothing was released:
     `drop(t, c); return c->dead;` was accepted. The release now counts in every
     reading. A function that says with its result whether it released is read
     by that, as before (RFC 0063). Test
     `test/Safe/ownership-released-if-found.c`.
210. **The reading that names the mistake.** Where the paths read apart leave as
     many errors as read together (amendment 123), the reading together was
     reported, and it may say that an owner was moved where it was not: a
     function that took `c` out of its list and forgot `c->q` was told that
     `*at` still owned the block. Of two readings with as many errors, that with
     fewer `owner-moved` ones is reported. And a link that an error said is left
     moved is not lost a second time where its node is released. Test
     `test/Safe/notes-ownership.c`.
211. **An owner that a function of the file fills again** (§3, amendment 169).
     `while (pop(&queue, &job)) { use(&job); free(job.name); }` was an error
     where the loop ends: `pop` puts a name there with one result and leaves the
     struct alone with the other, and with that one `job.name` still held the
     pointer that was freed. A second call and a second `free` in a row were
     accepted, which is a double free if the second call finds the queue empty.
     Amendment 169 has the answer for functions of other files: the compiler
     stores null in the owner right before the call, so that it is null wherever
     the call leaves it alone. The same now holds for a function whose body the
     file has, where the body puts a block there with some results and nothing
     with others, and for the owners in a struct whose address the call is
     given. What a function only reads, or leaves alone with every result, is
     `owner-moved` as before. An element of an array that was reached by an
     index is not cleared: which one gave its block up is not known. Tests
     `test/Safe/ownership-filled-here.c`, `test/Guards/filled-struct.c`.
212. **Swaps** (§5). `swap(&heap[i], &heap[parent])` was `call-alias`: two
     elements reached by an index may be one, and the function changes owners
     through both. A function of the file that does nothing but copy what the
     two parameters point to between them and its own locals, each part to the
     same part (all of it, or the same member), and calls nothing, leaves each
     block in its place where both are the same object. Its two arguments may
     overlap (`lib/Frontend/SafeSwaps.cpp`), unless one may be in a block that
     the other owns: `swap(&n, &n->next)` makes a list that owns itself, and
     stays an error where the type leads to itself and the two are not elements
     of one array. Everything else is an error as
     before, a function that releases what one of them held or that moves one
     member to another among them. Test `test/Safe/ownership-swaps.c`.
213. **What a walker found, and what it is above (§5, amendments 34, 102).**
     Removing a node of a tree with a helper, `struct tree *l =
     take_least(&gone->right); l->left = gone->left; … *root = l; free(gone);`,
     was four errors, for two reasons.

     What the function finds null in a block that it does not name was not kept:
     `while ((*root)->left) root = &(*root)->left;`, then `l = *root; *root =
     l->right;` gives `l` the block, and its caller was told that `l->left` may
     own one. The flow keeps, by the text that reaches them, the owners in such
     blocks that a test found null, that were assigned null, or that a call left
     null whatever it returns, while nothing is stored that they may be: a
     member of another name leaves them, anything else ends them. A local that
     is given what a text starts with has them too, and they are states of its
     owners once it takes the block.

     A local is above another (amendment 102) also where the call is given an
     address in the other's block (`&gone->right`), and where an owner in that
     block is assigned or moved: neither ends a borrow of the place that holds
     the block. That is no longer forgotten at each store. A store of null, or
     in a local, puts nothing below anything; what is read below `gone` holds
     none of the locals above it; a block that a local itself has may
     (`kid->left = gone;`), and is forgotten as before. Test
     `test/Safe/ownership-walkers.c`.
214. **Arms of a `switch`, and an object told its new place.** (2026-12-29) Two
     programs that a reader calls plain were refused. What follows a loop that
     releases the elements of an array was looked for among the statements of a
     block, and in `case ARRAY: for (…) value_free(items[i]); free(items);` the
     loop is a part of the `case`, so that nothing followed it: a statement is
     now taken with the labels on it. And in a heap whose objects know their
     place, `h[i] = h[up]; h[i]->at = i; h[up] = NULL;` told the object its
     place before the old one was cleared: a number that is stored through the
     place that has the block now, and is made of locals, reads nothing of the
     old one. Tests: `test/Safe/ownership-released-in-switch.c`,
     `test/Safe/ownership-moved-object.c`.
215. **A pointer to where the next node goes.** (2026-12-29) `struct node *first
     = NULL; struct node **tail = &first;`, then `*tail = n; tail = &n->next;`
     for each node, is how C builds a list in order. `tail` points to owners, by
     what it is given, and the start did not count as one without an annotation:
     three errors. A local whose address such a pointer is given is an owner too
     (amendment 29), and leaks, is used after its release or is given away twice
     as any owner is. The other way to write the step, `tail = &(*tail)->next;`,
     made a borrow of `*tail`, a place that means another one after the
     assignment, so that nothing ended it: `node_free(first); *tail = n;`
     compiled, and wrote into a block that could be another list's. What `tail`
     is of then is what it pointed below before. Test:
     `test/Safe/ownership-list-start.c`.
216. **Structs that borrow what a parameter owns.** (2026-12-29) A caller reads
     in the body of a function of its file that the pointer it returns is below
     what a parameter owns (amendments 102, 191). It did not for a struct with a
     `WEAVEC_BORROWED` member (`return (struct slice){t->text, t->length};`),
     nor for one that the function fills through another parameter (`out->at =
     t->text;`): the slice was used after `t` was dropped, with no error, and
     the block could be another object's by then. Both are followed as the
     pointer is, through other functions of the file too. A function that other
     files call says so in its declaration, or the definition is `escape`:
     `WEAVEC_LIFETIMEBOUND` (amendment 192) for the struct that is returned,
     `WEAVEC_KEPT_BY(out)` (RFC 0069) for the one that is filled; `weavec fix`
     writes them. A function that returns what a parameter owns on some paths
     and a reference on others (the string that is in the table already, or the
     one that it made) is taken to return a reference, and no store marks that
     one (RFC 0058), so its block could be reused while the caller had it. What
     such a function returns is marked now, as what a function returns that
     keeps the parameter anywhere (`WEAVEC_ESCAPES`) is. Tests
     `test/Safe/ownership-lent-structs-returned.c`, `ownership-fills-another.c`,
     `test/Guards/mixed-results.c`.
217. **An item beside its context** (`call-alias`). (2026-12-29) `split(ld, s)`,
     where `s` is one of the sections that `ld` owns: the call was refused,
     since `ld` leads to `s` and the function changes both. The compiler reads
     the function's body, where it is in the file, and accepts the call if what
     the function does with `s` is unseen by what it does with the others: it
     releases neither that object nor anything below it that it reached in
     another way; it names the owners that it changes there, and copies a whole
     struct of that type, only through `s`; it is given no pointer to one by a
     function of another file; it changes no owner below a third argument that
     is below `s`; and it calls nothing while an owner below a parameter has no
     block. Tests: `test/Safe/ownership-part-beside-whole.c`,
     `ownership-beside-list.c`, `ownership-members-named.c`.
218. **A pointer that is one of several places.** (2026-12-29) `u = s; if (t) u
     = t; free(u->label);`: a pointer that points to one local on one path and
     to another on the next was followed to neither, and a borrow of `t->label`
     outlived the release: a use after free that no rule said. The same held for
     a pointer that is a member of a local struct (`r.of->label`). A borrow's
     state has the places that its pointer may point to now (at most eight, each
     at most eight steps deep, so that a cursor's walk ends), and a release or a
     change through it ends what borrows from any of them; a change of the
     pointer that one of them is, only the borrows whose places it covers, so
     that `at = &(*at)->next` and `n->next = *at; *at = n;` stay right. Test:
     `test/Safe/ownership-one-of-several.c`.
219. **Borrows follow a struct that moves.** (2026-12-29) `list->head = n;` left
     what points into the block of `n` good (amendment 27 and after), and
     `struct box t = *a; *a = *b; *b = t;`, `v->at[v->n++] = b;` and `struct box
     b = {text, n};` did not: a struct that is copied gives each of its owners
     up, and every borrow of what those hold ended. Such a borrow goes to the
     owner that has the block then: to the place, if the function names it, and
     else as if it had been read there. So does what `realloc` leaves alone: a
     borrow of what `v->at[i]` owns, or of `b->name`, is in none of the bytes
     that the `realloc` of `v->at` or of `b` moves. It is in what the result
     owns if there is one, and in what the old pointer owns if there is not.
     What points at an element ends as before. Test:
     `test/Safe/ownership-structs-moved.c`.
220. **Locals whose scope ends.** `const struct item *best = NULL; for (…) {
     struct item it = read(); if (better(&it, best)) best = &it; }`: the block
     that the local is in ends before the function does, and `best` is used
     after it. A run found it (`use-after-scope`), and no rule said so. A borrow
     now knows the locals that it may point into: from their address, from an
     array of theirs, or from a call that returns, or stores, a pointer to a
     member of what it is given. Where the scope of one ends, the borrow does:
     `'best' points to 'it', which is gone: its scope has ended`. A function
     that takes the address of such a local, other than to lend it for a call,
     is followed for it even if it has no owner. A pointer that is assigned
     anew, or only compared with null, is fine, as it is after any other end.

     A function's own storage ends when it returns, so what it returns is asked
     too: `const char *r = none; if (n > 0) r = buf; return r;` is `escape`,
     `'r' may point to local 'buf', and cannot be returned`. (RFC 0041 left a
     pointer that may hold something else as well to the run time, which stops
     only on the path that goes wrong.) It is asked of each arm of a `?:`, and
     after a comparison with the address of the local (`return best == &none ?
     NULL : best;`) the pointer is known not to be that one.

     What a call stores through a pointer that it is given (`find(t, key,
     &found)`) is a borrow as well, of what RFC 0069 amendment 7 says. A
     function of the file may do so with some of its results only, and end what
     was there with all of them. Its summary has the results with which it
     always did (`*out = p;` on every path, or a call that did), and the
     caller's pointer is what was stored with those, and what it was or what was
     stored with the others: `if (add_page(c, n, &p) != 0) return -1;
     p->hits++;` is fine, and `p->hits` where `add_page` failed is
     `stale-borrow`.
221. **Iterators.** `struct iter it = {.table = t}; struct row *r = next(&it);
     table_add(t, …); r->id`: the table's array may have moved, and nothing was
     said, because `r` was read through `it.table`, a `WEAVEC_BORROWED` member,
     and what is read through one is a reference (which the runtime keeps from
     being reused, RFC 0058). The function that made the iterator knows more: it
     gave it `t`. The summary of a function of the file now says which
     parameters' structs refer to what it returns, on every path that returns
     something (`&it->table->rows[i]`, or what a local that was read there leads
     to), and a declaration says it with `WEAVEC_LIFETIMEBOUND`. Where the
     caller's struct is a local one, whose members the rules know, the result is
     then a borrow below what they were given, and it ends where a borrow that
     was read from `t` would. A result that may be the member itself
     (`table_of(&it)`) is as that is.
222. **A chain of assignments empties every place in it.** `e->key = e->value =
     NULL;` right after the two were freed was `owner-slot` for the second one,
     since only the first target of a statement counted. Each assignment of the
     chain now counts, the last one first, as it runs. Test:
     `test/Safe/ownership-emptied-together.c`.
223. **What a function leaves behind it.** `ctx->name = buffer;`, of a local
     array or of a block that the function frees, is right for as long as the
     function runs: what it calls reads the member, and it puts null or the old
     value back. Where it returns with the pointer still there, the member
     points to memory that is gone. The program read the dead object, zeroed
     (RFC 0058), and nothing said so before it ran. The dataflow now keeps, for
     each place that outlives the function (a global, `*out`, a member below a
     parameter or below a local pointer into what one refers to), the local
     whose address was last stored there, or the local that owned the block. At
     a `return`, one that is still there is `escape`: the local is gone, or the
     block was released on the way. An assignment to the place, or to the same
     member by any other name, ends it; so does a call of a function that the
     library table does not know, which may have cleared it: nothing is claimed
     after one. Test: `test/Safe/ownership-left-behind.c`.
224. **The node above the place that a cursor names.** `struct tree **at =
     &gone->right; while ((*at)->left) at = &(*at)->left; struct tree *least =
     *at; *at = least->right;` deletes a node with two children, and every
     borrow below `*root` ended there: `gone`, which borrows from `*root`, could
     not be read again. Amendment 213 follows which local points above a node
     through locals that point to nodes; it now follows a pointer to a link too:
     where one starts from a link of a node's, that node, and what is above it,
     are above what it names, and stay above as it steps down. A borrow of a
     local that is above the place outlives what the place's block becomes. (The
     facts are kept from the start of an assignment to its end: `*at =
     least->right;` moves the block out of `least->right` first.) Three smaller
     cases of the same function: a store of a number (`gone->key = least->key;`)
     says nothing of which links are null; what the last test of a walk said of
     `*at` (its `left` is null) holds of the local that takes the node; and a
     table of lists that grows with `for (e = m->slots[i]; e != NULL; e = next)`
     (amendment 79) may call a function of the file that changes no owner, such
     as the hash. A function whose body is not in the file still needs
     `m->slots[i] = NULL;`. Test: `test/Safe/ownership-tree-delete.c`.
225. **Links that are assigned late.** `*tail = a; a = a->next; tail =
     &(*tail)->next;` merges, splits or copies a list by its links. The node
     that was stored still has its old link, `*tail`, until the next turn, or
     the statement after the loop, assigns it. That was `owner-slot`, or
     `stale-borrow` at the cursor, in loops that C programs are full of. What a
     link holds after its block was taken out matters only if something reads
     it. So the compiler follows the node from there along every path of the
     function (`lib/Frontend/SafeHoles.cpp`), by whatever name the function has
     for its link then: a local that points to the node, a cursor at the link,
     `last->next` of a node or of a local struct that begins the list. If each
     path assigns the link before it reads it, before it calls a function of the
     program, before it releases the node and before it returns, the link counts
     as null at once. A path ends well too where the function does not return
     (`abort()`). Only links are followed, members of a struct that point to
     that struct, and only while no other place that the function can name leads
     to the node; in what is left, the old rules hold.

     What else such functions need:

     - `next = a->next; *tail = a; a->next = NULL;`: `next` borrows from the
       link until it is assigned (amendment 34). If every path assigns the link,
       whatever its name is by then, `next` has the block from where `a` is
       given to another owner. And one local, `next`, may save the link in a
       loop that moves nodes and in one that frees them.

     - A cursor that starts at a local, `tail = &head;`, points into no block.
       Where the paths of a loop meet, a pointer that is not below a node on one
       of them, because it is above it or points to a local, and is above it on
       the other, is not below it: a partition with two cursors.

     - `if (last) last->next = node; else first = node;`, in a loop and after
       one, starts a list or goes on with it; so does the same of two lists that
       are joined, `l->tail->next = from->head`.

     - `tail = first; while (tail->next) tail = tail->next; … rest = at->next;
       at->next = NULL;`: `tail` points where it did, into the block that `rest`
       has now or into what is left. It ends when either does.

     - `cur = l->head; last = l->head;`: `l->head` still holds the pointer that
       `cur` took, for as long as `cur` has that block and no other: reading it
       is reading `cur`. It may be copied or compared.

     - `cur->prev = next;` takes nothing out of a list: `prev` owns nothing.

     Not accepted: a link whose assignment depends on a flag, a node that is
     kept only on some turns, `odd->next = even->next` walks that alternate two
     cursors over one list, and `*pick = cond ? &a : &b` cursors that take from
     one of two lists without assigning the link of the node that is taken.
     Tests: `test/Safe/ownership-links-refilled.c`,
     `test/Guards/links-refilled.c`.
226. **Tables of records.** (2026-12-29) `M *k = t->at[i]; free(k->name);
     free(k); t->at[i] = NULL;` was an error at `free(k->name)`: `k` borrows an
     element, which no rule names, so what `k->name` gave up was forgotten
     before `free(k)`. The rules follow it now:

     - What a member of a lent element gave up is remembered as it is written,
       up to the release of the element, whatever is called in between:
       `endsWithBlock` has said that nothing reads it by then. The same for
       `free(t->at[i]->name); free(t->at[i]);`, for a record that is copied out
       whole (`*to = *k; free(k);`), for releases that are tested (`if (k->name)
       free(k->name);`, `if (k) { … } free(k);`), and past the end of the `if`
       they are in.

     - While `k` is lent by such a place, a statement between the two may not
       name a record of that type by another path: `free(k->a); log(t->at[j]);
       free(k);` reads a pointer to a released block where `i == j`, and is
       `owner-slot`. A parameter may be named: a caller that gives both is
       `call-alias`.

     - An array's elements may be released under a test before the array is:
       `for (…) if (t->at[i]) { free(t->at[i]->name); free(t->at[i]); }
       free(t->at);`, with `continue`, `break` and `else` too. Each statement of
       the turn, in either arm, names this element alone, and the turn steps
       once.

     - An element that is a record itself may be closed over by its address, or
       by a local that was made that address and nothing changed since: `struct
       item *it = &v->at[i]; free(it->name); memmove(&v->at[i], &v->at[i + 1],
       …);`, and cleared by `memset(it, 0, sizeof *it)`. A function of the
       program may release its members, as `free` may.

     - An index that reads memory (`t->kids[*w - 'a']`) names the same element
       further on, unless something in between may change a number of the type
       that it reads: a store of one, a record that may hold one, a call that is
       given a pointer that leads to one. Where it may, the error says to keep
       the index in a local, and has no fix that writes `NULL` beside an
       assignment that is there already.

     An error at the slot is the only one: that the record is released with the
     member in it follows from it. Tests:
     `test/Safe/ownership-element-members.c`, `ownership-index-again.c`.
227. **Trees and cursors.** (2026-12-29) Found by a generator of functions that
     change binary trees, which were run with AddressSanitizer too:

     - A release ends a borrow only if the types say that the block may hold
       what is borrowed: `free(x->text)` ends no pointer to a node, and
       `free(x->left)` ends one to a node below it. A pointer to a slot may
       point to the slot that is stale now, and ends.

     - What a cursor may lead to counts the node that it started at: `b = a;
       while (b->next) b = b->next;` may still be `a`, so a store through `b`
       may change what is known of `a`. The rules remember which roots a cursor
       is certainly below (`at = &(*at)->left;`), and those keep what is known
       of the node itself.

     - An assignment to a member of one type changes no slot of another:
       `(*pp)->text = t;` leaves what is known below `*pp`.

     - `text = a->text; a->text = b->text; if (text) b->text = text;` leaves
       `b->text` with the block that `a->text` has now where `text` was null. It
       is `owner-moved`; a program that did so released the block twice.

     Tests: `test/Safe/ownership-trees.c`.
228. **What a loop gave before it settled.** (2026-12-29) The dataflow joins
     what the paths into a block give, and a loop's paths give more with each
     turn. What the first turn said of a place by one name stayed beside what
     the settled one says by another, so a correct function that takes a node
     out of a list was told that `(*head)->text` may be moved. Where a function
     with a loop has errors, the dataflow is started again from what the ends of
     the loops give, once it settled, and that reading is taken if it leaves
     fewer. It is sound from any start: only a state that no path into its block
     changes any more is reported from.

     - `prev = l; cur = prev->next;` (or `cur = l->next;`) starts a walk with
       one node behind it as `prev = NULL; cur = l->head;` does (amendment 34):
       the list that keeps a first node which is never taken out.

     - `free(cur->text);` may be followed by an `if` whose arms each release
       `cur`: `if (prev) { prev->next = cur->next; free(cur); return; }`.

     - A cursor `at = &n->next;` points into what `n` was borrowed from once `n`
       is given another node or goes out of scope, and not into what `n` has
       next.

     - `next = n->next; free(n); l->next = next;` is still `owner-leak`: the
       note says to store `next` before `n` is released.

     - Where paths meet on which a local borrows two different places, a cursor
       that was made from the local keeps what the local was a borrow of on its
       own path: a walk along `s->sleeping` that moves a node to `s->ready` goes
       on along the first list.

     Tests: `test/Safe/ownership-list-removal.c`, `test/Safe/ownership-trees.c`.
229. **Removals from tables, continued.** (2026-12-29) Found by a second
     generator, which changes the ways C removes an element:

     - `r = a[i]; drop(r); a[i] = a[--n];` left `a[i]` with the released block
       where `i` was the last: the element that moves was cleared before it was
       stored, and not after, as it is where the call names the element itself
       (amendment 136). It is cleared after the store now, in each arm of an
       `if` too.

     - `memmove(&a[i], &a[k + 1], …)` closes the gap at `a[i]` for any `k`, and
       where the released element is one of those that move, its stale pointer
       moved too. The compiler clears that element before the call.

     - `drop(r); last = n - 1; if (i != last) a[i] = a[last]; n = last;` leaves
       the last element for the program to clear, `a[last] = NULL;`, where the
       block was released through a local: there is no read of the element that
       the compiler could clear it after. Without that it is `owner-slot`.

     - Correct forms that were errors compile: a number computed between the two
       (`int last = t->n - 1;`), an `if` whose arms both assign the element, and
       a record that goes to another owner before the last one takes its place
       (`u->at[u->n++] = r; t->at[i] = t->at[--t->n];`).

     - What only sets a number may stand between a move and the statement that
       clears the place it left, or before the move in the arm that makes it:
       `t->at[i] = t->at[last]; t->at[i]->pos = i;`, `t->moves++;`. A number
       that says which element is meant may not.

     - `free(a[i]); memmove(&a[i + 1], &a[i + 2], …); n--;`, and a loop that
       starts behind the gap, are `owner-slot`: the gap stays, and the element
       behind it is lost. The compiler clears an element that leaves its array
       only where the others move up from it.

     - A pointer to an element names it: `Rec *r = &a[i], *l = &a[n - 1]; … if
       (r != l) *r = *l; l->name = NULL;`. A filter in place may walk the
       records that way: `Rec *r = &a[k]; if (is(r)) { free(r->name); continue;
       } a[w++] = *r;`. The compiler clears each record after it was copied, as
       it does for `a[k]`, and a loop after the filter may clear the rest
       (`while (w < n) a[w++] = NULL;`).

     - Where an `if` assigns the released element in one arm and not in the
       other, what follows the `if` may assign it too, and the element that
       moves there is cleared as well. Before, only the first was, and an `i`
       that was the last kept a released block in the table.

     Tests: `test/Safe/ownership-table-removals.c`,
     `test/Safe/ownership-table-filters.c`, `test/Guards/table-remove.c`,
     `test/Guards/table-remove-pointers.c`, `test/Guards/table-filters.c`.
230. **An owner in its own block.** (2026-12-29) `n->next = n;`, and
     `l->head->next = l->head;`, move an owner into the block that it points to.
     Nothing outside owns that block then, and nothing can release it: an
     `owner-leak`, where it was accepted before. The place has to be reached
     from the owner through owners alone: `n->prev->next = n;`, with a `prev`
     that is a reference, stores it elsewhere.

     Test: `test/Safe/ownership-own-block.c`.
231. **A pointer to a node that is then linked.** (2026-12-29) `next = made;
     add_child(at, made); at = next;` was an error where the body of `add_child`
     shows that it stores the block: `made` went on as a borrow of what `at`
     owns (amendment 50), and `next`, which had the same block, was ended with
     the move. It goes on as `made` does, and so does a pointer into the block,
     or below it if the function releases nothing and is given one place to put
     it. Where the function stores the block with some results only, a test of
     the result says so for both.

     - A function that finds the place with a cursor stores the block below what
       the cursor started from, also where the cursor's type does not say that
       it points to owners: `struct node **at = &l->head; while (*at) at =
       &(*at)->next; *at = n;`.

     - A pointer that may be one of several nodes of the list (`k = c ? l->head
       : l->head->next;`) stays after such a call.

     Test: `test/Safe/ownership-node-linked.c`.
232. **A pointer that may be into what is given away beside it.** (2026-12-29)
     `k = c ? n : NULL; add(k, n);`: the call gives `n` away, and `k` may point
     to the same block, which the callee may release before it reads it through
     `k`. It was `owner-moved` only where `k` was `n`, or below it, on every
     path. Test: `test/Safe/ownership-given-beside.c`.
233. **One object, given twice.** (2026-12-29) `big_add(&a, &a, &b)` was
     `call-alias` wherever the callee changes what the first owns. If the callee
     is a function of the file, its body is read again with both parameters as
     one object: what it read through the one ends where it changes the other.
     If nothing it then does is an error, neither is the call; if something is,
     the error is still at the call, and its note says what goes wrong in the
     callee ("in 'add', where both are one object, …"). A comparison of the two
     in the callee (`if (to == from) return;`) is taken as true there. The same
     is asked of two arguments that may be one object and of which neither may
     own the other. Tests: `test/Safe/ownership-one-object-twice.c`,
     `ownership-one-object-compared.c`, `ownership-one-element-twice.c`.
234. **A place that is filled again after a call that is given text.**
     (2026-12-29) `free(it->name); it->name = dup_text(new_name, n);` in one
     function: a released place may be filled again where nothing between can
     read it, and a call of another file's function may. One
     that is given only numbers and text (a `const char *` that is not into the
     block) gets no way to the place from its caller; it may still have one of
     its own (a global). The compiler stores null in the place before the call,
     as RFC 0062 §5 does, so that such a function finds null there. Test:
     `test/Guards/slot-emptied-for-calls.c`.
235. **What a second pointer leads to.** (2026-12-29) `struct vec *v = b->v;
     const int *q = v->at; clear(b->v); use(*q);`: the borrow `q` was read
     through `v`, a pointer that was itself read from the place that the call is
     given. It ended only for calls that were given `v`, or what owns what `v`
     points to. It ends too where the call is given a pointer that is known to
     lead to what `v` does. Where it only may, the compiler says nothing, and
     RFC 0062 holds the block when the program runs. Tests:
     `test/Safe/ownership-through-a-second.c`,
     `ownership-two-that-may-be-one.c`.
236. **Places given as sums.** (2026-12-29) A function whose only owners were
     behind arguments such as `p->vecs + i`, or `c ? a : b`, was not read at
     all, as one that touches none. Test: `test/Safe/ownership-sums-given.c`.
237. **An owner taken out of the block that is replaced.** (2026-12-29)
     `e->child = n->edges[0].child; free(n->edges[0].label); free(n->edges);
     free(n);`, where `n` is `e->child`: what a tree does when a node has one
     child left. The assignment replaced the block of `n` while an array that
     this owns still had the new one. It is accepted where what is assigned was
     read from that array: the block that was in the place is then the local's,
     with everything that points into it, and the element is one that was taken
     out. Tests: `test/Safe/ownership-child-taken.c`,
     `ownership-first-element-taken.c`, `ownership-first-pointer-taken.c`.

     It also means that a stale use of what pointed into the old block is now
     said to be after the release, where it is one, and not after the
     assignment.
238. **Leaks of a table of owners.** (2026-12-29) `free(v->names);` where
     `names` is a `char *WEAVEC_OWNED *` and no loop released its elements was
     silent (the drawback "leaks through elements are still silent"), and is
     `owner-leak`: "the elements of 'v->names' may still own blocks when
     'v->names' is released". An array of structs with owners was already asked. A release of one element, in a loop or not, answers it:
     the rules do not count. Test: `test/Safe/ownership-names-released.c`.
239. **Elements of an array that is a member.** (2026-12-29) `free(n->kids[0]);
     free(n->kids[1]); free(n);`: each was to be cleared (`owner-slot`), since
     the rules knew only that some element of `kids` was released. An element
     that a constant names is a place of its own here: it need not be cleared if
     its block goes next, unless something may read it before (an element that a
     variable names, a loop, a pointer to the array). And `n->kids[i]` is not
     taken for `n->name`, two members of one object. Tests:
     `test/Safe/ownership-array-members-end.c`,
     `ownership-members-of-one-type.c`.
240. **A test after the scope.** (2026-12-29) `struct node *last; { struct node
     *made = make(); append(l, made); last = made; } if (last) remove_node(l,
     last); return last->v;` was accepted. The flow knew `last` as a copy of
     `made` (amendment 121), and a test of the one says what the other holds;
     `made` was gone, a local that is gone owns nothing, and so the branch in
     which `last` is not null was taken to be one that never runs, with
     everything in it. What the flow says of a local ends with its scope, and
     copies of it stay copies of each other. A generated program found it. Test:
     `test/Safe/ownership-kept-past-the-scope.c`.
241. **What a returned block was made of.** (2026-12-29) `struct expr *e =
     binary('+', left, right); left->parent = e;`, where the body of `binary`
     stores `left` in the block that it returns: `left` was moved, and a use of
     it was `owner-moved`. Amendment 50 follows a block that a call stores below
     one of its arguments, and does so for the result too: the local is a borrow
     of the place that the result was assigned to, `e`, from then on, as after
     `e->left = left;`, and so is what pointed into its block, if the call
     releases nothing. `return l;`, a call of another such function, and
     `push(list, binary(op, l, r))` are followed. If the function may release
     the block and return null, the local may be used where a test has shown
     that the result is not null, and the error elsewhere says so.

     A parameter of a function that returns an owner may be declared
     `WEAVEC_OWNED WEAVEC_ESCAPES` (amendment 100): its block is then below
     another argument, or below what is returned, whenever that is not null.
     (With a result of null, nothing is said of it, in every such function: a
     caller tests the result first.) The file that defines the function is
     checked for it, and `weavec fix` writes it where that file shows it. Not
     followed: a block that two assignments moved within the new one. (Where in
     the new block it is: amendment 242.) Tests:
     `test/Safe/ownership-made-of.c`, `ownership-made-of-wrong.c`,
     `ownership-made-of-inside.c`, `ownership-made-of-declared.c`.
242. **Where in the block it is.** (2026-12-29) After amendment 241, `m` was
     somewhere below `w = pair(m, k)`, and `w->next = NULL;` or `cut(m)` ended
     it. The summary of `pair` now has the member of the new block that holds
     each parameter, if that is the same on every path, and the caller reads the
     call as the assignment `w->first = m`: with that it follows each block as
     if the function had been written out, and a change of another member ends
     nothing. A result that is the parameter itself (`return n;`) makes the two
     locals names of one block. Where the place is not known, `m` is below `w`
     and no name of `*w`, which it was (a use of a released block was accepted
     in `drop(w->kids); m->v`). Test: `test/Safe/ownership-made-where.c`.
243. **What may be the node that is taken out.** (2026-12-29) `first = l->head;
     list_remove(l, n); first->v`, where `list_remove` takes `n` out of the list
     and frees it: `n` may be the first node, and the use was accepted (a trap
     in the checked build, the block's own bytes in a fast one). After such a
     call every borrow of a place that holds a pointer to such a node is ended,
     as one of what a node owns is (amendment 70), unless it cannot be `n`: it
     is above `n` (`n = first->next`), in another list as the places say, or a
     test found the two different (`if (first != n)`), neither has another value
     since, and the function releases no node that `n` led to. The members of a
     node that a function empties before it releases it are recorded for that. A
     function that gives its parameter to a call which stores it below what it
     returns, and returns that or a call that is given it (`N *a = wrap(n);
     return wrap(a);`), keeps its parameter below its result (`WEAVEC_ESCAPES`
     on an owner: amendment 241). Tests: `test/Safe/ownership-node-taken-out.c`,
     `ownership-made-of-made.c`.
244. **What was after a node that is taken out with all below it.** (2026-12-29)
     `next = n->next; list_remove(l, n); n = next;`, the way C walks a list from
     which it removes: amendment 141 followed it where the function releases one
     node, and not where a node owns others of its type (`free_tree(n->kids)`),
     because by the types those could be `next`. A function *passes a link on*
     if all that its body does with `n->next` is to test it, to store it in
     another place (at once, or from a local that has nothing else) and to
     assign null to it, stores no other node in a link of that name, and gives
     `n` only to what takes it or reads it. What the link had when the function
     was called is then where the node was, and no pointer reached through `n`
     that the function releases is that one: only what it reached otherwise, by
     the types, may be. What a function with one pointer and no global or result
     to take others from releases was reached through that pointer, however it
     walks (`while (n) { next = n->next; free(n); n = next; }`). A borrow whose
     owner another pointer names (amendment 235) is asked for as every other is:
     whether the call releases it. Test:
     `test/Safe/ownership-links-passed-on.c`.
245. **What a call leaves alone, above a node and beside it.** (2026-12-29)
     Amendment 243 took a local that is *above* a node (that the node was
     reached from through a link) to outlast its release. Four things were not
     known. (a) A local that is null on every path but the one that gives it a
     node (`best = NULL; while (n) { if (…) best = n; n = n->next; }`) is above
     what `n` goes to, for null is no node. (b) Two locals that may point into
     one block (`k = j;`, `T **p = &n->next;`, `int *v = &n->v;`, or two that
     were read from one place) are *level*: neither outlasts the other, whatever
     is above whom, until a comparison says that they are two. Where that was
     not asked, `if (c) j = k; list_remove(l, k); j->v` was accepted. (c) A
     copy, `n = next;`, is above what `next` was, and where a call puts `next`
     in the place of the node that it took out, `next` is below what the node
     was below. (d) A place that is named through a local (`n->kids`, where `n`
     is `l->head`) is below what the local is below, and a call that changes
     only what it names there (`clear_children(n)`) leaves what points to other
     members of `n`'s block. Test: `test/Safe/ownership-beside-a-node.c`.
246. **A node that was found, and is then taken out.** (2026-12-29) `best =
     l->head; while (n) …; while (*p != best) p = &(*p)->next; *p = best->next;
     best->next = NULL; free_node(best);`: a local that is compared with `*p`
     and whose link is then stored there is a node that the function takes out
     (amendment 70), wherever it was read from, and so borrows until then; so
     does each local that it was copied from or to. What was saved of its link
     (amendment 150) is where the node was, no matter that the saving local may
     own. A function that takes a node out may return it, `T *t = detach(l,
     n);`: `n` then points to what `t` has, where every path returns it, and is
     followed from there. It was taken to stay where it was, so that a use of
     `n` after `free_node(t)` was accepted. A link that such a function passes
     on (amendment 244) stays, too: `next = n->next; t = detach(l, n);`. Not
     followed: a function that returns the node by another name, `t = *p; *p =
     t->next; return t;`, for which `next` ends. Test:
     `test/Safe/ownership-found-and-taken.c`.
247. **What may be a node that a call returns.** (2026-12-29) `k = l->head; t =
     detach(l, n);`: `k` may be `n`. After amendment 243 it ended there. Where
     the body of `detach` shows that it returns `n` on every path and releases
     nothing, `k` points into the list or to what `t` has, and ends when `t` is
     released. And a node that was found in the list of one parameter is not in
     the list of another, `a->head` and `b->head`: where the caller gives one
     list as both, the block waits for a sweep (RFC 0062). Test:
     `test/Safe/ownership-found-and-taken.c`.
248. **Elements that a function gives to its caller.** (2026-12-29) `return
     v->at[--v->n];`, or the same through a local, was not among the owners that
     a function changes (amendment 39), nor was what it stores in another place
     (`o->at[o->n++] = v->at[--v->n];`): only assignments, copies of structs and
     what calls take were. So `p = v->at[v->n - 1]; free(pop(v)); p->count` was
     accepted where the file shows `pop`, and `while (v->n > 0) free(pop(v));
     free(v->at);` was an error of amendment 238. Both are changes now. A count
     that a statement of the loop lowers, `v->n--; free(v->at[v->n]);`, is
     lowered as one in the index is (amendment 136), so that the array may be
     released after the loop. Test: `test/Safe/ownership-popped-elements.c`.
249. **What a call takes over, beside what a pointer refers to.** (2026-12-29)
     `p = v->at[0]; push(v, x); p->count`: after the call `p` was also a borrow
     of `x`, which `push` took, and ended with it. A block that a function takes
     over is below its other arguments then, or gone: `p` is below those as
     before. Where the function may release the block (`if (full(v)) free(x);`),
     its type said that `p` may point to it. It does not: nothing but the
     caller's local pointed to the block, unless the function stored something
     in it first (`x->next = v->head; v->head = NULL; free(x);`), through a
     local that points into it as well. What the function releases of its other
     arguments counts as before. Test: `test/Safe/ownership-taken-beside.c`.
250. **The address of an owner that a function changes.** (2026-12-29) `p =
     head; push(&head, n); p->v`: a function that is given the address of an
     owner ended every borrow below it, as if it had released the block. It is
     now read as one that is given the struct (amendment 135): where its body,
     which the unit has, releases nothing that `p` may point to, `p` stays. And
     what a function stores through a local of the type `T **` (`p = &l->head;
     while (*p) p = &(*p)->next; *p = n;`) was not among what it changes, so
     that `l->head`, null before, was null after the call too, and `l->head =
     other;` lost a list with no error. It may hold a block then. Test:
     `test/Safe/ownership-pushed-before.c`.
251. **A part of a node that a call stores.** (2026-12-29) `s = n->name; push(v,
     n); s[0]`: amendment 231 follows `s` below `v` where the call releases
     nothing, which a table that grows does (`realloc`). It is enough that the
     call releases nothing that `s` may point to, by the types. The part may
     also leave the node on the way, to a global of the program or in what the
     call returns (`t = n->name; n->name = NULL; push(v, n); return t;`): `s`
     followed the node then, and was accepted after `free(t)`, where the call
     released nothing. It ends there now. Test:
     `test/Safe/ownership-parts-pushed.c`.
252. **The array of a table that is replaced.** (2026-12-29) `the = intern(&t,
     text, n); … s = intern(&t, text, n); if (s == the)`, where `intern` may
     grow the table: a new array is made, the nodes move over to it, and
     `free(t->slots)` releases the old one. By amendment 180 a release may be of
     a larger object than its type says, which the released one begins
     (`free(&r->base)`), and a node begins with a pointer to a node, so the
     release of an array of pointers was taken for one of a node, and each
     borrow ended. A block that is released through a pointer to pointers is an
     array of pointers: a struct's first member that is one owns no block at its
     own address. Test: `test/Safe/ownership-table-replaced.c`.
253. **An index that a function computes.** (2026-12-29) `e->next =
     t->slots[slot(key)]; t->slots[slot(key)] = e;`: the two name one place if
     `slot` gives the same number twice, and it was not known to. It does if the
     file has the function, and all that its body reads is its parameters, its
     own locals and constants, each of them a number, and it calls only such
     functions. Its arguments are the same if nothing between the two may change
     what they read, as for an index that is written out. A function that reads
     a global, a `static` local or memory is as before: the index goes into a
     local. Test: `test/Safe/ownership-computed-index.c`.
254. **Declarations in the order of the source.** (2026-12-30) The flow kept its
     places and variables in maps ordered by address, and some rules take the
     first that fits: which of two locals that hold a block took it when the
     place was assigned depended on where the compiler had allocated them. One
     test had one error on Linux and another on macOS. They are ordered by where
     they are declared now (`lib/Frontend/DeclOrder.h`), and so are the maps of
     the other rules, and the sets of types, by which an error says what a
     function releases. The tests' programs give the same errors under an
     allocator that places blocks at random.
255. **What a local struct leads to.** (2026-12-30) `struct context c = {text,
     0}; clear(c.text); return *at;`, where `at` points into what `text` owns,
     was accepted, and so was `run(&c)`: what a call is given by a member of a
     local struct counted as a pointer from nowhere, which RFC 0062 holds when
     the program runs. The flow knows what the `WEAVEC_BORROWED` members of a
     local struct hold (amendment 21), so such an argument reaches that now. A
     call that is given the struct, by its address or by value, may change what
     each member that is not to `const` leads to: by its body where the file has
     it, by the types of what it may release otherwise. What the struct's own
     members hold it leaves good. Test `test/Safe/ownership-through-a-struct.c`.
256. **What a node may be given to while a link of it was moved, and struct
     literals.** Three forms of an undo list that were errors.

     `e->undo = c->next; apply(e, c); c->next = e->redo; e->redo = c;`: a struct
     is not passed while an owner in it is moved, unless
     the function is one of the file whose body, and the functions that it gives
     the struct to, do not reach that member: it stays moved, and has to be
     assigned after the call as before.

     `struct change **from = undo ? &e->undo : &e->redo, **to = undo ? &e->redo
     : &e->undo;`: where every place that a pointer may point to has a name
     (amendment 218), and those of another pointer have too, replacing what the
     first points to ends the second only if one of its places is in a block
     that one of the first's owns.

     `*c = (struct change){text, c->next};` moves the blocks of the locals that
     it names, which then point into what the struct owns, as after `c->text =
     text;` (amendment 24): `strlen(text)` is good after it, and `free(text)` is
     not. So a function that stores what it was given in this way keeps it
     (amendment 50).

     Test: `test/Safe/ownership-left-alone.c`,
     `test/Safe/ownership-literal-givers.c`, `test/Convert/undo-redo.c`.
257. **A link that was moved, and a node whose function returns it.** What a
     program that frees a tree or splits a list needs.

     `next = c->next; node_free(c);`: where `node_free` compares `c->next` with
     null (amendments 117 and 152), because another of its callers gives it a
     node of which nothing is known, the comparison found the link that this
     caller had moved out, and the program stopped, though it was right. The
     compiler now stores null in the link before the call (`clearLinks`, with
     the marker `__weavec.taken`). So it does before `push(&done, c)`, which
     assigns `c->next` before it reads it, where the rules asked for `c->next =
     NULL;`. A function that reads the link first, or that another file has,
     keeps the error. That a function starts a link of its parameter by giving
     the parameter to another one is known to its callers.

     `node_free(f->root)`, of a tree whose nodes are in lists: `root->sibling`
     is a link of which the caller knows nothing. If the function dealt with
     another link of the node (`n->child`), the call is no error, and the
     release compares the link with null, as of the last node of a list
     (`releasesOthers`, `OwnerSummaries::Taken::among`).

     `detach(n);`, where `detach` takes `n` out of its list and returns it,
     leaves the block to `n` if the caller does not use the result
     (`leavesArgument`): before, the result was a block with no owner.

     Tests: `test/Safe/ownership-moved-link.c`,
     `test/Safe/ownership-taken-out-again.c`,
     `test/Guards/moved-link-cleared.c`, `test/Convert/memory-files.c`.
258. **Between the move out of `*at` and its assignment.** `n->sibling = *at;
     n->parent = dir; *at = n;`, where `at` walked along the links, was an error
     if a statement stood between the two (amendment 29 allowed it for members
     and elements). The slot is a place that may have other names, so what
     stands between may name no owner of the slot's type, in any struct, nor a
     struct that owns, nor `at`. Test: `test/Safe/ownership-slot-refilled.c`.
259. **A place refilled with what its block owned (amendment 34).** `top =
     h->root; h->root = join(top->left, top->right); free(top);` is how a heap,
     a treap or a binary tree loses its root, and `remove_node` a node. `top`
     took the block of `h->root` only where the call was given nothing to keep,
     as what it returns might own that block. It cannot where each argument that
     the call takes is null, a call's result, or an owner that the function
     names and that is not the block itself nor what holds it: such an argument
     has given up what it had, and nothing in it owns what owned it. `h->root =
     wrap(h->root);` still takes the block, so that `free(top);` after it is an
     error. Tests `test/Safe/ownership-joined-children.c`,
     `test/Convert/pairing-heap.c`.
260. **A node that comes back, and two at a time.** What a pairing heap does.

     `m = meld(a, b); m->next = pairs;`: what a function of the file returns,
     its body says, not that a link of it is null (amendment 49), and the second
     statement was an `owner-leak`. `meld` returns one of the nodes that it was
     given, and does not name its `next`: whether that is null is for its
     callers to know. Where the node that a function returns only ever holds
     what its owned parameters held (`holdsGiven`: each value that it, and each
     local it is given, is assigned is another such one or null), and it knows
     nothing of a link there, the link is unknown to the caller too
     (`OwnerSummary::passes`), who compares it with null when the program runs,
     as after a call of a function of another file. A function that returns a
     list that it built or took out of a struct is as before.

     `b = a->next; rest = b->next; a->next = NULL; b->next = NULL;` takes two
     nodes off a list. When `b` took the block of `a->next`, `rest` forgot that
     it was read from `b->next`, and the other order of the two stores was the
     only one accepted. A local keeps the slot it was read from if that is in
     the block that another takes, whether it is written from the place
     (`a->next->next`), from the local that takes the block, or from another
     that points below it (`takeInto`). Tests
     `test/Safe/ownership-given-back.c`, `test/Guards/link-given-back.c`,
     `test/Convert/pairing-heap.c`.
261. **Arguments that overlap: the function's body is asked.** `deliver(bus,
     session)`, where the session is one of the bus's, was `call-alias` unless
     one of several rules about the callee said that it is fine: that it touches
     other members (amendment 103), or changes the part only through its own
     parameter (amendment 217). They looked at which members the body names, not
     at when, so they refused functions that are right and allowed one that is
     not (`int *items = l->items; free(m->lists[0].items); …; items[0]`, for
     `f(m, &m->lists[k])`).

     A function whose body is in the file is now read once more with the one
     parameter a borrow of what the other leads to, from its first statement. If
     the rules say nothing of it then, the call is right however the two
     overlap: nothing that the body keeps across a release is what the release
     may end. The answer is kept for each function and pair of parameters. A
     function that calls itself, or another that calls it, with the two is taken
     to be right while it is asked, as amendment 137 does, and an answer that
     rests on that is not kept until the question it rests on has its own.

     - Where the types allow either to be within the other, both are asked;
       where they are of one type, so is what amendment 233 asks (they are one
       object).
     - If the body is wrong for some place, it is asked again for the places
       that the caller knows: `item *i = x->a; rename(x, i);` is right where
       `rename` keeps something of `x->b`. The places are paths from what the
       outer argument points to, exact or below.
     - Numbers and texts in a block that the other argument owns are asked about
       in the same way: `set_name(t, t->name)` is right if `set_name` copies the
       text before it releases the old one.
     - Where the compiler would clear a place for the body (amendments 136 and
       257) only when it is read so, it is not right: the function is made once.

     Amendment 217's rule is gone, and amendment 103's is asked only for numbers
     and texts. What a function of another file gives back is what its
     declaration says: a pointer into what it was given is
     `WEAVEC_LIFETIMEBOUND`.

     In the same place, `f(x, y->a)` where `y` walks through what `x` owns was
     taken to be apart from `x`; it is where `y` may be. Tests:
     `test/Safe/ownership-overlapping-arguments.c`,
     `ownership-overlapping-places.c`, `ownership-overlapping-text.c`.
262. **What a function that is given to a pointer lacks.** Where the type of the
     pointer says `WEAVEC_OWNED` of a parameter or of the result and the
     function does not, the error had only the advice to declare the same in
     both. It proposes the annotation on the function now. If the function's
     body does not agree (it returns a static buffer), the error that follows
     withdraws it. The other way round, the fix was on the pointer's type
     already (amendment 23). Test: `test/Driver/safe-fix-functions-given.c`.
263. **What is null below an owner, across a call.** A call that is given a
     struct may change what the struct owns, and what a function leaves in the
     owners of its parameter is known from its body (amendment 26), for the
     owners of the struct itself. What a block that it owns has (`a.obj->next`)
     was taken for unknown after each call, so that a program whose `assemble`
     makes an object, gives `&a` to the function for each line and frees the
     object after an error was told that `next` may own a block, though nothing
     it calls ever assigns that. An owner that was null and is in a block that
     the struct owns now stays null across a call where neither the function nor
     any function of the file that it runs assigns, by its name, a member on the
     way to it, takes the address of one or stores a whole struct that has one,
     and all that they run is seen: a function of another file, or one that a
     pointer names, may do anything. Test: `test/Safe/ownership-null-below.c`.
264. **A node that goes in front of another through its link back.** `n->next =
     at; n->prev = at->prev; if (at->prev) at->prev->next = n; else l->head = n;
     at->prev = n;` is how every doubly linked list and every tree with links to
     its parent and siblings inserts, and it was an error: `at` is a borrow, and
     nothing said where its block came from. The two statements say it together:
     the place that `n` goes to is the one that held `at`. The checker finds the
     pair in one list of statements: a link of a local or a parameter `n` that
     is given another one, `at`, whose link back the function reads somewhere,
     and, before or after it, one statement in which each way stores `n` once in
     an owner that is no local and no link of `n` or `at`. Between the two there
     is no call, no `return`, no loop, and no assignment of `n` or `at`. Where
     the link comes first, it has the block from there on, and the store takes
     it out of the place; where it comes last, the store takes the block out for
     `at`, as amendment 70 does, and the link is given it. The compiler compares
     the place with `at` when the program runs, with that amendment's report
     (`owner-leak`: "'at' is taken out of 'l->head', which owns another block"),
     so that a wrong `at` stops there. What the block of the place gave up
     before (`free(l->head->name);`) goes with it. Where `at` is an owner
     itself, the place has to be empty, which amendment 153 compares. Tests:
     `test/Safe/ownership-insert-before.c`, `test/Guards/insert-before.c`,
     `test/Convert/html-document.c`.
265. **What stands between `n->next = p->next;` and `p->next = n;`.** Until the
     second assignment two links lead to one block. That harms nothing while
     nothing is released: `if (n->next) n->next->prev = n;` and `if (p->next)
     p->next->prev = n;` between them are what a doubly linked list does there.
     They were errors after a loop that walked `p` to its place, as the same
     member was named. Now the statements between may name the slot as it is
     written, and the link that was given its block, as long as nothing was
     called since; any other expression that names that member is an error
     still, and so is a slot that has other names (`*at`). Test:
     `test/Safe/ownership-insert-after.c`.
266. **What a call stores is of a type.** A function that may release what it is
     given, and otherwise stores it (`post(bank, txn)`), was followed since
     amendment 249 only where it stores nothing else. It may store anything that
     can neither be nor own what the caller's borrow points to: the types of
     what it stores, and of what those own, say so. So a table of pointers may
     grow in it (`history = realloc(history, …)`), and a borrow of another
     transaction stays; one into the table ends. What a function of another file
     stores, or one that the compiler has no body of, is of any type. Test:
     `ownership-stored-or-released.c`; `test/Convert/account-books.c`.
267. **A return under the test that tells the last from the first.** `top =
     a[0]; last = a[--n]; if (n == 0) return top;` takes the only element out
     twice, by name; amendment 229 read it where the rest of the function was no
     loop. The test alone decides it: under it, the two locals have one block,
     which is given away once, and `last` has none. It is so for the first
     element, compared with no elements left, and for nothing else: `n == 1`,
     `a[1]` or a count that was assigned in between stays an error. Tests:
     `ownership-heap-pop.c`, `test/Guards/heap-pop.c`;
     `test/Convert/network-events.c`.
268. **The address of an owner, beside the object that the owner is in.**
     `insert(&tree, &tree.root, key)` gives a function an object and the place
     of an owner in it. Amendment 217 asks the body of the function where two
     arguments overlap; it did not ask here, because one argument is the address
     of an owner. It does now: the body is read again with the place somewhere
     in the object, and it is right if it finds nothing that it does not find
     where they are apart, and relies on no comparison when the program runs
     that is not made there. So a recursive `insert` or `erase` compiles, which
     passes `&(*at)->left` beside the tree on, and a function that releases
     `*at` and then reads what it took from the object before is `call-alias`.
     Test: `ownership-place-beside-its-object.c`.
269. **Each value of a `?:` is what it was in its own arm.** `Value *v = found ?
     found->value : add(t, key);` was `stale-borrow`: `add` changes the table,
     and the first value was read as if that had happened before. An owner that
     is stored was given from its arm already (amendment 114); now what a local
     borrows is too. What another local borrowed before the `?:` still ends
     where one arm changes its owner. Test: `ownership-each-arm.c`.
270. **A null pointer is a constant that decides what runs.** Amendment 178
     leaves out of a function's summary what does not run for a call that gives
     it the number 0. It does the same for a null pointer: `reset(t, NULL)` does
     not run what stands under `if (p)`, and `realloc(p, n)` releases nothing in
     a function that is given null for `p` and assigns it only the result. So
     `grow(NULL, size)`, the program's way to allocate, does not end what a
     caller holds. A parameter that is assigned, or whose address is taken, is
     no constant. Test: `ownership-null-given.c`.
271. **A struct that is stored through what a call returns.** `*slot(t, key) =
     value;` is `s = slot(t, key); *s = value;`, as `slot(t, key)->text = s;`
     was by amendment 127. It was `owner-path`: nothing said what owns the
     place. Test: `ownership-stored-through-result.c`.
272. **The address of either of two owners.** `clear(k ? &a : &b)` may have
     changed the one or the other. Nothing was taken to change: a borrow of the
     block of `a` was used after `clear` had released it, and the error was seen
     only when the program ran. Now the call does to each what it would do to
     that one alone, and what follows is what both leave. Which of them it was
     is not known, so that filling one that may hold a block (`for (i = 0; i <
     2; i++) make(i == 0 ? &a : &b);`) is no leak, unless it surely holds one. A
     local whose address is given so is an owner without an annotation, as one
     is that is given alone. Test: `ownership-address-of-either.c`.
273. **Tests of what a call filled.** A test that a function makes twice tells
     its paths apart (amendment 123), and an answer about a local whose address
     was taken anywhere held only until the next store or call. If the address
     is only given to calls that do not keep it (`open(&file)`), those calls
     change the local and nothing else does: `if (ok) p->a = n; log(); if (!ok)
     free(n);` compiles after `look(&ok)`. Test:
     `ownership-paths-by-out-parameters.c`.
274. **Functions of the library that the table has no row for.** The table has a
     row for each function through which a pointer crosses (RFC 0057);
     `toupper`, `rand` and `floor` have none. A function that called one was
     taken to change what any function of the program may, but for what it
     releases. Now a function that a header of the system declares, that is
     given numbers only and returns a number or nothing, changes, stores and
     releases nothing. On macOS each test of `<ctype.h>` is an inline function
     that calls such a one, so that a program with `isspace` in it had an
     `owner-leak` there that it had not on Linux. Tests:
     `ownership-library-numbers.c`, `test/Convert/assembler.c`.
275. **A subtree that takes the place of a node.** A node with a pointer to its
     parent leaves a tree when what is below it goes where it was: `if
     (!u->parent) t->root = v; else if (u == u->parent->left) u->parent->left =
     v; else u->parent->right = v;`. An `if` of which every way has one store of
     the same `v`, or of null, each to an owner, and of which one test compares
     the place that a way stores to with the node, takes the node out: the
     compiler compares each place with the node when the program runs (amendment
     70), and stops a tree whose pointers to the parent are wrong. The same
     holds of a helper, `transplant(t, u, v)`, whose caller has the node then,
     with the links that it had before the call; `v`, if it was borrowed from
     below the node, is not any more. A link that is given from one node to
     another that was taken out, `y->left = z->left;`, takes nothing out:
     `y->left` is compared with null. For all this a local that takes a block
     out of a place borrows it until the block is given up, if that reading
     leaves no error (amendments 34 and 38 end the borrow sooner, and their
     errors are kept otherwise), and an argument that is one of two places (`c =
     z->left ? z->left : z->right; transplant(t, z, c);`) is each of them.
     Tests: `ownership-transplant.c`, `test/Guards/transplant.c`.
276. **A copy has the answer of what it copies.** In `if (z->left && z->right)
     return; c = z->left; if (!c) c = z->right;` the function tests `z->left`
     and then `c`, which is the same pointer. A test of a local takes the answer
     that was known of the place it was assigned from (amendment 123), so that
     `z->right` is null where `c` was not. A loop over a list which never ran,
     by the node before that is still null, is known by the same: `prev = NULL,
     cur = l->head; while (cur && …) { prev = cur; …`, where the program asks
     for `prev` afterwards. Tests: `ownership-transplant.c`,
     `ownership-plain.c`.
277. **A place that is assigned to itself.** `p = r->name; r->name = r->name;`
     was read as the replacement of what `r->name` held, whose block `p` has
     then (amendment 31), and where nothing names `r` (an element of a table),
     `r->tag = p;` made two owners of one block, which stopped the program when
     it released both. The assignment leaves the block where it is, and `p`
     borrows it still. Test: `ownership-assigned-to-itself.c`.
278. **One of two owners as an argument.** `put(t, z, z->left ? z->left :
     z->right);` gives the function the block of one of two places. The call is
     read once for each arm of the `?:`, as if the function said `if (z->left)
     put(t, z, z->left); else put(t, z, z->right);`, and the paths join after
     it. In `z->left ? z->left : …` the arm that is taken was compared with
     null: what is there is a block. Tests: `ownership-picked-child.c`,
     `test/Guards/picked-child.c`.
279. **Which child was picked, and a node with several names.** `c = z->left; if
     (!c) c = z->right;` or `if (z->left) c = z->left; else c = z->right;`
     leaves `c` with the block of one of two places, and the paths that lead to
     its use are kept apart by where `c` came from, as those of a flag are
     (amendment 123), if the function is right when they are and is not when
     they are joined. A local that borrows a place until it is given up
     (amendment 275) borrows the place that its own path read. A parameter that
     the function assigns, `if (z->left && z->right) { y = least(z->right);
     z->key = y->key; z = y; }`, is taken out of its place as another is, and
     released. A link of the node that was moved under another name of it, `y =
     z; put(t, y, y->left); free(y);`, is no place any more when the node is
     released. In return, a release ends more. What was assigned from the node,
     or into it (`y = z; k = &z->key;`), points into the block that the release
     ends. A parameter that points to the block is not used after it, and nor is
     what a caller gave for the parameter: the function is known to release its
     argument, whatever name it had there. Such errors were found only where the
     released pointer was the one that was used. A function whose nodes are read
     as borrowed until they are given up reports the errors of that reading if
     it leaves one error only, and the other says of what the function takes out
     that it is no owner. Tests: `ownership-picked-child.c`,
     `ownership-picked-child-errors.c`, `ownership-released-argument.c`,
     `test/Guards/picked-child.c`.
280. **A link that is null where another is not.** `if (z->left && z->right)
     return; put(t, z, z->left ? z->left : z->right); free(z);` releases a node
     whose link that was not given is null, because the function tested the two
     together; where it tests them apart from the choice, or in a caller, no
     path shows it. What is known of two links of one node, that one is null
     wherever the other is not, is kept with their states and joined with them.
     Where the function does not show it, and the node is released after one of
     its links was given away, the compiler compares the other with null when
     the program runs, as it does a link whose state is not known (amendment
     117): a program that loses a subtree stops with `owner-leak`, at the
     release. A link that the function never read is an error when it compiles,
     as before. Tests: `ownership-picked-child.c`, `test/Guards/picked-child.c`.
281. **The deletion that textbooks have.** `y = least(z->right); x = y->right;
     if (y->up != z) { put(t, y, y->right); y->right = z->right; y->right->up =
     y; } put(t, z, y); y->left = z->left; y->left->up = y; free(z);`, with what
     the function does next to `x` or to the parent of `y`, compiles as it is
     written. It needed the following.

     - A local that is found by a walk from a child, `least(z->right)`, is below
       that child: a test `y->up == z`, or `y == z->right`, says that it is the
       child itself, for `y` and for every local that has the same pointer.

     - `y = z;` makes `y` a name of the node, until it is given something else
       (`y = least(z->right)`): whether a use of `y` may still be one of the
       node is asked of the values it was given last on the ways that lead
       there. A member that the node gave up may not be read by any name.

     - A call that takes the node out of its place, stores what it was given
       there and releases nothing (`put(t, z, y)`) leaves no other way to the
       node: what the function reads through others afterwards, `for (up =
       y->up; up; up = up->up) pull(up);`, is not of it, and the links that it
       gave away need no null.

     - What was stored below a node goes along when the node is moved: `y`,
       whose right child `y->right = z->right` is, takes that child to its new
       place, and what points into it is held there.

     - `up = y->up == z ? y : y->up;` and the same with an `if` are kept apart
       by what was picked, and on the path of an arm the local is a copy of that
       arm.

     - A link back that the function assigns, `x->up = y;`, moves nothing.

     Where the node that a link back names is not the node that has the link,
     the program stops at the release, as before (amendment 280). Reading the
     node after its release, a link of it that was given away, or what a release
     of the tree ended is an error, whichever local it goes through. Tests:
     `ownership-textbook-deletion.c`, `ownership-textbook-deletion-errors.c`,
     `test/Guards/textbook-deletion.c`, `test/Convert/tree-with-parents.c`,
     `account-tree.c`.
282. **Taken and set again.** (2026-12-31) `split(b, 1, &b, &c);`, as treaps and
     ropes are cut, was an error: `b` is moved to the call and passed to it
     again. A place that gave its block up is empty, and a callee that only
     stores there does not see what it held; the call then leaves the block
     there that the callee stored. So `call(p, &p)` is accepted where the
     function only sets what the second argument points to. A function that may
     read it (one of another file, or one that sets it with some results) finds
     null, which the compiler stores once the block was read, as for a place
     that is filled again (amendment 169); arguments are evaluated from left to
     right, so that this is accepted only where the block comes before the
     address. One of the file that reads the old value stays an error, and so do
     two addresses of one place, a place within the block that is given, and a
     borrow of the block that is used afterwards. And `*root = merge(merge(a,
     n), b);` was an error where `merge` may take a node out of a list: a local
     that owns its node has it in no list, so that a call which is given nothing
     of `b` leaves it alone. The fixer writes `WEAVEC_OWNED` in place of a
     `WEAVEC_KEPT_BY(p)` that it wrote before it saw that the function takes the
     block. Tests: `ownership-taken-and-set.c`, `test/Guards/taken-and-set.c`,
     `test/Convert/sequence-treap.c`.
283. **A link that is read once more.** (2026-12-31) `if (s->prev) s->prev->next
     = s->next; else l->head = s->next; if (l->cursor == s) l->cursor = s->next;
     struct node *next = s->next; free(s);`: the link gave its block away, so
     that the last two reads were `owner-moved`, and a program had to read
     `next` first. Nothing has happened to any owner since: the link still holds
     the pointer, and the block is where it was stored. Such a link may be read
     (amendment 60 lets it be compared) into a pointer that owns nothing: a
     local, a member or a global that is no owner, a result, an arm of a `?:`
     that goes to one. What it is given is a borrow of the place in which the
     block was stored; where paths stored it in different places, of each. A
     walk that takes nodes out with the node before in a local goes on from
     there (amendment 174). A second owner that is given the link is
     `owner-moved`, as is a read after a call or a change of any owner. Tests:
     `ownership-link-read-after.c`, `test/Guards/link-read-after.c`,
     `test/Convert/playlist.c`.
284. **Links of the struct that an object begins with.** (2026-12-31) `struct
     poly { struct shape base; char *WEAVEC_OWNED label; }` with `struct shape {
     …; struct shape *WEAVEC_OWNED next; }` is how C makes objects of several
     kinds in one list, and the function that destroys one, `struct poly *p =
     (struct poly *)s; free(p->label); free(p);`, was an `owner-leak` for
     `p->base.next`, though `free(s)` was accepted: the link of a parameter's
     node is compared with null when the program runs (amendments 26 and 149).
     `free` of a pointer to a struct now compares the links of the struct that
     it begins with too, at any depth, for a parameter and for a local that is a
     cast of one and is assigned nowhere else. A member that is not first, or
     that owns another kind of block, stays an error. The report names the path:
     `'p' is released while 'p->base.next' owns a block`. Tests:
     `ownership-derived-released.c`, `test/Guards/derived-released.c`,
     `test/Convert/shapes.c`.
285. **Keys and tables on the frame (§2, amendment 105).** `struct value key =
     {TEXT, {.text = name}}; row = find(table, &key);`, `struct column columns[]
     = {{"id", INT}, {"name", TEXT}}; create(db, "people", columns, 2);`. What
     amendment 105 says of a local struct holds for a member that is a union and
     for a local array of such structs: its elements' owners are given only what
     lasts as long as it does, and they are read, given to functions that only
     read them (`strlen(columns[i].name)`, `&cells[1]`, `columns + 1`) or
     assigned such a value again. What lasts is null, a literal, a pointer that
     a parameter was given, and now an array that is declared before the struct
     (`char name[16]`) and a local that is given one of these once. Tests
     `test/Safe/ownership-keys.c`, `test/Guards/keys-on-the-frame.c`,
     `test/Convert/table-store.c`.
286. **Arrays inside the elements (§4, amendment 34).** `for (i = 0; i <
     t->count; i++) for (k = 0; k < 3; k++) free(t->rows[i].cells[k].text);
     free(t->rows);`. The inner loop releases every element of an array that is
     a member of the outer one's element, which has no block of its own, so the
     outer loop releases it as it does any other member, and the rows go before
     anything reads them. So does `free(t->rows[i].cells[0].text);
     free(t->rows[i].cells[1].text);`. Test `test/Safe/ownership-keys.c`.
287. **What goes into a block that grew (§4, amendment 78).** `char **items =
     realloc(o->items, (n + 1) * sizeof *items); if (!items) return -1; items[n]
     = copy(text); o->items = items; o->count = n + 1;`, where `o` was found in
     a list or a table. Until it is assigned `o->items` still names the old
     block, and what stands between must not read it. Places in the new block
     (`items[n]`, `cells[n].name`) are not `o->items`, whatever their types are,
     as long as the local that has the block is not assigned again; and a
     function of the file that is given text and numbers cannot reach it, if
     neither it nor what it calls names a global that leads anywhere. A function
     of another file might, and stays an error; its note says the order that
     works: the larger block is stored first, then what counts it, then the new
     element. (It said to set `o->items` to null in the next statement, which
     loses the block where `realloc` fails.) In the same amendment: a member
     that was moved out and is moved out again before it is assigned (`r->name =
     r->tag; … r->name = r->tag; r->tag = p;`, for a record of a table) gives
     the block a second owner, and is an error. Tests
     `test/Safe/ownership-grown-block.c`, `ownership-moved-twice.c`,
     `test/Convert/command-options.c`, `map-with-tombstones.c`.
288. **The last node that was kept (§4, amendments 224 and 245).** `while (*at)
     { struct node *n = *at; if (n->gone) { *at = n->next; free(n); } else {
     last = n; at = &n->next; } }`: a local that is a copy of one above the
     cursor is above it too, on every path until it is assigned; and a block
     that is released goes below nothing, so that `free(n)` leaves what is known
     of the others. Before, `last` ended at `*at = n->next`, and lists that keep
     their last node had to be walked again. Not known: `at = &(*at)->next; last
     = n;`, where the cursor is stepped by its own place in a loop that also
     takes nodes out. Tests `test/Safe/ownership-last-kept.c`,
     `test/Convert/event-log.c`.
289. **Cursors over references (amendment 250).** `unhash(t, p);
     unlink_child(p); free(p);`, where `unlink_child` goes along `struct process
     **at = &p->parent->children;` and assigns `*at`: every place that such a
     cursor is given is a member that owns nothing, and so the call leaves the
     owners in `*p` as they were, `p->hash_next` null among them. It was an
     error that they may own a block. Test
     `test/Safe/ownership-through-reference-cursor.c`.
290. **Structs that are taken by the result (amendments 29 and 219).** `if
     (!push(v, r)) { free(r.name); return false; }`, where `r` is a struct that
     owns its name and `push` takes it by value: `push` leaves what `r` owns
     with the results with which it does not store it, and the caller has that
     then, as with a pointer that is an owner. The summary keeps what the owners
     of such a parameter are at each result, `leavesWith` answers for it, and at
     the call each owner of the caller's struct is given up only with the other
     results (`givenUnless`, `giveUnless`). A struct that has no place of its
     own (a call's result, a literal) cannot be left to anyone: that is an error
     where one of its owners holds a block. An element that a call takes with
     some results is cleared where it did: `if (push(to, from->at[i]))
     from->at[i] = NULL;`, or `from->at[i].name = NULL`, or after `if (!push(…))
     return false;` (`filledWhereTaken`). Tests:
     `test/Safe/ownership-structs-taken.c`, `ownership-results-dropped.c`,
     `test/Guards/records-taken.c`, `test/Convert/quadtree.c`.
291. **Calls that leave an element (amendment 130).** `struct quad *kid =
     q->kids[i]; put(q, p); quad_free(kid); q->kids[i] = NULL;`: a call that is
     given `q` may put another block into the element, and `kid` was then taken
     to own nothing. Where the unit has the body, and those of all that it
     calls, the writes in them decide (amendment 263): none is to the member
     `kids`, to an element of it, to a struct that has it, or through a pointer
     to its type, nor to anything that says which element it is
     (`leavesElement`). Test: `test/Safe/ownership-element-left.c`.
292. **Functions that call themselves (amendment 29).** `if (n->left) return
     insert(n->left, key);`: what a function does with a block by its result was
     not known while it was asked of its own body, so that every call of itself
     was taken to take the block with every result. Now the other paths of the
     body say with which results it leaves the block, the calls of itself are
     read as if that were so, and the answer stands if the body does the same
     then: by induction over how deep the calls are nested, it is so for each.
     If it does not, the results say nothing of the block. What was found of
     other functions on the way is found again (`assumed`, `mayTakeWith`,
     `summarized`). This closes a hole too: `insert(n->left, key); return true;`
     was accepted, and lost the block. Test:
     `test/Safe/ownership-recursive-results.c`.
293. **Members of elements in a released block (amendment 239).**
     `free(n->items[0].name); free(n->items[1].name); free(n);`: as
     `n->kids[1]`, and only what names the same member of the same element reads
     what is stale (`Stale::part`). Test:
     `test/Safe/ownership-released-elements.c`.
294. **Two objects that a test tells apart.** `call-alias` asked a call that is
     given two elements of one array whether their names are apart, `i` and `i
     + 1`, and nothing else: `if (i != j) merge(&l->items[i], &l->items[j]);`
     was an error, as was the pair of every `for (j = i + 1; …)`, with no way
     to say it. Where both arguments point to structs of one type, and no block
     that such a struct owns holds another (or both are elements of one array),
     they are one object or have nothing in common, and a test decides which.
     What holds at the call is read off the statements round it, from the
     inside out: the conditions of the branches and loops that it is in, the
     tests before it whose branch leaves, what a local was started with
     (`size_t last = l->count - 1;`), and a counter that only goes up from
     where it began. It ends at the first statement that may change one of the
     names. The two may be named by their indexes, or by pointers (`if (a !=
     b)`) that locals hold. An index may be a member of a local or of what a
     local points to (`e->from`), or an element (`at[i]`, `edges[i].from`); it
     lasts until a call that may write, or a store through a pointer or to a
     member of that name. Without a test the error proposes one. Tests:
     `test/Safe/ownership-told-apart.c`,
     `test/Safe/ownership-told-apart-members.c`, `test/Guards/told-apart.c`.
295. **What is null gives nothing up** (#91). `free(b->text); b->text = NULL; …
     free(b->text);`, and a release after `if (b->text) return;`, left `b->text`
     "moved". A place that holds null, and nothing else, where a call is given
     it or it is stored is null afterwards (after a `realloc` too it may hold a
     block, as before). An error of a leak on some paths names the test that
     leads there (amendment 107) where the block was given up on the others, and
     now where the place is null on them too: `returning while 'b' may still own
     its block, when 'a' is null`, after `while (a && b)`. Test:
     `test/Safe/ownership-released-null.c`.
296. **Branches where a local is not null** (#91). The dataflow follows no
     branch that what it knows rules out, and three facts ruled out branches
     that run. The errors in such a branch, and what it leaves for the code
     after it, were not seen: `Tree *a = x->l; if (a) y->r = a; x->l = NULL;
     free(a);` was accepted and frees a block that `y->r` owns (it stopped at
     the second release). A local that takes the block out of a member (`x->l`,
     which the function assigns on every way before it reads it) was still noted
     as a copy of the member (amendment 121): the member was null from then on,
     and the local with it. It is no copy now. A place in the block that a local
     *borrows* was read as a place with no memory (`nowhere`), because the local
     owns nothing: where paths met, such a link was null. And the local of `n =
     m->next; m->next = NULL;`, where `m` may be one of several nodes, was never
     null, whatever the walk that found `m` ended at: it may be now, unless a
     test on the way says that it is there. Where paths meet of which one stored
     the block of a local elsewhere, and the local is null on the other, the
     block is stored on both. Found by a comparison of what the dataflow does
     not reach with what runs: of the functions that the fuzzers generate and
     the rules accept, compiled with coverage, no line runs that the rules take
     to be never reached. Test: `test/Safe/ownership-null-branches.c`.
297. **What a function that calls itself does (amendments 19, 26, 172 and
     292).** A call that the function makes of itself, or of one that calls it,
     said nothing: where a recursive `decode(r, out)` returns false, `out->text`
     was taken to have what it may have where it returns true, and the caller's
     `if (decode(r, &v)) clear(&v);` was an `owner-leak`. Now all of what a
     function does (its summary) is found by rounds. The first takes the calls
     of itself not to return, each other one to do what the last round found,
     and the answer is the one that a round finds again: it is so by induction
     over how deep the calls are nested. If eight rounds find none, a call of
     itself is taken to do anything, and its results say nothing of a block that
     it was given. This takes the place of the round that amendment 292 made for
     blocks that are taken. A result that a function of the file never returns
     is none of a `return` of its call either. Whether each call gives an empty
     place (amendment 172) is asked in the same way: a call by the function
     itself gives what the first call gave (`fixedSummary`,
     `OwnerSummary::never`, `relied`). Test:
     `test/Safe/ownership-recursive-fills.c`.
298. **What a function does with the node that another returned (amendments 246
     and 257).** `finish(f)` calls `own = detach(f);`, where `detach` takes `f`
     out of its list and returns it, and then `free(own);`. Its callers were
     told that it returns the node, as `detach` does, so that `finish(f);` was
     an `owner-leak` of `f`, and `finish(f); free(f);`, which that error asked
     for, was accepted and released the block twice. A function returns the node
     only if each value that it returns is what that call returned, or null. If
     not, the node is gone: it was released, or is in another place. And one
     that does not reach the call on every path (`if (!b) return NULL; return
     detach(f);`) may leave the node where it is, so a caller that drops the
     result does not own it. Test: `test/Safe/ownership-unlink-wrapped.c`.
299. **`realloc` as one arm of `?:` (§4).** `int *items = cap < max ?
     realloc(t->items, n) : NULL;` was an `owner-moved` and an `owner-leak`,
     because the block was tied to the result only where a local is given
     `realloc`'s own. Whichever arm ran, `t->items` owns its block still if
     `items` is null, and does not if it is not. Both hold in the arm that is
     null, so the test of `items` says it for both. The other arm has to be a
     null constant. Test: `test/Safe/ownership-realloc-chosen.c`.
300. **A new node given to another file as a `void *` (amendment 49).** `c->fd =
     watch(listener, c); c->next = server->conns;`: after a call of a function
     whose body is not here, `c->next` might own a block, so that the assignment
     was `owner-leak`. If the function takes the node only as a `void *`, a
     context to give back, the link counts as one of which nothing is known, and
     the compiler compares it with null when the program runs. A function that
     takes a `struct conn *` may well link it, and the error stays. Test:
     `test/Guards/linked-after-context.c`.
301. **A struct whose address is taken later (`owner-slot`).**
     `consume(l.items); l.count = 0; list_init(&l);` was an error: the address
     of `l` is given away somewhere, so the call to `consume` might have read
     the block that was just given up. Nothing can have the address before the
     function takes it. A place counts as lent at a call only if its address was
     taken in a block from which that call is reached, or before it in the same
     block.
302. **A tag that an accessor reads (§6).** `if (kind_of(v) == TEXT)
     free(v->u.text);`, and `if (is_text(v))`, test the tag as `v->kind == TEXT`
     does, where the body of the accessor is in the file and returns the member,
     or a comparison of it, or what another such accessor returns. The struct
     may be given by pointer or by value, and the tag may be a bit field or some
     bits of a word. A struct that is copied whole before its place is set again
     (`v = *slot; *slot = none();`) gives up what it owns to the copy, if the
     call that makes the new value reads none of it.
303. **Functions with many tests.** Ways into one block are kept apart up to 24
     of them. In a function with more, the last one stands for the rest, of
     which nothing is known, and if that reading still has errors, one that
     keeps only the paths of flags apart is tried. Both are readings as the
     others are: the one with the fewest errors is reported.
304. **Blocks given to a wrapper of `free` (amendment 257).** `xfree(b->text);
     xfree(b);`, where another file defines `void xfree(void *WEAVEC_OWNED p)`,
     was `owner-moved`: `b->text` was moved out of `b`, which is moved while it
     still points there. With `free` itself it is accepted. A function that
     takes a `void *` does not reach the members, so that nothing is said if
     they are null: the compiler stores null in those that were moved out,
     before the call. A function that takes a `struct box *` may read them, and
     the error stays. Tests `ownership-released-by-wrapper.c`,
     `test/Guards/released-by-wrapper.c`.
305. **A function that only reads an owner (§3).** Code that hides its
     representation reads it through small functions: `static struct text
     *text_of(value v) { return (struct text *)v.u.ptr; }`, `box_text(b)`. What
     such a call returned was a borrow of everything in the argument, so that
     `struct text *t = text_of(v); free(t->bytes); free(t);` was rejected where
     `t = (struct text *)v.u.ptr` was not. In C, the call of a function of the
     file with one `return`, of an owner reached from a parameter, which assigns
     nothing and calls nothing that may change what the parameter points to, is
     that read, wherever the argument has a name: the local takes the block, or
     borrows it until the place is assigned (amendments 34 and 38), and a
     release of the call's result releases the place's block. Test
     `test/Safe/ownership-read-by-a-function.c`.
306. **The first member, stored (§2).** Amendment 44 takes `&s->base`, the
     address of the first member of what the owner `s` points to, for the block
     where it is assigned, returned or given to an owner. So it is in an
     initializer (`value v = {TEXT, {&s->count}};`), and of a block that a call
     just made (`{&text_new(n)->count}`). Test
     `test/Safe/ownership-first-member-stored.c`.
307. **Lists that are passed by value (§3).** `typedef struct { struct inst
     *WEAVEC_OWNED first; struct inst *last; } block;`, as compilers keep their
     instructions. Amendment 152 takes a node out at the end where
     `n->prev->next = NULL;` and `else l->head = NULL;` are the two ways;
     `n->prev->next = n->next;` beside the same `else` is that too, and the node
     that it takes was the last one and the only one, which the compiler
     compares. A function that puts what it is given in a struct and returns it
     (`block b = {n, n}; return b;`) changes nothing in the node: what the
     caller's `block_of(node_new())` has in it is null where `node_new` left it
     null. An owner that compares equal to the address of a global (`if (b !=
     &standard) free(b);`) has no block. Tests `test/Guards/blocks-by-value.c`,
     `test/Safe/ownership-not-a-global.c`.
308. **A pointer that a `?:` steps (§3).** `at = key < (*at)->key ? &(*at)->left
     : &(*at)->right;` assigns `at` in both arms, and each was followed from the
     end of its arm, where `at` still has its old value (amendment 114): a local
     that was read from `*at` before the walk counted as taken out of `*at`
     after it, with nothing that compared the two, and its block was released
     while the root still led to it. (Found by the generated tree programs.)
     What was known through the old value ends in each arm now. Test
     `test/Guards/stepped-by-choice.c`.
309. **A call whose result is null (§3).** `p->name = release(p->name);`, with
     `void *release(const void *p) { free((void *)p); return NULL; }`, is how
     some programs release and clear in one statement. The result of a function
     of the file whose body returns nothing but null is null to its callers, and
     nothing proposes `WEAVEC_OWNED` for it. (popt's `_free`.)
310. **Each reading once (amendments 113, 123, 228).** The questions of how a
     function is best read (when its locals take a block, which paths are kept
     apart, whether loops start again) shared readings, which were made again
     for each: nine for a function with errors. Each is made once now. And a
     function with more than 32 errors by its first reading is reported by it:
     no other way to read it makes that many go, and one file of mxml took 4 s,
     now 1.
311. **What a computed goto leaves (§3).** Clang's graph of a function ends no
     local where `goto *target;` leaves its scope. Such a jump is no part of the
     safe language (`no-asm`), but the rest of the function is read all the
     same: what a local owned there was not said to be lost, and each local of
     an interpreter's loop was followed to the end of the function. They end at
     the jump now, except those of a scope that one of the labels is in too.
     (Lua's `luaV_execute` took over 30 s to check, now 1.) Tests
     `test/Safe/ownership-computed-goto.c`, `cxx-computed-goto.cpp`.
312. **A node that is put before another, wherever that is.** RFC 0066
     (amendment 8) reads the body of a function with two `WEAVEC_PRESERVES`
     parameters as if the one were below the other, and as if the two were one
     object. `n->next = at; if (at->prev) at->prev->next = n; else parent->first
     = n;` (amendment 264) was an error in both readings: a parameter that is
     below another was a borrow for the whole body, and so could not go behind
     `n`; and where the two are one, the place that `n` takes over was not
     recognized by their names. It is a borrow only until `n->next = at;` now,
     and which statements belong together is found before the names are made
     one. In that second reading, `parent->first = n;` would say that an object
     owns itself. None does, and the compiler's comparison of the place with
     `at` stops the program there: what follows is not read.
313. **A test that a local keeps.** `bool empty = l->first == NULL; n->key =
     l->count++; if (empty) l->first = n;` tests the owner before it is
     assigned, and was an `owner-leak`. A local of an integer type that is given
     a test made only of names, members, comparisons, `!`, `&&` and `||` is
     remembered with it (`Flow::saved`), until a name or a member that it reads
     is assigned, a pointer is stored through another one, or a call may change
     an owner. A condition on the local (`empty`, `!empty`, `empty == 0`) then
     says of each pointer that the test compares what the test itself would say
     (`refineSaved`): of both operands of a `&&` that held, and of a `||` that
     did not. Test: `test/Safe/ownership-saved-tests.c`.
314. **`realloc` as what a function returns.** `return realloc(p, n);` and `q =
     realloc(v->d, n); return q;` were taken to give the block up, which they do
     only where the result is not null: where it is, `p` was lost with no error,
     and `v->d` left naming a block that is gone where it is not. The result of
     a `return` is now settled as that of a test is (`settleReturned`): `p`
     still owns its block where null is returned (`owner-leak`;
     `WEAVEC_OWNED_IF(return != NULL)` on the parameter says that the caller
     keeps it then, and the error offers that), and a member is left moved where
     it is not (`owner-moved`). Test: `test/Safe/ownership-realloc-returned.c`.
315. **Two arrays, two loops.** `for (i…) free(t->a[i]); for (i…) free(t->b[i]);
     free(t->a); free(t->b);` was an `owner-slot` for `t->a[i]`: only a loop
     over another member of the same elements (`free(a[i].name)`) could stand
     between the loop and the release of its array. One over another array,
     whose member is another one of the same struct, may now too, and a
     declaration that reads nothing (`size_t j = 0;`). Test:
     `test/Safe/ownership-two-arrays.c`.
316. **Counted elements that a loop gives up.** `for (i…) if
     (--a->items[i]->refs == 0) item_free(a->items[i]); free(a->items);` was
     `owner-slot`, although the array goes right after: amendment 29 knew a loop
     that releases each element with one statement, and a macro that gives a
     share up, but not the `if` that the macro is. An `if` whose condition
     counts a share down, and that releases the block with the last one, is one
     release of the element; the release may be a call, or `free(o->name);
     free(o);`. Test: `test/Safe/shares-in-loops.c`.
317. **The statements of a list or tree operation in any order** (amendments 34,
     225, 264 and 265). What takes a node out of its place or puts one in is two
     or three assignments of owners, and programs put what sets the links back,
     the tail and a count between them, and read the neighbors into locals
     first. (a) `after = p->next; n->next = after; if (after) after->prev = n;
     else l->tail = n; p->next = n;`: the first assignment is half of the
     insertion, and not a node that leaves a list. (b) What may stand between
     the two assignments may be in an `if` too, if it only sets references and
     numbers. (c) `next = n->next, first = l->head; n->prev->next = next;
     n->next = first; l->head = n;`: `next` takes its block later, as `first` is
     given to `n->next` after that, so that at the first assignment it still
     names what `n->next` has, and the assignment takes `n` out of its list. (d)
     `last = l->tail;` after `l->tail = n->prev;` names the node before the
     last. (e) An assignment to `p->next` ends no borrow of what `l->head` owns:
     that is another member, and no node has an `l` below it. (f) A local that
     was read from a link of `n`, or of another local that was, names a block
     below `n`, which is never `n` itself: where `n` is taken out of its place,
     the local stays what it was. So a rotation may assign the parent's link
     first. (g) `n->next = NULL;` says nothing of the node before `n`, which the
     walk found. (h) For amendment 225, `n->up = p;` between two assignments of
     owners reads no link, whatever `p` is. Every order of the statements of 36
     operations was generated, 18 on a doubly linked list, 11 on a singly linked
     one and 7 on a tree, but for the orders in which a statement reads what
     another one has changed: 30 are accepted in every one. In the other six,
     what is not accepted is a node that is given to its new owner before any of
     the links that lead out of it or to it has changed. Tests:
     `test/Safe/ownership-list-forms.c`, `ownership-neighbors-saved.c`.
318. **A node that has a second name.** `N *gone = n; l->head = n->next;
     free(gone);` is how a removal is written where `n` goes on, and what a
     rewriting tool makes of `free(n)`. It was an error, because `n`, which is
     never released itself, was not known to borrow from a place, and so its
     copy did not take the node out of it. A local that borrows and that is
     given to one which may own (`givesSlot`) now keeps the place that it was
     read from, as a local that is released does; after the copy has the block,
     the first name points to what the copy does, so that `n->next` is
     `gone->next` (`leaveToCopies`). And a block that only gets another name,
     `old = n;`, may have members that were given up already: `free(n->name);
     old = n; n = n->next; free(old);` (`renames`). They stay given up under the
     new name: a use, a return and a store into an owner that outlives the local
     are errors as before. A use of the first name after the release is
     `stale-borrow`.
319. **An element that a loop empties and then clears.** `for (i = 0; i <
     m->cap; i++) { n = m->at[i]; while (n) { … } m->at[i] = NULL; }` was
     `owner-slot`, as the assignment is not the next statement; without it the
     loop was accepted, if the array is released after it (amendment 79). The
     assignment now counts, if it is a statement of the loop's own body, nothing
     between the two names the array or leaves the turn, and nothing that is
     called changes an owner (`clearedAtEnd`). The array may stay then. Test
     `test/Safe/ownership-cleared-after.c`.
320. **A subtree that a function took out (§5).** `p = find(t, 1); b = find(t,
     2); c = detach(p); … b->k … free_tree(c);`: `detach` returns an owner that
     it took out of the tree, so `b`, which was found before, points into what
     `t` has or into what `c` has. It was `stale-borrow` at its next use. If the
     function releases nothing, changes no owner but below what it is given and
     takes no block over, `b` goes on from both once the result is stored, and
     the release of either ends it (`besideMade`, `followMade`). Where the
     result is not stored, `free_tree(detach(p));`, it ended. The same holds
     where the function itself cuts the subtree off, `d = c->left; c->left =
     NULL;`, and knows only that `b` is somewhere below `t`: amendment 237
     followed what it knew to be in the block. A call that is given both,
     `attach(b, c)`, is still an error, as `b` may be in `c`, which would then
     own itself; its note says to find `b` again after the subtree was taken
     out, where it is not in it any more. So is `b->left = c;`, which would
     leave a block that only it owns (`owner-leak`, `checkBelowItself`; it was
     `stale-borrow`). Of two readings that leave one error each, the one that
     does not say `owner-moved` of a local is reported (`betterCloser`, as
     amendment 123 has it). Test `test/Safe/ownership-subtree-taken-out.c`.
321. **A node that is put in the place of another, or of none.** `if (*at &&
     (*at)->seq == seq) { struct seg *old = *at; s->next = old->next; *at = s;
     free(old); } else { s->next = *at; *at = s; }` is how a sorted list
     replaces or inserts. Amendment 120 recognized `s->next = old->next;` and
     then every `P = s` of the function as the store that takes `old` out of
     `P`, also the one in the other branch, where the program then compared a
     local that was not in scope with `*at` and stopped. Now a store and the
     assignment that passes the link on belong together only if some run has
     both: not where they stand in the two branches of an `if`, or one of them
     in a branch that returns and the other after it. Where the store also runs
     without the other (`struct seg *old = NULL; if (found) { old = *at; s->next
     = old->next; } else s->next = *at; *at = s; free(old);`), the comparison
     allows both: `old` is what `*at` has, or `old` is null and `s->next` is
     what `*at` has. And no comparison names a local outside its scope: a store
     there takes nothing out. An assignment to the link of another node
     (`prev->next = s;`) reads nothing of the released node's link, and does not
     keep it from being cleared (amendment 177). Tests
     `ownership-insert-or-replace.c`, `test/Guards/insert-or-replace.c`.
322. **A node released before its place is assigned.** `struct seg *old = *at;
     s->next = old->next; free(old);` in the branch that replaces, and one `*at
     = s;` after both branches, was `owner-slot`, as nothing said that
     `old->next` and `s->next` are not `*at` itself. `old->next`, where `old` is
     given nothing but what `*at` had, is in the block that was moved, and not
     the place that has it; and `s->next` is written there, not read. In return,
     a local that only takes its block late (amendment 47) does so through a
     place that the rules cannot name only if the place is assigned next:
     `free(old); s->len = f->held->len;`, where `at` may be `&f->held`, was
     accepted. Test `ownership-insert-or-replace.c`.
323. **Nodes that leave a list ahead of a cursor.** `for (cur = head; (next =
     cur->next);)` with `cur->next = next->next; take(next);` changes a link of
     `cur`, or of the node after it. The local `prev`, the node before `cur`, is
     not behind such a link by any name: what is known of `prev` and `cur`
     (amendment 131) stays, where it was dropped. So two trees of a binomial
     heap can be merged while its list of roots is walked. And a local that is
     given another value, when what it pointed to is not one of the places that
     are followed, leaves nothing behind in what is known of the others.
324. **What is outside of a block that goes.** `next = cur->next;`, where `next`
     takes the block: `cur`, what is above `cur`, and the place that leads there
     are not in that block. This is kept for the local. When its block is given
     to a function or a place, what is known of two locals of which one may be
     in the block is forgotten, as before (the function may have put other nodes
     below it); what is known of two that are outside stays, because neither
     moved. So `prev->key` may be read after a loop that gave nodes behind
     `prev` away. Two locals that start as one parameter (`prev = list; cur =
     list;`) are at one block, too.
325. **Stores through a cursor, where they ran.** What a function leaves in an
     owner by its result (amendment 37) is not known where the owner's address
     went into a local that the function stores through (amendment 250). That
     holds only at a `return` that such a store may come before: after `if
     (total < n) return -1;` at the start of a function that then appends at the
     end of a list, the list is as it was, and the caller may release the object
     when the function fails.
326. **Functions that return their argument.** `add(page, add(element("h1"),
     text("x")))` builds a tree by nested calls: `add` ends with `return
     parent;`. The value of such a call is that argument, as `strcpy`'s is (the
     clause `resultIsArgument` of the library's table): a block that the
     argument just made is still to be given on or kept, and what the call
     returns for a local that owns is a borrow of it. It holds in C for a
     function whose body the file has, each `return` of which returns the same
     parameter, which is no owner and has the type that the function returns.
     The function neither assigns the parameter nor takes its address, keeps it
     nowhere, gives it only to functions that do the same, and counts no owner
     of it. The argument is a local that owns its block and whose address nobody
     has, the address of a variable, or a call that gives a block. Of a pointer
     that was found in something, `s = detach(list, s);`, the function may have
     taken the block out: its declaration says so. `weavec fix` reads such calls
     in the same way: it makes neither the parameter nor the result of `add` an
     owner.
327. **Until this node.** `while (vm->dict != w) { top = vm->dict; vm->dict =
     top->prev; word_free(top); }` takes nodes out of a list until a certain one
     is the first. `w` was found in what `vm->dict` owns. Where a comparison
     says that the block of a place (or a local that borrows it until the place
     is assigned) is another than the one `w` points to, `w` is in a block that
     an owner there holds (amendment 219), or null. When the link `top->prev` is
     then given to the place, `w` went along, if no other owner in the node
     leads to a struct of its type, and no larger struct of the program begins
     with it. So `w` is still in the list when `top` is released. A second node
     that is released needs a second comparison. An array's block has no such
     fact: `w` may be another element of it.
328. **Made from nothing.** `e = make(op, NULL, NULL);` gives a node with no
     children, where `make` ends with `e->left = left; e->right = right; return
     e;`. The compiler knew of the owners in what a function returns which are
     null whatever it was given, and not of those that hold what a parameter was
     given and nothing else: they are null where the argument is. It holds for a
     node that the function makes in its one value (a call that gives an owner,
     in which that owner is null), if the function has one store of another
     value than null in that member, of a parameter that it never assigns, takes
     no address of the member, gives the node to no function of the program, and
     calls none that could reach the node after it was stored elsewhere. A
     function that returns what such a call returns, `return make(op, NULL,
     left);`, passes it on. So `free(e)` needs no release of the children first.
     Where a function returns its block on some paths and has stored it on
     others, `if (dir) dir->kids[dir->n++] = f; return f;`, the note says what
     to do: one function makes the block, another stores it.
329. **An array of owners that is only read.** `merged(a->names, a->columns)`,
     given the strings of a `const struct table *a`, was an error wherever the
     parameter is a `char *WEAVEC_OWNED *`: a pointer to owners that is not to
     `const` may replace them. Where the body of the function is in sight and
     changes none of them, as amendment 39 asks of a pointer to a struct, the
     call borrows what it is given. What was read out of the array before the
     call is still there after it.
330. **A struct that is copied, and then given owners of its own.** `*n = *r;
     n->name = strdup(r->name); n->next = NULL;` is how C copies an object, and
     `*n = *r` was a move: an error where `r` points to `const`, and elsewhere
     `r->name` was gone. The owners stay with the struct that is copied if that
     is reached through a pointer to `const`, or if each owner of the new struct
     is assigned by a statement of the same block that follows, before anything
     else names it. The new struct then has copies: a use of one, or of the
     whole struct, is `owner-moved` until it is assigned, and the error names
     the place that owns the block. One may be read for the value that replaces
     it (`n->name = strdup(n->name);`), if only assignments and early returns
     stand between. A local that only reads what was copied (`const struct item
     i = list[k];`) needs nothing. The pointer stays in the new struct while a
     function runs only if that struct is a block of a local owner, or if the
     function can change no owner (`owner-slot` otherwise). In an element of an
     array, which no name follows (`c.at[i] = v->at[i];`), each owner has to be
     assigned next, whatever the source is, and no other function runs before
     the last. Of a tagged union, the member to assign is the one that the tag
     names, and a test of the tag of either struct says which (`struct value c =
     *v; if (v->tag == TEXT) c.u.text = strdup(v->u.text);`), until something
     may have changed one. `memcpy(n, r, sizeof *n);` is still an error, whose
     certain fix is `*n = *r`.
331. **Deletion from a binary tree that has no pointers to the parents.** The
     textbooks' deletion finds the node `l` by a walk that keeps the node before
     (`up`), and was accepted only where the links went through a `struct node
     **` or a pointer to the parent. Three forms of it are followed now. (a) *At
     most one child:* `child = l->left ? l->left : l->right;`, or the same by an
     `if`, picks one of two links of one node: the local is a borrow of
     whichever it was, and the link that was not picked is compared with null
     when `l` is released, if no test said that it is (amendment 280). (b) *The
     next node's value is copied:* `low = l->right; while (low->left) { above =
     low; low = low->left; }` keeps where the walk began, as amendment 166 keeps
     the head of a list: after `above == l` (or `low == l->right`, `!above`) the
     walker is what it was first read from, and after the opposite it is a link
     of `above`. (c) *The next node takes the place:* `above->left = low->right;
     low->right = l->right; low->left = l->left;`, in either branch or after it,
     and `low` stored where `l` was. A local that walks only by links of its own
     from a link of `l` (`walksBelow`) is a node below `l`, and the function
     takes it out as it takes `l` out. What the rules cannot know there is
     compared when the program runs, as before: a subtree that is lost is
     `owner-leak` at the release, a node that was not in the place is
     `owner-leak` at the assignment. Tests `test/Safe/ownership-tree-removal.c`,
     `test/Safe/ownership-tree-removal-errors.c`, `test/Guards/tree-removal.c`.
332. **Two walks in one deletion.** In amendment 331's third form the node that
     is replaced was found by a walk itself, so that both it and its parent may
     have another name (`b->root->left`). What stands above each walker is kept
     when it steps (`low = low->left;` leaves the old `low` above the new one),
     an assignment to a link of such a node does not touch the walkers below it,
     and what a local moved out under the other name on one path only is joined
     as the same. Where paths that a test tells apart ask for different
     comparisons with null (amendment 280's ways), the comparison stands on all
     of them if each one needs it or knows its answer, as for the places that a
     node is taken out of; so `if (!l.count) l.head = n;`, after a call that may
     have reset the list, is accepted and compared. The reading that takes
     blocks late (amendment 275) also stands if it leaves one error where the
     first reading leaves more than two: that one is then the cause. And `*at =
     s;`, which takes `old` out of the place on other paths, is compared on the
     path where `old` is null, too: the place has to be empty there. A loop that
     counts down from where a `for` starts it (`for (i = v->n; i > 0; i--)
     free(v->d[i - 1]);`) lowers its index, as one whose index a declaration
     starts does. Tests `test/Guards/list-reset.c`,
     `test/Guards/insert-or-replace.c`, `test/Safe/ownership-loops-down.c`.
333. **The next node, found inline, in a tree with pointers to the parents.**
     `low = l->right; while (low->left) low = low->left; if (low->up != l) {
     low->up->left = low->right; low->right = l->right; … }` and then `low` in
     the place of `l`, all in one function, was an error if that place is
     assigned in the function too: `low` was said to take the block of
     `l->right` where it starts to walk. A local that walks only by links of its
     own (amendment 331) takes none there, whether or not another local keeps
     the node before. `low->up == l` is believed and compared when the program
     runs, as for a walk that is a function (amendment 281). The errors of a
     function of this kind that is wrong are those of the reading that takes
     blocks late, which name the subtree that is lost, where the first reading
     says of the walker that it has its block on some paths only. A reading
     whose paths need different checks is no good only where it leaves no error:
     one that has errors adds no check. One use of a borrow that several paths
     ended, each in its own way, is one error. The report of a link that still
     owned a node names it as the program does (`'low->right'`, not `'right'`).
     Tests `test/Safe/ownership-tree-removal-parents.c`,
     `test/Safe/ownership-tree-removal-parents-errors.c`,
     `test/Guards/tree-removal-parents.c`.
334. **A picked child that goes through a pointer to the link.** `struct node
     *child = n->left ? n->left : n->right; *at = child; free(n);`, with `at` a
     pointer to the link that `n` is in, was an error in a function that also
     takes the next node of a tree out (amendment 333), as the reading which
     that needs took the child only where a named link was assigned
     (`n->up->left = child;`, amendments 275 and 279). `*at = child` is such an
     exchange as well: that `*at` is where `n` was is asked when the program
     runs, and so is that the other child is none. Tests
     `test/Safe/ownership-tree-removal-link.c`,
     `test/Guards/tree-removal-link.c`, `test/Convert/order-book.c`.
335. **A call that may not take the block, and a local that names it.** `n =
     *at; … if (!add(in, n)) { drop(in); return false; } *at = in;`, where `add`
     takes `n` only if it succeeds, was an error where `add(in, *at)` was none:
     `n` was an owner from where it was read, and the place had nothing where
     the call failed. A local whose only givers are such calls, and that no
     store before them takes the block for, borrows the block, and the call is
     given the place that the local was read from, if that has the block still.
     Where the call took it, the place is to be assigned before anything reads
     it, as for `add(in, *at)`. Tests `test/Safe/ownership-given-if.c`,
     `test/Safe/ownership-given-if-errors.c`, `test/Convert/hash-trie.c`.
336. **A node that takes another one's place, before its neighbors are told.**
     `with->next = old->next; p->first = with; if (old->next) old->next->prev =
     with;` was rejected at `old->next`: the block that the link gave up was
     known to be in `with`, and `with` had been given to the list since. What a
     read of such a link borrows now goes along with the local whose block holds
     it, to the place that the local is stored in. What a place that is reached
     through a reference lends keeps where that reference leads, so that
     releasing what is above it ends the borrow: one such use after free was not
     seen before. Tests `test/Safe/ownership-replaced-node.c`,
     `test/Safe/ownership-replaced-node-errors.c`.
337. **A link that is cleared a few statements later.** Where a local names the
     node and only joins stand between (assignments and `if`s that take no owner
     out of a place, and no call, jump or loop), a link of the node may hold the
     block that it gave up until a later statement of the same block stores null
     in it: `old->next = NULL;` after the new node's neighbors were told. The
     same tests.
338. **The next node, which a loop saved, when its link goes to another node.**
     `next = c->next; … w->next = c->next; … c = next;`: `next` points to the
     same block when `w`, which the function owns, has it, and follows `w` from
     there on. An assignment through the link back of a node (`c->prev->next =
     w;`) is not in the block that the node is in. The same tests.
339. **A function that releases what another one made.** `free(n)` in a function
     of the file was an error if one of its callers gave it a block whose link
     might own one, also where the caller's local had what a call returned, and
     another call had been given the object since (`root = parse(text);
     edit(root); tree_free(root);`). The compiler tests such a link there, as it
     does for a function that other files call (amendment 117). A node that a
     list had is an error still. The same tests.
340. **`next` in place of `c->next`.** `next = c->next; … w->next = next;` says
     what `w->next = c->next;` says, if `next` is given nothing else and still
     borrows the link's block: `w` gets the rest of the list, and the place that
     is given `w` afterwards is where `c` was. A `static` function that replaces
     or removes a node by its links back leaves the caller's `next` in the list
     too, where it gives the link to the node that it puts there, and a function
     that returns the released node's successor, or any other node, does not.
     The same tests, and `test/Guards/replaced-node.c`.
341. **A root that only a list's last node was linked to.** After `append(root,
     n)`, which stores `up->last->next = n`, the function that made `root` had
     an error where it released it: `root->next` may own a block, by the types.
     A call of a function of the file that assigns the link only of nodes that
     it reaches through a member leaves the caller's own node as one that
     nothing is known of, and the compiler tests the link where the node is
     released (amendment 117). One that starts at its parameter and walks on
     (`while (at->next) at = at->next; at->next = n;`) says that it may be that
     node's. Tests `test/Safe/ownership-appended-to.c`,
     `test/Driver/safe-fix-taken-out.c`.
342. **A release function that may be null.** `if (t->drop) t->drop(t->state);
     free(t);` is how C writes a container whose caller says how its values are
     released. It was an error, since `t->state` may own a block where `t->drop`
     is null, and every conversion had to stop there by hand. The test says that
     what the function would release needs no release without it: where the
     pointer is null, the argument it would be given is taken for given up. That
     is so for an `if` with no `else` whose body calls the pointer that it tests
     and goes on; for `if (drop) drop(p); else free(p);` nothing changes. What
     such a program loses is a block that it was given with no function for it:
     a leak, which the leak check of RFC 0065 finds. A loop under such a test
     may release the elements of an array that is released after it, and so may
     several, each for its own array. Tests
     `test/Safe/ownership-release-function.c`, `test/Convert/task-scheduler.c`.
343. **A call between reading an element and giving it away.** In a tree with
     its nodes in arrays, `child = n->kids[i]; if (!remove_at(child, id,
     orphans)) …; orphans[(*m)++] = child; n->kids[i] = NULL;` had an error: a
     call that is given a pointer to owners may reorder the elements that it
     leads to, and `child` was then no longer known to be the block of
     `n->kids[i]`. Two parameters that a function never assigns are kept apart
     by its callers, so a call that is given `orphans` leaves the elements that
     are reached from `n` where they are. Test
     `test/Safe/ownership-child-handed-on.c`.
344. **An insertion before the node that a comparison found.** `while (*at !=
     best) at = &(*at)->next; made->next = best; *at = made;` was an error at
     `made->next = best`, and so was `if (p->first != best) return; made->next =
     best; p->first = made;`, while the same with `cur = *at` in the place of
     `best` was accepted. After the comparison `best` is the block of that
     place, as if it had been read there: it may be stored if the next statement
     assigns the place, which gives the block up. That holds for a local too
     that a walk found before, and for a parameter. A loop that may end before
     it finds the node (`while (*at && *at != best)`) says nothing, and remains
     an error. Tests `test/Safe/ownership-insert-found.c`,
     `test/Convert/glyph-pages.c`.
345. **A struct that is copied and filled anew.** `old = *m; if (!alloc(m, 2 *
     old.cap)) { *m = old; return false; } … free(old.slots);` is how many
     tables grow. The copy took the blocks, `*m` still held the pointers when
     `alloc` ran (`owner-slot`), and where `alloc` stored nothing `*m = old` was
     said to lose what it had stored (`owner-leak`). Where a function of the
     file is given a pointer whose struct was copied since, the compiler now
     clears the owners that the copy took, before the call, if the function
     stores others there before it reads any, or none with some results. They
     are null then where it stored none. One that reads what it finds there
     keeps the error. Tests `test/Safe/ownership-rehashed-copy.c`,
     `test/Guards/rehashed-copy.c`, `test/Convert/open-addressing.c`.
346. **Elements that move while the program's own function runs.** Amendment 79
     lets a loop move each element of an array that is released right after it,
     and only if nothing that it calls changes an owner. A table that is given
     its hash as a function, `h = t->hash(t->slots[i].key); … slots[at] =
     t->slots[i];`, was an error for it: a function that is not followed might
     find the old array by a path of its own, with pointers to blocks that the
     new one owns. Such a function may run now if it is given pointers to
     `const` alone, and the compiler clears each element once it was moved, so
     that there is nothing to find. Tests: the same, and
     `test/Guards/rehashed-by-hash.c`.
347. **The sibling that takes its parent's place.** A tree in which every inner
     node has two children (the panes of a terminal, a layout, a quadtree of
     two) loses a leaf by giving its sibling to the grandparent: `struct node
     *keep = parent->first == n ? parent->second : parent->first; … free(n);
     free(parent);`. The comparison says more than amendment 281 took from it:
     where `n`'s link back is `parent` and `parent->first` is *not* `n`, the
     other of the struct's two owner links owns `n`. So both arms know which
     link gave its block to `keep` and which one holds `n`, and the release of
     `n` is the release of that link. This holds for the test written as `?:`,
     as an `if`, with `!=`, or kept in a flag (`bool left = parent->first ==
     n;`), and only where `parent` is read from `n`'s link back and given
     nothing else, `n` is not assigned, and the struct has exactly two owner
     links, both of which the function names. That `n` is in the other link is
     compared when the program runs, in the arm that rests on it (`owner-leak`:
     "'n' is taken out of 'parent->second', which owns another block"). `n` has
     to be released after the relink, or its link cleared first. Tests
     `test/Safe/ownership-promoted-sibling.c`, `test/Guards/promoted-sibling.c`.
348. **What both arms gave up.** `w->root = c ? p->a : p->b; free(p);`, or the
     same through a local, noted both links as given away, so that the one that
     was not picked leaked with no error and nothing compared it. Each arm gives
     up its own; only what both did is gone after them. Test
     `test/Safe/ownership-one-of-two-links.c`.
349. **Two places that are set at once.** `w->root = w->focus = make();` gives
     the block to `w->root`, which owns it, and lets `w->focus` refer to it. The
     assignment that runs first is that of `w->focus`, and the rules found a new
     block in a place that is no owner. In a safe C function it is read, and
     compiled, as `w->focus = w->root = make();` where the first target is a
     `WEAVEC_OWNED` member, the second a member or a global of the same type
     that is not, and neither is volatile, has an effect, or is found through
     the other. Two owners that are set at once stay an error, and null, which gives neither
     a block, is set as the program writes it. (`ownerFirst` in
     `lib/Frontend/SafeSpelling.cpp`; test
     `test/Safe/ownership-chained-owners.c`.)
350. **The root that is closed.** `if (!n->parent) { node_free(n); w->root =
     NULL; }`: a node with no parent is the root, so the place that is set to
     null beside its release is the one that owned it. Where a test says that
     the link back of a node is null (the link, or a local that was given only
     that), a store of null to an owner beside a call that is given the node,
     before or after it, takes the node out of that place; the compiler compares
     the two where the store is, and stops with `owner-leak` where the place had
     another block. The comparison stands after the release in one of the two
     orders: it compares addresses, and the block is not reused in between. An
     arm that leaves (`else return;`) says nothing of what follows the `if`.
     Also, what a `?:` gives a local counts as moved from each of its arms, for
     what a store of null to such a link closes. (`Replacements::findAlone`,
     `closedAfter`, `takeClosing`; tests `test/Safe/ownership-closed-root.c`,
     `test/Guards/closed-root.c`.)
351. **The last element of a heap, put where the sifting ended.** `top = a[0];
     last = a[--n]; while (…) { … a[i] = a[kid]; i = kid; } if (n > 0) a[i] =
     last; return top;` was an `owner-leak` of `last` where `n` is 0: amendments
     138 and 267 read what follows only as far as the first loop. The statements
     between the two may now be anything that only looks at members of what
     `last` has (or gives it to a function whose parameter points to `const`)
     and that leaves the array and its count where they are. Then the test says,
     where it is false, that the last element was the first one, so its block is
     that of `top`. It is so of the first element alone, and of a test that says
     exactly that: `n > 1`, `a[1]` and a count that changes in between stay
     errors. The two locals may be declared in one statement. (`onlySifts` and
     `tells` in `removedAt`; tests `ownership-heap-sift.c`,
     `test/Guards/heap-pop.c`.)
352. **A node that was given on one path, and made on another.** `if (c->broken)
     { conn_free(c); c = conn_open(p); } idle_push(p, c);`: of `c->next` the
     function knows nothing where it was given `c`, and that it is null where it
     made one. Amendments 49 and 117 compare such a link when the program runs,
     but of a node that came from two places they asked only what the call
     returned. Where each path knows nothing of the link, or has a node that
     owns nothing yet, it is compared as well. A path on which the link is known
     to own a block, or on which the node comes from a function whose node may
     have one, stays an error. (`OwnerState::unasked`, which `join` merges;
     tests `ownership-given-or-made.c`, `test/Guards/given-or-made.c`.)
353. **What runs before the element is cleared.** `row *r = st->buckets[i];
     while (r) { …; version_free(st, v); …; } st->buckets[i] = NULL;` was an
     `owner-slot`: the loop calls a function that is given `st`. A function of
     the file that never names the array's member, nor anything it calls, and
     that copies no struct with owners in it, cannot read the element, so it may
     run in between; so may a call that only takes text, and one that ends the
     program (`if (r->users) abort();`). (`neverNames`, `givesUp` in
     `leavesAlone`; test `ownership-cleared-around.c`.)
354. **What a function that only tests says.** `if (topic_empty(t)) { *at =
     t->next; free(t); }`, where `topic_empty` returns `!t->children &&
     !t->subs`, was an error: the rules decide in one function, and nothing in
     this one said that `t->children` is null. A test that several places need
     gets a name, so that such functions are in every program. Where the body of
     the function is in the file, and only tests (it assigns nothing but its own
     locals, and what it calls changes nothing), what each of its results says
     of its parameters is read from it once (`toldBy` in
     `lib/Frontend/SafePredicates.cpp`): which pointers below them are null or
     are not, and what a tag is. The caller refines what it knows of its
     arguments as its own test would (`refineTold`), also for `is_empty(s) ==
     false` and `assert(is_empty(s))`. `!s || !s->top` says that `s->top` owns
     nothing: nothing is below a pointer that is null. A loop in the body says
     nothing but what its `return`s do. A struct that begins with an array
     (`char name[16];`) is also no longer taken to be in each block of
     characters that a call releases. Tests `test/Safe/ownership-predicates.c`,
     `test/Convert/message-broker.c`.
355. **An assert that ends the program where `realloc` failed** (amendment 299).
     `p->kids = realloc(p->kids, size); assert(p->kids);` is read as `if
     (!p->kids) abort();` is: the next statement ends the program where the
     place is null. That is a call that does not return, under any of the forms
     that an `assert` of a C library expands to (a statement expression with an
     `if`, a conditional expression, `__builtin_expect` around the test);
     `assert(p->kids && ready)` says it too, `assert(p->kids || ready)` does
     not. With `NDEBUG` there is no test, and the statement is the error that it
     was: the old block is lost where `realloc` fails.
356. **A node whose neighbor goes** (amendments 139, 243 and 265). In `n =
     r->next; list_remove(l, n); r->len++;` the function takes out and releases
     the node that it is given, which is not `r`: `n` is below `r`. So what a
     call releases of a parameter ends no borrow of a node that is above the
     argument, or that a test told from it (`areOtherNodes`), unless it also
     releases what it reaches from that parameter; the same for `list_remove(l,
     r->next)`, where only `r`, and what is above it, is known to be another.
     Three things that stood in the way of using this: a block of characters or
     numbers that is released or stored says nothing of which node is above
     another (`r->text = text;`); a place whose block `realloc` was given may be
     set after statements that read the same member of another such node
     (`memcpy(text + r->len, n->text, n->len); r->text = text;`); and a link
     that an `if` reads and another one sets may have a store to a member of the
     node that it led to between the two (`if (r->next) r->next->prev = r;`).
357. **A link that only goes up** (amendments 175 and 256). `n->left =
     insert(n->left, n, key);` takes the block out of `n->left` and is given
     `n`, which is right where the callee does not reach `n->left` through its
     second parameter. Storing that parameter in a member that owns nothing
     (`made->up = up;`) was such a use, as what has the node afterwards may lead
     to it. It is none where the function and all that it calls only store that
     member, copy it to the same member of another object (`r->up = n->up;`) and
     compare it (`onlyKeepsLink`): nothing goes up. `n->up->left`, and `for (at
     = n; at->up; at = at->up)`, which copies the link to a local, keep the
     error.
358. **A list that is cut after its last node** (amendments 224, 288 and 324).
     In `while (*at && keeps(*at)) { last = *at; at = &(*at)->next; }` the local
     `last` has the node whose link `at` points to, in any turn of the loop, so
     what is released from `*at` on is not `last` (`noteStep`). Two calls said
     less than they could between the two: one that is given a struct that leads
     only to numbers and characters (`clear(&s->entries[i]);`) changes nothing
     of which node is above another, and a function of the file that releases
     its argument, and does nothing else with it, puts no node below another, as
     `free` does not.
359. **A list that is built in a local** (amendments 80 and 91). What a function
     changes of a parameter was not known once it took the address of a pointer:
     `struct type *first = NULL, **last = &first; … *last = t; last = &t->next;
     … return first;` ended every borrow from what its callers gave it. An
     assignment through a cursor that has `&first` changes that local, which no
     caller has (`rootsOf` with `place`); and where the address goes only to
     cursors that are themselves only assigned and dereferenced, `first` is
     given what is stored through them, and nothing else (`settleCursors`). A
     cursor that may point into a parameter as well, or one that is given to a
     function, is as before. Nor is anything of a parameter reached by a variable
     whose address is given to functions as a `T *WEAVEC_OWNED *`
     (`arguments(&in, …)`): what they leave there is a block that nothing else
     owns.
360. **A number read beside its block.** `join(a->weight, a, b)` was
     `owner-moved`, and `join(a->weight + b->weight, a, b)` was not. An argument
     that is a number was read before the call, in any order of evaluation: it
     says nothing of what the callee does. A pointer into the block
     (`&a->weight`) stays an error.
361. **The links in a tagged union** (amendment 257). A node that is released
     with a link of which nothing is known (`t->next`) is asked when the program
     runs, where the function dealt with another link of it. That may be a
     member of a union in the node (`if (t->kind == LIST) type_free(t->item);`),
     and it may have been given up on some paths alone; `releasesOthers` did not
     see either.
362. **A struct that is chosen.** `struct list r = c ? a : b;` was an error, as
     a struct with owners was only moved from one place. It is read as `if (c) r
     = a; else r = b;`, which a C function's body then has for good
     (`givenApart`, in `SafeSpelling.cpp`; amendment 156): `r = first ? next :
     other ? either(r, next) : both(r, next);` too, a member as the target
     (`q->found = c ? a : b;`), and `return c ? a : b;`. What was not chosen
     still owns its blocks: `free(c ? b.ids : a.ids);` releases them. An
     argument of a call (`f(c ? a : b)`) is still to be one struct.
363. **Flags that are set at once.** `first = other = 0;` says what both are, as
     `first = 0; other = 0;` does. The paths that amendment 123 keeps apart knew
     it of `other` alone (`PathTests::valueOf`).
364. **The node before, and one that was taken out.** `gone = rest; rest =
     rest->next; gone->next = NULL; free(gone);` in two blocks, each with a
     `gone` of its own, made the first the node that the second walk left
     behind, as it assigns its link (amendment 174): `rest` then owned nothing.
     An assignment of null links nothing (`assignsLink`). What the locals are
     given is now walked in the order of the source, and not by address.
365. **Which borrows follow a block that moves, by its type.** What points
     somewhere below `t` was taken to be, perhaps, in each block that leaves
     `t`: after `*t->last = m;`, a subscriber that is unlinked from `t->subs`
     and released ended `m`, a message. A borrow follows only a block that may
     hold what it points to (`mayBeBehind`, amendment 227).
366. **What a function did not make is below a block only from then on.** `if
     (!j->name || !j->inputs) { job_free(j); return NULL; } j->next = r->all;
     r->all = j;`: the release runs while nothing but what `job_add` made is
     below `j`, and what it frees is no block of `r`'s. That `r->all` goes below
     `j` was held for the whole function, so that each call of `job_add` ended
     the pointers to the jobs made before. It counts now from the statement that
     stores it, as for a parameter that a function takes over (RFC 0066,
     amendment 9): a release before that, which no loop or label runs again with
     the same object, only ends what the function made (`givenBefore`). And what
     another function stores below it (`take(r, j);`) counts too, which a load
     around the argument had hidden. A block may come out of a `?:` whose other
     arm is null (`armsOf`). Test: `test/Safe/ownership-released-before.c`.
367. **Null members of a node that a call takes out.** `if (c->here) continue;
     unlink_age(w, c); free(c);`: the caller knows that `c->here` is null, and
     `unlink_age`, which takes the block of `c` out of its list, assigns no
     member `here` of anything. The node that the caller then has was given the
     states that the function leaves, which knows nothing of `here`, and the
     release was an error. What was null before the call, and what nothing that
     the call runs assigns (`writesNoneOf`), is null after it (`linksKept`).
     Test: `test/Safe/ownership-empty-unlinked.c`.
368. **A node that a cursor stands at, given to a function.** `while (*at &&
     (*at)->next) at = &(*at)->next; if (*at) { conn_free(*at); *at = NULL; }`:
     `conn_free`, a `static` function that releases its parameter, was an error,
     for this call might give it a node whose `next` owns one. Where the
     function releases `*at` itself nothing is asked, for the place has no name.
     The link is now one whose state is not known (amendment 49): the compiler
     compares it with null where the node is released. What else the node owns
     is an error still. Tests: `test/Safe/ownership-released-at-cursor.c`,
     `test/Guards/released-at-cursor.c`, `test/Driver/safe-fix-connections.c`.
369. **A call that only stores an element.** A heap whose elements know where
     they are has one function that puts an element in its place, `static void
     put(queue *q, size_t i, job *j) { q->heap[i] = j; j->place = i; }`, and its
     sift is `put(q, i, q->heap[parent]); i = parent;`. Written out (`q->heap[i]
     = q->heap[parent];`), the rules follow which element is there twice and
     which store fills it. Through the call each move was an `owner-slot`. Such
     a call is now read as what its body does: where the body is one store of a
     parameter in an element of an array that another one points to, at an index
     that is a third, and stores of numbers in the same block, and the arguments
     have no side effects. Only ownership's rules read it so, and only where
     that leaves fewer errors than the call does; the code that is made has the
     call. What the rules ask the compiler to do with an argument (amendment
     229) is done with the argument; where it would be done after the store
     itself, which the code does not have, the call is read as a call. The fixer
     proposes nothing in those lines. Not done in C++, where a container does
     this. Tests: `test/Safe/ownership-stored-by-a-call.c`,
     `test/Guards/stored-by-a-call.c`, `test/Driver/safe-fix-ticker.c`.
370. **What a function preserves, below `const`.** `blob_ref(e->data)`, of a
     `const struct entry *e`, was `owner-path`: the function is not one that
     takes a pointer to `const`, because it counts one up. What the `const` is
     for is that the caller's borrows go on, and a parameter that is
     `WEAVEC_PRESERVES` says just that (RFC 0066), except for a table of
     pointers, which the function may move. So it may be given what is reached
     through a pointer to `const`, unless what it points to may own such a
     table. It may add a block where there was none; a caller that stores its
     own there afterwards loses that one, which is a leak. `weavec fix` writes
     `WEAVEC_PRESERVES` where the function's file shows it. Tests:
     `test/Safe/ownership-preserved-below-const.c`,
     `test/Driver/safe-fix-snapshots.c`.
371. **A node that is stored through a link of its own.** `b->prev = next ?
     next->prev : d->last; if (b->prev) b->prev->next = b; else d->first = b; if
     (next) next->prev = b;`: after the assignment through `b->prev`, `b` was
     moved and used again. Through a local (`prev->next = b;`) it goes on as a
     borrow, and through a link of the node that is taken out as well (amendment
     120). Now it does here too: a borrow of no place that is known, for the
     node before `b` may be any. That `b` is given to another owner or released
     is an error as before. A release of the list by another name ends such a
     borrow no more than it ends one that a walk found: the block of `b` is then
     used as what it was. Test: `test/Safe/ownership-linked-through-itself.c`.
372. **Loops that empty an object.** `void queue_free(queue *WEAVEC_OWNED q) {
     job *j; while ((j = queue_pop(q))) job_free(j); free(q); }` is how a queue
     is released, and it was an error: that `q->head` is null where the loop
     ends is a promise of `queue_pop`, whose body is in another file or takes
     what a third function found. The loop says what the program means, so the
     rules believe it, and the compiler compares: where such a loop ends by its
     condition, and the function rests on the owner being null (it releases the
     object, leaves the object's scope or returns while the parameter is
     `WEAVEC_DROPS`), the owner is compared with null there, and the program
     stops with `owner-leak` if something is left. What tells such a loop is its
     condition (or that of the `if (!j) break;` in a loop that has none): a call
     that returned an owner from an object and now returned null; a call that
     returned no more than a number, or the object's own number (`q->n > 0`), if
     the loop gives the object to a function that may change it. The owner is
     the only one in the object that has blocks of the type returned, or, for a
     number, blocks with links to each other: of an array, which stays when it
     is empty, nothing is believed. The function must come to the place that
     needs it whenever the loop has ended, so that no program stops for what it
     was not going to release; otherwise it is an error as before, as it is
     where another way out of the loop (`break`) leads there. And a local that a
     call fills through its address (`while (queue_next(q, &j)) free(j);`) is
     released as one that it returned is: its link is compared when the program
     runs (amendment 117). Tests: `test/Safe/ownership-drained.c`,
     `test/Guards/drained.c`, `test/Driver/safe-fix-block-editor.c`.

## Measured gates

Measured on darwin-arm64 (Homebrew LLVM 23.1, `dev` preset) on 2026-11-11.
The conversions were made by Claude subagents (the session's model), each
given a brief, the rules page and the RFC, starting from RFC 0042's typed
conversions; they used a copy of the compiler frozen at their start, and
the compiler changed after them (amendments 5 to 9, from what they
reported). Every result below is the final compiler's: each library was
compiled again with it (one more round where it reported something: zlib,
bzip2, cJSON, the `lzw` port and the C port), and every project's tests
were rebuilt and run with it in the three modes (D default, F
`-fweavec-safe-checks=full`, V `-fweavec-checks=verify`). Rounds count whole
compiles of the library with `-fsyntax-only -fweavec-safe`. Lines changed
are added plus removed lines of the library against RFC 0042's typed
version, as a share of the original's lines. The working copies, records
and logs are in `build/rfc43/` (not committed).

| Project | Functions safe (guarded): RFC 0042 → 0043 | Lines vs typed | Rounds to zero (first annotated round's errors) | Tests, D/F/V | First-round errors that were real defects |
| --- | --- | --- | --- | --- | --- |
| jsmn | 6/6 → 6/6 (0) | 0 | 0 (0) | pass | none (no pointer fields) |
| http-parser | 18/18 → 18/18 (0) | 0 | 0 (0) | pass | none (4 reference fields) |
| sds | 48/53 → 47/54 (7) | 14.0% | 2 (38) | 46/46 | 3, all upstream: failure paths that lose the string (`s = sdsMakeRoomFor(s, …)`, `sdscatvprintf`, `sdssplitargs`' `vector = s_realloc(vector, …)`) |
| cJSON | 116/122 → 115/129 (14) | 22.5% | 4 (127) | 17/18, as RFC 0042 (`stack-escape` in `misc_tests`) | 1, upstream: `cJSON_AddItemReferenceToObject` leaks the reference when `strdup` fails |
| zlib | 153/170 → 155/172 (17) | 2.6% | 6 (120) | pass | none |
| tinyexpr | 47/51 → 47/51 (4) | 12.6% | 3 | pass | none |
| inih | 11/14 → 11/15 (4) | 6.4% | 2 | 15/15 configurations | none |
| bzip2 (held out by RFC 0042) | 61/73 → 64/78 (14) | 6.5% | 4 (48) | 12/12 | none |
| `lzw` port | 19/19 → 19/20 (1) | 2.8% | 2 | 971/971 | its benchmark driver's leaks on error returns (the port's, not Go's); one more found by the final compiler |

The port (G5): an LRU cache specified in `build/rfc43/g5/BRIEF.md` (a
doubly linked list and a hash map written by hand, eleven operations,
property tests against a model, a fixed benchmark), written by two agents
started at the same moment, one in Safe C and one in safe Rust.

| | Rounds to a clean build | Rounds to tests passing | Wall time | Library lines | Functions safe | Benchmark (×R, 20 runs, best of 3) |
| --- | --- | --- | --- | --- | --- | --- |
| Safe C | 2 (8 errors: `owner-path` 4, `escape` 2, `owner-leak` 2), and 1 with the final compiler (1 `owner-leak`) | 2 | 4 min 31 s | 337 | 22/22, no guarded helper; 1 owner field, 4 reference fields | 1.81 (1.71 without reference tests) |
| Rust (no `unsafe`) | 1 (0) | 2 | 1 min 31 s | 349 (286 without comments and blanks) | — | 1.32 |

R is the Safe C sources with `clang -O2`; both print the same line.

| Gate | Result |
| --- | --- |
| G1 Rules | **Pass**: `test/Safe/ownership.c` has accepted and rejected forms of every rule, each error a note; `resources/safe-c/rules.md` gives each rule a rejected and an accepted example, which `docs/scripts/check-examples.py` compiles. |
| G2 Seeded bugs | **Pass, on mechanical seeds.** `build/rfc43/g2/seed.py` seeds, at every release in a safe function of the nine conversions and the C port, a removed release, a duplicated one, a use right after it and a borrow read after it, and duplicates each allocation (372 mutants; 6 of them, a second call of zlib's `WEAVEC_DROPS` destructor and reads after it, are not bugs). Of the 366 bugs, 347 (94.8%) stop the compile with the expected rule and none with another. The 19 that compile: releases through cJSON's hooks after a call that leaves an owner unknown, tinyexpr's `te_free_parameters` (a helper that releases a fixed array of owners, which is not checked, amendment 14), and zlib's `deflateEnd` in two error paths (owners below a borrowed parameter are the caller's). The agent-written plausible bugs the body asked for were not made. Today: none stops the compile. |
| G3 Conversion | **Partly met.** Every project compiles and passes its tests in the three modes. The 90% of functions safe holds for jsmn, http-parser, zlib, tinyexpr and the port; not for cJSON (89.1%), sds (87.0%), inih and bzip2 (73% and 82%, as under RFC 0042). The 5 points of lines hold for jsmn, http-parser, zlib and the port; not for sds, cJSON, tinyexpr and inih, whose ownership by flag, by outcome and through an interior pointer (S0's M3 to M5, not built) was rewritten into safe code or guarded helpers. |
| G4 Held-out | **Pass.** Run after the owner allowed it, by two agents given the guide and `--weavec-explain` only (`build/rfc43/g4/BRIEF.md`), each from the unchanged upstream. **parson** (ec53fb6): 143 of 148 functions safe (96.6%); 9 rounds (263 errors, then 25, then none; the first is RFC 0041's rules); 46% of its lines changed; 362/362 tests in D, F and V. Its 5 guarded functions: the release through the user's free hook (`pointer-bytes`), the pair that takes a value only when the call succeeds (M3), and two the struct-return false trap forced (amendment 16). **c-algorithms** (90c1c80): 169 of 209 safe (80.9%); 4 rounds (262, 137, 0); 19.9% of its lines; 16/16 test programs in D, F and V. Its 40 guarded functions are mostly the AVL and red-black trees' rotations (through `parent` references: `owner-path`), the lists' unlinks and iterators, and `void *` adapters. Defects: one in c-algorithms, upstream: `trie_insert_binary` and `trie_remove_binary` read one byte past the key (a first-round `index-single`; the original, guarded, stops with `global-buffer-overflow` at `trie.c:314`). The agents found an ownership hole and four false errors and traps, fixed in amendment 16, and reported what remains: an in-out owner slot (`T *WEAVEC_OWNED *`) given a holding owner is `owner-leak`; containers of the caller's values need `WEAVEC_ESCAPES`, whose stack check traps tests that store stack addresses; `owner-path` rejects passing a reference to any function that may change owners, even one that only updates a count; a `stale-borrow` message can name the wrong owner; a project's own allocators and release functions cannot be declared (M10); `weavec.h`'s `[[…]]` fails `-std=c89 -pedantic-errors`. |
| G5 The port | **Partly met**: 100% of the C library safe with no helper, tests pass in the three modes, the same output. Safe C runs at 1.37 times the Rust port, over the 1.25 the gate sets; the reference tests are 0.10 of R of it, the allocator and the checks the rest. Rust took 1 round and 1.5 minutes, Safe C 2 rounds (3 with the final compiler) and 4.5. The C design needed 4 reference fields where the Rust one used indices into a vector. |
| G6 Defects found | Five defects in the original code, all leaks on failure paths: sds's three and cJSON's one above, and bzip2's `BZ2_bzclose` (when its second close fails), found while reading for the conversion. One use after free found at run time: zlib's `deflateReset` leaves `gzhead` pointing at a header the caller may free; a safe function's load of that reference stops with `heap-use-after-free`, and AddressSanitizer reports the same read in the original zlib (`build/rfc43/s7/zlib/probes/own/gzhead-uaf.c`). In the held-out projects (G4), one more, upstream: c-algorithms' `trie_insert_binary` and `trie_remove_binary` read one byte past the key, which the guarded original reports too. The leaks were not reproduced under a leak checker. |
| G7 Cost | **Run time, of the reference tests: pass** (each program with and without them, same sources and compiler: cJSON, http-parser, jsmn, `lzw`, sds 1.00; inih, tinyexpr 1.01; zlib 1.01; the C port 1.06). **Against RFC 0042's T: not met for sds and cJSON**: 2.09 and 2.11 times R against 1.69 and 1.90. RFC 0042's typed sources built with the final compiler run at 1.69 and 1.88, so the difference is in the conversions' rewrites (sds's guarded rebase helper, whose results are checked against the shadow; cJSON's list edits that now walk from the parent, and its helpers), not in the compiler. The others are within run-to-run noise of T (jsmn 1.26, zlib 1.15, inih 1.71, tinyexpr 1.16, http-parser 1.17, `lzw` 1.13). **Compile time: not met**: `-fsyntax-only` takes 1.36 to 1.54 times as long with the rules as without (`-mllvm -weavec-ownership-rules=0`) on zlib's `deflate.c` and `inflate.c`, `cJSON.c` and bzip2's files, 20 to 35 ms more per file. |
| G8 Verify | **Pass for the tests**: no `weavec.proven` in any conversion's tests in V (sds's probe of the upstream `sdscatsds(s, s)` use after free, outside its tests, reports it). The seeded bugs that compile were not run under V. |
| G9 No change elsewhere | **Pass**: `corpus-gate.py --quick` passes, and every config of the quick set guards, proves and leaves unguarded exactly the accesses it did in RFC 0042's run (`build/corpus-quick-42.json` against `build/rfc43/corpus-quick-43.json`). The Linux build and tests (Docker, `ci-release`) pass, and so does `ci-tidy` over the new code. |
| H1 Hygiene | **Pass with amendment 15**: library 17,487 of 17,500 lines, runtime 9,976 of 10,500. |

137. **An owner stored over at once** (O3). `it->title = strdup(a); it->title =
     strdup(b);`, where `it` borrows an element of an array, or is a reference,
     was accepted. The dataflow does not follow what such a place holds, since a
     store through another pointer may change it, and says nothing of what it
     does not know. But where nothing between the two stores could have done so,
     the first block is lost for certain, and that is `owner-leak` now
     (`lib/Frontend/SafeRefills.cpp`).

     The search starts at each store of a block (an owned call, or an owner that
     is a local) in a member or an element that the dataflow does not follow, and
     goes on while there is one way to go: through a block, and past a test of the
     slot itself, where it is not null. It ends at whatever may take the block or
     change which slot the expression names: a load of the pointer other than to
     test it or look at its block, a store to a variable or a member that the
     expression names, or through a pointer to anything but characters, the address
     of one, a call that is given a pointer through which it could, and any function
     of the program but one whose body changes no owner. A choice between two ways
     that does not test the slot ends it as well: what the program tests there may
     say that the slot is empty.

     Found by mutating converted programs, with the leaks that RFC 0065 reports.
     What it does not find is left to that.

138. **An element whose place the last one takes, unless it is the last** (O1,
     amendment 136). A binary heap's pop and a removal from an array that has no
     order take one element out and put the last in its place, and the element
     that goes may be the last one itself:

     ```c
     struct item *top = h->a[0];
     struct item *last = h->a[--h->n];
     if (h->n > 0) {
       h->a[0] = last;
       sift_down(h, 0);
     }
     return top;
     ```

     It was rejected three times over: `top` still borrowed from `h->a[0]` where
     nothing was stored, and `last` was lost there. Both are the same block then,
     and `h->a[0]` is no element.

     A test says which. For an element `a[i]` that is taken out, and the element
     `a[k]` that is stored in its place (directly, or through a local that was
     read from it), the test must say `i != k` where the store is and `i >= k`
     where it is not: `i < k`, `i != k`, `i + 1 < n` for `k = n - 1`, `--n > 0`
     and `n` for `i = 0`, and the same tests turned round, with the store in the
     `else` or after an `if` that leaves. Both indexes are sums of variables and
     constants (as in amendment 40), followed through the statements between that
     step them. Nothing between the two may read the array but the read of
     `a[k]`, and where the test fails neither the array nor the local that holds
     `a[k]` may be named in the `if`.

     The function then takes `a[i]` at once, as if it were assigned next, and the
     compiler clears the element where it is read, with amendment 136's marker.
     Where the store is not made the element is empty and past the end, and the
     local that was read from it is null, which the flow knows on that edge
     (`removedAt`, `removedTests`). `free(a[i]);` in place of the read is the
     same.

     The other order, `last = a[--n]; if (i < n) { free(a[i]); a[i] = last; }`,
     failed too: what amendment 136 takes for a program that says itself what the
     array holds is not one where the tests around say that `a[i]` is not the
     element that was read (`testedApart`).

     A test of the pointers, `if (top != last)`, is not read: the compiler's
     clearing would change its answer.
139. **A result is a borrow of what its function walked** (O2). `struct entry
     *find(struct map *m, …)` with a loop over `m` gave its callers a borrow of
     `m` only with `WEAVEC_LIFETIMEBOUND`. Without it, and with the body in the
     same file, `e = find(m, k); map_remove(m, k); return e->value;` passed the
     check, and read a dead block, zeroed, when it ran. A function of the file is
     now read for what its result points into, as it was for the errors in its own
     body, and the annotation is for a function that another file defines.

     The borrow must then end only where it should. `arena_alloc(a, n)` and
     `list_add(l, v)` change `a` and `l`, and what was found in them before is
     still there. Amendment 135 knew this of a function that releases nothing at
     all. It now asks *what* a function releases (`releasesOf`): the types of
     what is given to `free`, `realloc` and the library's other releases, in the
     function and in those of the file that it calls. Two things do not count: a
     block that the function made itself and that owns nothing of another's (`n =
     malloc(…); if (!(n->text = strdup(t))) { free(n); return -1; }`), and a
     block of a type that what the borrow points to cannot be in. So
     `free(n->text)` leaves a pointer to a node alone, and
     `realloc(l->tags, …)` too. A type that is not known, `void`, and a call of
     something with no body end it as before. Test
     `test/Safe/ownership-found-result.c`.
140. **A released struct whose union may own a block** (O1). `free(e)` with
     `e->text` not released is an `owner-leak`; with the same pointer in a tagged
     union it was accepted, since the flow does not know which member the union
     holds, and a program that forgot to look leaked. A release of a local or a
     parameter that points to a struct with a tagged union that has an owner in
     it is now an error if nothing in the function could have looked: no use of
     the pointer reads the tag, names the union or what it is in, or gives the
     pointer (or the part) to a call or copies it. The note has the code: `if
     (e->value.kind == TEXT) free(e->value.text);`. A block that the function made
     itself holds what the function put there, and is not asked about
     (`checkUnions`, `looksInto`). It is a rule against forgetting, not a proof:
     a function that reads the tag and releases the wrong member's block is
     `union-member`'s or the leak report's. Test
     `test/Safe/tagged-union-released.c`.
141. **The node after the one that goes** (O2). In `next = n->next; if (n->v == v)
     drop(l, n); n = next;`, where `drop` is a `static` function that takes `n`
     out of the list and frees it, `next` ended: the function releases a `struct
     node`, and `next` points to one. But an owner in the block of `n` owns
     another block than `n`'s. So a local that was read from an owner in what `n`
     points to, with `n` unchanged since, is not what a function releases that is
     given `n` and releases that block alone, not one that it reached from it
     (`BorrowState::after`, `Releases::inside`). Test
     `test/Safe/ownership-next-kept.c`.
142. **A node passed beside its list** (O2, `call-alias`). `insert(l, l->head, n)`,
     which puts `n` before a node, was rejected: `insert` may change the owners
     that `l` leads to, and `l->head` is below them. The rule protects what the
     callee's own check rests on, that no other name reaches the owners it
     changes. A `static` function that names no owner in what the parameter
     points to (`at->prev`, `at->v`, a comparison), and releases no block that
     this may be in, uses it as it would a reference that it loaded, and those
     may point anywhere already. Such an argument is no alias (`onlyRefers`).
     Where the callee is in another file and takes the pointer to `const`, the
     note says what helps there: a key by value. Test
     `test/Safe/ownership-beside-list.c`.
143. **A block stored through a local (amendments 37, 75 and 100).** `struct
     table *t = &d->tables[g]; t->buckets[i] = e;` and `struct entry **bucket =
     &t->buckets[i]; *bucket = e;` store `e` below the parameter `d`, and a
     function that says `WEAVEC_OWNED WEAVEC_ESCAPES e` was told that it does
     not, unless it named the whole path. A local that is given nothing but
     addresses inside what one parameter points to, through owners at most,
     stands for that parameter (`insideParameter`). A block given to
     `*bucket`, where `bucket` is given only the addresses of owners, has moved
     as it has through a member, so that `e->chain` is still known to be null
     where the function returns without taking `e` (`throughSlot`).

     A function that returns a pointer says with it what it took: after `p =
     malloc(...); if (!p) return NULL;`, `return p;` returns no null, and
     `if (p) p->value = value; return p;` is followed as its two results
     (`WEAVEC_OWNED_IF(return)`). And the note no longer offers
     `WEAVEC_ESCAPES` for a parameter that is taken with some results only,
     which is an error. Tests `test/Safe/ownership-through-slots.c`,
     `ownership-result.c`.

     Amendment 53 keeps the `const` that callers go by. Now that a struct may
     become a `void *` anywhere (RFC 0054 amendment 34), a pointer to `const`
     that is given to a `void *` that is not is `owner-path` too, as it is for
     a struct with owners.
144. **A view of the struct itself (§5).** `struct session s =
     session_new(store); tick(store); session_run(&s);` was `stale-borrow`,
     though a `struct session` holds the `struct store *` it was given and
     nothing that the store owns. If no pointer in what a function returned can
     point, by its type, into a block that the parameter's struct owns, at any
     depth, the result is taken to point where the argument does
     (`pointsAtItself`), and ends when that ends. Test
     `test/Safe/ownership-view-of-itself.c`.
145. **A table that is only read (amendment 23).** `struct site **more =
     calloc(...); find(more, n, key); more[i] = s;`, where `find` takes
     `struct site *WEAVEC_OWNED const *`, was `owner-path`: the local took its
     type from the first place its block went, with the `const` of a function
     that only reads the table. A place whose elements are `const` says nothing
     of a local whose are not. Test `test/Safe/ownership-table-read.c`.
146. **The value of a statement expression (§4, §5).** `struct node *n = ({
     struct node *made = node_new(p); made; });`, as a macro writes it, lost
     what `n` points into: `made` had ended before its value was read, and what
     it borrowed was forgotten with it. The locals that such a value names now
     last until the statement that uses it was looked at (`valueLocals`), so
     that the value is the borrow, or the owner, that they were. A use after a
     release that went through such a macro was accepted before. Test
     `test/Safe/ownership-statement-values.c`.
147. **One error for a struct (§4).** A local struct that goes out of scope
     while two of its members may own blocks was two errors. Where one function
     of the program takes a pointer to it that says `WEAVEC_DROPS`, it is one,
     and its note says the call: `release what it owns before this:
     'weavec_arena_free(&a);'`. Test `test/Safe/arena.c`.
148. **The address of a link, kept (`field-address`).** `q->tail = &job->next`
     is how a queue in C appends without a test. The address of a pointer field
     may be stored in memory where the declaration of that place says of the
     pointer what the field's own does (`struct job *WEAVEC_OWNED *tail`): the
     test that amendment 90 made for results. `escape` looks at what it points
     into, as at any address. A field with a count is not such a one, since the
     count is not found through the address.

     `*q->tail = job` is an assignment to an owner of which nothing is known, so
     the program compares it with null (as amendment 49 does), unless the
     function reads the link itself. It may be an owner that the function follows
     by another name: one whose address the function takes, and that was empty,
     may own a block from then on. An address left behind in a block that is
     released is a reference like others (RFC 0058): the block is not used again
     while it is kept, so a store through it reaches no other object, and the
     checked build reports it. Tests `test/Safe/kept-slots.c`,
     `test/Guards/kept-slot.c`, `test/Convert/queue-tail.c`.
149. **Links in a struct of their own (amendments 24, 28, 49, 72 and 120).**
     `n->link.next` and `n->link.prev`, where the node embeds a struct of its
     links, were owners as others are, and none of the forms by which a node
     enters or leaves a list knew them: a doubly linked list written so, or one
     made by the macros of `<sys/queue.h>`, could not be. A link of a node is
     now any owner of the node's type that the node reaches by members, with no
     pointer between (`nodeMember`, `linkIn`), wherever an amendment above says
     `n->next`. Two structs of links in one node are two places. The programs of
     the measured gates were compiled again with their links moved into a struct
     (60 of them): each has the errors it had before. Tests
     `test/Safe/ownership-link-struct.c`, `test/Guards/link-struct.c`,
     `test/Convert/connection-table.c`.
150. **Taking nodes out as the list is walked (amendments 24, 28 and 29).** In
     `for (n = s->first; n; n = next) { next = n->next; ... }`, a node that
     leaves the list through `n->prev->next = n->next`, through `*n->at`, or
     through a `static` function, ended `next` with it, as if the rest of the
     list were still behind `n`.

     - `next` was read from `n->next`, and no owner of that name was assigned
       since (`BorrowState::link`). The assignment that takes `n` out gives that
       very block to the place `n` was in, so `next` points into what that
       place owns, and the release of `n` does not end it. If `n->next` was
       assigned over in between, if another link of the node goes up, or if a
       function that took `n` out left it with a link, `next` ends as before.
     - `next` may stand for `n->next` in the assignment
       (`n->prev->next = next;`), whether it was initialized with it or assigned
       it once, as a macro of `<sys/queue.h>` does (`savedIn`).
     - `*n->at = n->next`, where `n->at` is the address of the owner that holds
       `n` (amendment 148), takes `n` out as `n->prev->next = n->next` does. The
       program compares `*n->at` with `n` first (amendment 24): a node that
       says it is where it is not stops the program with `owner-leak`.
     - A node may be given to a second list at once: `next` stays with the
       first.
     - One local may look for a node and then hold a new one: `for (n = l->first;
       n; n = n->next) ...; n = calloc(...); ... l->first = n; return n;`. A
       local with no initializer starts as what it is assigned first.

     Tests `test/Safe/ownership-walk-removes.c`, `test/Guards/walk-removes.c`.
     1,250 mutants of five such programs were built and run: none that was
     accepted frees a block twice or loses one, or uses a block through a local
     after its release.
151. **`<weavec/queue.h>`.** The lists of `<sys/queue.h>` are how much of C
     keeps its objects, and its macros declare no owner. The header that comes
     with the compiler has the same macros, for `SLIST`, `STAILQ`, `SIMPLEQ`,
     `LIST` and `TAILQ`, with lists that own their nodes: the head owns the
     first, each node the next, and a node that is taken out belongs to the
     local again. Nothing in it is trusted. The macros are the program's own
     code, and the rules read them where they are used, so a node that is
     lost, freed in the list, used after it was freed, or put into two lists is
     an error at that line.

     Two things differ from the system's. A `TAILQ` node keeps the node before
     it (`tqe_prev`) beside the address of the owner that holds it (`tqe_at`),
     and the head keeps its last node: the system's `TAILQ_LAST` reads a node's
     links as those of a head, which is no conversion that a rule can follow. A
     program that uses only the macros does not see it. And a list says
     nothing of nodes that it does not own; those keep the system's header.

     `weavec fix` writes the include: an ownership error about a node whose
     links a macro of `<sys/queue.h>` declared, or of a project's own
     `queue.h`, carries `include <weavec/queue.h> in place of <sys/queue.h>` as
     a likely fix, before any that would annotate the program (`ownedLists`).
     Tests `test/Safe/queue.c`, `test/Guards/queue.c`,
     `test/Guards/queue-elsewhere.c`, `test/Driver/safe-fix-lists.c`,
     `test/Convert/system-lists.c`.

     *Alternative:* rows of the library table that say the system's macros own.
     A macro leaves no declaration to hang a row on, and its expansion differs
     from one system to the next.
152. **The last node of a list (amendments 24 and 70).** In a list that is linked
     both ways, the last node leaves through the link of the one before it, which
     nothing read from the node says is its owner:

     ```c
     struct job *j = q->tail;
     q->tail = j->prev;
     if (q->tail) q->tail->next = NULL;   // or j->prev->next = NULL
     else q->head = NULL;
     free(j);
     ```

     Storing null in `j->prev->next`, or in the owner `P` where the other way of
     the same `if` does that (or returns after it), takes `j` out: `j` owns its
     block afterwards, as after `j->prev->next = j->next`. The program compares
     the owner with `j` before the store and stops with `owner-leak` if it held
     another block (`__weavec.unlinks`), as amendment 70 has it do. `prev`
     may be read before, into `q->tail` or a local (`Replacements::lastOf`).

     - The node was the last, so its own link has nothing behind it. That is a
       fact of the program as well: where the node is released, the compiler adds
       the test of `j->next` that amendment 117 adds (`dropsLink`), and so it
       does in a `static` function that is given such a node. A function that
       returns one tells its callers so (`OwnerSummary::lasts`).
     - Where the block that the owner held was read before, to be given
       elsewhere (`rest = n->prev->next; n->prev->next = NULL;`), the store cuts
       a list in two and takes no node out.
     - `weavec fix` tells the ends of such a list apart by its links
       (`ownerLinkOf`, `ownerEnd`). The link whose name does not say that it
       leads back (`prev`, `parent`, `back`, `up`) owns, and so does the end that
       it leads from, whichever end the program takes its nodes from. A name is
       used only to choose between two annotations that would both do. The rules
       check the one that is written.

     Tests `test/Safe/ownership-last-node.c`, `test/Guards/last-node.c`,
     `test/Convert/browser-history.c`.
153. **The first node of a list (amendment 49).** `if (q->tail) q->tail->next =
     j; else q->head = j;` was an error at `q->head = j`: that `tail` is null
     says nothing of `head`. It is how most of C appends. One way of the `if`
     stores `j` in the link of a node that the function holds no other name of,
     and the other stores the same `j` in an owner of the same kind. The second
     starts the list, and the program tests that the owner is null there
     (`__weavec.starts`, amendment 49), stopping with `owner-leak` if it is not.
     The condition may be anything: `q->tail`, a count, a flag. An owner that
     the function knows to hold a block stays an error.
     Test `test/Guards/last-node.c`.

     *Alternative:* the likely fix of RFC 0061 amendment 2, which tests the owner
     in place of the tail. It asks for a change of a program that is correct, and
     its check costs the same.
154. **An argument into a block that another argument owns.** `call-alias`
     compared the owners that a callee may change with the arguments that have
     owners below them. `push(v, &v->items[i])`, where `push` may move the block
     of `items`, was accepted if an item owns nothing: the callee then read a
     block that it had released. An argument that points into a block which the
     other argument's object owns is `call-alias` too, if the callee may release
     that block: for a function of the file, by what its body releases; for any
     other, if its parameter is neither to `const` nor `WEAVEC_PRESERVES`. A
     pointer into the object itself, such as `&t->n`, is in none of its blocks.
     Test `test/Safe/ownership-alias-block.c`.

     This was accepted before, and what it read was the released block: in a fast
     build zeroed memory of its own type, never another object.
155. **A reference read in the call (`call-alias`).** `mark(h, h->gray[--h->count])`
     was `call-alias`, and `o = h->gray[--h->count]; mark(h, o);` was not. A
     pointer that is read from a place that only refers leads to nothing that `h`
     owns, as far as the rules follow it, whether a local is given it first or
     not. (What it points to was marked when it was stored, so it is not reused
     while the callee has it: RFC 0058.) Given twice, `merge(l->cur, l->cur)`, it
     is still an error. Test `test/Safe/ownership-alias-block.c`.

156. **Parentheses change nothing.** `(v)->items = realloc(v->items, n);`, as a
     macro writes it, was another place than `v->items`, and `(a[i]).name`
     another than `a[i].name`: false `owner-leak`, `owner-slot`, `owner-source`
     and `stale-borrow`, and a pointer stepped in parentheses, `(p += 1)`, was
     stepped twice when the program ran. The rules now read a C function's body
     with no parentheses in it: they are taken out when Clang has built the tree,
     which says without them which operand belongs to what. Reports name a place
     without them too. Tests `test/Safe/ownership-parentheses.c`,
     `test/Guards/parentheses.c`.
157. **What a tagged union holds is not lost (`owner-leak`).** `struct value v =
     parse(s); if (v.kind == INT) return v.as.n; return 0;` leaked the string
     that `v` may hold, and nothing said so: a union's member is an owner only
     under its tag, so that the check at the end of a local left unions out. The
     owners in a tagged union of a local, or of a parameter given by value, are
     now looked at with the others where the function leaves it. None is there
     if the tag that is known on the path is for another member (a test, an
     assignment, an initializer, a callee of the file that leaves another tag),
     if the member is null, moved or released, or after `v.as.n` is used, which
     stops the program under any other tag (RFC 0054 §2). The error says which
     member and under which tags, and the fix is the release of the struct where
     the program has a function for it, or `WEAVEC_BORROWED` on a parameter
     that the function only reads. A copy of the whole struct moves what it
     holds, as before. Test `test/Safe/ownership-union-leak.c`.

     *Alternative:* to test the tag when the program runs, and stop with
     `owner-leak`. A leak that is found on the path that a test does not take is
     not found; Rust drops the value there.
158. **What a macro makes of a statement.** Four more spellings mean what the
     plain statement does. In `(memset(&e, 0, sizeof(e)), e.mark = mark, e.tag =
     n->tag); n->tag = NULL;` the parts of the comma before the move ran before
     it, and nothing but the move stands between it and the assignment of the
     slot. `memset(p, 0, sizeof(*p))` assigns the slot `*p`, as `*p = (struct
     t){0}` does. `&*p` is `p`, taken out of the tree with the parentheses. A
     `void *` argument is what it is under `?:` as well. And an address that is
     given to a call whose result nothing uses, as to that `memset`, or whose
     result is a struct with no member that borrows, was lent for the call and
     is not kept, so that other calls do not reach the local.
     Test `test/Safe/ownership-spellings.c`.
159. **The arm that gave a value (amendment 123).** `#define PUSH(p, t)
     (push(p, t) ? 1 : ((p)->error = MEMORY, 0))`, and `if (!PUSH(p, t)) {
     free(t); return 0; }`: that the value is 0 says that `push` failed, and
     `free(t)` was `owner-moved`. Where a `?:`, a `&&` or a `||` that is tested,
     or given to a flag, has an arm that is a constant (or ends in one, after a
     comma), the paths through its arms are kept apart, and the test goes the
     way of the constant. As with the flags of amendment 123, this is done only
     if it leaves fewer errors. Test `test/Safe/ownership-choices.c`.
160. **Functions with many tests (amendment 123).** The paths that flags and
     repeated tests tell apart are looked at one by one up to a limit, and a
     scanner's function, which asks for the next character again and again, is
     over it: its `if (is_tag)` was then as if the flag were unknown. An answer
     is now forgotten where nothing asks for it any more (what it reads has
     changed on every way there, or no test of it follows), so that paths which
     differ in nothing else are one. If there are still too many, the flags
     alone tell them apart. Test `test/Safe/ownership-flags-many.c`.
161. **An out parameter's block, given on (amendment 96).** `static int
     one(int s, char **out) { char *n = NULL; if (!name_of(s, &n)) return 0;
     *out = n; return 1; }`, where `name_of` is in another file: `*out` was
     taken to be as `name_of` found it, as an owner in a struct is that such a
     function was given. A caller of `one` that forgot the block was no error. It
     is so only for what lies behind the parameter that the call was given.
     Test `test/Safe/ownership-out-again.c`.
162. **Another member is another place (amendment 130).** `h = token->handle; s =
     token->suffix; token->handle = NULL; token->suffix = NULL;`, where `token`
     is a reference: the first store was one that may change what any reference
     leads to, `suffix` with it, and `free(s)` was `owner-moved`. A store to one
     member changes no other, whatever objects the names lead to, unless one is
     on the way to the other, both are in a union, or the store is of a struct
     that holds owners or of a union's tag.
     Test `test/Safe/ownership-other-field.c`.
163. **What a function of the file does to a table (amendments 19 and 26).** Two
     cases of a call that is given a struct with an array of owners in it.
     - *It allocates the table with `calloc` and stores nothing in it*
       (`static int nodes_init(struct nodes *s)`): the elements own nothing, so
       that a caller which fails afterwards may release the table alone. This
       was `owner-leak`.
     - *It only stores blocks in the elements*: `free(nodes.start)` after it,
       with no loop that releases the elements first, was no error, as any
       function given the struct was taken to have emptied the array perhaps.
       A function whose body the unit has does so only if it, or one it calls,
       releases a block or moves an owner out of an array. The rest leaves what
       it found.
     Test `test/Safe/ownership-fresh-table.c`.
164. **Elements one at a time (amendments 10 and 97).** Plain C fills and
     releases small arrays with no loop. Two more of its forms are accepted.
     - *An element that turned out to be null.* After `t[0].name = strdup(s);
       if (!t[0].name) { free(t); return 1; }` nothing was stored, and what is
       known of the table is what was known before the store. The test is of the
       same element, in the statement right after the store or around it, and
       neither changes an index.
     - *Elements released before their array ends.* `free(t[1].name);
       free(t[0].name); free(t);` needs no `t[1].name = NULL;`, nor does
       `free(names[0]); free(names[1]); return 1;` for a local array `names`
       that is only indexed or lent to a call. What comes between the release
       (or the move) and the array's end names only elements that a constant
       index or another member tells apart from the slot; a loop, a `break` or
       an index that is not a constant leaves the rule of §4 as it was.
     Test `test/Safe/ownership-elements-ended.c`.
165. **Streams, directories and pipes (§2, amendment 54; _Future work_).** What
     `fopen`, `fdopen`, `fmemopen`, `open_memstream` and `tmpfile` return is an
     owner that `fclose` releases; what `popen` returns, `pclose`; what
     `opendir` and `fdopendir` return, `closedir`; what `if_nameindex` returns,
     `if_freenameindex`. The rows say so with `ptr:owned(N)`, which `mmap` had,
     and the argument that is released is `handle:release`. So a file that is
     not closed, is closed twice, is used afterwards or is closed by another
     function's hand (`free(f)`, `pclose(f)`) is an error as it is for a block,
     and a struct that keeps one says `FILE *WEAVEC_OWNED out`. The notes and
     the fixer write the function that releases the type (`fclose` for a
     `FILE *` of unknown origin, since most rows that give one name it).
     - *Streams that are always there.* `stdin`, `stdout` and `stderr` (the
       globals whose row is `handle`) are no block. An owner may be given one,
       or may be null, in an assignment, an argument, a result or a branch of
       `?:`, and need not release it. `f == stdin` and `f != stdout` tell the
       paths apart, for a local and for a member. Closing one is allowed, as it
       is in C.
     - *`freopen`* returns its third argument, or null when it closed it. Files
       are the resource an AI port from another language gets wrong most often
       after memory, and the first finding of a trial that wrote `ed`. Tests
       `test/Safe/ownership-files.c`, `test/Convert/log-files.c`.
166. **With which results the library stores a block (§2, RFC 0063).**
     `if (asprintf(&p, "%d", n) < 0) return -1;` was `owner-leak`: the row said
     that a block is stored, and not that a call that fails stores none. A row
     says `owner(>= 0)` (`asprintf`, `vasprintf`, `scandir`) or `owner(== 0)`
     (`posix_memalign`), which reads as `WEAVEC_OWNED_IF(return >= 0)` does; and
     `owner(== 0, freeaddrinfo)`, `owner(== 0, freeifaddrs)` name the function
     that releases the block. A borrow of the list that `getaddrinfo` made ends
     at `freeaddrinfo`. `ptr:owned-if-null(aN)` is the result of
     `realpath(path, NULL)` and `getcwd(NULL, 0)`: a block of the caller's if
     argument N is written as null, and otherwise a pointer to that argument.
     Test `test/Safe/ownership-stored-results.c`.
167. **A function of another file releases what its arguments' types own (§4).**
     `struct user *u = user_find(app, id); log_user(&app->log, u);` was
     `call-alias`, and `u` was stale after the call: `user_find` returns a
     pointer into `app`, and of `log_user`, defined elsewhere, nothing was
     known. Its declaration says enough. Through an argument it may release or
     move what the argument's type owns: the blocks of its `WEAVEC_OWNED`
     members, and what those own. If no such block may hold a `struct user`, the
     borrow is there after the call, and the two arguments are apart. A type
     that is not complete, or a `void *` that owns, may hold anything; a block of
     characters may hold what owns nothing; and an owner that the function
     returns came from somewhere, so that its type counts too. A parameter that
     is `WEAVEC_DROPS` leaves owners that are gone, which another pointer to the
     object would read: there the borrows end as before. For a function of the
     same file, its body is read, as before.

     What the function reaches by another path, a reference in an argument or
     a global, is RFC 0062's: the borrow is held while the call runs.
     Test `test/Safe/ownership-other-files.c`.
168. **A struct that is not defined here may own anything (§4).** Of a module
     with an opaque handle, the rules knew only that the handle's type shows no
     owner: `struct user *u = db_find(db, id); db_compact(db); return u->age;`
     had no error in the files that use `db.h`, and had one in the file that
     defines `struct db`. A pointer to a struct that the program declares and
     this file does not define is now taken to lead to owners, wherever that is
     asked: a call that is given one, not by a pointer to `const`, ends what
     was borrowed from it, as with a type that is known. `db_find` may
     take a `const struct db *`, and a function that releases nothing says
     `WEAVEC_PRESERVES`. The system's own incomplete types (`DIR`) have their
     contracts.
169. **An owner filled again through its address (§3, §4).** The usual loop
     over what a function hands out, `while (next(it, &item) == 0) { use(item);
     free(item); }`, had two errors: `&item` was a use of the freed block, and
     after the loop `item` might own one, because the function leaves with a
     failure what it finds. So had a handle that is closed and opened again in
     one variable. In both, the function is to fill the pointer. If an owner
     that gave its block up is given by its address to a function of another
     file whose parameter is declared an owner there (`T *WEAVEC_OWNED *`, or
     with a condition of RFC 0063), the compiler now sets it to null right
     before the call: the function finds what it finds in a local that was not
     set yet, which a safe function zeroes. It does so only if the block is gone
     on every path that leads there. A function of the same file whose body
     reads the pointer first is an error, as before. (The marks of amendment
     136, `SafeUnit::Taken::Filled`; `TypeMarks::fills`.) Two more of the kind:
     `rc = n < 9 ? next(it, &item) : -1;` keeps what `rc` says of the call, by
     the paths of amendment 123 (`PathTests::armTaken`); and a local whose
     address was only lent to calls is followed after a function of the file
     stored its block (amendment 50). For a pointer that only borrows, which a
     call may set and may leave as it was, the note says to use another pointer.
     Tests `test/Safe/ownership-filled-again.c`, `test/Guards/filled-again.c`.
170. **A function that stores null, given null (§5).** `static void
     set_leaf(struct cursor *c, char *WEAVEC_OWNED leaf) { free(c->leaf);
     c->leaf = leaf; }` leaves in `c->leaf` what it is given, so that after
     `set_leaf(c, NULL);` the cursor owns nothing, and `free(c);` is complete.
     The summary of a function of the file now says which owner below a
     parameter holds what another parameter was given, if it does at each return
     and the parameter is not assigned; a caller that gives a literal null finds
     the owner null.
171. **What a call can end, by what it is given (§5).** Two more cases of
     amendments 119 and 167. In `for (n = db->nodes; n; n = n->next)
     update(n->index);` with an opaque `struct index`, which may own anything
     (amendment 168), the call ended `n`; but what `n` owns does not own `n`, so
     that a call given nothing but a place below the node (`n->index`,
     `&n->index`) ends no borrow of it. And a node found by `struct node **link
     = &db->nodes; while (…) link = &(*link)->next;` is known, after the loop
     too, to be below `db->nodes`: a call whose body changes only what
     `db->pager` owns leaves it. Test `test/Safe/ownership-below-the-argument.c`
     for both amendments.
172. **A `static` function that fills what its callers just made (§3,
     `owner-leak`).** `static int open_files(struct pager *p) { p->file =
     file_open(…); … }` was an error, since `p->file` might own a block, though
     the one caller makes `p` with `calloc` in the line before. Where every call
     of a function is in the file, its callers are asked (amendment 112 asks
     them of a node that is freed): each one's own flow says whether the owner
     below the argument may hold a block at the call, and one that only passes
     its parameter on is asked in turn (`emptyInCalls`, `whoGives`). The owner
     is then null until the function changes it: a second store, or one in a
     loop, is an error as before, and so is any where one call gives an object
     that is filled, where the function calls itself, or where its address is
     taken. Test `test/Safe/ownership-empty-in-calls.c`.
173. **A share given up releases no link (amendment 117, RFC 0064 §3).** After a
     function of the file changed a `struct page` with a count, `unpin(page)`
     was an error: `page->next` might own a block, and `unpin` frees the page.
     It does with the last share alone, and tests the link then. The same test
     file.
174. **Loops that take every match out of a list (§3, amendments 34 and 35).**
     A garbage collector's sweep walks its list with a pointer to the node
     before, and so does a function that removes what matches:

     ```c
     struct object *previous = NULL, *object = vm.objects;
     while (object != NULL) {
       if (object->marked) {
         previous = object;
         object = object->next;
       } else {
         struct object *unreached = object;
         object = object->next;
         if (previous != NULL)
           previous->next = object;
         else
           vm.objects = object;
         free(unreached);
       }
     }
     ```

     Every spelling of it was rejected: amendment 34 took a node out of a list
     through `object->next` itself, and only once. Now the locals after the
     node take part. One that is given the node's link (`next = object->next;`,
     or the walk itself) *goes on*: it keeps the link that it was read from,
     and, once a place was given that link, it points into the block that the
     place owns. A local that is given the walk's node and released, or put
     into another list, is its *victim*: it takes the block when the place
     where `previous` says that the node is, `previous->next` or the head, is
     given what is after the node. `previous->next = object;` after the walk
     went on is then `previous->next = unreached->next;`. The link may be read
     once more after the node was taken out (`object = object->next;` just
     before `free(unreached);`): it goes to the same block, unless the link was
     given another since.

     What amendment 34 asks holds as before: `previous` is null at the first
     node, and at each other the node whose link the walk read. A loop that
     moves `previous` only sometimes, or to the node it releases, is an error
     at the assignment of the link. Tests:
     `test/Safe/ownership-remove-matches.c`, `test/Convert/remove-matches.c`.
175. **A node is released by a function that does not reach its link (§2,
     amendment 112).** The sweep above releases a node with
     `object_free(unreached);`, and `unreached->next` was given to the list
     and not cleared, so the call was an error where `free(unreached);` is
     none. It is accepted if every call of the function is in its file and
     neither it nor a function that it gives the node to names the member; a
     function that does, or whose address is taken, still wants
     `unreached->next = NULL;` before the call. Amendment 112's question, what
     the calls leave in the member, is asked of the callers' own callers where
     they pass on a node that they were given. And such a call ends no fact
     about global owners if the local had its block. Test:
     `test/Safe/ownership-untouched-link.c`.
176. **A result that is null for a size of 0 (§2).** An interpreter allocates,
     resizes and releases through one function, `reallocate(pointer, old,
     new)`, which with a new size of 0 calls `free` and returns `NULL`, and
     every `FREE(type, pointer)` calls it and drops the result: an
     `owner-leak`. The result of a call that nothing keeps is no error if each
     `return` of the function that can run for the call (amendment 178)
     returns null. Test: `test/Safe/ownership-null-for-zero.c`.
177. **What a part of an object owned is released with it (§2).** `string =
     (struct string *)object; free(string->chars); free(object);` is how a
     function releases an object of one of several kinds. `string` and
     `object` name one block under two types, so nothing followed
     `string->chars`, and it had to be cleared in the next statement. It need
     not be if the block is released in one of the statements that follow, in
     the same list, and those before it do not use the member, return or jump:
     the two locals are never assigned, nothing else in sight points to the
     block, and a function of the file that takes the block does not reach the
     member (amendment 175). (A function of the program that runs in between
     finds it null, as at any other owner that has no name: RFC 0062 §5.)
     `free(string);` asks what `object->next` holds where it asked what
     `string->object.next` does. Test:
     `test/Safe/ownership-released-parts.c`.
178. **What does not run for a call (amendments 39, 111 and 135).** What a
     function may change and what it may release is read from its body and the
     bodies of what it calls. `reallocate(pointer, size, 0)` was so taken to
     run the collector, which it does only `if (newSize > oldSize)`. These
     summaries, and whether a function reaches a member or returns null, are
     now made for the integer arguments of the call that are the constant 0
     (of the first 32, if the function never changes the parameter), and are
     handed on to what it calls: the arm of an `if`, `?:`, `&&` or `||` whose
     condition they decide, and what follows a `return`, does not count
     (`lib/Frontend/SafeZeros.cpp`). Nothing in it is compiled in another way.

     The fixer asks the same of the functions called after an owner is read
     into a local: where none of them can name it, `vm.objects = NULL;` is
     written, and was a choice. With amendments 174 to 178, `weavec fix` alone
     makes a virtual machine with a mark-and-sweep collector safe: test
     `test/Convert/collected-vm.c`.
179. **More handles (§2, amendment 165).** What `newlocale` and `duplocale`
     return is released by `freelocale`; `setmntent`, by `endmntent`;
     `fts_open`, by `fts_close`. In C++ `std::unique_ptr` with a deleter that
     calls it holds one, as it does a `FILE *`: `newlocale(mask, "", nullptr)`
     was said to release a block by hand, for the base it was not given. Tests
     `test/Safe/ownership-handles.c`, `test/Safe/cxx-handles.cpp`.
180. **A list walked by the pointer that a call set (amendments 3 and 37).**
     `ressave = res; do { … } while ((res = res->ai_next) != NULL);
     freeaddrinfo(ressave);` is how the manual page of `getaddrinfo` uses it.
     The local that was filled was the owner, and lost the list at its first
     step. The other local, which had the head and which is released, owns it
     instead (`findKeptHead`). A local that a call filled, and that was then
     stored in an owner, points into it, as one that a call returned does. Test
     `test/Safe/ownership-walk-saved-head.c`.
181. **A pointer that a call may set again (amendment 145).** After
     `map_remove(m, k)`, the borrow `v` of an entry is gone, and `map_next(m,
     it, &v)` was an error for the old value, which the call only writes over.
     Such a pointer is null before the call, which the compiler stores, so that
     one the call does not set is not what it was. A library function whose
     parameter is also read (`strsep`) is an error, as it was. Tests
     `test/Safe/ownership-set-by-calls.c`, `test/Guards/set-again.c`.
182. **What a library function sets.** `strtol(s, &end, 10)` leaves `end` in
     `s`, which its row says (`into`). Safe C did not read it: `free(s); if
     (*end)` was accepted, and read the block, cleared. `end` borrows what `s`
     does, as Safe C++ has it; so does the place that `strtok_r` keeps. Test
     `test/Safe/ownership-set-by-calls.c`.
183. **`(free(x), *(&(x)) = NULL)`.** An address that is followed at once is the
     place itself, and the second part of a comma is the statement that follows
     the first. Test `test/Safe/ownership-walk-saved-head.c`.
184. **Functions that never return (§3).** A program's `die`, which prints a
     message and calls `exit`, seldom says `_Noreturn`. The rules followed the
     code after a call of it: `char *d = realloc(b->data, n); if (d == NULL)
     die("out of memory"); b->data = d;` left a path on which `realloc` failed,
     `b->data` still owns its block and is assigned over. A function whose body
     has no `return` and never reaches its end is taken to be declared so, in
     the file that has the body: through others, by each branch, or by a loop
     with no way out. Not one that another definition may replace (a weak one, a
     virtual function of C++). The compiler reads the same: a call of it ends
     the block. Where other files call it, `weavec fix` writes
     `__attribute__((noreturn))` on its first declaration, once the rules have
     an error about an owner in one of them, and `weavec check` names it, as it
     did (RFC 0059 amendment 14), if such an error is in another file than its
     own. Tests `test/Safe/ownership-ends.c`, `test/Driver/safe-fix-noreturn.c`.
185. **A local that makes nodes and pops them.** In `node = malloc(…);
     node->next = top; top = node;` and, later in the function, `node = top; top
     = top->next; free(node);` one local first holds what it made and then what
     it takes out of the list. It owns what it holds in both parts, `top` owns
     the list, and the step of `top` after the second is a pop. The place that a
     push goes through may be a global, a member or an element, and what stands
     between `node->next = place;` and `place = node;` may assign members of the
     node. Where the place names globals (`table[count]`), nothing between may
     assign one of their types, or call a function of the program. The rule of
     amendment 180 (`head = p;` in front of a walk) no longer takes the step of
     a loop that assigns `head` too, which had made errors of the plain `while
     (p) { node = p; p = p->next; free(node); }`.
186. **`WEAVEC_DROPS` on a pointer to an owner.** `void num_free(struct num
     *WEAVEC_OWNED *WEAVEC_DROPS n);` releases what `*n` owns, and leaves null
     there. The body is checked for both at each `return`. For a caller the
     place is null after the call, and what it borrowed from the block has
     ended: so `num_free(&r->n); free(r);` leaks nothing.
187. **A node that a function puts at a link it walks to.** The caller of
     `insert(&tree, node)` may go on to use `node`, which borrows what `tree`
     owns (amendment 100), also where `insert` walks: by its parameter (`while
     (*at) at = &(*at)->left; *at = node;`), by a local that began at a
     parameter or a global, by `?:`, and by calling itself. The function may do
     nothing with its owners but store them below its parameters or a global.
     The borrow ends when what the place owns is released or given away, as
     every borrow of it does; one kept below a global that the function names
     ends with that global's.
188. **A local that makes some nodes and only looks at others.** `n = t->root;
     while (…) n = n->down;` borrows, and `n = make(); t->root = n;` in the same
     function gives up what it made. Where a function gives a local up only at
     statements that follow its own `make()`, with no read of a place in
     between, what the local reads from places it borrows, and the place keeps
     its block. This holds for a local that says `WEAVEC_OWNED` too, where that
     reading of it leaves fewer errors (amendment 111). A step of a walk (`p =
     p->next`, or `t = p; p = t->next`) is no such read.
189. **What stands between the loop that copies a table and its release.** `for
     (…) fresh[i] = old[i]; names = fresh; count = n + 32; free(old);`: an
     assignment that names neither the old table nor an element, reads through
     no pointer, makes no call and changes nothing that the table is named by,
     may stand there (amendment 79).
190. **What is below a global is a place too.** `v = variables[i]; variables[i]
     = NULL; if (v) { variables[i] = v->next; free(v); }`, where `variables` is
     a global that points to a table, was accepted and then stopped when it ran,
     with "'v' is taken out of 'variables[i]', which owns no block": a local
     that is read from what a global points to borrowed no slot (amendment 34),
     so the null did not make it an owner, and the assignment after it got
     amendment 70's test. An element or a member of what a global points to is a
     slot now where the function shows that it stays one place until it is
     assigned: nothing between changes what is read to find it, assigns a
     pointer of the global's type or calls a function of the program (`steady`,
     amendment 34's condition for elements). The test is no longer made for
     these.
191. **A lookup in a structure that is `const`.** (2026-12-27) What a function
     of the file returns below a parameter is a borrow of the argument
     (amendment 139 and RFC 0061, amendment 6), but not if the parameter was a
     pointer to `const`: `static const struct entry *find(const struct map *m,
     const char *key)` gave a reference, as a function of another file does. A
     read of the entry after the map was cleared was no error, and read a zeroed
     block (RFC 0062). It is an error now, as it is for a lookup without the
     `const`. A pointer to `const` that walks (`for (const struct entry *e = …;
     e; e = e->next)`) stays below what it started from, as one that is not to
     `const` does: that no owner may change through it is another question. A
     string literal among the results (`return e ? e->key : "none";`) is nothing
     to borrow. And where a slot is moved out and the next statement assigns the
     same place, with a call in its index (`e->next = t[hash(k)]; t[hash(k)] =
     e;`), the note of `owner-slot` says that the second call may give another
     index. Tests `test/Safe/ownership-lookups.c`, `ownership-lookup-results.c`.
192. **A result that points into what a parameter owns says so in a header.**
     (2026-12-27) Returning a parameter, or a position in it, was `escape`
     unless the parameter is `WEAVEC_LIFETIMEBOUND`; returning what its struct
     owns (`return &t->entries[i];`) was not. A caller in the same file reads
     the body (amendment 191), but one in another file took the result for a
     reference: `e = table_find(t, 1); table_add(t, 2); e->value` compiled, and
     read a dead block, zeroed. Safe C++ has rejected the definition since RFC
     0053 amendment 129. Safe C does now too, for a function that a file other
     than the source file declares, if on every path what it returns is null, a
     literal or below a parameter's owner, as its summary says. The error is at
     the `return`, and `weavec fix` writes `WEAVEC_LIFETIMEBOUND` in the header
     and at the definition. A pointer to an object of a `WEAVEC_ALIASED` struct
     is a reference wherever it is held, so nothing is asked of a function that
     returns one, and the note offers that annotation where members of other
     structs point to such objects (an entry of a dictionary that is in a list
     too). In the C programs of the trials it finds none to four such functions
     each. Tests `test/Driver/safe-fix-lent-results.c`, `lent-aliased.c`.
193. **A struct started on both ways.** (2026-12-27) A function that starts its
     caller's struct is one that sets every owner of it on each path to its end
     (amendment 25). Statements within a condition did not count. They do if
     both arms of an `if` or a `?:` set the owner, or the arm that does not
     leaves the function; and what the condition of a `?:` does is always done,
     as in `return pthread_mutex_init(&h->lock, NULL) == 0 ? 0 : -1;`. Test
     `test/Safe/ownership-starts.c`.
194. **What a function releases through one of another file.** (2026-12-27)
     `cancel(p, p->jobs[0])` was `call-alias` if `cancel` calls
     `heap_remove(&p->ready, job)`, a function of another file, for that was
     taken to release anything. By amendment 167 such a call releases what its
     arguments own by their types, and the function that makes it now releases
     no more: here an array of plain pointers. And two arguments may overlap if
     the callee names no owner through the second (`job->state = 1;`), and
     releases no block that this points to, or that is below it, by the types of
     what it releases: what it borrows through one stays whatever the other
     changes. A release of such a block through a pointer that no rule follows
     is RFC 0062's, as before. A function that says `WEAVEC_PRESERVES` still may
     not call one that does not. Test
     `test/Safe/ownership-released-elsewhere.c`.
195. **An append after a call that waits.** (2026-12-27) Amendment 153 let `if
     (q->tail) q->tail->next = n; else q->head = n;` be written where nothing
     ran between the test and the store, or between the function's start and it.
     A queue behind a condition variable is filled after `cnd_wait`,
     `pthread_cond_wait` or a signal, and what these ran may have changed the
     queue, so the flow knew nothing of its links. The comparison that the
     compiler adds asks the question when the program runs: what ran before does
     not matter to it. It is added after any call that gives no pointer. The
     note of an owner that is given its block again names the function that
     releases it: `munmap(m.map, ...);` for a member whose blocks this file
     gives to `munmap`, where it said `free`. Tests
     `test/Safe/ownership-append-after-wait.c`, `notes-fields.c`.
196. **What a `void *` result releases and makes.** `int *ops = grow(fs->ops,
     n);` with `void *WEAVEC_OWNED grow(void *WEAVEC_OWNED block, size_t size);`
     in another file is a wrapper of `realloc`, as Lua and most interpreters
     have. Amendment 194 reads what a function of another file may release from
     the types of its arguments, and a `void *` result could be a block of any
     type that the function took out: a caller's `fs` ended, though only the
     array of `ops` is given up. The result is now of the type that the program
     converts it to at once, and a function that is given only numbers
     (`xmalloc(n)`) makes a new block and takes none out. One that returns a
     `void *` and is given a pointer to what has owners, whose result is not
     converted, still may release what it is given. Test
     `test/Safe/ownership-untyped-results.c`.
197. **A file, or `stdin`.** `FILE *f = is_stdin ? stdin : fopen(path, "rb");
     ... if (!is_stdin) fclose(f);` was an `owner-leak` when `is_stdin` is true,
     and the likely fix, `else fclose(f);`, closed `stdin`. An object that is
     always there was taken for an owned result where the other arm was one, so
     that the arms were not followed apart (amendment 114). Each arm now says
     what it gives. Test `test/Safe/ownership-own-or-stdin.c`.
198. **Streams of memory.** `open_memstream`, `open_wmemstream` and `fmemopen`
     return owners that `fclose` releases. The text that the first two store
     through their first argument is another owner, which `free` releases (the
     row's `owner(!= 0, free)`), whether the stream was closed or not.
     `fmemopen`'s stream refers to its buffer until it is closed (RFC 0070).
     Test `test/Safe/memory-streams.c`.
199. **A `realloc` that failed took nothing** (§5). Where the result of
     `realloc` is known to be null, the old block is still its owner's; now what
     points into it does still, too, so that a stream over it can be ended
     before it is freed. A borrow that ended in two ways before stays ended.
     Test `test/Safe/ownership-realloc-failed.c`.
200. **What stands between `n = rest;` and the step** (§5). A loop that takes a
     list apart by a second local (`struct node *n = rest; rest = n->next;`) was
     read as such only where nothing stood between the two but reads of a
     number. Now any statement may that leaves the links of the node alone: a
     member that is no link is read, changed or released (`free(n->name)`), a
     function is called with one, and an `if` does either. A `return`, `break`,
     `continue` or `goto` before the step still is not read so: the list from
     there on would be lost. Test: `test/Safe/ownership-walk-steps.c`.
201. **A result found through a `const` parameter** (§6). Amendment 192 asks
     that a function that returns a pointer into what its parameter owns says
     `WEAVEC_LIFETIMEBOUND`. A function that takes the table as `const` and
     walks it by a local that is not (`struct node *s = t->head;`) was not
     asked, since the local gave up the borrow with the `const`; its callers
     then kept the result past a change of the table. The error and its fix are
     those of amendment 192. Test: `test/Safe/ownership-lent-const.c`.
202. **A function that releases nothing** (§5; amendments 191, 194). `groups(ld,
     f)`, where `f` is a file of `ld` and `groups` interns its text in a table
     of `ld` by a function that is `WEAVEC_PRESERVES`: the two arguments
     overlap, and that was `call-alias`, since `groups` names an owner of `ld`.
     Naming one is not releasing it: a function of the file that releases no
     block, by its body and those it runs, but tables of pointers in what a
     function preserves, may be given both. And where a callee of the file does
     release something, or may, because it calls a function of another file,
     however deep, the note names that function, and `weavec fix` writes
     `WEAVEC_PRESERVES` there and not `const` on the one in between. Tests:
     `test/Safe/ownership-releases-nothing.c`,
     `test/Driver/safe-fix-preserves-deep.c`.
203. **Calls that are given nothing that owns.** A function of another file is
     taken to release what the objects that it is given own (amendment 167).
     `db_read(db, key)`, whose `struct db` has a file descriptor and numbers,
     was still taken to release something where another argument or the result
     led to a type that owned: what it could release was read from the types
     that a call names, not from what is owned under its arguments. If nothing
     is, it releases nothing. If an argument refers to what owns by a plain
     pointer, it may release what that leads to: only a function that says
     `WEAVEC_PRESERVES` is held to that (RFC 0066, amendment 7). A result that
     is a `void *` is judged by what the arguments own as well: `void
     *map_get(const struct map *m, int key)` says nothing about blocks of the
     program. Test `test/Safe/ownership-preserves-calls.c`.
204. **The operands of one expression.** `take(p->name, drop(p))`, where `drop`
     releases `p->name`, gave `take` a released string: the rules asked whether
     a borrow in a *local* was used after its block had gone, and this one is in
     none. A pointer that is an operand is held now until the expression that
     uses it, against each call beside it: the other arguments of a call, the
     other elements of an initializer, what is added to it, and its index. C
     says no order for them, so a call to the left counts as one to the right
     does. A number (`p->n + release(p)`) holds nothing, and the left side of an
     assignment is evaluated after the right one. The error is `stale-borrow`,
     at the operand; its fix is a local for what the call returns. Safe C++ asks
     the same (RFC 0052, amendment 28). Test `test/Safe/ownership-operands.c`.
