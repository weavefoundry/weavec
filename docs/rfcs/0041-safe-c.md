# RFC 0041: Safe C

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-11-09
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Adds a tier to the guarantee of RFC
  0035–0039 (*Soundness*) without changing what it says about the code
  that does not opt in. Amends AGENTS.md rule 2 (WeaveC gets compile-time
  diagnostics, for safe functions only), rule 3 (`WEAVEC_UNSAFE` stops
  being the only annotation) and rule 9's library line budget; the
  enforcement ledger (a new reason, RFC 0035 §9); the case
  runner's report kinds. Revisits, with a different premise, the opt-in
  checked code of RFCs 0018–0029 (*Motivation*, *Alternatives*). Its
  stage S0 checks on paper that the design extends to C++ (§12) before
  any of it is built.

This RFC was written at the request of the project owner on 2026-11-09,
who stated the goal it serves: C and C++
projects, and projects that would otherwise move to Rust, have AI agents
rewrite code to Rust because Rust's compiler rejects memory-unsafe code
and an agent can iterate on its errors until the code is safe. WeaveC
should give them a reason to stay in C (and later C++) by offering the
same loop: a compiler that rejects code it cannot show is memory safe,
with errors an agent can act on, and code that, once accepted, is as safe
as safe Rust's and about as cheap. The same day the owner asked for it to
be implemented end to end in one change instead of being reviewed alone;
Accepted records that authorization, not an independent review. The
*Implementation amendments* at the end override the body.

## Summary

WeaveC today makes unmodified C and C++ memory safe at run time: every
access is guarded against the runtime's shadow, and released memory is
reused only after a sweep finds no pointer to it. That costs about 1.7 to
1.9 times the reference build's CPU time, says nothing until a bad access
runs, and gives an agent nothing to iterate on at compile time.

This RFC adds **safe functions**: C functions, marked `WEAVEC_SAFE` or
compiled under `-fweavec-safe`, that WeaveC checks against a small set of
local rules at compile time, rejects with an error naming the rule and the
fix when they break one, and then compiles with bounds checks in place of
guards. The design divides memory safety in two:

1. **Spatial safety by a type discipline** (§2–§4). Every pointer in a
   safe function has bounds the compiler knows: a pointer in a signature,
   a field or a global points to one object unless an annotation says how
   many (`WEAVEC_COUNTED_BY(n)`, `WEAVEC_SIZED_BY(n)`, `WEAVEC_ENDED_BY(e)`,
   `WEAVEC_NULL_TERMINATED`, Clang's `counted_by` on fields); a local
   pointer has the bounds of what it was computed from. Arithmetic,
   indexing, casts and stores that could leave those bounds are compile
   errors or, where only the run-time value can tell, a comparison against
   the bounds that traps. This is the model of Apple's `-fbounds-safety`
   (*Prior art*), checked by WeaveC because Clang 23 does not implement it.
2. **Temporal safety by the sweep** (§6). Released heap memory is not
   reused while any pointer to it exists, as RFC 0036 and RFC 0037 already
   guarantee for every program WeaveC links. A safe function therefore
   needs no check against use after free to stay memory safe: a dangling
   pointer can only reach the bytes of the block it pointed to, never
   another object, as in a garbage-collected language. The stack needs
   two small rules. A safe function's pointer parameters are *borrowed*
   for the call (§5): storing one is an error unless the parameter is
   `WEAVEC_ESCAPES`, and returning one is an error unless it is
   `lifetimebound`, Clang's attribute for "the result may point into this
   argument". A local whose address may outlive its scope is not an
   error: the compiler places it on the heap, as Go does, and the sweep
   keeps its bytes from reuse while a pointer to it exists (§6).

Pointers that enter safe code from code the checker did not see (a
parameter of a function guarded code can call, a pointer loaded from
memory, the result of a call to a function that is not safe) are
validated once, against the shadow, when they enter (§5); inside, accesses
compare against bounds and never read the shadow. Guarded code is
unchanged: a program can convert one function at a time, and an
unconverted function keeps today's guarantee.

Expected result: an agent can convert small and medium C libraries
function by function to safe C, guided only by WeaveC's errors and its
guide; the converted code runs within about 1.25 times the reference
build, against 1.7 for the same code guarded (*Detailed design* §14, the
gates). C++ is not implemented here, but every decision above is chosen
to extend to it, and S0 checks that on paper by converting a C++ library
before the checker is written (§12).

## Motivation

### What WeaveC offers today, compared with Rust

The guarantee of RFCs 0035–0040 holds for C and C++ that nobody changed,
which is what a drop-in compiler is for. Measured against what an agent
rewriting a program to Rust gets:

- **When bugs show.** Rust rejects code whose memory safety it cannot
  show, before the program runs, on every path. WeaveC stops a bad access
  when it runs: a bug on a path no test runs ships, and stops the program
  in production instead of corrupting it. WeaveC has no compile-time
  diagnostics (AGENTS.md rule 2).
- **What an agent can iterate on.** An agent rewriting to Rust compiles,
  reads errors, and fixes them; the borrow checker's errors are the loop
  that makes the rewrite converge. An agent improving C under WeaveC can
  only run tests and read reports, which requires tests that reach the bug.
- **Cost.** Safe Rust pays for bounds checks on indexing and nothing for
  temporal safety. Guarded C paid 1.72 times the reference build's cycles
  on the corpus benchmarks on darwin-arm64 (RFC 0037, G7), 1.93 times on
  linux-aarch64 (RFC 0038, G6; ASan 2.17), and C++ 1.90 (RFC 0039, G7).
  Projects choose C and C++ largely for speed; a safe version that costs
  70–90% more loses to safe Rust on the axis they care about.

So for a project deciding between "rewrite in Rust" and "stay in C",
WeaveC is today a hardening tool for the C it keeps, not a target to
rewrite into.

### Why checked code failed before, and why that does not decide this

RFCs 0018–0029 made checked code opt-in: selected functions had to be
proved against safety contracts. RFC 0030's *Motivation* records the
result: complete contracts on the corpus stalled at 150 of 1,619
definitions after nine RFCs (RFCs 0026–0029 added about 157K lines for
two more), checked mode rejected 17 of 28 correct probe programs, cJSON
took 45–65 s to check and Lua more than 1,188 s, and the default mode's
bug claims were about 92% false.

Every one of those measurements was taken on **upstream code nobody was
allowed to change**. Checked code tried to prove C as people already
write it: realloc wrappers that lose the correlation between result and
input, object invariants, state machines, recursive workflows. Each idiom
needed an inference family, and the families never converged.

Rust does not work that way. Its checker is simple, local and strict, and
code is written to fit it: what it cannot check is written differently, or
behind `unsafe` in a small library (`Vec`, slices) that safe code uses.
The rewriting is the price, and an agent now pays most of it. This RFC
takes the Rust bargain for C: the rules are simple enough that each is
checked inside one function from that function's own declarations, and
code that does not fit them is rejected, not inferred. It never tries to
prove an existing idiom; it tells the agent which rule the code breaks
and what the accepted form is.

### Why the temporal half is already done

The hardest part of Rust's model to write code for, and the part RFC 0001
modeled first, is ownership and lifetimes: who frees what, and that no
reference outlives its referent. WeaveC's runtime already guarantees, for
every program it links, that a released heap block is not reused while a
pointer to it exists (RFC 0037 (T)). With no reuse, a dangling heap
pointer cannot read or corrupt another object; that is the guarantee
garbage-collected languages give, and it is enough for memory safety
without a borrow checker. Only pointers to the stack need a rule, and a
small one (§5). This makes a safe C dialect far smaller than Rust's
ownership model or Checked C's and Cyclone's (*Prior art*).

## Soundness

### The guarantee for safe functions

For a program that meets the precondition of the existing guarantee
(`docs/pages/reference/guarantees.md`: every unit compiled by `weavec-cc`
in an enforcing mode, one runtime, the runtime's allocator), every access
in a safe function (§1) satisfies:

- **(S1) Bounds.** A load, store or memory intrinsic of *w* bytes at
  address *a* in a safe function lies within the bounds of the pointer it
  is computed from (§2), or the program traps before it
  (`pointer-out-of-bounds`), or the function did not compile.
- **(S2) Entry.** A pointer that enters safe code (§5) points, when it
  enters, to the start or inside of bytes that are addressable across its
  whole bound: one live tracked object (every tracked object is followed
  by bytes no object owns, so an addressable range cannot span two) or
  memory the runtime does not track (A1). Otherwise the program traps
  (`invalid-bounds`, or `heap-use-after-free` for a released block).
- **(S3) Heap lifetime.** A heap pointer in safe code reaches only the
  bytes of the block it was derived from, whether or not the block has
  been released: a released block is not reused while the pointer exists
  (T), and its bytes stay mapped or fault.
- **(S4) Stack lifetime.** No pointer to a stack object of a safe
  function outlives the object's scope: a local whose address may outlive
  it is on the heap (§6), and a borrowed parameter (§5) is not stored in
  memory, and is returned only through a `lifetimebound` parameter, whose
  result the caller treats as borrowed from the same argument. An escaping
  parameter (`WEAVEC_ESCAPES`) does not point into a stack
  (`stack-escape`).
- **(S5) No forged pointers.** No pointer in safe code is made from an
  integer, from bytes of a non-pointer type, or from a union member that
  may hold something else (§3).
- **(S6) Library calls.** A call from a safe function to a function in
  the library table accesses, through each memory argument, only the
  bytes the row says it does, and those lie within the argument's bounds,
  or the program traps (§9).

Accesses in guarded functions keep (A) through (P) unchanged.

### Bugs caught

```c
#include <weavec.h>
#include <stddef.h>

WEAVEC_SAFE int sum(const int *WEAVEC_COUNTED_BY(n) v, size_t n) {
  int s = 0;
  for (size_t i = 0; i <= n; i++)  /* reads v[n]: pointer-out-of-bounds */
    s += v[i];
  return s;
}

WEAVEC_SAFE int first(const int *p) {
  return p[1];                     /* error: p is a single pointer;
                                      indexing it needs WEAVEC_COUNTED_BY
                                      [weavec-safe:index-single] */
}

struct node { struct node *next; int v; };
WEAVEC_SAFE struct node *keep(struct node *n) {
  static struct node *last;
  last = n;                        /* error: n is borrowed; storing it needs
                                      WEAVEC_ESCAPES [weavec-safe:escape] */
  return n;                        /* error: returning it needs
                                      lifetimebound [weavec-safe:escape] */
}
```

Every overflow through a bounded pointer traps at the access or is
rejected at compile time, including an overflow inside an object (a
counted field that indexes past its own count, which the shadow cannot
see). Every pointer handed in from guarded code is validated once.

### Bugs deliberately not caught

- **A use after free in safe code is not reported.** It reads or writes
  the released block's own bytes (S3), so it cannot corrupt another
  object or leak another object's data, but the program goes on with
  stale data, as it would in Go or Java after logically discarding an
  object. `-fweavec-safe-checks=full` (§7) keeps every guard in safe
  functions too, so tests report it as today.
- **Data races.** Two threads that race on a pointer and its count (a
  counted field and its `n`) can let a reader pair a new pointer with an
  old count (S-A3). Rust rules this out with `Send` and `Sync`; this RFC
  does not (*Future work*).
- **Bad bounds from code WeaveC does not compile.** A precompiled
  library that stores a pointer with a wrong count into an annotated
  field is caught when safe code loads the pointer (S2) only if the bytes
  the count claims are not all addressable; a count that overstates a
  pointer into memory the runtime does not track passes (A1).
- **Overflow inside an object, through a pointer validated on entry.**
  Validation (S2) works at the shadow's granularity: an over-long count
  for a field inside a heap block is caught only if it reaches past the
  block.
- **Leaks**, integer overflow other than in sizes the checker computes,
  and logic errors.

### Accepted rejections

A safe function rejects correct C that uses an idiom the rules do not
cover: pointer arithmetic on a single pointer, `void *` user data cast
back to its type, unions holding pointers, pointer tagging, `container_of`,
storing a parameter in a structure without `WEAVEC_ESCAPES`, and others
(§3). That is the design, not a defect: the code is rewritten to an
accepted form, or kept in a guarded function that the safe one calls.
The cost of the trade is measured by gates G2 and G3.

### Assumptions

The existing assumptions A1–A9 hold. Safe functions add:

| | Assumption |
| --- | --- |
| **S-A1** | Annotations on a function that is not safe (a guarded or precompiled function's declaration that safe code calls) are true: its pointer results have the bounds their annotations state. They are validated against the shadow on return (S2), so a false one is caught when it overstates past an object. |
| **S-A2** | Code not compiled by `weavec-cc` does not write a borrowed pointer into memory that outlives the call, and does not keep a pointer it was passed beyond the call unless its declaration says `WEAVEC_ESCAPES`. |
| **S-A3** | No data race on a pointer and the count or end that bounds it. |
| **S-A4** | The pointers that keep a heap block alive meet A6 (the sweep sees them). |
| **S-A5** | A pointer passed for a `WEAVEC_ESCAPES` parameter does not point into another thread's stack, or into a stack the thread switched to (a signal or coroutine stack): the check of §5 tests the calling thread's own stack (amendment 19). |

## Detailed design

### 1. Safe, guarded and unsafe functions

Every function WeaveC compiles is in one of three tiers:

| Tier | How | Compile time | Run time |
| --- | --- | --- | --- |
| **Safe** | `WEAVEC_SAFE` on the definition, or any function of a unit compiled with `-fweavec-safe` | the rules of §3; an error stops the build | bounds checks (§4), entry validation (§5); no guard reads the shadow |
| **Guarded** | the default; `WEAVEC_GUARDED` in a `-fweavec-safe` unit | none, as today | guards, as today |
| **Unsafe** | `WEAVEC_UNSAFE`, `no_sanitize("address")`, as today | none | none, as today |

A safe function contains no `WEAVEC_UNSAFE` block: code that needs one is
moved into a guarded or unsafe function the safe one calls, which keeps
every exemption visible in a signature. (Whether to allow unsafe blocks
inside safe functions, as Rust does, is an *Unresolved question*.)

The tier is a property of the definition. A declaration may carry the
annotations of §2 whatever the tier of its definition; a call from a safe
function to a function whose definition is not visible treats it as not
safe (§5).

Under a compiler that is not WeaveC, every annotation in this RFC expands
to nothing: safe C is plain C, and the code builds anywhere.

### 2. Pointer bounds

Every pointer value in a safe function has bounds, a range of bytes
[*lo*, *hi*), known to the compiler either statically or as values it
keeps alongside the pointer. Where they come from:

| Pointer | Bounds |
| --- | --- |
| A parameter, a function's result, a field, a global, or a pointer loaded from memory, with no annotation (**single**) | one object of the pointee type: [*p*, *p* + `sizeof *p`) |
| `T *WEAVEC_COUNTED_BY(n) p` (also `counted_by(n)` on a field, Clang's attribute) | [*p*, *p* + *n* × `sizeof(T)`) |
| `void *WEAVEC_SIZED_BY(n) p` (also Clang's `sized_by(n)` on a field) | [*p*, *p* + *n*) |
| `T *WEAVEC_ENDED_BY(e) p` | [*p*, *e*) |
| `char *WEAVEC_NULL_TERMINATED s` | [*s*, the first NUL] (§3, rule `string`) |
| The `_OR_NULL` forms (`WEAVEC_COUNTED_BY_OR_NULL`, Clang's `counted_by_or_null`, …) | as above, or null with any count |
| An array `T a[N]`, or the address of a local or global | the object |
| A string literal | the literal with its NUL |
| The result of an allocation (`malloc(n * sizeof *p)`, `calloc(n, sizeof *p)`, `realloc(q, …)`, `aligned_alloc`) | the bytes requested, with the multiplication checked for overflow |
| A local pointer variable (**wide**) | the bounds of the value last assigned to it, carried as hidden values |
| `p + i`, `&p[i]`, `p->f` (the address of a field) | `p + i` keeps *p*'s bounds; `&p->f` has the field's bounds |

A count or end names a parameter of the same function, a field of the
same struct, or an integer constant; it is not a general expression in
this RFC. A count is read when the pointer is used, so a function that
changes its own count parameter must assign the pointer and the count
together (§3, rule `counted-pair`).

Wide locals never reach memory or another function as wide: storing one
converts it to the destination's kind, with a check (§4). That keeps
every ABI the C ABI: a safe function is called, and its structs are laid
out, exactly as the same C compiled by Clang.

### 3. The rules

Each rule has a stable identifier, printed with every error it raises
(`[weavec-safe:<id>]`) and documented in the guide (§13) with a rejected
example and its accepted rewrite. The rules are checked inside one
function, from the declarations it can see; no rule depends on what
another function does.

| Id | Rule |
| --- | --- |
| `index-single` | A single pointer is dereferenced (`*p`, `p->f`) but not indexed or offset (`p[i]`, `p + i`, `p++`) except by 0. |
| `arith-bounds` | Arithmetic is on a pointer with bounds; the result keeps them. Subtracting two pointers needs both to derive from one bounded value. |
| `int-to-pointer` | No integer is converted to a pointer, except the constant null. |
| `pointer-cast` | A pointer converts only to its own type with fewer qualifiers, to `char *`/`unsigned char *`/`void *` (keeping its bounds in bytes), or from `void *` when the value is an allocation's result or a pointer that was converted from the same type in this function. Function pointers do not convert. |
| `union-pointer` | A union member that holds a pointer is not read. |
| `pointer-bytes` | No memory that holds a pointer is written as bytes (`memcpy`, `memset` with a nonzero value, a `char *` store) except by copying from an object of the same type. |
| `counted-pair` | A counted or ended pointer and its count or end are assigned together, in adjacent statements, from one bounded value; decreasing a count alone is allowed and checked at run time. |
| `escape` | A borrowed pointer (a parameter not marked `WEAVEC_ESCAPES`, or anything derived from one, including the result of a call that received it through a `lifetimebound` parameter) is not stored in memory other than a local, not passed to a parameter marked `WEAVEC_ESCAPES`, and returned only through a `lifetimebound` parameter. The address of a local is never an error: where it may outlive the local's scope, the local is placed on the heap (§6). |
| `string` | A null-terminated pointer is read at index 0; it advances by one only where a test that its current byte is not NUL dominates the advance; `strlen(s)` gives it bounds [*s*, *s* + `strlen(s)` + 1) until it changes. |
| `call-args` | An argument to a parameter with bounds has bounds that cover it (checked statically or at run time); an argument to a single parameter points to at least one object; a call to a function in the library table passes each memory argument with bounds that cover what the row says the call accesses (§9). |
| `variadic` | A variadic call is only to a function of the library table whose row describes its format. |
| `no-asm` | No inline assembly, `setjmp`, `longjmp`, `__builtin_frame_address` or computed `goto`. |
| `unsafe-block` | No `WEAVEC_UNSAFE` block inside a safe function. |

The rules are written to be satisfiable by rewriting, never by proof: a
rule rejects a construct, and the guide says what to write instead. Where
a rule cannot be decided from the code (an index against a count known
only at run time), the compiler inserts a check (§4) rather than an
error. Each error is a Clang diagnostic with a fix note, so an agent can
read it in Clang's SARIF output (`-fdiagnostics-format=sarif`).

### 4. Checks inserted in safe functions

- **Bounds.** An access through a pointer with run-time bounds compares
  [*a*, *a* + *w*) against [*lo*, *hi*) and traps
  (`pointer-out-of-bounds`) if it is outside. The comparisons are plain
  IR, so LLVM hoists them out of loops and folds those an induction
  variable already implies (`for (i = 0; i < n; i++) v[i]` keeps none).
- **Conversions.** Storing a wide local into a single field checks that
  one object fits; into a counted field with its count, that the count
  fits; a decreased count, that it is not more than the old one.
- **Null.** A single pointer that may be null is dereferenced at an
  offset under 4 KiB without a test (the null page faults, and the fault
  handler reports `memory-fault`); a larger offset, and any bounded
  pointer whose count may be nonzero while it is null, is tested.

No access in a safe function is guarded against the shadow, except the
validations of §5 and the library calls of §9.

### 5. The boundary: borrowing and validation

**Borrowed and escaping pointers.** A safe function's pointer parameters
are borrowed for the call unless marked `WEAVEC_ESCAPES` (rule `escape`):
the function may read and write through them, pass them on to other
borrowed parameters, and keep them in locals, but not store them where
they outlive the call. That is the only lifetime the rules know besides
"heap or global", and `lifetimebound` ties a result to an argument (a
search returning a pointer into its buffer, an accessor returning a
pointer into its object). A caller's local passed to a borrowed parameter
stays on the stack; passed to an escaping one, or kept through a
`lifetimebound` result beyond its scope, it is placed on the heap (§6). A
function that stores its argument in a structure, a list push, says so in
its signature.

**Validation.** A pointer *enters* safe code when the checker did not see
where its bounds came from:

1. **Parameters**, when the function can be called from code that is not
   safe (external linkage, or its address is taken). Such a function gets
   two entry points: its C symbol validates each pointer parameter
   against its bound and then calls the internal entry, which safe
   callers in the same image call directly. Validation is the existing
   range guard (`__weavec.guard.range`) over [*lo*, *hi*); an escaping
   parameter is also tested not to lie in the current thread's stack.
2. **Loads**: a pointer loaded from memory is validated once, at the load,
   against its bound (a single pointer's one object, a counted field's
   count).
3. **Results** of calls to functions that are not safe, against their
   declared bound.

A validated pointer then carries static or wide bounds like any other.
Validation also catches a pointer to a released block when it enters
(the range guard reports `heap-use-after-free`).

Validation at loads is the cost of mixing safe and guarded code: guarded
code may write any field. A pointer-chasing loop in safe code pays one
range guard per pointer it loads, about what it pays today for its guarded
accesses; an indexing loop pays only bounds comparisons. A program whose
every unit is safe could skip load validation (*Future work*).

### 6. Temporal safety

- **Heap.** Nothing is added: (T) already makes a released block's bytes
  unreusable while any pointer to it exists, for every image the runtime
  serves. (S3) follows from (T) and from the runtime keeping a released
  slot's metadata outside the slot (`weavec_alloc.c`: the free lists and
  quarantine queues live in the region metadata) and huge blocks reserved
  without access until a sweep.
- **Stack: parameters.** Rule `escape` keeps borrowed pointers in the
  frames that borrowed them.
- **Stack: locals placed on the heap.** The checker decides, inside the
  function, whether the address of each local (an array, a struct, a
  scalar whose address is taken) may outlive the local's scope: whether it
  or a pointer derived from it may be stored in memory other than a local,
  returned, passed to an escaping parameter, or kept through a
  `lifetimebound` result past the scope. Such a local is allocated from
  the runtime's allocator (zeroed, as locals are) when its scope begins
  and released when it ends, and is the heap block (S3) protects: a
  pointer that outlived it reaches only its bytes, and they are not reused
  while the pointer exists. Every other local stays in the frame. The
  checker emits a remark for each local it places on the heap
  (`-Rweavec-safe-heap-local`), so an agent can see and restructure the
  ones on a hot path; their cost is measured by G5.
- The existing frame layout and (U) are unchanged for guarded functions.
- **Globals** live as long as the image.

### 7. Guard removal, `verify` mode and testing mode

The guard passes treat safe functions as follows: `GuardInsert` places
its markers as today; the safe-code pass (§8) replaces each access's
`__weavec.guard` with its bounds check, and records the removed guard
with the ledger reason `safe` (PROVEN). The removal depends only on the
function's own code and its entry validation, so it is local to the
function as RFC 0035 §6 requires, and `-fweavec-checks=verify` keeps
every removed guard as a monitor that reports `weavec.proven` if it would
have failed.

`-fweavec-safe-checks=bounds` (the default) compiles safe functions as
above. `-fweavec-safe-checks=full` keeps every guard in safe functions as
well as their bounds checks: tests then report uses after free in safe
code, at the guarded cost.

### 8. Implementation

- **The checker** (`lib/Frontend/SafeCheck.cpp`, `include/weavec/
  Frontend/SafeCheck.h`): an AST visitor over safe functions, after Sema,
  in the `weavec-cc` cc1 job that already runs the unsafe-region
  collector. It reads the annotations from the types (`annotate_type`
  attributes and Clang's `CountAttributedType`), tracks wide locals' bounds
  along Clang's CFG, applies the rules, and emits Clang diagnostics with a
  custom diagnostic ID per rule and a fix note.
- **Bounds in IR** (`lib/Frontend/GuardSafe.cpp`): at
  `PipelineStartEP`, after `GuardInsert`, for each guarded access in a
  safe function, trace the pointer to its bounded root (a parameter, an
  allocation, an `alloca`, a global, a load from an annotated field, a
  call result) with the root-tracing of `GuardExpand` (RFC 0038 §3), and
  replace the guard with a `__weavec.bounds(ptr, lo, hi, width)` marker
  that `GuardExpand` expands into the comparison. The checker hands the
  pass a table of each safe function's parameter bounds and annotated
  field offsets. An access the pass cannot root keeps its guard and is
  counted in the ledger (`safe-unrooted`); the test suites require none.
- **Validation**: the two entry points, the load and result validations
  as range markers, inserted by the same pass.
- **The runtime**: report kinds (§*Diagnostics*), the stack-bounds test
  for escaping parameters (`__weavec_rt_on_stack`), about 200 lines.

### 9. Library calls

The library table is the source of what a call accesses (rule 9). In a
safe function, a call to a function with a row checks each memory
argument's bounds against the bytes the row says the call reads or
writes, with comparisons where the bounds are known (`memcpy(d, s, n)`
with both counted: `n` against both counts) and the row's existing guard
where they are not. Calls the table redirects to the runtime's checked
wrappers keep them. A string argument of a row takes a null-terminated
or bounded pointer. Functions with no row and no visible safe definition
take single or bounded arguments and are trusted to stay within them
(S-A1); their results are validated (§5).

### 10. The driver

- `-fweavec-safe`: every function defined in the unit is safe unless
  marked `WEAVEC_GUARDED` or `WEAVEC_UNSAFE`.
- `-fweavec-safe-checks=bounds|full` (§7).
- Errors of the rules are errors, not warnings; `-Wno-…` does not turn
  them off. A function the checker rejects stops the build.
- `-fweavec-checks=none` and the other modes without the runtime (the
  existing guarantee's *Without the runtime*) still run the checker, so an
  agent can iterate on errors without the runtime; they insert no checks.

### 11. The ledger

Ledger version 4 adds the reason `safe` under PROVEN and the counter
`safe-unrooted`; the summary line (`-fweavec-summary`) gives the number of
safe functions and of their accesses that kept a guard.

### 12. C++

`weavec-c++` rejects `WEAVEC_SAFE` and `-fweavec-safe` with an error in
this RFC; safe C++ is a later RFC, written once safe C's conversions
(S5) have measured the rules. The design is chosen so that it extends,
and S0 checks that on paper before anything is built.

**What carries over.**

- **Bounds.** `std::span`, `std::string_view`, `std::array` and the
  containers are bounded types already, and the hardened C++ library
  checks their indexing (RFC 0039, `library-assertion`). Raw pointers take
  the same annotations: `annotate_type` is a C++ attribute in the first
  place.
- **Heap lifetimes.** C++'s worst memory bugs, iterator invalidation and
  references into reallocated storage (`auto &x = v[0]; v.push_back(1);
  x = 2;`), are memory safe under the sweep without a borrow checker: the
  old buffer is not reused while `x` points into it. The write is a logic
  bug, not a corruption of another object. Use after `delete` and after a
  smart pointer's release are the same case.
- **The unsafe constructs** (`reinterpret_cast`, unions, placement `new`,
  type punning) map onto rules `pointer-cast`, `union-pointer` and
  `pointer-bytes`.
- **`lifetimebound`** is Clang's C++ attribute, with the same meaning and
  the same spelling.

**The risk: stack lifetimes.** C++ makes pointers into the stack in more
ways than C, and they are where a checked C++ subset needs the most
(Safe C++ added lifetimes and a new standard library for them):

- references as parameters and results, which are borrowed pointers
  under another name;
- lambdas capturing by reference, which escape when stored in a
  `std::function` or returned;
- temporaries: `std::string_view sv = std::string("hi");` views a
  temporary whose characters, with the short-string optimization, are in
  the temporary itself, on the stack;
- `this` escaping from a constructor or a member function; coroutine
  frames.

Locals placed on the heap (§6) are the answer the C design already
contains: a local, a temporary or a lambda's captured frame whose address
may outlive its scope goes on the heap and is protected by the sweep,
with no lifetime annotations. The open question is cost and how often it
fires in idiomatic C++, which S0 estimates and the later RFC measures.

**Decisions here that must extend.** The annotations are type attributes;
borrowed parameters are what references become; validation happens where
a pointer enters safe code, which in C++ includes a virtual call's
arguments; the two entry points work with mangled names; the library
table's mangled rows (RFC 0039) describe the C++ library's calls as its C
rows describe C's.

### 13. Documentation

- `docs/pages/guides/safe-c.md`: the tiers, the annotations, every rule
  with a rejected example and its accepted rewrite, and a procedure for
  converting a module, written to be given to an agent as its only
  instructions.
- `docs/pages/reference/guarantees.md`: (S1)–(S6) and S-A1–S-A4.
- `docs/pages/reference/cli.md`: the flags and the report kinds.
- `docs/annotations.md` and `weavec.h`: the annotations.

### 14. Stages and gates

The stages:

- **S0 The rules on paper and the baseline.** The guide's rules written
  first; jsmn and sds converted by an agent against the paper rules, with
  no checker, and the diffs reviewed for rules that are unworkable; the
  conversion set and the held-out set frozen (the held-out projects'
  commits recorded and not opened until S6); the guarded cost of the
  conversion set measured on main. If converting jsmn or sds needs more
  than a few guarded helpers, the rules change before S1. **The C++
  check:** the rules of §12 written on paper for references, lambdas,
  temporaries and views; Snappy (RFC 0039's `fresh39`) converted on paper
  by an agent against them; a record, for each construct the conversion
  meets, of the rule or the heap-placed local that handles it or the
  guarded helper it needs, and of the locals and temporaries that would go
  on the heap on Snappy's benchmark path. S0 ends with a decision: if a
  decision of this RFC (§2–§6, the annotation surface) does not extend to
  C++, it changes here, before S1.
- **S1 The annotations and the checker**: `weavec.h`, `SafeCheck`, every
  rule with lit tests (`test/Safe/<rule>.c`, Clang's `-verify` for the
  errors).
- **S2 Bounds in IR**: `GuardSafe`, the `__weavec.bounds` marker and its
  expansion, guard removal, the ledger.
- **S3 The boundary**: two entry points, load and result validation,
  escaping parameters.
- **S4 Library calls.**
- **S5 Conversion**: agents convert the conversion set; rule and message
  changes follow what they hit; the guide.
- **S6 Held-out conversions and the gates** on darwin-arm64,
  linux-aarch64 and linux-x86_64.

The gates (thresholds to be confirmed by S0):

- **G0 C++ (S0).** Snappy's paper conversion maps every construct to a
  rule, a heap-placed local or a guarded helper, with guarded helpers for
  at most 10% of its functions, and needs no change to §2–§6 that safe C
  could not take; otherwise S0 amends this RFC before S1.
- **G1 Rules.** Every rule has an accepted and a rejected lit test, and
  every error carries a fix note.
- **G2 Conversion.** jsmn, sds, cJSON and linenoise converted with every
  function safe except at most three guarded helpers each, and zlib with
  at least 90% of its functions safe; each project's own tests pass; at
  most 30% of each project's lines changed. Recorded: the agent's rounds
  of compile errors, its time, the guarded helpers and why.
- **G3 Held-out.** Two C projects from the held-out set, converted by an
  agent given only the guide: at least 80% of functions safe, tests pass.
- **G4 Detection.** `test/cases/safe/`: each spatial bug class traps or
  is rejected; each use after free in safe code reads only its own block
  (and traps under `full`); bad bounds handed in from guarded code trap as
  `invalid-bounds`; an escaping stack pointer traps as `stack-escape`.
- **G5 Run.** The converted programs' benchmarks: geometric mean at most
  1.25 times the reference build's CPU time and below the same code
  guarded, on each platform; the locals placed on the heap and their share
  of the time recorded.
- **G6 No change elsewhere.** A unit with no safe function compiles to
  the same object as on main (the corpus quick set), and the corpus gate's
  results do not change.
- **G7 Verify.** `-fweavec-checks=verify` reports no `weavec.proven` in
  the converted projects' tests; no access is `safe-unrooted`.
- **H1 Hygiene.** The checker and pass within a library budget raised from
  9,500 to 13,500 lines (the library code is at 8,844 today); the runtime
  within its budget plus 200.

## Annotation surface

New macros in `resources/include/weavec.h` (version 2.0). Under Clang
with `weavec-cc` they expand as listed; under any other compiler, to
nothing. Their spellings live in `weavec.h` and in `SafeAnnotations` in
`include/weavec/Frontend/SafeCheck.h`, which must agree (AGENTS.md
rule 3, amended).

| Macro | Attaches to | Expands to |
| --- | --- | --- |
| `WEAVEC_SAFE` | a function definition | `__attribute__((annotate("weavec.safe")))` |
| `WEAVEC_GUARDED` | a function definition in a `-fweavec-safe` unit | `__attribute__((annotate("weavec.guarded")))` |
| `WEAVEC_COUNTED_BY(n)` | a pointer type, after the `*` | `[[clang::annotate_type("weavec.counted_by", #n)]]` |
| `WEAVEC_COUNTED_BY_OR_NULL(n)` | the same | `[[clang::annotate_type("weavec.counted_by_or_null", #n)]]` |
| `WEAVEC_SIZED_BY(n)`, `WEAVEC_SIZED_BY_OR_NULL(n)` | the same | `annotate_type("weavec.sized_by…", #n)` |
| `WEAVEC_ENDED_BY(e)` | the same | `annotate_type("weavec.ended_by", #e)` |
| `WEAVEC_NULL_TERMINATED` | `char` pointer types | `annotate_type("weavec.null_terminated")` |
| `WEAVEC_ESCAPES` | a pointer type of a parameter | `annotate_type("weavec.escapes")` |
| `WEAVEC_LIFETIMEBOUND` | a parameter, after its name | `__attribute__((lifetimebound))`, Clang's own attribute, which Clang 23 accepts on C parameters as on C++ ones |

`annotate_type` keeps the annotation in the type, so it follows typedefs,
fields, parameters and results; Clang 23 accepts the `[[clang::…]]`
spelling in C11 and C17 as well as C23 (checked on Homebrew's Clang
23.1.0; the GNU spelling is not accepted). Clang's own `counted_by`,
`sized_by`, `counted_by_or_null` and `sized_by_or_null` on fields (the
Linux kernel's `__counted_by`) are read as the WeaveC forms. Clang 23
rejects `counted_by` on parameters, which is why WeaveC needs its own
spelling for them. `WEAVEC_UNSAFE` keeps its meaning.

## Diagnostics

**Compile-time errors** (new: WeaveC had none). One per rule of §3:

```
<file>:<line>:<col>: error: <what the code does> [weavec-safe:<id>]
<file>:<line>:<col>: note: <the accepted form>
```

For example:

```
sum.c:9:10: error: 'p' is a single pointer and cannot be indexed [weavec-safe:index-single]
sum.c:7:30: note: declare its count: 'const int *WEAVEC_COUNTED_BY(n) p'
```

**Run-time report kinds** (each pinned by a `test/Guards/` test and
listed in `cli.md` and `scripts/run-cases.py`):

- `pointer-out-of-bounds`: an access in a safe function outside its
  pointer's bounds.
  `weavec: pointer-out-of-bounds at <file>:<line>:<col>: <read|write> of <n> bytes at <address>, outside [<lo>, <hi>) of '<expression>'`

  ```c
  WEAVEC_SAFE int at(const int *WEAVEC_COUNTED_BY(n) v, size_t n, size_t i) { return v[i]; }
  int main(void) { int a[4] = {0}; return at(a, 4, 4); }
  ```
- `invalid-bounds`: a pointer entering safe code whose bound is not
  addressable.
  `weavec: invalid-bounds at <file>:<line>:<col>: <what> claims <n> bytes at <address>; <address> is not addressable`

  ```c
  WEAVEC_SAFE int total(const int *WEAVEC_COUNTED_BY(n) v, size_t n);
  int main(void) { int *p = malloc(4 * sizeof *p); return total(p, 8); } /* guarded caller */
  ```
- `stack-escape`: an escaping parameter that points into a stack.
  `weavec: stack-escape at <file>:<line>:<col>: escaping parameter '<name>' points into the stack at <address>`

  ```c
  WEAVEC_SAFE void push(struct list *l, struct node *WEAVEC_ESCAPES n);
  void f(struct list *l) { struct node local; push(l, &local); } /* guarded caller */
  ```

## Drawbacks

- **It is a language.** The rules are a dialect of C, and the work is
  language design: every rule that is too strict costs conversions, and
  every one that is too loose costs the guarantee. RFCs 0018–0029 show
  how a checker can grow without converging; the protection here is that
  rules reject rather than infer, and the gates measure conversions, not
  proofs.
- **Converted code is WeaveC's dialect.** It still builds with any C
  compiler (the annotations vanish), but its safety exists only under
  WeaveC.
- **Mixed programs pay at the boundary.** Load validation costs about a
  guard per loaded pointer; G5 decides whether that is acceptable.
- **Weaker than Rust in three places**: data races (S-A3), a silent use
  after free that reads stale bytes (S3), and trust in the annotations of
  code that is not safe (S-A1).
- **WeaveC gets compile-time diagnostics again.** They are confined to
  functions that opt in, so drop-in compiles keep RFC 0033's promise of no
  false stops.
- **Line budget.** About 4,000 more library lines.

## Alternatives

- **Do nothing.** WeaveC remains a way to keep C without rewriting
  ("recompile, don't rewrite"), which is valuable but does not give a
  project a reason to choose C over Rust for new or rewritten code. This
  RFC keeps that path unchanged.
- **Rust's model: ownership, borrowing with aliasing rules, lifetimes.**
  The model of RFC 0001. It would also rule out data races and make
  temporal safety static, but it is the hardest part of Rust to write code
  for, needs annotations C has no syntax for, and repeats what the sweep
  already guarantees. Locals placed on the heap where they escape, and
  two lifetimes for parameters (borrowed for the call, heap or
  global) cover the stack, which is all the sweep leaves open.
- **Explicit span types** (`struct { T *ptr; size_t len; }` through
  macros) instead of annotated pointers: a smaller checker, but C has no
  generics, so every element type needs a declared span type; signatures
  change ABI; and code looks less like C and less like what agents and
  the Linux kernel already write (`__counted_by`).
- **Wait for Clang's `-fbounds-safety`.** Apple is upstreaming it, but
  Clang 23 has only `counted_by`, `sized_by` and their `_or_null` forms on
  fields; `-fexperimental-bounds-safety` exists as a `-cc1` flag that does
  not accept the pointer attributes (`__single`, `__indexable`,
  `ended_by`) and inserts no checks (measured on Homebrew's Clang
  23.1.0). This RFC takes its model and its field spellings now; if
  upstream lands, WeaveC can read its attributes as aliases.
- **Infer the bounds** (CCured's approach, RFCs 0011–0029's): measured to
  stall on unchanged code. Inference within one function, for wide
  locals, is kept; across functions, signatures say.
- **Compile errors only, guards kept.** Gives the agent its loop but no
  cost advantage over guarded code; kept as `-fweavec-safe-checks=full`.
- **Reject escaping locals** instead of placing them on the heap: no
  hidden allocations, but every `&local` that flows into a structure or a
  result becomes a rewrite, and C++'s temporaries and lambdas would make
  it the most common error of safe C++. Placing them on the heap costs an
  allocation where the address escapes, which the remark shows and G5
  measures.
- **C++ first, or a C++ RFC next.** C++ projects are more likely to
  consider Rust, but its rules are harder (references, templates,
  iterators, temporaries), and a C++ RFC written now would rest on C
  rules nobody has converted code against. C first proves the approach on
  the smaller language; S0's paper check (§12, G0) guards against a C
  design that would not extend.

## Prior art

- **Rust**: safe and `unsafe` code, slices carrying their length, bounds
  checks on indexing at run time, `extern` declarations trusted. Taken:
  the bargain (strict local rules, code rewritten to fit), run-time bounds
  checks, trusted declarations for foreign code. Not taken: the borrow
  checker's aliasing rules and lifetimes, `Send`/`Sync`.
- **Apple's `-fbounds-safety`** (the Clang RFC, 2023, and its
  documentation): pointers in ABI positions are `__single` by default;
  `__counted_by`, `__sized_by`, `__ended_by`, `__null_terminated`; locals
  are wide by default; assignments to a counted pointer and its count are
  grouped. Taken almost whole for spatial safety. It does not address
  temporal safety; WeaveC's sweep does.
- **CCured** (Necula et al., 2002–2005): pointer kinds (SAFE, SEQ, WILD)
  inferred over whole programs, with a conservative garbage collector for
  temporal safety. The closest precedent for "bounds plus a collector".
  Its whole-program inference and changed pointer representation hurt
  adoption; this RFC requires signatures to state kinds and keeps the C
  ABI.
- **Deputy** (Condit et al., 2007): dependent types for C (`count(n)`)
  checked locally with run-time checks; the ancestor of `counted_by`.
- **Checked C** (Microsoft Research, 2016–): checked pointer types
  (`_Ptr`, `_Array_ptr` with bounds declarations) and checked scopes.
  Spatial only, and a new type syntax that needs its own compiler.
- **Cyclone** (Jim et al., 2002): fat pointers, regions for lifetimes,
  and a conversion burden that kept it a research language; the lesson is
  to keep the lifetime system tiny.
- **Go and MarkUs/MiraclePtr**: escape-to-heap and quarantine-until-
  unreferenced as temporal safety without a borrow checker. Go's compiler
  decides inside a function which locals escape and allocates those on
  the heap; §6 does the same, with the sweep in place of a collector.
- **Clang's `lifetimebound`** and its `-Wdangling` warnings: an
  annotation, already used by C++ libraries, saying a result may point
  into an argument. Taken as the only way a borrowed pointer is returned.
- **Safe C++ (Circle) and C++ profiles**: proposals to add a checked
  subset to C++. Safe C++ needed lifetimes and a new standard library,
  largely for the stack references §12 lists; the bet here is that heap
  placement and the sweep make most of that unnecessary.

## Unresolved questions

1. **`void *` user data and callbacks** (`qsort`, `pthread_create`, every
   C library with a `void *ctx`). Rule `pointer-cast` rejects the cast
   back. Options: a typed-callback convention in the guide, a run-time
   type tag in the heap slot (the allocator knows the allocation site), or
   keeping such callbacks guarded. S0 should measure how often conversion
   hits this.
2. **Unsafe blocks inside safe functions.** Rust allows them; this RFC
   forbids them to keep exemptions in signatures. Conversions may show
   that a block is far easier for an agent than a helper function.
3. **Insertion in IR versus the AST.** §8 inserts bounds in IR at
   `PipelineStartEP`, before `mem2reg`, tracing roots through `alloca`s of
   locals. If that proves fragile, checks could be inserted in the AST
   through Sema as RFC 0030 did, at the cost of the deferred-CodeGen
   machinery RFC 0036 deleted.
4. **Load validation's cost** in pointer-chasing code, and whether a unit
   (or program) that is all safe may skip it.
5. **Null-terminated strings entering safe code** are validated by
   scanning to the NUL (the runtime's guarded scan): O(*n*) per entry. Is
   that acceptable, or should strings enter bounded?
6. **Generic containers.** C's vectors and hash tables are macros or
   `void *` code; what the guide recommends (macro-generated typed code is
   accepted by the rules as written) needs conversion experience.
7. **The gates' thresholds** (30% changed lines, 80% held-out, 1.25×) are
   guesses until S0's baseline and the first conversions.
8. **The agent protocol**: which model, which prompt, and how its rounds
   are counted, so G2 and G3 are reproducible.
9. **Locals placed on the heap**: how often it fires in converted C and
   in Snappy, and whether a local whose scope runs in a loop needs a cache
   of its block rather than an allocation per iteration.
10. **C++'s stack cases that heap placement does not settle** on paper:
    a `std::function` holding a lambda's references, `this` escaping a
    constructor, coroutine frames. S0 records each; the C++ RFC decides.

## Future work

- **C++** (a later RFC): `std::span` and `std::string_view` as bounded
  pointers, references as borrowed, the hardened standard library inside
  safe code.
- **All-safe programs**: no load validation where every unit that writes
  a type's annotated fields is safe.
- **Data races**: a `Send`/`Sync`-like rule for pointers shared between
  threads, or atomic counted pairs.
- **More lifetimes**: a parameter borrowed for as long as another
  (`WEAVEC_BORROWS(p)`), if conversions need it.
- **Tooling for agents**: `weavec-cc --weavec-safe-report` listing each
  function's tier and, for a guarded one, the first rule that blocks it;
  fix-its applied by Clang's `-fixit`.

## Implementation amendments

These record where the implementation departs from the design above, from
S0's paper conversions (jsmn, sds, and Snappy for C++) and from building it.
They override the body.

1. **What keeps a guard (§5).** A pointer loaded from memory, and one a call
   returns without a bound, are not validated where they enter: accesses
   through them keep their guards, as in guarded code. A guard is replaced by
   a bounds check only where the pointer derives, through arithmetic, phis
   and selects, from a root whose bounds the function knows: a bounded
   parameter, a local, a global the unit defines (its exact size), an
   allocation (`allocsize`), or a call whose declared result has a bound
   (checked against the shadow when the callee is not safe). This costs a
   pointer-chasing loop about what the load validation would have, needs no
   pointee sizes in IR, keeps guarded code's detection of a use after free
   through loaded pointers, and is sound in mixed programs whatever guarded
   code writes into a field. Counts of fields are therefore not used at run
   time; rule `counted-pair` is not needed and is not implemented.
2. **One entry point (§5).** A safe function validates its bounded and
   escaping parameters at its own entry, whoever calls it, instead of
   having a validating symbol and an internal one. This closes the hole S0
   found for a `static` safe function called by guarded code in the same
   unit (jsmn is header-only); a safe caller pays one range guard per
   bounded argument. Counts are the parameters' values at entry: a function
   that changes its own count parameter (`while (n--) v[n]`) keeps its
   bounds.
3. **Bounds in IR (§4, §8).** The checker hands the passes a table of each
   function's parameter and result bounds by symbol. In a safe function,
   before GuardInsert, promotable locals are promoted and `inbounds` is
   dropped from its address arithmetic, so that an out-of-bounds address is
   never poison the optimizer could use to delete its check. After
   GuardInsert, each replaceable guard becomes `offset < usub.sat(size + 1,
   width)` on offsets from the root: one comparison per access, whose limit
   is loop-invariant (a `for` loop over a counted parameter compiles to one
   compare and branch per iteration). Verify mode keeps the guard as its
   monitor; `-fweavec-safe-checks=full` keeps it as a guard; the ledger
   records the replacement with the reason `safe` under PROVEN. The ledger's
   version is unchanged (a new reason value); no `safe-unrooted` counter
   exists, since an access without rooted bounds simply stays guarded.
4. **Borrowed fields (§5).** S0's C++ check (Snappy) and cJSON's
   `parse_buffer` need a struct that carries a borrowed pointer down the
   call tree. `WEAVEC_BORROWED` after a field type's `*` lets a borrowed
   pointer be stored in that field of a local variable (through `.` only);
   a pointer loaded from such a field is borrowed, and so are the local's
   address and a copy of it, so none of them can be stored, returned or
   passed to an escaping parameter. Storing through a pointer
   (`b->content = v`) stays an error: it would need a lifetime relating the
   two objects.
5. **The rules (§3).** `arith-bounds` is part of `index-single`, which
   allows an offset of constant 0 (`p[0]` is `*p`) and does not fire inside
   a system header's macro (glibc's `ctype` macros index
   `*__ctype_b_loc()`; the access keeps its guard). Subtracting pointers is
   allowed: it touches no memory. `pointer-cast` rejects only conversions to
   a type that holds pointers (a view between types without pointers cannot
   forge one), with the allocation's result as the exception, and function
   pointer conversions. `pointer-bytes` allows a byte view passed directly
   to a function that is not safe (its own accesses are guarded and S-A2
   holds), to a library call that reads it or releases it, to a copy whose
   other side has the same type, and to a zero fill. `string` is replaced by
   scanning a null-terminated parameter at entry (amendment 1), after which
   it is bounded. `variadic` also rejects `va_arg` of a type that holds
   pointers (S0, sds: a `va_list` parameter). `no-asm` allows an empty
   template with no operands, a compiler barrier (S0, Snappy). New
   identifiers: `bad-annotation` (a bound naming no parameter of the right
   type) and `cxx` (§12).
6. **Report kinds (§*Diagnostics*).** `invalid-bounds` is not a kind of its
   own: an entry validation that fails reports what the shadow says
   (`stack-buffer-overflow`, `heap-buffer-overflow`, `heap-use-after-free`,
   `unterminated-string`, `null-dereference`), at the function's line.
   `pointer-out-of-bounds`'s object line reads `… bytes after the <size>-byte
   bounds of the pointer at …`. `stack-escape` is as specified.
7. **Library calls (§9).** A library call in a safe function keeps the
   row-driven guards and wrappers it has in guarded code; its arguments are
   not compared against their pointers' bounds. The table describes what a
   call accesses at object granularity, which is what (S6) now says.
8. **Heap-placed locals (§6).** The passes decide which locals go on the
   heap, from the IR after promotion: an address stored in memory, returned,
   converted to an integer, passed to an escaping parameter, kept through a
   `lifetimebound` result, or used where the local may be out of scope. The
   block is allocated with `calloc` (`aligned_alloc` above 16-byte
   alignment) at each `lifetime.start` and released at each `lifetime.end`
   and return. The remark is `-Rpass=weavec-safe`, Clang's own remark
   mechanism, not `-Rweavec-safe-heap-local`. A safe function's locals that
   stay in its frame and are passed to guarded callees keep their redzones
   (S0, Snappy D6: checked). *Unresolved question* 9's per-loop cache of a
   block is withdrawn: reusing a block before a sweep would break (T).
9. **(S3) and the release record.** RFC 0040 amendment 4 keeps a released
   block's release stack in its first 16 bytes. A write in a safe function
   through a pointer to a released block may overwrite that record; its
   complements then make a later report say "not recorded". The allocator's
   own state is outside the block, so the guarantee is unchanged.
10. **Annotation spellings.** `[[clang::annotate_type]]` is accepted in C11
    and C17 as an extension; `-std=c99 -pedantic -Werror` builds fail on
    it (S0, jsmn). The header keeps the attribute; such a build compiles
    the annotations away by defining `WEAVEC_TYPE_ANNOTATE_` empty first.
11. **Budgets and ABI.** The library budget is 11,500 lines (the
    implementation adds about 2,450), the runtime's 10,000; the runtime ABI
    is 41, and the compiler's frame descriptors take the ABI from the
    build, which a hard-coded 40 had let drift.
12. **What S0 left for later.** Counts through an out-parameter
    (`size_t *len`) and counts given by a macro or an expression (Snappy
    D2, D3; sds), a checked way to find the heap block around a pointer
    (sds's header before its string), and validation in constant time from
    the allocator's metadata instead of the shadow's range (sds) are
    *Future work*. Snappy's C++ findings D8–D12 belong to the C++ RFC.
13. **Strings keep their guards (§5).** The held-out inih conversion ran
    slower safe (3.10 times the reference) than guarded (2.35): its string
    helpers are called once per line, and each call scanned its
    `WEAVEC_NULL_TERMINATED` argument to the NUL. A null-terminated
    parameter is no longer scanned at entry; it may be indexed (the rules
    treat it as bounded), and its accesses keep their guards, so string code
    costs what guarded code does. `WEAVEC_NULL_TERMINATED_OR_NULL` is added,
    and passing a literal null for a parameter without `_OR_NULL` is a
    `call-args` error.
14. **What inih's conversion corrected.** Comparing a function pointer with
    `NULL` is not a conversion; an integer computed from pointers
    (`end - s`) carries no origin; an `ENDED_BY` end before its start is an
    empty range, not a huge one; an `escape` error about a pointer loaded
    from a borrowed field suggests an offset, not an annotation that cannot
    help.
15. **What sds's and tinyexpr's conversions corrected.** A bound may name an
    object-like macro whose expansion is an integer literal
    (`WEAVEC_COUNTED_BY(SIZE)`; `#n` stringizes before expansion, so the
    checker expands it). A negative signed count is an empty range, not a
    huge one that traps at entry. Address arithmetic is not a use for heap
    placement (only what uses its result can be out of scope), and
    `va_start`, `va_copy`, `va_end`, `llvm.objectsize` (fortification) and
    other queries keep nothing, so they no longer place a local on the heap.
    A copy between `const T *` and `T *` elements is a copy of one type: the
    rules compare types without qualifiers at every pointer level. An
    `escape` error about a borrowed field's pointer no longer suggests
    `WEAVEC_LIFETIMEBOUND`, and one about a parameter mentions
    `WEAVEC_BORROWED` fields.
16. **What zlib's conversion corrected.** A macro bound is read only when
    its expansion is one integer literal: `(2*30+1)` had been read as 2, a
    bound smaller than meant, and an expression could as well have been read
    larger. Any other macro or expression is a `bad-annotation` error. A
    field's bound must name a field of its struct (an integer one, a pointer
    one for `WEAVEC_ENDED_BY`), a literal or such a macro. A copy whose
    operands are cast to `void *` explicitly is a copy of their types. An
    error names a variable or field a macro parenthesized by its name.
17. **What cJSON's conversion corrected.** A declared result bound is
    checked against the shadow where a safe caller receives it, a safe
    callee's too: no rule makes a function return what it declares, and a
    callee that returned 4 bytes for `WEAVEC_COUNTED_BY(n)` let its caller
    overflow silently. A pointer loaded from a borrowed field is borrowed
    for as long as the struct it came from: its origins are those of the
    struct's pointer or local (so it may be returned through a
    `lifetimebound` parameter), or the field itself when those are not
    known. An integer read from a struct that holds borrowed pointers
    carries no origin. cJSON's `misc_tests` links stack nodes through
    `WEAVEC_ESCAPES` parameters and stops with `stack-escape`: an accepted
    false trap, since the annotation promises a pointer that may be kept.
18. **Two entry points after all (§5; supersedes amendment 2).** Validating
    a bounded parameter at every entry scans the shadow over its bytes, and
    the jsmn conversion's static helpers take the whole 3.5 MB document once
    per token: parsing became quadratic, 212 times the reference. A safe
    function with counted or ended parameters is now split: its body keeps
    the definition (internal, `<name>.weavec.safe`), and its public symbol is
    an entry that validates the parameters against the shadow and calls the
    body. Every use in the unit (a call from guarded code, the function's
    address) names the entry, which closes the hole of amendment 2 for a
    `static` function too. A call from a safe function whose validated
    arguments have known bounds calls the body after one comparison per
    argument (its bytes inside the argument's bounds), which is the
    `call-args` check of §3 at run time; any other call goes through the
    entry. The entry is artificial in the debug information, so when it is
    inlined a failed validation is reported at the caller's line, the code
    that overstated the count. Safe callers in another unit pay the entry's
    validation.
19. **What the review of the implementation corrected.** Six defects, each
    with a test (`test/Guards/safe-roots.c`, `test/Safe/declarations.c`,
    `test/cases/safe/heap-vla.c`):
    - Whether a pointer has bounds is decided for every value it derives
      from at once, as the greatest fixpoint over the cycles of its phis.
      The walk had cached a value inside a cycle as bounded on an
      assumption that a later operand refuted, and building its bounds then
      reached a pointer loaded from memory and crashed the compiler.
    - The roots are decided in one place that both the decision and the
      building read. A call that may throw (an invoke) is not a root,
      since its bounds have no place after it in its block; its accesses
      keep their guards.
    - A framed local's bounds are computed after the run of allocas it is
      in, not before the first instruction that is not one. A local placed
      on the heap had put a store there, and an array declared after it got
      bounds that used it before its definition.
    - A local placed on the heap is null from the function's start, so
      that a path that never reaches it releases nothing at return. An
      array of variable length has no lifetime markers: its block is
      released when the local is allocated again (a loop's next iteration)
      or the function returns. It had been released only at return, from
      a slot no path but its own had set.
    - A struct's bounds are checked only in a unit with safe functions, and
      may name a field of an anonymous struct or union in it. A guarded
      unit whose struct used Clang's `counted_by` that way had failed to
      compile.
    - A bound's macro must have one value in the unit (amendment 16): the
      rules run at its end, where a macro redefined or undefined after the
      bound has another value or none. Every declaration of a function with
      bounds, and its safe definition, must give the same bounds
      (`bad-annotation`); the last declaration had replaced the table.
      A guarded definition need not repeat them.

    The `stack-escape` check of §5 tests the calling thread's own stack
    only. Testing every thread's would take the runtime's thread list on
    each call of such a function; a pointer into another stack that safe
    code keeps is still checked as guarded code checks it when it is used
    (a returned frame's shadow). It is assumption S-A5.
20. **A result does not point to a local (§6; issue 111).** A local placed
    on the heap was released where its scope ends, before the function's
    result was read back from its slot, so `return &v;` gave null (which an
    optimized fast build then read through, RFC 0051 amendment 19), and a
    result that held the address in another way gave a released block, which
    a fast build reads as zeroes without a word. Now:
    - *When it compiles*, the rule `escape` rejects a `return` of an address
      in the function's own storage: a local, a parameter or a compound
      literal, through casts, members, elements, arithmetic, either branch
      of a `?:`, a call's `lifetimebound` argument (or a table row's
      `ptr:of`), an initializer of a returned compound literal, and a local
      pointer variable each of whose values is one and whose own address is
      not taken. A variable that may hold something else as well is accepted:
      the function may clear it before it returns, and the rule follows no
      paths.
    - *When it runs*, the function compares its result with each of its
      locals placed on the heap before it releases them: a pointer, the
      pointers of a struct or array returned by value (the first 32), and
      those of the struct a caller's hidden pointer names. One that points
      into the block, or that was made from the local's address on the path
      that ran (its scope may have ended), stops with `stack-escape`, which
      names the function and the local (`__weavec_rt_local_escape`). The
      release at the end of a scope that leads to a `return` with nothing
      between moves to the return for that. The address of a member or an
      element, and the result of a library function that points into its
      argument (`strchr`, `strcpy`), count as the local's address in deciding
      which locals go on the heap (§6). A block already released is not
      compared: its bytes may be another object by then. Where a struct's
      or a union's pointers are is what its declaration says, not the
      result's type in the code: AArch64 returns a struct of one or two
      pointers in integer registers, whose words are then compared. A
      result that is an integer is not.
    - A local that stays in its frame is compared at the return as in C++
      (RFC 0045 (Y4)), in both builds of Safe C (`checkResults`), where the
      result is not known to be something else: a guarded function may have
      given back what it was passed.
    Tests: `test/Safe/escape.c`, `test/Guards/stack-escape-local.c`,
    `ir-struct-results.c`.
21. **What a borrowed parameter reaches (§5).** The origins of a pointer
    were followed through locals, arithmetic, casts and `lifetimebound`
    calls, and no further, so that a borrowed parameter could be kept or
    returned and a caller's local read after its frame returned. They are now
    followed through every other way a function has of naming the pointer: a
    parameter assigned another (`a = b; return a;`), a local whose address
    was taken, an array in what a parameter points to (`return p->name;`, as
    `&p->name[0]` was), a struct with `WEAVEC_BORROWED` fields taken by value,
    and the C library: `strchr(p, c)` and every other function whose result
    points into an argument (`ptr:of(aN)` in the table), and the pointers it
    stores (`strtol`'s end and `strtok_r`'s place: a new clause of a
    parameter, `into(aN)`). The ownership rules read the same rows, so that
    `strchr(o->name, ':')` is a borrow of what `o->name` owns.
22. **An address `%p` prints is not a byte view (§3, `pointer-bytes`; issue
    116).** `printf("%p", (void *)n)` was rejected as a write over what `n`
    points to. The argument a constant `printf` format (of any function with
    Clang's `format` attribute) prints with `%p`, and reads in no other way,
    may be converted to `void *`: the call reads nothing through it.
23. **An integer that is only compared (§3, `int-to-pointer`).** `mmap`
    returns `MAP_FAILED`, `signal` returns `SIG_ERR` and `sem_open`
    `SEM_FAILED`, each `-1` made a pointer, and a program has to test for it.
    The conversion is accepted, in C and C++, where its value is an operand
    of `==` or `!=` and nothing else: no access is made from it. Kept in a
    variable, it is rejected as before. Test `test/Safe/casts.c`.
24. **`lifetimebound` where it is in sight (§5).** A safe C function whose
    every declaration is in the file being compiled, and not in one it
    includes, returns what it borrows without saying so: each parameter its
    results may point into is `lifetimebound`, found from the body before any
    function is checked and again until nothing changes (one may return what
    another does). Its callers read it as if it were written, in the rules
    and in where their locals are placed. A function a header declares is
    called by files that see only that, and is still `escape`. A unit that
    declares such a function by hand, without the annotation, does not link
    (RFC 0051 amendment 19).
25. **A struct that borrows is a value (§5).** A struct with
    `WEAVEC_BORROWED` fields could not be returned, or copied into another
    local, and could be copied out of an array or from behind a pointer into
    a global. Its origins are now those of the pointers it was given, field by
    field: a compound literal, an initializer, a copy, an element and a call
    that returns one carry them, a parameter's own is returned if it is
    `lifetimebound`, and none is stored where it outlives the call. A local
    struct says all it holds only if every value it was given comes from
    outside the function (its parameters, memory, globals, literals: not its
    own locals, nor a block it owns) and nothing else may have written it (its
    address is only given for a pointer to `const`); any other is still an
    origin itself, and is not returned.
26. **Variadic arguments passed on (§3, `variadic`; the Safe C trial).** No
    function that formats a message, appends formatted text or dies with one
    could be safe, nor call one its file defines. In C and C++ a safe
    function now starts a `va_list` when a `format(printf, N, N + 1)`
    attribute names its format parameter, and passes it to a `v` function of
    the table whose wrapper checks the strings (RFC 0035 amendment 7), or to
    a function with `format(printf, M, 0)`, with that parameter, which it
    does not change, as the format. The attribute makes Clang check the
    arguments of every call against the format, an error in safe code (RFC
    0051), so the types the library reads are those passed; the strings
    among them are checked when they are read. A caller is therefore
    accepted where the callee has a format attribute, defined in the file or
    not. A dataflow over the CFG holds each list to C23 7.16: started once,
    read once (a call leaves it without a value), ended on every path that
    returns, and only by the function that started it. `va_arg` stays
    rejected on a list the function starts, as is any other use of one (its
    address, a lambda, a call that does not say how it reads it), and
    `vsyslog`, whose arguments no wrapper checks (`SafeVariadic.cpp`; tests
    `test/Safe/variadic-format.c`, `cxx-variadic-format.cpp`,
    `test/Guards/variadic-format.c`).
27. **A function of the program is not the library's by its name (§2).** The
    table's rows are found by name, so a program's own `stat(int, void *)`,
    a callback, was refused as POSIX's `stat`, which writes bytes. A function
    that a file of the program defines, or declares with a struct, a union or
    an enumeration of its own in its type, has no row, for the rules and for
    the guards. Test `test/Safe/own-names.c`.
28. **A local array of pointers is local pointers (§5).** `cols[n++] = t;` and
    `const char *parts[] = {prefix, name};` were `escape` for a borrowed `t`,
    though the array ends with the frame. A borrowed pointer may be stored in an
    element of a local array of pointers, of any dimensions, and in one made in
    place. What is read from it, by its name or by a pointer that may point into
    it (`*c`, `**q`, what a call returns through a `WEAVEC_LIFETIMEBOUND`
    parameter), has the origins of all that was stored in it; so has a pointer
    read through `&p`, which had none. An array in a struct is its field, which
    says `WEAVEC_BORROWED` or does not. Test: `test/Safe/slots.c`.
29. **A format nothing compares is an error with its fix (§3, `variadic`; the
    Safe C trial).** Clang knows which `format` attribute a function lacks,
    and says that "diagnostic behavior may be improved" by it, which reads
    as advice though safe code does not compile without it, and which `weavec
    fix` never saw. In a safe unit and in a survey that diagnostic
    (`-Wmissing-format-attribute`) is taken before it is printed, and the
    rule reports it: the format's callers are not compared with it. The fix
    is certain, since the attribute only states what the function does with
    the parameter, and it goes on the function's first declaration in the
    program, which every caller sees. It is one error: the rule reads the
    function and its callers as if the attribute were there. Where a function
    has no `...` and takes its arguments as parameters, GCC rejects the
    attribute that Clang accepts, so the note names it beside a literal
    format, and nothing is written; a lambda's attribute has another place,
    and is only named too.
    Other compiles, whose callers the attribute would begin to warn, hear
    nothing new (`collectMissingFormats` in `SafeVariadic.cpp`; tests
    `test/Safe/fix-format.c`, `defined.cpp`, `cxx-variadic-format.cpp`).
30. **A borrowed pointer stays in its struct (§5).** A lexer keeps its place
    and its token in one struct: `lexer->token.start = lexer->at;` stored a
    borrowed pointer through a parameter, which was `escape`, with a fix
    (`WEAVEC_ESCAPES`) that broke every caller. What a `WEAVEC_BORROWED` field
    of what a parameter points to held, stepped, searched (`strchr`) or kept
    in a local since, may be stored in another `WEAVEC_BORROWED` field of the
    same struct, or of a struct in it: the struct then holds nothing that it
    did not hold before, which is what its owner's borrows follow. A pointer
    into the struct itself (`lexer->at = lexer->text;`) is no such value. A
    struct in it that holds such fields is copied within it too
    (`parser->previous = parser->current;`).
    Test `test/Safe/borrowed-within.c`.
31. **A returned struct that points here (amendments 24 and 25).** A struct a
    call returns points into what its `lifetimebound` parameters were given,
    which was asked of a local that keeps it and not of a `return`: with
    `struct view view_of(const char *);`, `return view_of(buffer);` of a local
    array was accepted, and the caller read a frame that was gone. It is
    `escape` now. And the survey (RFC 0049 §7) infers lifetimes as the rules
    do for a safe function, where `weavec fix` counted an error that `weavec
    check` does not have. Test `test/Safe/escape.c`.
32. **A string that is tested for null (§2).** A result or a field that is
    `WEAVEC_NULL_TERMINATED` may be null and a parameter may not, so
    `int log_open(const char *WEAVEC_NULL_TERMINATED path)` with `if (path)` in
    its body compiled, and stopped at its entry when it was given a null field,
    with a report of a read that the function does not make. A body that tests
    the parameter for null (`if (path)`, `!path`, `path == NULL`) now says what
    `WEAVEC_NULL_TERMINATED_OR_NULL` does. A null that is written in a call
    (`log_open(NULL)`) from another file is an error until the declaration says
    it, as the caller sees nothing else. Test
    `test/Guards/null-tested-string.c`.
33. **A program built as one file (amendment 24).** What a function returns of
    its parameter is read from its body where all its callers see it. That was
    asked of the main file only, so that a program whose one file includes the
    others had errors that its files did not; and what RFC 0067 asks of a struct
    or a global that no header has was asked in the same way. A source file that
    is included (`.c`, `.cc`, `.cpp`, `.cxx`) is now a part of the one that is
    compiled (`inSourceFile`), and a `static` function is read wherever it is
    written. Tests `test/Safe/lifetimes-included.c`, `threads-included.c`.
34. **A format that a call shows (amendment 29, `variadic`, `foreign-call`).**
    The error for a pointer that goes through `...` said to add a `format`
    attribute, and not which. A call whose literal takes exactly the arguments
    that follow it says which: the note writes `__attribute__((format(printf, 2,
    3)))`, and `weavec fix` writes it on the declaration as a likely fix, one
    for every such call. In a system header, which the fixer does not change,
    the note alone says it. Test `test/Safe/fix-format-call.c`.
35. **What a build system asks (§10).** Autoconf's first program returns from
    `main` with a `FILE *` that may be open, which is an `owner-leak`:
    `./configure CFLAGS=-fweavec-safe` ended there with "cannot run C compiled
    programs". A source named `conftest`, or in the directory in which CMake
    (`CMakeFiles/CMakeScratch`, `CMakeFiles/CMakeTmp`) or Meson
    (`meson-private`) compiles its questions, is no part of the program. It is
    compiled without `-fweavec-safe` and `-fweavec-summary`, and with its
    guards. *Alternative:* no error for what `main` leaves open. It would hide
    leaks that a program has. Test `test/Driver/safe-probes.c`.
36. **What code that is not safe gives away may be on its stack (§5, S4;
    supersedes amendment 17's false trap and S-A5; RFC 0048 §7).** The entry of
    a safe function stopped with `stack-escape` where a `WEAVEC_ESCAPES`
    parameter pointed into the stack. A correct program does that:
    `reader_set(&r, text)` in `main`, with both on its stack. The test suites of
    cJSON, tinyxml2, libyaml and muparser each stopped so once their library was
    safe. A library that is converted before its callers, or whose callers
    another compiler compiles, could not have been used. Nothing safe depends on
    it: a safe caller's local is placed in typed memory, and other code is
    trusted to keep its bounds and its owners. It is trusted to keep such a
    local as long as the pointer is used. The test, its entry point in the
    runtime (`__weavec_rt_escape_check`) and its call at each entry are gone.
    What a safe function returns is still compared with its frame (amendment
    20). *Alternative:* the test in the checked build only. That is what `-O0`
    compiles, and what a project runs its tests with. Tests
    `test/Guards/plain-callers.c`, `kept-from-guarded.cpp`, `safe-escape.c`.
37. **A struct with two borrowed members is not one borrow** (amendment 30). A
    call that is given the address of a struct could, by amendment 30, put what
    one member holds in any other, so each such call made every member a borrow
    of all of them, and a member that was set again did not help: a stream whose
    `next_out` is moved to a larger buffer stayed `stale-borrow` for what its
    `next_in` was taken to hold. A call now mixes only the members that the
    callee's body, or one that it calls in the file, gives another member's
    value; a function of another file is taken to keep them apart, as it is
    taken to keep no pointer that its declaration does not show. One that does
    not reads a reference (RFC 0058). Test `test/Safe/borrowed-members-apart.c`.
38. **Bounds that an enumerator says.** `enum { BLOCK = 4096 };` is C's constant
    for a size that a debugger shows, and `WEAVEC_COUNTED_BY(BLOCK)` was
    `bad-annotation`: a name was a member, a parameter or a macro. It may be an
    enumerator that is declared at file scope now, looked for after those. Its
    value is the bound; one that is negative is no count, and none is an end
    (`WEAVEC_ENDED_BY`). Tests `test/Safe/bounds-by-enumerators.c`,
    `test/Guards/counted-by-enumerator.c`.
39. **Bounds that are macros with an expression.** A macro in a bound had to
    expand to one literal: with `#define LINES 144` and `#define PIXELS (160 *
    LINES)`, `WEAVEC_COUNTED_BY(PIXELS)` was `bad-annotation`. A macro stands
    for a constant now if it expands to an integer constant expression of
    literals, enumerators, other such macros, parentheses, casts to a named
    integer type and the arithmetic operators. One that is defined differently
    where the declaration is read again is an error as before. The bound in the
    annotation itself is still one name or number. Test
    `test/Safe/bounds-by-macros.c`.
40. **A parameter that was assigned.** A parameter named after a statement of
    its own of the function's body assigned it (`base = copy(pool, base);
    p->base = base;`) holds only what it was given there and since: the use is
    not one of the caller's pointer. A body with a label keeps the caller's (a
    `goto` may pass the statement), and so does an assignment inside an `if` or
    a loop. This is for C; C++ follows loans by the order in which they are
    made. Test `test/Safe/parameters-assigned.c`.
41. **Names that are no annotation.** The parser took `char *WEAVEC_CSTR name`
    for a declaration of `WEAVEC_CSTR`: it said "expected ')'", then that `name`
    is not declared at each use, twenty errors for one name. A name that begins
    with `WEAVEC_`, is neither a macro nor declared, and stands where an
    annotation goes is one error of `bad-annotation` now. It says the annotation
    that was meant, by the words that other tools use for it (`CSTR`, `NONNULL`,
    `CONSUMES`) or by its spelling, or that `<weavec.h>` is not included. Every
    such name of the file is listed, and the compile ends there. The rule holds
    in files that are not safe too. Test `test/Safe/annotation-names.c`.
42. **An annotation on the wrong side of a name.** (2026-12-29) `WEAVEC_OWNED
    struct node *n` is an error of Clang's ("'counted_by' attribute only applies
    to non-static data members", "type attribute cannot be applied to
    declaration"), which says neither what is wrong nor where the annotation
    goes. It is an error of `bad-annotation` now: "'WEAVEC_OWNED' goes after the
    '*', before the name: '*WEAVEC_OWNED n'", with the edit as a fix-it, and for
    `WEAVEC_LIFETIMEBOUND` on a pointer's type or after the parameters "goes
    after the name of the parameter that the result points into". Each place is
    said once. `weavec fix` makes the edits, as a file with one does not compile
    and shows no other rule. The message of `weavec check` for the same (RFC
    0059, amendment 15) is this one. Test: `test/Safe/annotation-side.c`.
43. **References, and types with no star.** (2026-12-29) Amendment 42 looked for
    a `*` alone: `const std::string &name WEAVEC_ESCAPES` in C++ was told
    nothing. The annotation goes "after the '&'" of a reference, and of a type
    with neither (a `std::string_view`, a typedef of a pointer) "before the
    name", each with the edit. Test: `test/Safe/annotation-side.c`.
44. **Bounds by constant expressions.** (2026-12-29) A bound was one name or one
    number (amendment 39). `WEAVEC_COUNTED_BY(ROWS * COLS)` and
    `WEAVEC_SIZED_BY((W + 1) << 1)` are read too, if every name in them is a
    macro that expands to a number, or an enumerator: what they give is what the
    array has. A bound that is computed from a parameter or a field stays an
    error, `bad-annotation`: the pairs of a pointer and its count are kept store
    by store, and a product has two counts. The note says what to write, for a
    matrix most often nothing: the program finds the bound (RFC 0056). Test:
    `test/Safe/bounds-by-expressions.c`.
45. **A result that points only into blocks** (§5, `escape`). (2026-12-30)
    `c->at[n].text = take(&c->pool, len);`, in a struct that has both a pool and
    a table of what is in it, was an error where `take` declares its parameter
    `WEAVEC_LIFETIMEBOUND`, and none where it does not: the pointer is into a
    block that the pool owns, which a reference in memory keeps (RFC 0058). The
    body of a function of the file says which it is, so that the declaration
    makes no difference now: a parameter that its results need no
    `WEAVEC_LIFETIMEBOUND` for gives only references. A result that may point
    into the struct itself (`p->small`) or at what it borrows is a borrow as
    before. Of a function that another file has, the error says to take the
    annotation out if that is so. Test `test/Safe/lifetime-into-blocks.c`.
46. **What a parameter's copy was given since** (§5, `escape`). (2026-12-31)
    `struct node *y = z; … y = least(z->right); … y->right->up = y;`, where `z`
    is a parameter, was the error that the function keeps `z`: a local was taken
    for everything that it was given anywhere in the function. What may be
    stored is what the local was given last on some way that leads to the store,
    which is found by a walk over the body: an `if` adds what both of its ways
    leave, a loop what its body does. A local whose address is taken, and a body
    with labels or inline assembly, is read as before. A store into a block that
    the function made still makes the block hold what each of the block's names
    was given. Test `test/Safe/escape-assigned-since.c`.
47. **A `void *` that is compared (§3, `pointer-bytes`).** `return arg == t;`,
    with a `void *arg`, converts `t` to `void *`, which was called writing the
    struct as bytes. A comparison looks at no byte. Test:
    `test/Safe/ownership-realloc-chosen.c`.
48. **The library's functions, whatever the command line says of builtins.**
    `-fno-builtin`, `-fno-builtin-NAME` and a build that has one of them for its
    own reasons (an allocator's file, a kernel's) have Clang forget that
    `memset`, `longjmp`, `calloc`, `printf` or `std::move` are the library's,
    and the rules that asked Clang said less or more in such a unit: a `memset`
    of an array of owners was a call like any other, `setjmp` was no error, a
    moved object was borrowed by the call that moved it, and `weavec fix` lacked
    what shows that a member is null at first. `builtinOf`
    (`lib/Frontend/SafeBuiltins.cpp`) knows them by their names and their types,
    `builtinCalled` and `isMove` ask it of a call, and a declaration gets what
    Clang would have said of it (`describeBuiltin`: a format, the size of an
    allocation, that it returns twice), so that the rules, and `-Wformat`, are
    the same. The code that Clang makes is not: the calls are made. A header's
    fortified `memcpy` then has a body in the unit, and its address is a
    checking thunk's as a declaration's is (RFC 0035 §2.5). Tests: the second
    run lines of `test/Safe/ownership.c`, `typed-rules.c`, `forbidden.c`,
    `cxx-loans-calls.cpp` and others, and `test/Guards/library-thunk.c`.
49. **Conditions in one form.** `if (!(a && b))`, `if (unlikely(!p))`, `if ((p
    != NULL) != 0)` and macOS's `assert`, which is a `__builtin_expect(!(e),
    0)`, say of their operands what `if (!a || !b)` and `if (!p)` say, and the
    rules took nothing from them: Clang's CFG has a way for each operand of `&&`
    and `||` only where they stand alone. `BranchHints`
    (`lib/Frontend/SafeConditions.cpp`) brings each condition of a function, and
    each operand of a `&&` and a `||`, to that form once Clang has built it: `!`
    goes in by De Morgan's laws, two of them go, and so does a comparison with 0
    of what is 0 or 1 itself. The operands are the program's own expressions, in
    their order, so that the code does what it did. Which way `__builtin_expect`
    says is likely is kept: what says it is put back around the condition when
    the code is made, and is out of sight while the rules read. Tests:
    `test/Safe/conditions.c`, `cxx-conditions.cpp`, `test/Guards/conditions.c`.
50. **One spelling.** The same function may be written in many ways, and the
    rules, which look for the shapes that programs have, knew some of them: a
    program in the style of C89 (`T *p; … p = e;`), a `while` that counts, a
    loop that steps with `i = i + 1`, `a = b, c = d;`, a release in the `else`
    of an empty `if` had false errors where the usual form had none. The rules
    now read a C function in one form: `SafeSpelling.cpp` writes the tree anew
    once Clang has built it (`(*p).n` as `p->n`; `(void)(p->n = q);` and
    `f((void *)p)` without the cast; `i = i + 1` and `i += 1`, whose value
    nothing reads, as `i++`; each assignment of a comma's and the statements of
    a block that declares nothing but numbers as statements of their own; what
    `do { … } while (0)` runs in its place; `if (p) ; else f();` as `if (!p)
    f();`; and `i = 0; while (i < n) { …; i++; }` as the `for` that it is, where
    no `continue` skips the step), which the program does not notice: the same
    things run in the same order. Conditions, which amendment 49 already writes
    in one form, read `!(a == b)` as `a != b` and `c ? 1 : 0` as `c`. Two more
    forms are only read so, and are put back when the code is made
    (`BranchHints`): a local that is used once, in the statement after the one
    that makes it (`bool last = --n->refs == 0; if (last)`), stands where it is
    used (`BranchHints::Once`; not a pointer that a condition tests); and a
    local that gets its first value by an assignment that every use follows is
    declared there, with that value (`SafeLateValues.cpp`, `BranchHints::Late`).
    An error names the local that the program has (`BranchHints::localOf`), and
    a fix is not written where it would need braces that the source lacks
    (`FixPlanner::leave`). Tests: `test/Safe/spellings.c`, `late-values.c`,
    `spellings-errors.c`, `test/Guards/spellings.c`.
51. **A result that is chosen where it is returned (§4).** `return ready(n) &&
    fill(out, n);` is a function that leaves a block in `*out` where it returns
    true, and that was lost: the two ways meet before the `return`, and a
    caller's `if (take(&s, n))` was told that the block leaks where the call
    fails. The functions of a C file are read, and compiled, with `return a &&
    f(b);` as `if (!a) return 0; return f(b);`, and so are `||` and `?:` with a
    call in them (`returnApart` in `lib/Frontend/SafeSpelling.cpp`); each
    conversion of the value stays. Tests `test/Safe/returned-conditions.c`,
    `test/Guards/returned-conditions.c`.
52. **A link that is cleared after its block went elsewhere.** One child of a
    node takes the node's place, and the node gives it up last:

    ```c T *keep = p->left == n ? p->right : p->left; if (!up) t->root = keep;
    else if (up->left == p) up->left = keep; else up->right = keep; if (p->left
    == keep) p->left = NULL; else p->right = NULL; node_free(p); ```

    Which link is cleared is said by a comparison of one of two links of a
    local's node with another local. Where the statements before it only test
    and assign, name neither of the node's two links, assign neither local and
    read nothing through a computed pointer, the rules read the comparison
    before them (`lib/Frontend/SafeLateClears.cpp`, one more of the blocks that
    they read in place of the program's). The code that is made keeps the
    program's order, and so do the comparisons that the compiler adds: a wrong
    link that is cleared there stops with `owner-leak`. (`p->left` and
    `up->left` are two links: one node is not below itself.) Tests:
    `test/Safe/ownership-cleared-late.c`, `test/Guards/cleared-late.c`.

## Measured gates

Measured on darwin-arm64 (Homebrew LLVM 23.1, `dev` preset) on 2026-11-09
and 10. The conversions were made by Claude subagents (the session's model),
each given a brief with the rules of the exercise and, for the held-out
projects, only the guide and the compiler's errors; rounds count whole
compiles of the library with `-fsyntax-only -fweavec-safe`. The checker
changed during the conversions (amendments 4, 13–18, from what the agents
reported); the final numbers recompile every conversion with the final
compiler (0 errors in each) and benchmark the three builds serially on a
quiet machine (load 2.5–3.2, five interleaved rounds, best user CPU): R the
original with `clang -O2`, G the original with `weavec-cc -O2`, S the
conversion with `weavec-cc -O2 -fweavec-safe`.

| Project | Functions safe (guarded helpers) | Lines changed | Rounds (first-round errors) | Tests (S) | G/R | S/R |
| --- | --- | --- | --- | --- | --- | --- |
| jsmn | 6/6 (0) | 8.7% | 2 (35) | 16/16 | 1.57 | 1.72 |
| sds | 48/54 (6) | 19.0% | 3 (139) | 46/46 | 2.15 | 2.04 |
| cJSON | 116/121 (5) | 6.9% | 10 (269) | 17/18 | 2.47 | 2.48 |
| linenoise | 86/88 (2) | 5.4% | 3 (96) | 102/102 | — | — |
| zlib | 152/168 (16) | 2.3% | 9 (668) | pass | 1.34 | 1.29 |
| inih (held-out) | 9/12 (3) | 17.8% | 8 (27) | 15/15 | 2.48 | 2.50 |
| tinyexpr (held-out) | 47/51 (4) | 19.0% | 5 (256) | pass | 1.10 | 1.23 |

| Gate | Result |
| --- | --- |
| G0 C++ | **Pass with amendments**: Snappy on paper, 190 of 204 functions safe (6.9% guarded) once borrowed fields (amendment 4), counts through pointers (*Future work*) and the empty `asm` barrier are allowed; no decision of §2–§6 had to change for C++ beyond those. |
| G1 Rules | **Pass**: every rule has an accepted and a rejected test (`test/Safe/`), and every error a note; `notes.c` pins one. |
| G2 Conversion | **Partly met.** jsmn (0 helpers), linenoise (2) and zlib (90.5% of its functions, 97.4% of the original ones) meet it; sds needs 6 helpers (its header before the string, `SDS_NOINIT`, `va_arg`) and cJSON 5 (the error pointer into the input, the preallocated print buffer, `cast_away_const`, an allocator through a pointer), over the limit of three. Lines changed are at most 19%, under 30%. cJSON's `misc_tests` stops with `stack-escape`, an accepted false trap (amendment 17). |
| G3 Held-out | **Pass**: inih 9 of its 10 functions safe, tinyexpr all 47; all tests pass. |
| G4 Detection | **Pass**: `test/cases/safe/` (11 cases, a detection twin among them) and `test/Guards/safe-*.c`. |
| G5 Run | **Not met.** Only tinyexpr is within 1.25 times the reference. Safe C costs about what guarded C does: below it for sds and zlib (4–5%), equal for cJSON and inih, above it for jsmn (10%) and tinyexpr (12%, a forced out-of-line `call` helper). Three causes: allocation-heavy code is dominated by the runtime's allocator, which both builds pay (sds, cJSON); pointers loaded from fields keep their guards (amendment 1: 88 of 1,657 accesses in zlib's `deflate.c` and none in `inffast.c` became bounds checks); and a bounds check is a comparison per iteration where guarded code's loop versioning (RFC 0035 §6.4) checks a loop's range once. |
| G6 No change elsewhere | **Pass**: `corpus-gate.py --quick` passes with no ratchet regression; every config guards and proves the same accesses as before (measured by the ledger, not by comparing objects bitwise, which the new runtime ABI in frame descriptors would fail anyway). |
| G7 Verify | **Pass where run**: verify mode reported no `weavec.proven` in zlib's, jsmn's and linenoise's tests. |
| H1 Hygiene | **Pass**: library 11,295 of 11,500 lines, runtime 9,826 of 10,000. |

What the gates say about the goal: an agent converts real C to Safe C in a
few rounds of compile errors (2 to 10), changing under a fifth of the lines,
and the result is checked at compile time and safe at run time. It does not
yet run like safe Rust: the cost is guarded C's. Closing G5 needs bounds for
pointers loaded from fields, loop-range checks for bounds, and an allocator
cost closer to the system's; those are the next RFC's.

