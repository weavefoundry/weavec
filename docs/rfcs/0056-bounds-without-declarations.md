# RFC 0056: Bounds without declarations

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-03
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Amends [RFC 0041](0041-safe-c.md) §2 and
  §3 (a pointer with no annotation is no longer one object that cannot be
  indexed), [RFC 0047](0047-conversion-in-place.md) §1 (the same in safe
  C++), [RFC 0050](0050-checked-once.md) §5.1 (a library call through a
  pointer with no declared bound is checked when it runs),
  [RFC 0049](0049-errors-that-carry-their-fix.md) §3 (a bound the evidence
  gives is a proposal for a found bound, not the fix of an error) and
  [RFC 0054](0054-one-of-several-types.md) amendment 22 (the run of objects
  a checked conversion is bounded by becomes the bound of every pointer
  with no declaration). Guarded code, ownership, the borrow rules, the
  thread rules and what a declared bound means are unchanged.

## Summary

Nearly half of what stops an agent from making existing C or C++ safe is
one sentence: _this pointer has no bound_. On fifteen projects surveyed
with no edit on today's main, 4,664 of 10,097 rule errors (46%) are
`index-single` or `call-args`, and 3,357 of the 4,313 `index-single`
errors carry no fix, because nothing in the function says which integer
counts the pointer. An agent has to find the count, thread it through
every caller and write an annotation, thousands of times, before the first
function compiles. Rust has no such error. A slice carries its length, an
index is checked when it runs, and the compiler's errors are about
ownership and borrows.

WeaveC already knows the length. Since [RFC 0054](0054-one-of-several-types.md)
the runtime records the type and the extent of every heap block, every
registered global and every recorded local in every build, and since its
amendment 22 a checked conversion's result is bounded by the run of
objects of its type those records show.

This RFC makes that run the bound of every pointer that has no
declaration:

- **A missing bound is found, not rejected.** Where a pointer with no
  declared bound arrives in a safe function that indexes or steps it, the
  function asks the runtime once for the run of objects of the pointer's
  type around it, and compares each access with the answer.
  `index-single` and the one-object cases of `call-args` stop being
  errors. Memory with no record is one object, never believed.
- **A bound the caller holds is passed.** Between safe functions a caller
  hands the callee the bounds it already holds, in one hidden parameter of
  the callee's body, so a bound is asked of the runtime only where no code
  holds it: a pointer loaded from memory, and one that arrives from code
  that is not safe.
- **A declaration is a promise, not an admission ticket.**
  `WEAVEC_COUNTED_BY` and the others mean what they mean today and cost
  what they cost today: a comparison with a count the function has. They
  make a function faster and say more (a length inside a capacity). No
  function needs one to be safe.
- **The compiler lists what it finds.** The ledger and the audit list
  every found bound with the declaration that would replace it, the
  runtime's statistics name the sites that asked most, and
  `weavec-cc --weavec-fix-bounds` writes the declarations the evidence
  makes certain. `-fweavec-safe-bounds=declared` keeps today's errors for
  a project that wants every bound written down.

An agent's loop becomes Rust's: the errors left are about what cannot be
made safe (a borrow that escapes, an owner used after it moved, a pointer
forged from bytes), the program runs safe as soon as those are fixed, and
the list of found bounds says where a declaration would make it faster.

## Motivation

### What stops a conversion today

The survey: every function of ten C projects and five C++ projects of the
corpus checked by the rules with no edit (`-fweavec-safe-survey`, main at
`1f47ae9c`, distinct errors by location; `build/rfc56/s0`).

| Project     | Errors | `index-single` | With no fix | `call-args` | Functions | With no error | Only bound errors |
| ----------- | -----: | -------------: | ----------: | ----------: | --------: | ------------: | ----------------: |
| Lua         |  3,291 |          1,062 |         993 |          40 |     1,123 |           567 |               106 |
| mujs        |  1,295 |            423 |         248 |          12 |       746 |           402 |                66 |
| libyaml     |  1,041 |            596 |         419 |          48 |       196 |            33 |                43 |
| wren        |    890 |            500 |         480 |          14 |       497 |           257 |                81 |
| hiredis     |    487 |            309 |         199 |          62 |       349 |           226 |                63 |
| cJSON       |    207 |            162 |         129 |           7 |       151 |            98 |                38 |
| sds         |    162 |            111 |          88 |          11 |        49 |            13 |                16 |
| linenoise   |    136 |             79 |          37 |          15 |        85 |            44 |                20 |
| http-parser |     38 |             38 |          38 |           0 |        18 |            15 |                 3 |
| inih        |     23 |             15 |          11 |           0 |        10 |             2 |                 1 |
| pugixml     |    930 |            518 |         304 |          32 |       744 |           493 |                81 |
| leveldb     |    828 |            163 |         134 |          50 |       849 |           497 |                69 |
| snappy      |    347 |            227 |         195 |          35 |       188 |           110 |                43 |
| tinyxml2    |    249 |             81 |          55 |          20 |       440 |           338 |                25 |
| yaml-cpp    |    173 |             29 |          27 |           5 |       917 |           817 |                18 |
| **C**       |  7,570 |          3,295 |       2,642 |         209 |     3,224 |         1,657 |               437 |
| **C++**     |  2,527 |          1,018 |         715 |         142 |     3,138 |         2,255 |               236 |
| **All**     | 10,097 |          4,313 |       3,357 |         351 |     6,362 |         3,912 |               673 |

Three things stand out.

**It is the largest class, in both languages.** 46.3% of the C errors and
45.9% of the C++ errors are a missing bound. The next classes are a
quarter of that or less: `union-pointer` 1,892 (which
[RFC 0054](0054-one-of-several-types.md) made a checked form where the
program has a tag), `escape` 772, `pointer-cast` 527, `variadic` 499.

**It is the class with the fewest fixes.** RFC 0049's evidence finds a
bound for 22% of the `index-single` errors. For the other 3,357 the
function does not say what counts the pointer: the count is a field of
another struct, a convention (`buf` and `end`, a sentinel, a capacity the
caller keeps), or nothing the program wrote down at all. 797 of the errors
name a pointer loaded from a member; the rest a parameter or a local made
from one.

**It decides how much of a program is safe before anyone edits it.**
61.5% of the surveyed functions have no error today. 673 more have none
but missing bounds: with them, 72.1% (65% of the C, 79% of the C++).

The agents' records say the same thing from the other side. RFC 0049's
two-hour conversions ended at 81% (libzmq) and 61% (nng) of functions
safe; `index-single`, `escape` and `call-args` were 28% and 27% of their
errors at the start, and the known problems the agents hit were bounds the
fixer guessed too small (libzmq's `_inpos`, a cursor that grows): a wrong
declaration compiles and then stops the program.

### What Rust does with the same code

Nothing at compile time. `fn third(p: &[i32]) -> i32 { p[2] }` compiles,
and stops when it runs if the slice is short. The length travels with the
pointer, in a second word, and every index is compared with it. What Rust
rejects when it compiles is what no run-time check can repair cheaply: a
use after a move, a borrow that outlives its owner, two writers.

WeaveC asks more of a C programmer than Rust asks of a Rust programmer
here, and for a reason that no longer holds. RFC 0041 required a
declaration because a safe function's checks were to be comparisons with
what the function holds and not readings of the shadow, and when it was
written the runtime kept no record a comparison could be made from. It
does now.

### What the runtime already knows

`__weavec_rt_cast(address, type)` answers, for any address, whether an
object of `type` is there and how many bytes of objects of that type
follow one another from it: the rest of a heap block that is an array of
the type, the elements of an array member up to its last, the whole
elements of a plain buffer, one object otherwise. It reads the heap's slot
words and type map, the table of registered globals and the thread's frame
records. A safe function that converts a `void *` is bounded by that
answer today (`__weavec.object(pointer, size, extent)`).

What it costs today, on the general path (a safe function that converts
its `void *` parameter and reads one member, called 100 million times;
Release runtime, darwin-arm64; `build/rfc56/s0/cast.c`):

| The parameter                               | ns a call |
| ------------------------------------------- | --------: |
| `const struct item *` (no question asked)   |       2.8 |
| `const void *` into a heap block            |      12.3 |
| `const void *` into a global                |      12.7 |
| `const void *` into a local with no record  |      20.9 |

About 10 ns a question. That path hashes a type, walks a layout's parts
and counts statistics; §7 gives the question a short path for the common
answer and S0 limits it to 4 ns. A question is asked once for a pointer
however many times the function indexes it, and §6 means it is not asked
at all where a caller held the answer.

### Why this, of what is left

- **The thread rules** reject correct programs (51 `lock-held` errors in
  the trial key-value server as written) and are the largest class in new
  threaded C++. They are a tenth of this class on existing code, and they
  are rules that say no for a reason; this one says no for want of a
  number the runtime has.
- **`escape`** (772) is a real question of lifetimes, with fixes
  (`WEAVEC_ESCAPES`, `WEAVEC_BORROWED`) that are choices.
- **`union-pointer` and `pointer-cast`** have their checked forms since
  RFC 0054; what is left needs the program's tags.
- **Cost.** RFC 0055 brought the fast build of new safe code to 0.98 to
  1.28 of Clang's. Another 10% there helps less than letting twice as much
  code be safe.

## Soundness

### What is guaranteed that was not

For a program that meets the assumptions of the guarantees page
(`docs/pages/reference/guarantees.md`), in both builds:

- **(B1) A found bound.** An access a safe function makes by indexing or
  stepping a pointer with no declared bound, and a library call's access
  through one, is inside the run of objects of the pointer's type in which
  the runtime's records place the pointer where the function received it,
  or inside the bound a safe caller held for it; with no record and no
  caller's bound, inside the one object the pointer points to. Outside it
  the program stops with `pointer-out-of-bounds`.
- **(B2) Inside a member.** Where the records hold a layout (a typed heap
  block, a registered global, a recorded local), a pointer into an array
  member runs to that member's last element, not to the end of the struct:
  what `intra-object-overflow` gives fortified library calls, for every
  access.
- **(B3) A stepped pointer that leaves.** A pointer a safe function made
  by arithmetic from a found one and then stores, passes or returns points
  to at least one element inside the found bound (or is null, or goes to a
  declaration that says it is an end): typed memory (RFC 0042 (W1)) keeps
  holding for pointers that had no declaration.

Today these functions do not compile, so nothing is taken away from a
program that compiles today: the meaning of a declared bound, its check
and its cost are unchanged.

### What it rests on

- **The records** (RFC 0054 §1, D6): every block of the runtime's
  allocator in every build, every global a unit compiled by `weavec-cc`
  registers, and the locals this RFC records (§4). They are the runtime's
  own memory, which (A4) already assumes the program does not write.
- **No record is one object.** RFC 0054 believes a conversion in memory
  with no record, and counts it. A bound does not: a pointer into memory
  of another allocator, a mapping, a library's static buffer or a frame of
  code WeaveC did not compile is bounded to its first object. This is the
  deny-by-default of RFC 0052, applied to bounds.
- **The pointer's type is believed as it is today** ((V1), RFC 0048): the
  question is how many objects, not whether there is one.
- **A found bound lives as long as the pointer.** The function asks once
  and holds the answer in registers. What a release or a `realloc` then
  does to the bound is what it does to the pointer: in the checked build
  every access also keeps its guard, so (T) stops a use after the release;
  in the fast build the pointer and the bound still lie in the slot the
  block had, which is reused only for the same type on the same element
  boundaries ((Y1), (Y2)). A released block that is asked about has an
  empty run.

### Bugs caught

Each of these compiles under this RFC and must stop where it is marked.

```c
struct buffer { char *data; size_t length; };       /* no annotation */

WEAVEC_SAFE void put(struct buffer *b, size_t i, char c) {
  b->data[i] = c;              /* i past the block data points into: stops */
}

WEAVEC_SAFE int third(const int *p) {
  return p[2];                 /* a caller passed &x, or two ints: stops */
}

struct message { char name[8]; void (*done)(void); };

WEAVEC_SAFE void rename_to(char *name, const char *from) {
  strcpy(name, from);          /* name is m->name: stops at its 8 bytes */
}

WEAVEC_SAFE void copy(char *to, const char *from, size_t n) {
  memcpy(to, from, n);         /* n past either object: stops */
}

WEAVEC_SAFE const char *skip(const char *p) {
  while (*p == ' ')
    p++;                       /* past the object with no other byte: stops */
  return p;
}
```

### Bugs deliberately not caught

- **An index inside the object but past what the program means.** A found
  bound is the object's extent: a buffer's capacity, not its length. A
  read of `data[length]` in a block of 64 bytes passes. A declared
  `WEAVEC_COUNTED_BY(length)` stops it, as a Rust slice would. The audit
  lists the found bounds so that a project can say which it has.
- **A stale pointer in the fast build** has the bound of what lives at its
  address now ((Y2)); the checked build stops it.
- **Code that is not safe**, as before.

### Accepted stops

- **Memory with no record, indexed through a pointer with no
  declaration** (a mapping has one: amendment 43): a buffer a library that WeaveC did not compile hands to a callback. The
  program stops at the first index past one object, and the report says
  that the address has no record and that the declaration needs a bound.
  The same code is a compile error today.
- **A walk from one member into the next** (`&s->x` stepped into `s->y`)
  stops where the records hold the struct's layout (B2). The language
  leaves it undefined; convert the struct to bytes, which RFC 0054 checks.
- **An error that becomes a stop.** A function that indexes a pointer
  every caller gives one object is rejected today and stops under this
  RFC. `-fweavec-safe-bounds=declared` keeps the error.

### What gets weaker

One thing, and only for a reader who took `index-single` as a promise:
that a safe function's pointer parameter with no annotation is used as one
object. It is now a fact the audit reports (the found bounds of a unit)
instead of one the rules enforce.

## Detailed design

### 1. A pointer's bound

Every pointer value in a safe function that the function indexes, steps or
hands to something that reads past its first object has a bound, a range
`[low, high)` of bytes. It comes from one of three places:

1. **Declared**: an annotation on the parameter, result, field or global
   it is (RFC 0041 §2, RFC 0042 §5). Unchanged.
2. **Known**: the function sees the object: an array, a string literal,
   the address of a variable, an allocation, the result of a call the
   library table bounds, a checked conversion, a container's `data()`, a
   pointer derived from one of these (RFC 0041 §2, RFC 0047 §1).
   Unchanged.
3. **Found**: neither. A parameter, a pointer loaded from a field, an
   element or a global, the result of a function of the program, a
   lambda's capture, with no annotation. Its bound is the bound a safe
   caller passed for it (§6), or else the answer of the runtime's records
   (§3).

A pointer declared `WEAVEC_NULL_TERMINATED` is a string as before, with
`string-write` (and `string-index`: amendment 40). A `char *` with no annotation is not a
string: its found bound is its object's bytes, which may be read and, if
the pointer is not to `const`, written.

### 2. Where a found bound is asked

A found pointer's _arrival_ is where the function gets it: its parameter,
the load, the call. Pointers made from it by arithmetic, a phi or a select
share its bound, as roots do in `SafeBounds` today.

The bound of an arrival is _needed_ when the function

- accesses through it anywhere but at a constant offset inside its first
  object (a variable index, a constant index of one or more or below
  zero, a stepped pointer);
- passes it to a library function whose row accesses a counted or a
  terminated range through it (§5);
- passes, stores or returns it where a declaration gives a bound, so that
  the conversion check of RFC 0042 §6 has something to compare;
- stores, passes or returns a pointer it made from it by arithmetic (B3).

It is not needed for an access at a constant offset inside the first
object (believed in the fast build, guarded in the checked one, as today),
a comparison or a difference of pointers, or passing the pointer itself to
a parameter, a field or a result with no declaration.

An arrival whose bound is never needed asks nothing and costs nothing:
`struct node *n` used as `n->next` is compiled exactly as it is today.

Where it is needed, GuardSafe places one question,
`__weavec.bound(pointer, layout, held)`, at the nearest point that
dominates every need and is inside no loop that does not contain the
arrival. The marker reads only memory the program cannot name
(`memory(inaccessiblemem: read)`, no unwinding, always returns), so the
optimizer merges two questions about one pointer and moves one out of a
loop that calls nothing. GuardExpand makes it the runtime call of §3, or
nothing when §6 gave the bound. Each access is then the comparison
`SafeBounds` writes today for a known bound, with the same report.

### 3. What the records answer

```c
struct __weavec_rt_bounds { uintptr_t low, high; };
struct __weavec_rt_bounds
__weavec_rt_bound(const void *pointer,
                  const struct __weavec_rt_layout *element,
                  const struct __weavec_rt_site *site);
```

The answer is the _run_: the largest range around `pointer` that the
record of what holds it shows to be whole objects of `element`'s type, one
after another, with `pointer` at the start of one of them. It is RFC 0054
amendment 22's run, in both directions, with these additions.

| The pointer is in                                         | The run                                                                                                                                                                                                                                              |
| --------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| a live heap block whose type has a layout                 | the block, when it is an array of the element's type; the elements of the array member the pointer is in; from a trailing array member's first element to the block's end (a flexible array member, or a last member that is an array, in a block larger than its type); the block's bytes in whole elements, for a plain scalar over a type that holds no pointer; one object otherwise |
| the bytes after the first object of a block larger than its type (a header and its data) | whole elements from the pointer's own alignment to the block's end, never into the header                                                                                                                                                            |
| a live heap block with no type                            | whole elements of the block from the pointer's own alignment                                                                                                                                                                                         |
| a released heap block                                     | empty                                                                                                                                                                                                                                                |
| a registered global                                       | as a heap block with its layout                                                                                                                                                                                                                      |
| a string literal, or a constant or `thread_local` global with no redzone | the object: units record their extents from now on (§3.1)                                                                                                                                                                                    |
| the program's arguments and environment                   | the string the pointer is in: the runtime records the block when it starts                                                                                                                                                                           |
| a recorded local (§4)                                     | as a heap block with its layout                                                                                                                                                                                                                      |
| a local of a guarded frame                                | the local, found from the frame's descriptor as a report finds it, in whole elements                                                                                                                                                                 |
| one past the end of a recorded object and in no other     | the run that ends there (an end pointer steps backward)                                                                                                                                                                                              |
| anything else                                             | one object: `[pointer, pointer + size)`                                                                                                                                                                                                              |
| null                                                      | empty                                                                                                                                                                                                                                                |

A record never touches the next: the heap already keeps a byte after each
object, globals have their redzones, and a recorded local is laid out with
a byte after it, so that a pointer one past an object is in no other.

#### 3.1 Extents with no redzone

`GuardGlobals` gives no record to a mergeable constant (every string
literal), a `thread_local`, a common symbol or a global with a section,
because it cannot wrap them in redzones. A bound needs only their extent.
A unit now emits, beside its registered globals, a list of
`{address, size}` for each such object it defines, which the runtime
registers with the unit and searches after the globals. The objects are
not moved or padded, and a linker that merges two literals leaves two
records that both describe bytes of the merged one.

### 4. Locals

A local needs a record only if a question can be asked about it by code
that does not hold its bound. In a safe function, since §6 passes a held
bound to every safe callee, that is:

- a local whose address is kept: it is already placed in typed memory
  (RFC 0048 §5), a heap block with a record;
- a local array, or a local with an array member, whose address the
  function passes to a function of the program that is not safe, which may
  hand it back to safe code: the function writes a frame record for it
  (`__weavec_rt_frame_push`, RFC 0054 §1.2) for its scope. Safe C records
  such a local already, since RFC 0054 (D7); safe C++ records only the
  locals it converts, and gains these.

A local that is not an array and holds none needs no record: with none it
is one object, which is what it is.

A guarded function's locals have redzones and a frame descriptor
(RFC 0035 §3): the runtime finds the local an address is in from them, as
its reports do. Nothing in guarded code changes.

### 5. Comparisons, library calls and declarations

- **An access** compares with the found bound exactly as with a known one:
  `pointer-out-of-bounds`, with one more line in the report (see
  _Diagnostics_). Verify mode keeps the guard as its monitor and
  `-fweavec-safe-checks=full` keeps it as a guard.
- **A library call** whose row accesses `n` bytes or elements through a
  found pointer compares `n` with the bound before the call; one whose row
  reads a string through it is given the bound as its limit and stops with
  `unterminated-string` if no terminator is inside it. This replaces the
  second paragraph of `call-args` (RFC 0050 §5.1).
- **A found pointer where a declaration gives a bound** (an argument for
  a `WEAVEC_COUNTED_BY(n)` parameter, a store into a counted field, a
  counted result) is converted as a known one is: the count is compared
  with the found bound where the conversion is made. This replaces the
  first paragraph of `call-args`.

### 6. A bound the caller holds is passed

A safe function with validated parameters is already two functions (RFC
0041 amendment 18): the entry with the public symbol, and the body
`f.weavec.safe` that safe callers call directly, in any unit.

The body of a function with at least one pointer parameter that has no
declared bound and points to an object type gains one parameter, the last:
`const struct __weavec_rt_bounds *held`, an array with one element for
each such parameter in order.

- A safe caller that holds a bound (declared, known, or found and already
  asked) for at least one of those arguments builds the array in its frame
  and passes it; an element it holds nothing for is zero. A caller that
  holds none passes null, one instruction.
- The body, where a parameter's bound is needed (§2), uses `held[i]` when
  `held` is not null and the element is not zero, and asks the runtime
  otherwise.
- The entry passes null. So does an indirect call, which goes through the
  entry.

A caller never asks the runtime on a callee's behalf, and nothing is
passed for a result: a pointer a function returns usually points into the
heap, where the records are exact.

The array is the caller's local, read by the body before it calls anything
else; after inlining it is gone. The body's signature follows from the
function's declaration alone, in either mode of
`-fweavec-safe-bounds`, so every unit agrees on it, and
[RFC 0051](0051-nothing-undefined.md)'s comparison of safe units at the
link (N6) already rejects two declarations that differ.

What this buys beyond time: a bound that only a caller knows (the string
`getenv` returned, an array in the caller's plain frame, a count narrower
than the object) reaches the callee without a record, so the accepted
stops of memory with no record are limited to pointers that passed through
memory or through code that is not safe.

### 7. What a question costs

The common answer is a live heap block that is an array of the element's
type, or a plain buffer asked about as plain scalars. `__weavec_rt_bound`
tries that first: the arena test, the slot from the region's class, the
slot's word for the live size, the slot's type against the index the site
resolved the first time (as an allocation site caches its pool, RFC 0045
§2), and the division by the element's size, which is a shift for a power
of two. No lock, no layout walk, no counter unless `WEAVEC_RT_STATS` is
set. Everything else takes the general path that `__weavec_rt_cast` takes
today.

S0 limits the short path to 4 ns and the general path to today's. A
question is then four to ten times an index's comparison, paid once for
each arrival that is indexed and that no caller held. Where that is hot (a
byte appended to a buffer through a field, in a function that is not
inlined), the list of §8 names the field and the declaration that removes
it.

### 8. The list

A found bound is not an error, so it must not be invisible.

- **The ledger** (version 16) gains each unit's `found` list: the
  declaration that has no bound (a parameter of a function, a member, a
  result, a global), the functions that need it, and the fixes RFC 0049's
  evidence (E1 to E7) proposes, with their levels. The planner's wants for
  `index-single` and `call-args` attach to these entries instead of to
  errors. The summary line counts them: `…; 12 bounds found`.
- **The audit** (version 11) prints them by declaration, the one most
  functions need first, with its proposal, and `conversion:` counts a
  function with found bounds as safe.
- **At run time** `WEAVEC_RT_STATS=1` prints how many questions were
  asked, how many took the short path, how many had no record, and the
  twenty sites that asked most, each with its declaration:
  `weavec: runtime: 1204331 bounds found at json.c:412:9 (parse_string, 'p')`.
- **When it compiles** `-Rpass=weavec-safe` gives a remark for each found
  bound, as it does for a placed local.
- **`weavec-cc --weavec-fix-bounds[=certain|likely] <ledger>...`** writes
  the proposed declarations for found bounds: those the evidence makes
  certain by default, the likely ones when asked. `--weavec-fix` alone no
  longer writes a bound, because a bound is no longer what stops the
  compile, and a likely bound that is too small stops a program that ran.

### 9. `-fweavec-safe-bounds=found|declared`

`found`, the default, is this RFC. `declared` is today's language: a
pointer with no bound is one object, `index-single` and `call-args` reject
what would need a found bound, and no question is asked. It is for a
project whose audit lists no found bound and wants to keep it so, and for
new code whose author wants every bound written. The two modes link
together (§6).

### 10. What changes elsewhere

- **`index-single`** keeps what no record can answer: a pointer with no
  element type (`void *`, a pointer to a function) is not stepped, and a
  pointer declared to no element (`WEAVEC_COUNTED_BY(0)`, an end) is not
  read. Its page says so, and that `-fweavec-safe-bounds=declared`
  restores the rest.
- **`call-args`** keeps the cases the compiler decides: a constant bound
  smaller than the constant a parameter or a library call asks.
- **The guides** (`safe-c.md`, `safe-cxx.md`, `convert-cxx.md`): bounds
  become the second step of a conversion (make it safe, then read the
  list), the table of annotations says what each one promises and saves,
  and "Writing new code" recommends declaring the bounds of interfaces.
- **The guarantees page** gains (B1) to (B3) and the assumption that the
  records are exact for memory WeaveC allocates or defines.
- **Tests** that pin `index-single` and `call-args` for a pointer with no
  bound move under `-fweavec-safe-bounds=declared`; the fixer's tests for
  bounds run `--weavec-fix-bounds`.
- **Versions**: runtime ABI 52 (`__weavec_rt_bound`, the extents, the
  statistics), ledger 16, audit 11. `weavec.h` is unchanged.

### 11. What does not change

Guarded code. Declared and known bounds, their checks and their cost.
Declared strings. Ownership, the borrow rules, the thread rules, tagged
unions and checked conversions. The fast build's heap. A unit with no
found bound whose functions have no pointer parameter without a bound
compiles to the same object; one that has such parameters gains the
`held` parameter of their bodies and nothing else.

### 12. Stages and gates

- **S0. Measure first.** (a) The marker through the pipeline: two
  questions about one pointer merge, and one leaves a loop that calls
  nothing. (b) The short path of §7: at most 4 ns for a heap block of the
  element's type (9.5 ns today through the conversion's entry point). (c)
  The `held` parameter where nothing is held: RFC 0050's programs and
  RFC 0054's Safe C json port at most 1.01 of main's fast build. (d) The
  Safe C json port and RFC 0048's sds and cJSON conversions with every
  bound annotation removed that the rules then allow: at most 1.25 of the
  annotated program's time, and at most 1.10 after
  `--weavec-fix-bounds`. (e) Frame records for arrays passed to code that
  is not safe: tinyxml2 and yaml-cpp at most 1.01. A limit missed goes
  back to the owner with the numbers (D8).
- **S1.** The runtime: `__weavec_rt_bound`, both directions, trailing
  arrays, the data after a header, the extents, the arguments and the
  environment, guarded frames, the statistics; `rt_test` tests.
- **S2.** Found bounds in Safe C: the checker's default, the needs, the
  marker and its placement, the comparisons, library calls, conversions
  to declared bounds, the recorded locals.
- **S3.** The `held` parameter.
- **S4.** Safe C++: members, captures, elements of containers.
- **S5.** The list: ledger, audit, statistics, remarks,
  `--weavec-fix-bounds`, `-fweavec-safe-bounds`.
- **S6.** The rules' pages, the guides, the guarantees page, the
  command-line reference, the roadmap.

Gates:

- **G1. Tests.** `test/Safe/found-bounds.c`, `cxx-found-bounds.cpp`,
  `bounds-declared.c`; `test/Guards/found-bounds.c` (each row of §3's
  table stops where it should, with its report lines),
  `ir-found-bounds.c` (one question for an arrival, none without a need,
  the `held` array), `found-bounds-held.c`; cases
  `test/cases/bounds/`; `rt_test` `bound-*`; `test/Driver/found-bounds.c`
  (the flag, the ledger, the audit, the fixer).
- **G2. The survey.** On the fifteen projects with no edit: no
  `index-single` error for a pointer with no bound (4,313 today), at most
  40 `call-args` errors (351), no other rule's count more than 2% higher,
  and at least 71% of functions with no error (61.5%).
- **G3. As written, running.** cJSON, sds, http-parser, inih and
  tinyxml2 with every function that has no error marked safe and no other
  edit: their tests pass in the fast and the checked build with no
  `pointer-out-of-bounds` stop. Each stop on correct code is listed with
  its cause, and the gate is none.
- **G4. A conversion.** A fresh agent with two hours on libzmq and on nng
  as written, RFC 0049's brief: at least 90% of functions safe (81% and
  86% before), tests passing in both builds, with fewer annotations added
  than the earlier conversions added.
- **G5. New code.** A fresh agent given RFC 0044's `json` brief writes
  the port in Safe C with no bound annotation asked of it, then follows
  the list: minutes and rounds to all-safe at most RFC 0054's 7.5 minutes,
  and the benchmark after `--weavec-fix-bounds` and the agent's own
  declarations at most 1.05 of RFC 0055's port.
- **G6. Injected bugs.** The corpus's spatial injections
  (`test/corpus/injections`) in functions made safe with found bounds:
  each stops, at the access.
- **G7. A round.** Two fresh adversarial agents, one for C and one for
  C++, try to read or write outside an object through a found bound in
  all-safe code. Every hole is rerun. The gate is none.
- **G8. Nothing slower.** RFC 0050's programs, both json ports and the
  LRU port within 1.01 of main's fast build and of its checked build; a
  guarded program (the corpus gate's quick tier) within 1.01; compiles
  within 1.02 with a Release compiler.
- **G9. The lines of code** the library and the runtime gain and lose,
  reported. The draft expects about 900 in the library and 400 in the
  runtime.

## Annotation surface

None is added and none changes its meaning. `WEAVEC_COUNTED_BY`,
`WEAVEC_SIZED_BY`, `WEAVEC_ENDED_BY`, their `_OR_NULL` forms and
`WEAVEC_NULL_TERMINATED` are no longer required for a function to be safe;
`docs/annotations.md` says what each promises and what it saves.

## Diagnostics

**Compile time.** No error is added. `index-single` and `call-args` are
narrowed (§10) under the default and unchanged under
`-fweavec-safe-bounds=declared`. The driver rejects any other value:
`'-fweavec-safe-bounds=<value>': expected 'found' or 'declared'`. A remark
under `-Rpass=weavec-safe`:

```
<file>:<line>:<col>: remark: the bound of '<pointer>' is found when '<function>' runs; '<declaration with its proposed bound>' compares with a count instead [-Rpass=weavec-safe]
```

**Run time.** No kind is added. A `pointer-out-of-bounds` report whose
bound was found says where the bound came from, after its first line:

```
weavec: pointer-out-of-bounds at <file>:<line>:<col>: write of <n> bytes at <address>
weavec: <address> is <n> bytes after the <size>-byte bounds of the pointer at <file>:<line>:<col>
weavec: the bounds were found: <the object's paragraph, as a guard's report gives it>
```

or, with no record,

```
weavec: the pointer has no declared bound and <address> has no record (memory WeaveC did not allocate or define): one object, or one string; declare the bound of '<declaration>'
```

or, for a released block, `weavec: the bounds were found: the block was
released` and its paragraph.

```c
#include <stdlib.h>
#include <weavec.h>
WEAVEC_SAFE int third(const int *p) { return p[2]; }
int main(void) {
  int *two = calloc(2, sizeof *two);
  return third(two);
}
```

`test/Guards/found-bounds.c` pins the three forms. The statistics lines of
§8 are added to the command-line reference.

## Drawbacks

- **A compile error becomes a run-time stop.** A function that indexes
  what its callers give as one object was caught when it compiled. Under
  the default it is caught when it runs, on the path that does it. This is
  what Rust does for an index and not what it does for `&T` against
  `&[T]`, which C's pointer type cannot say. `declared` keeps the error.
- **Stops on memory with no record** come at run time, possibly on a path
  the tests did not take. §6 and the arguments' record are there to make
  them rare; G3 and G4 count them.
- **A program can be safe and slower than it needs to be** with nothing
  failing. The list, the statistics and G5 are the answer; an agent that
  never reads them leaves questions in hot paths.
- **The `held` parameter** is one more argument to every safe body with a
  pointer parameter that has no bound, used or not.
- **The object's extent is not the program's count** (capacity against
  length). Found bounds are memory safety, not the stronger check a
  declaration gives.
- **Two modes.** `declared` is today's code path kept, but it is a second
  language to test.

## Alternatives

- **Do nothing; improve the fixer's evidence.** RFC 0049 measured it: 22%
  of these errors get a fix, and the likely ones are sometimes wrong in a
  way that compiles. The count is often not in the function at all.
- **Guard the access against the shadow, as guarded code does.** RFC 0047
  did this for single pointers in C++ and RFC 0048 took it back: a fast
  safe unit's frames have no redzones and its pooled slots keep their
  shadow, so the shadow no longer bounds what safe code holds. The records
  are what every build keeps.
- **Ask at every arrival and pass nothing (no §6).** Simpler, and the
  first thing S0 measures. It needs a record for every local array a safe
  function passes on, and it stops a program whose caller held a bound the
  records lack (`getenv`'s string). §6 is in the design for those two
  reasons more than for its time.
- **Pass both words for every pointer parameter** (fat pointers at calls).
  Two more registers for each pointer of every call, used or not. One
  pointer to an array the caller builds only when it holds something costs
  one instruction where nothing is held.
- **Fat pointers in memory.** Changes every struct's layout and the ABI
  with code WeaveC did not compile. Not drop-in, and not C.
- **Believe memory with no record**, as RFC 0054 does for a conversion. A
  believed bound is no bound. One object is sound and says what to
  declare.
- **Whole-program inference of counts.** The analysis RFCs 0011 to 0029
  built and RFC 0036 deleted.

## Prior art

- **Rust slices and Go slices.** The length is a value beside the
  pointer and an index is checked when it runs. We take the semantics and
  the division of labor between the compiler and the run time; we cannot
  take the representation.
- **Low-fat pointers** (Duck and Yap, CC 2016; NDSS 2017 for the stack)
  and **Baggy Bounds** (Akritidis et al., USENIX Security 2009) find an
  object's bounds from a pointer's value by the allocator's size classes.
  That is §7's short path. They pad objects to their class and so miss
  small overflows; WeaveC's slot word keeps the live size.
- **SoftBound** (Nagarakatte et al., PLDI 2009) keeps bounds for every
  pointer in a disjoint table and updates them at every pointer store,
  which is its cost. We keep nothing for a pointer in memory and ask the
  object instead.
- **CHERI** carries bounds in the pointer, in hardware. The model to
  measure against, not one a compiler can adopt alone.
- **`-fbounds-safety`** (Apple, Clang) is today's Safe C bounds: a pointer
  is `__single` unless declared, and adoption is annotation by hand. Its
  own `__bidi_indexable` locals are wide pointers inside a function, which
  is what a found bound in registers is.
- **Checked C** has the same three-way split (`_Ptr`, `_Array_ptr` with
  declared bounds, unchecked); its conversion studies (3C) report the
  bounds as the part inference does worst, as RFC 0049's G2 did.
- **`__builtin_dynamic_object_size`** and `_FORTIFY_SOURCE=3` ask the
  allocator for a size at library calls. This RFC asks at every access a
  declaration does not cover.

## Unresolved questions

1. **Whether §6 is worth its parameter** on programs that hold nothing
   (S0 (c)), and whether asking at arrivals alone meets S0 (d); if both
   pass without it, the owner decides between the simpler build and the
   bounds only a caller knows.
2. **Where the question goes** when the needs are on a cold path (§2):
   the nearest dominator may be the entry of a function that rarely
   indexes. S0 (a) looks at the functions of S0 (d).
3. **The extents of §3.1**: their size in a program with many string
   literals, and the time to register them when it starts. A search of the
   image's constant strings section instead (a string runs to its
   terminator) records nothing and bounds only `char`. S1.
4. **A guarded frame's local** (§4): what finding it from the descriptor
   costs, and whether a pointer into a guarded frame that returned can be
   told from one into a live frame. S1.
5. **`void *` stepped as bytes** (a GNU extension): stays rejected in this
   draft. Lua and wren use it; the survey after S2 says how often.
6. **A `realloc` in place that shrinks a block** while a function holds
   its found bound: the fast build's accesses stay in the slot (Y2). S1
   confirms it for huge blocks.
7. **A view made from a found pointer** (`std::span(p, n)`,
   `std::string_view(p)`) is range-guarded where it is made (RFC 0050
   §2): whether the found bound replaces that guard is left to S4.

## Future work

- **Variadic functions of the program** (499 errors): a call checked
  against a `format` attribute, as the library's rows are.
- **A bound for a result**, passed back as §6 passes parameters, if the
  statistics show results asked often.
- **Records for mappings** the runtime's wrappers see (`mmap`), so that a
  mapped file kept in a plain field has a bound.
- **The thread rules** on correct programs (RFC 0046's G3), the next
  largest class in new code.

## Decisions to accept

Accepted as drafted on 2026-12-03.

- **D1. Scope.** The bounds of pointers with no declaration, in safe
  functions of both languages and both builds. Nothing in guarded code,
  and no rule of ownership, borrows or threads.
- **D2. A missing bound is found**: the run of objects of the pointer's
  type that the runtime's records show (§3), asked once for an arrival
  whose bound is needed (§2). `index-single` and `call-args` are narrowed
  to what §10 says.
- **D3. No record is one object** (or one string: amendment 41), never
  believed, and the report says
  what to declare.
- **D4. Declarations keep their meaning and are never required.**
- **D5. A safe caller passes the bounds it holds** to a safe body through
  one hidden parameter (§6), subject to S0 (c) and _Unresolved question_
  1.
- **D6. The list**: ledger 16, audit 11, the statistics, the remark, and
  `--weavec-fix-bounds`; `--weavec-fix` alone writes no bound.
- **D7. `-fweavec-safe-bounds=found|declared`**, default `found`.
- **D8. Measured first.** S0's limits (§12); one missed returns to the
  owner before S1.
- **D9. Versions.** Runtime ABI 52, ledger 16, audit 11; `weavec.h`
  unchanged.

## Implementation amendments

These record where the implementation departs from the design above, from
building it and from what S0 and the gates found. They override the body.

1. **S0 (d) was missed and the owner went on.** The Safe C json port with
   every bound annotation the rules allow removed ran at 1.375 of the
   annotated port (limit 1.25); cJSON 1.165 and sds 1.139 met it. The port
   asks 125.5 million questions a run, 2.4 ns each: a member indexed beside
   its count (`p->s`, `b->data`, `s->data`), loaded again after each call,
   is asked again each time. Returned to the owner under D8 with the
   numbers, who answered to go on and record the miss.
2. **The question's record is the third parameter.** `__weavec_rt_bound`
   takes `(pointer, element, question)`, where the question is a record
   per place (`struct __weavec_rt_question`: the declaration's name, the
   site, the count of answers and the block type the short path compares
   with) instead of the site: the statistics, the report's bounds line and
   the short path's cached type all hang off it. An access outside a found
   bound calls `__weavec_rt_found_fail`, which names the question in the
   report.
3. **The report's bounds line** says where the bound came from in one of
   three forms (*Diagnostics*): a record (the object paragraph's own
   words), a released block, or no record with the declaration to write;
   `WEAVEC_RT_REPORT_FORMAT=json` writes the same as an object
   `bounds: {low, high, found: record|released|no-record, declaration}`.
4. **An extent with no redzone (§3.1)** is recorded for string literals and
   constants, not for a `thread_local` (whose address differs per thread:
   it is one object), and not for `llvm.*` or Objective-C metadata
   globals. The program's arguments and environment are recorded as one
   extent each from the process's start (`argv`, `envp`), so that a string
   in them has its own bound.
5. **The short path answers untyped blocks too** (§7): a heap block with no
   type is answered from its slot's size in whole elements without the
   records' lock. A registered global costs 13.8 ns and a local of a
   guarded frame 27.5 ns through the general path (S0 (b)); the table in
   §7 had about 10 and 18.
6. **Arrivals are marked by the checker and needs are decided in IR.**
   `Arrivals` (`SafeTypes.cpp`) marks every place a pointer with no
   declared bound arrives and is indexed or stepped (`__weavec.arrival`),
   and `findArrivals` (`GuardSafe.cpp`) places a question only where an
   access after inlining and the optimizer's simplification still needs
   one: an access that stays on the first object (a constant index of 0, a
   member read through the pointer) is believed as before and asks
   nothing. The marks are transparent to Clang's constant evaluation (a
   `constexpr` function indexed through a parameter still folds). The
   checker's list (`foundBounds`, the remark and the ledger's `found`) is
   what the source shows; the ledger's `boundQuestions` counts the
   questions the code asks.
7. **`held` is an array of bounds,** one element per pointer parameter
   with no declaration (`"weavec-held"` on the body), and a caller that
   holds none passes a zero array (`__weavec.held.none.N`) that the callee
   reads as "ask". An entry point passes the zero array. The callers that
   see a body stop filling the elements it never reads (`pruneHeld`); the
   parameter stays, since callers in other units pass it. It is added in
   either mode of `-fweavec-safe-bounds`, from the declaration alone
   (§6, §9: the two modes link together); a unit compiled with
   `declared` passes zeros and reads nothing of it.
8. **B3 at a call is checked only for a safe callee.** A pointer a safe
   function steps and passes to a guarded or library function is guarded
   by the callee as before; to a safe one it is compared with the bound
   the caller holds and passed with it.
9. **A conversion to a larger element type is a need.** A `char *` with a
   found bound converted to `long *` and indexed asks again with the new
   element, since the run of `char` says nothing of the `long` elements.
10. **Questions are hoisted out of loops that call nothing** (S0 (a)), and
    two about one pointer merge; a loop that calls a function and reloads
    the member asks each time round (S0 (d)'s cost).
11. **A found string** (a `char *` read by a library call that reads to
    the terminator) is checked with `__weavec_rt_convert_string` against
    its found bound, and a library wrapper's write through a pointer with
    a found bound is limited by it, as by a declared one.
12. **The lookup's order** is heap, the thread's recorded locals, a
    guarded frame's descriptor, a guarded frame's dynamic object (amendment
    25), the defined extents and globals, then no record.
13. **A one-element trailing array** (`T a[1]` last, in a block larger
    than its type) is read as a flexible member, as the C library and
    older code use it.
14. **`positionIntoSingle` is a compile-time error only under
    `-fweavec-safe-bounds=declared`.** Under the default an end pointer a
    safe function returns or stores where no bound is declared compiles,
    and stops at run time with `bounds-conversion` when it is outside
    (B3); the rules' page says so.
15. **Lambdas' call operators** in a safe C++ unit are safe bodies with
    their own arrivals (`lambdasOf`), and a capture by reference with no
    declaration has its bound found where the lambda indexes it.
16. **Every local array a safe function passes to a function of the
    program is recorded** (§4), in C++ too: tinyxml2 1.007 (S0 (e)).
17. **A `musttail` call keeps the entry.** A body that takes `held` has
    one more parameter than a caller with none, which a `musttail` call
    cannot pass, so the call stays the caller's tail call to the entry,
    and the callee asks the records.
18. **A block whose size is a multiple of its type's** is read as an array
    of it, and a plain scalar pointer into a type that holds a pointer
    has an empty run of bytes (a byte read over a pointer member is one
    object): B-A2.
19. **String reads are listed under `call-args`** in the list and the
    remark, since the rule they stood for is that one.
20. **A survey lists the needs of guarded functions too,** so that
    `--weavec-fix-bounds` over a survey of a unit that is not yet safe
    writes the bounds its functions will need.
21. **`--weavec-fix-bounds`** reads a survey's ledgers only (a build's
    ledger has no edits), ignores `--level`, marks no file safe and writes
    only declarations; the ledger's `found` entries carry `declaration`,
    `kind`, `name`, `of`, `line`, `functions`, `places`, `rules` and the
    planner's `fixes`.
22. **An end pointer from guarded code** that a safe entry receives as a
    parameter with no declaration and indexes backward is answered by the
    run that ends there; one that is in no record stops at the entry.
23. **Corpus gate kinds.** `scripts/corpus-gate.py` knows every safe-code
    report kind (`pointer-out-of-bounds`, `bounds-conversion`,
    `stack-escape`, `bad-cast`, `union-member`, the stops of RFC 0051): a
    stop of a safe function was counted as no finding before.
24. **A header that holds no pointer is part of its data's run** (G3: sds).
    A trailing array's run and the data after a header start at the
    block's start when no member before them is a pointer or a union
    (`plainHeader` in `weavec_types.c`): sds reads its header's flags byte
    as `s[-1]` through the string, as a header of counts and sizes is read
    by many C libraries. A header that holds a pointer is still left out,
    so that typed memory keeps holding for it. B-A2 says so.
25. **A dynamic stack object of a guarded frame** (a variable-length array,
    an `alloca`) has a record (G3: http-parser's tests pass a VLA to the
    parser). `__weavec_rt_alloca_poison` writes `{magic, address, size}` at
    the start of the object's right redzone, and the lookup walks the
    shadow up from the pointer to it (`weavecRtDynamicLocalAt`).
26. **`call-args` keeps a call that reads several objects through `&x`.**
    `sum(&x, 4)` into a safe callee is accepted and stops at run time
    (the callee's found bound is one object), as it did on main through
    the callee's own check.
27. **A guarded frame is found at the lowest frame word of its left
    redzone** (G3: cJSON). The redzone is 64 bytes and the frame walk
    steps by 32, so its upper half could hold the word of a frame that
    began there before, and the walk read the frame 32 bytes off: a local
    with the wrong extent, or none. `frameBase` in `weavec_report.c` goes
    on down while the boundary below has the same shadow and the word too;
    the reports' own walk (RFC 0040 §5.3) had the same fault and takes the
    same fix (`rt_test` `bound-guarded-frames`).
28. **Known limits.** A `%s` argument of a variadic call is checked as
    guarded code checks it, not against a found bound; a call made with
    `invoke` (C++ with exceptions) calls the entry, which passes no held
    bound, so the callee asks; the general path costs 13.8 ns for a global and 27.5 ns
    for a local of a guarded frame (amendment 5).
29. **A member's pointer is one object of the member** (G7: C p03–p12,
    C++ p56, p57, p60). A pointer a safe function makes where the code
    names a member (an array member that decays, a row of an array, `&s->x`
    for a scalar, pointer or array member) is bounded by the member, in the
    function's own accesses and in the bound it passes in `held`: the
    checker marks it (`__weavec.extent`, `ExtentMarker` in `SafeCheck.h`)
    and the pass makes it a checked object of the member's bytes
    (`__weavec.object`), a root as RFC 0054's are. The records alone could
    not say it: a pointer into an `int[4]` member of a struct of two of
    them is answered with the struct's run of `int`. A union's member, a
    bit-field and a trailing array Clang takes as flexible are not marked,
    nor a member passed to a library function, whose field limit (RFC 0037
    §10) already bounds the call and names it `intra-object-overflow`.
30. **A block of whole objects whose one-element last member follows a
    pointer is an array of them** (G7: C p38, p39). Amendment 13 read any
    block larger than its type with a `T a[1]` last as one object and its
    trailing elements, so that an array of such structs ran the trailing
    elements over the next struct's pointer. When the block is a multiple
    of the type and the header holds a pointer, it is an array of the type
    (`runIn`); a header of counts and sizes keeps amendment 13's reading
    (B-A2).
31. **B3 at every call that may reach safe code** (G7: C++ p14, p15, p19).
    A pointer made from a found bound, or from a member's checked object
    (amendment 29), and passed through a function pointer, a virtual call
    or an `invoke` points to one element inside its bound
    (`bounds-conversion`), as for a direct call of a safe function: the
    callee may be a safe body that believes it.
32. **The checked build of C++ keeps its guards where main did** (G7: C++
    p13, p19, p20, p40–p44 in the checked build). RFC 0047 compiles a
    checked C++ function as guarded code unless it uses a declared bound,
    and a library call through a found pointer does not count as one: its
    access keeps its guard, which bounds the object and not a member. A
    pointer a checked C++ function stores in a member is not converted
    (B3), since its members are not typed memory there (RFC 0045: the
    checked build is the guarded one). Compiling such functions against
    found bounds closes p40–p44 there and was built, then taken out
    unmeasured: their callers in the checked build are guarded code that
    holds no bound to pass, so each would ask at every call, which is
    amendment 37's cost in another place.
33. **An array of arrays is its innermost elements** in a type's layout
    (G7: C++ p35). A two-dimensional member was missing from the records'
    parts, so a row's pointer ran over the whole block; it is now one part
    of the innermost element, so a row's pointer runs over the member's
    rows. An array of records keeps one part per record member at the
    array's stride; an array member nested in such a record is not
    recorded (one stride per part), and its pointer runs as a plain scalar
    over the block (C++ p48, open).
34. **A guard as wide as a memory intrinsic is a need** (G7: C f01, f02).
    A `memset` of 16 bytes through a pointer loaded from a member with no
    declared bound carries a guard of width 16, which `needed` did not
    count; the access was compared with the member's typed bound of one
    object and stopped a correct program. It asks now.
35. **G7's open items.** Holes left in safe C++: an end captured by a
    lambda's initializer (p04), a `std::function` called with an end (p18),
    `std::next` and a vector's range over a found pointer (p21, p45: the
    library's trusted clones are given the range as the library says), a
    byte view over the next member (p25) and a pointer forged from a plain
    struct's bytes (p26) (both B-A2: a plain scalar views the bytes of a
    plain object; telling them apart needs the allocation's form recorded,
    future work), p48 (amendment 33); and in the checked build only, the
    member stores of p13, p19 and p20 and the library calls of p40–p44
    (amendment 32). A false stop is left in C: a recursive walk that
    passes `p + 1` one past its last element (f06) stops at B3, though the
    callee is passed its bound in `held`; B3 at a call that passes `held`
    could allow the end.
36. **A call that passes `held` keeps what is known of its result** (G5).
    A safe callee with a pointer parameter is called through a new call of
    its body that passes `held`, and the bound found for the old call's
    result was keyed on the call it replaced: a result with no declared
    bound passed on to a `WEAVEC_COUNTED_BY` parameter was compared with
    one object and stopped the json port on correct input. The question is
    asked before the call is replaced, and what the function knows of the
    result moves to the new call (`renamed`).
37. **What the library bounds is not asked about** (G8). A parameter
    whose declared `WEAVEC_NULL_TERMINATED` the checked C++ build leaves to
    its guards (RFC 0047) is declared, not an arrival (`guarded`): tinyxml2's
    checked build asked 31.6 million questions about such strings and took
    5.1 times Clang's. A member function of a library class
    (`std::string::c_str`) returns memory of its object, which the library
    bounds, so its result is not an arrival (the json port asked 400,000
    times through a local string's frame). A class of the library holds
    none of the program's arrays (§4): recording every local `std::string`
    passed to a function of the program cost the interpreter a third of
    its time.
38. **A fortified definition's call in a safe function gets the row's
    guards** (G1, on Linux). glibc's fortified headers define `memset` and
    the others as inline functions, which Clang names `memset.inline`;
    RFC 0037 §10 checked such a call against the field at its call and
    left its body's calls to be guarded as any others. In a fast unit's
    safe code those guards read the shadow, which does not bound what the
    code holds, so a safe function that `memset` 16 bytes through a
    parameter given an 8-byte member wrote past it with no stop on Linux,
    and stopped on Darwin, where the call is the library's. A safe function's call of such a definition now gets the
    row's guards at the call, which the bounds it holds or finds replace
    (`guardLibraryCalls`, `test/Guards/found-bounds-members.c`).
39. **A member's bound holds at a constant offset, from an element and in a
    library call** (with RFC 0042 amendment 24). Three gaps of amendment 29.
    LLVM's own walk to a pointer's base goes through `__weavec.object`,
    whose argument is `returned`, so a guard at a constant distance past a
    member of a global, a local or a reference (`int *p = g.a; p[2]`) was
    proved inside the whole object and removed; the passes' walk now stops
    at an object the bytes are not inside (`strippedBase`). `&s->a[i]` had no
    mark, as `s->a[i]` has its index check, and so reached past `a` when
    moved; it is now bounded by the array it names an element of, the whole
    one for `&m[0][0]`, which C code walks. And a member passed to a library
    function is marked too: the field limit covers only the first argument a
    call writes, and only when LLVM still names the member (a global's
    address is a constant that does not); the limit is now the rest of the
    marked object where there is one. A row passed to a library function
    (`memset(m[0], 0, sizeof m)`) is bounded by the whole array.
40. **A declared string that is indexed has a found bound.** Adding
    `WEAVEC_NULL_TERMINATED` to a parameter made `s[i]` and
    `s += strspn(s, " ")` errors that the same code without it did not
    have, so an annotation could only cost. A declared string is now an
    arrival when the function indexes or steps it by a variable or backward,
    with no `strlen` of it before; one that is read at constant offsets and
    stepped forward by constants is a string as before, and asks nothing.
    `string-index` remains under
    `-fweavec-safe-bounds=declared`, and for what `c_str()` returns
    (amendment 37: the library's object is not in the records).
41. **A string with no record reaches to its end** (D3 narrowed). The
    strings the C library keeps (`strerror`, `ctime`, `setlocale`,
    `localeconv()->decimal_point`) are in no record, so `strlen` of one, or
    `message[i]`, stopped a correct program at the string's second byte.
    Where a pointer to bytes (`char`, `unsigned char`) points into memory
    with no record, its bound is one past the zero byte that ends the string
    there, when one comes before memory that is poisoned or not mapped, and
    one byte otherwise. That is what every library function that takes a
    string reads. The thread's own stack is left out: a local that is one
    `char` has no record (§4), and one byte is its bound. (One whose address
    is kept is on the heap, one of a guarded frame ends at its redzone, and
    every global of a unit WeaveC compiled has a record: §3.1.) There only a declared string, which was
    found to end where it arrived, and a result whose row says `ptr:str`
    (`WeavecRtQuestionString`) reach to their end. The report says "one
    object, or one string". Any other pointer into such memory still has one object.
    Bytes that are not a string and have no record are bounded by the first
    zero byte that follows them: declare the size of those.
42. **`held` passes no bound a joined pointer has from one object (§6).** A
    pointer believed to point to one object (a call's result with no declared
    bound) is not held for a callee: the records may know more. A pointer
    that joins such a result with null or, in a loop, with its own previous
    value was held with that one object's bound, and the callee stopped at a
    correct access (`while ((row = strsep(&rest, "\n")) != NULL)
    length_of(row);`). What a joined pointer derives from is followed now
    also where its bounds are already made. Test
    `test/Guards/found-bounds-joined.c`.
43. **A mapping is a record** (§3). A file mapped by `mmap` and kept in a
    `const char *` stopped at its second byte. The runtime's `mmap` (a
    checked version in the library table) keeps the range it returned, and
    `munmap` takes what it unmaps out of it; pages mapped again inside a
    range the program reserved (`MAP_FIXED`) stay part of it. The bound of a
    pointer into one is the whole elements that fit, as for a block with no
    type. A report calls it "the 8192-byte mapping". What a library maps
    itself has no record, as before.
44. **A conversion from `void *` to a plain type asks the same.** Where the
    records answer neither yes nor no (RFC 0054 §2: the conversion is
    believed), the bound was one object of the type, so
    `unsigned char *p = mmap(…)` could read one byte. It is now what a
    question about a pointer of that type there would find: the rest of the
    mapping, the untyped block or the local it is in, or a string.
45. **A pointer stepped in memory arrives (§2.1).** `l->p++` and `l->n += 4`
    read a pointer from memory, and the read is no expression of its own in
    Clang's tree, so it was not marked: in a lexer's `while (*l->p == ' ')
    l->p++;` the pointer's bound was the one byte the function had read
    through it, and the step's store stopped with `bounds-conversion`. The
    step is made as `l->p = l->p + 1`, with the place evaluated once and the
    value it holds marked, in C, for any place but a local variable (whose
    value is followed from where it arrived). A parameter is such a place too:
    in `while (n--) sum += *p++;` nothing else reads it, and the loop stopped
    at the second element. Test
    `test/Guards/found-bounds-step.c`.
46. **A library call's `void *` has a found bound (§1, §3).** `strcpy(xmalloc(
    strlen(x) + 1), x)`, `memcmp(a, b, n)` of two `const void *`: the rows
    access bytes through a pointer to nothing that has a size, and the call
    was an error (`call-args`, "its 0 bytes"). The runtime is now asked for
    the bytes around such a pointer, with one of two elements of its own:
    bytes that are read (or cleared: a row that fills with a constant zero)
    run to the ends of the object, and bytes that are written to the nearest
    pointers of the object's type (or its `bool`s), since bytes would forge
    one; a member that holds none after them, and the padding, may be
    written. Memory with no record is bounded by the shadow, as the guard
    of the call would have it: a `void *` says nothing of one object. In a
    guarded frame's local, which has no type recorded, the whole local is
    the run. Bytes written through a parameter or a member keep the error,
    which now says that nothing gives their number (and names a call, where
    a macro made one, by its function): the declared bound
    (`WEAVEC_SIZED_BY(n)`) is what holds a safe caller to objects without a
    pointer (`pointer-bytes`). A pointer part of a layout says that it is a
    `bool`, one byte and not eight. A C library function that glibc defines
    in its headers (a fortified `strcpy`) is read by its row here too. Tests
    `test/Safe/found-bounds.c`, `test/Guards/found-bounds-bytes.c`.
47. **The first element's address (§2).** `&p[0]` was taken for a member of
    the first object, so `memmove(&v->data[0], &v->data[1], n)`, a list's
    removal of its first element, stopped as a write past one element. It is
    `p`: a library call through it, or a step from it, needs `p`'s bound.
    Test `test/Guards/found-bounds-first.c`.
48. **A pointer made from a reference or `this` arrives (§2).** A fast
    unit's accesses inside the object of a reference need no check, and
    those at a computed offset or of a computed size (`std::memcpy(out, &r,
    n)`, `reinterpret_cast<const char *>(&r)[n]`) read the shadow, which
    says nothing when the object is a caller's local in a plain frame (RFC
    0048 §5.2): they ran past it with no stop. `&r`, an array of `r`, and
    `this` where it is converted are now marked as the other pointers are,
    with the type of the object, and asked about where such an access needs
    the bound. What a library class's member gives (`&v[0]`) is not
    (amendment 37). `test/Guards/reference-bytes.cpp`.
49. **Ends and cursors without a declaration (B3).** `while (r->cur < r->end)
    c = *r->cur++;` is how C reads a buffer, and with nothing declared it
    stopped: `r->end = buf + n` and the last `r->cur++` leave a pointer that
    points to no element, where a pointer to one was believed.
    `range(a, a + 3)`, a search that returns its `end`, and a token that
    starts where the text ends stopped the same way, and nothing in the
    report said that an end was meant. `WEAVEC_ENDED_BY` on a member, which
    the rules accept, meant one object too.

    A pointer to a number (an integer, a floating-point number, an `enum`, a
    vector) or to `void`, with no declared bound, is now a **position**: it is
    null, inside its object, or where the object's elements end. A safe
    function believes nothing else of it. Every access through one, that of
    its first element included, is compared with the bound found (§2) or held
    by the caller (§6), and one through an end stops with
    `pointer-out-of-bounds` where it is made. Where a position is stored,
    passed or returned the function checks that it stayed with its object
    (`bounds-conversion`, "is outside the object it was made from"), so that
    the bound found for it next is that object's and not a neighbor's. A
    declaration alone decides what is a position, so that units agree with
    nothing to compare: a parameter, a result, a member and a global by their
    type; a place with no declaration of its own (`*out`, an element, an
    argument of an indirect call) by the type of what is stored, which the
    checker marks (`__weavec.position`).

    A pointer to a struct or to a pointer is believed as before: links are
    most of what a program loads, and a cursor over an array of structs is
    rare. Its end is declared: `struct token *WEAVEC_ENDED_BY(end) cur;`
    makes a position of a member of any type, and of the member it names;
    `WEAVEC_COUNTED_BY(0)` is an end alone. The report of an end that is
    stored undeclared names both. `weavec fix --bounds` writes the first where
    a function compares `cur < end`, in a loop or not, as certain: a cursor
    over structs that declares nothing stops, and the annotation on a member
    is no bound that a use could break (`test/Driver/found-cursor.c`).

    In C++ a reference is never an end: `f(*p)` through a position is checked
    where the reference is made.

    What it costs is a question for an access that had none (`*c->slot`, one
    object behind a member), and the bound a caller holds for `int *out`.
    What it saves: a question about a pointer that the function stepped from
    one it asked about has that answer, once the optimizer keeps the member
    in a register, so a lexer's loop over `l->cur` asks once and not at each
    byte.

    What is lost: the end of a member array is where the next member starts.
    `f(s.a + 4)` with `int a[4]; int b[4];` stopped where it was passed; now
    `f` is given a position, and where no bound comes with it (a call through
    a pointer, a stored cursor) a read through it is a read of `b[0]`, an
    object of the same type in the same struct. A member of another type
    after it stops, as does the end of the struct, and a direct call passes
    the bound of `a` (§6).

    A step of a local whose address the function gives away (`q += n;
    use(&q)`) is checked where it is stored too; it was not, and `use` then
    asked about whatever the pointer had reached. Tests
    `test/Guards/positions.c`, `positions-inside.c`.
50. **A generic container's bytes (§5, §10).** `qsort(v->data, v->length,
    v->elem_size, compare)` writes bytes through a `void *` member. That was
    `call-args`, as its declaration should say how many there are. It cannot:
    the count is a product, and no annotation names one. What is behind the
    member is now asked when the call runs, and counts as amendment 46's bytes
    written do: no pointer of a typed object is among them. A parameter keeps
    the rule, as its count is another parameter. Test
    `test/Guards/found-bounds-generic.c`.
51. **The last answer is kept (§6).** An interpreter reads `vm->ip` and
    `vm->stack_top` from its struct at each instruction, and a lexer its
    cursor at each character; each read arrives, and each arrival asked the
    runtime. A bytecode interpreter of six files took 13 times clang's time,
    most of it in 272 million questions. A function now keeps, for each
    declaration it asks about in a loop or more than once, the last answer
    and asks again only when the pointer is not to an element of that run, or
    when a block may have ended since. What ends one:

    - A release, a `realloc` that keeps its block among them. The runtime
      counts them for the thread (`__weavec_rt_held.ended`), and the count is
      compared with the one read when the question was asked, in a function
      that calls something.
    - Another thread's release. The thread that uses the block afterwards has
      synchronized with the other, or the program has a data race: an atomic
      operation stronger than `relaxed`, a function of the C or C++ library or
      foreign code. The function that does it asks again, and counts it, for
      its callers.
    - A local whose space another one takes. A run of more than one element is
      an array's, so a function that has none ignores this; one that has
      asks again after the start of each local's lifetime.

    A question about a string is not kept, nor one in a function that is not
    optimized. With the marks that amendment 22 of RFC 0058 ends and the two
    changes below, the interpreter's questions went from 272 million to 23,
    and its time from 2.83 s to 1.00 s (clang's is 0.22). Tests
    `test/Guards/found-bounds-kept.c`, `ir-found-bounds.c`.

    A fast unit's guards are priced by the inliner as they were in C++ (RFC
    0039, amendment 13), so that a stack's push is still inlined. And a
    parameter that is a struct passed in two registers is now one parameter
    (RFC 0043, amendment 17, gave up on such a function: `push(VM *vm, Value
    value)` had no entry of its own, and its body used the shadow). The
    checker says how many arguments a parameter is, from the C ABIs of x86-64
    and AArch64, and says nothing where it does not know them (an over-aligned
    or packed struct, a `long double` or a vector in it). Test
    `test/Guards/safe-split-arguments.c`.
52. **A byte after each literal (§3.1).** `c = *r->p++; if (c == '\0')
    r->p--;` stopped with `bounds-conversion` in a correct program: the
    linker lays string literals out one after another, so that a pointer one
    past `"[abc"` is the first byte of the next literal, whose record answered
    for it (amendment 49 rests on a pointer one past an object being in no
    other). A mergeable constant that a unit records keeps one byte after it
    now, which its record does not count. The linker no longer merges equal
    literals of different units. Tests
    `test/Guards/found-bounds-literal.c`, `found-bounds-table.c`.
53. **Answers about globals are kept too (§3).** A question about a string
    literal or a table searches the registered globals, which is the slowest
    row (G3), and the answer does not change until an image is unloaded. Each
    thread keeps the last 128 such answers, by address and element type, with
    the number of the registry's changes. They are in the mapping that holds
    the thread's recorded locals: the thread-local storage of a library that a
    program loads with `dlopen` is too small for them.

    Two more locals stay out of the runtime's way. One whose address the
    compiler takes for its own comparison (RFC 0043, amendment 70) is no longer
    recorded for it, so that a loop that frees a list pushes no record. And an
    argument of a function with `...` is matched with its parameter again, so
    that `char line[32]; snprintf(line, sizeof line, …)` stays on the stack;
    since amendment 51 such a function's arguments matched nothing, and the
    buffer was a heap block. Tests `test/Guards/ir-plain-frames.c`,
    `found-bounds-kept.c`.
54. **One of several arrivals is an arrival (B3).** A pointer that a function
    stores, passes or returns is checked where arithmetic made it. A merge of
    pointers (`b->lends ? b->lent : b->own`) counted as arithmetic, so each
    call of such an accessor asked for a bound that its caller then asked for
    again. Now a merge is checked only if one of its pointers was stepped.
    Printing with cJSON, whose buffer is chosen this way, asked 71 million
    questions in a benchmark and asks 32 million, in 0.73 of the time. Test
    `test/Guards/ir-found-bounds.c`.
56. **A struct that runs on has no next one (§1, B-A2).** With `struct text {
    int *next; char bytes[]; }` and a block of `sizeof(struct text) + 16`, safe
    code could write 16 characters into `p->bytes` and read `p[1].next`: both are
    inside the block, and a pointer was made of text. `char bytes[1]`, the older
    form, did the same with two structs from `calloc`. A pointer to a struct that
    holds a pointer and whose last member may run on (an array of no size, or of
    at most one element, its own or its last member's) is now not indexed,
    stepped or offset, whatever its bound: `index-single` (`runsOn`). Such
    structs are kept apart in every program we know, since each has its own size.
    A struct with no pointer in it is not affected, nor is one whose last array
    has two elements or more, which cannot run on. (Amendment 55 is the Safe C++
    work's.) Test `test/Safe/trailing-array-step.c`.
57. **What a hook allocates (§1).** `void *WEAVEC_SIZED_BY(size) my_malloc(size_t
    size) { return hook(size); }`, where `hook` is a function pointer whose type
    says nothing of its result, was `call-args` (_points to one object_), though
    a `void *` with no declared bound is found everywhere else. The bytes at a
    `void *` that must have a bound are now asked for when the program runs: a
    hook that gives too few stops where it is returned or stored. Test
    `test/Guards/found-bounds-hook.c`.
58. **Arrays inside an array's elements, and in a union (§3).** A type's record
    names its members, with an array member as its elements. An array in each
    element of an array member (`struct { char name[16]; } e[4]`) had no part of
    its own, and what is in a union was left out, since the record cannot say
    which member is there. A pointer to such characters was then bounded by one:
    `length(t->e[1].name)` stopped a correct program at the second character
    where `length` is in another file (a caller in the same file passes what it
    knows). In C++ this was every `std::string` of at most 15 characters in a
    block of the heap, whose characters lie in a union with its capacity.

    A part now says how many of it follow one another in each element, and a
    question about characters or numbers is answered from a union's arrays as
    well. The pointer was made where the tag, or the library, said that the
    array is there, so only its extent is in question. Members of several types
    may lie at one address: the answer is the longest array in which no pointer
    lies or, where there is one in each, the shortest. A pointer in a union is
    still one object. Tests `test/Guards/found-bounds-nested.c`,
    `found-bounds-short-strings.cpp`.
59. **An array inside a library object, or in a temporary** (§4). `int length(const
    char *p)`, which steps through `p`, called as `length(name.c_str())` for a
    local `std::string` with a short text, stopped at the second character: the
    text is inside the local, whose frame in a fast unit is a plain one (RFC 0048
    §5.2), and only a local of the program's own types was recorded. So did
    `std::to_string(n).c_str()`, a `std::string` passed by value, and the `data()`
    of a `std::array`. A record is kept for a named local with an array of the
    program's; for any other local that has an array or a union in it, the
    compiler now follows its address, and what is loaded from it or returned by a
    call that is given it, and if any of them reaches a safe function that is
    called, the local is laid out in a guarded frame, where the question finds
    its extent. One that reaches none is in a plain frame as before; TinyXML,
    which passes strings everywhere, takes the same time. In `boundAsked`
    (`GuardExpand.cpp`). Test `test/Guards/found-bounds-library-arrays.cpp`.
60. **A safe caller reaches the body of a safe function of another file** (§6).
    Every function of the program that other files call has two forms: its
    entry, which looks at the shadow for what each argument points to, and its
    body, which believes it. A caller in the same file calls the body with the
    bounds it holds; one in another file called the entry, unless the header
    said `WEAVEC_SAFE` (RFC 0042 §6), and each call asked what the caller knew.
    A caller cannot know that the function is safe, but the linker can:

    - The file that defines a safe function also gives its body a hidden name,
      `f.weavec.link.<hash>`, whose hash is of the declaration's bounds and of
      the function's type (`linkName` in `GuardSafe.cpp`).
    - A safe caller calls that name, and defines it weakly as a function that
      calls `f`. Where `f`'s file is a safe one, compiled in the fast mode, and
      declares the same bounds, the linker takes its body; else, and where `f`
      is in a shared library, the weak one stays and `f` is called as before.
      Two declarations that differ have two names, and never meet.
    - The caller compares each argument with what the declaration says of it, as
      for a function of its own file. Where one does not cover it, the call is
      of `f`, whose entry looks at the shadow and reports as it did.
    - The bounds go along (`held`), so that the body asks for none that a safe
      caller had; for the address of one member (`&path->exact`) that is the
      member. The array they are in is the compiler's, and does not make the
      caller's frame a guarded one.

    A call that may throw is the same. Neither `verify` nor the checked build
    does this. The hidden switch is `-mllvm -weavec-linked-bodies=0`. A store of
    keys and values in five files (a B-tree over pages) reads a key in 0.13 s
    instead of 0.20 s, this amendment and RFC 0058's amendment 26 together.
    Tests `test/Guards/linked-bodies.c`, `linked-bodies-cxx.cpp`.
61. **The text after a header (B2).** `char *text = (char *)(h + 1);`, where `h`
    came from a function and its block is `sizeof *h + n` bytes, was bounded by
    the one `*h` unless `n` was a multiple of its size. The bound of a pointer to
    a header that holds no pointer, in a block with one of them, is the end of
    the block: the bytes after it are its data. Tests
    `test/Guards/found-bounds-header.c`, `cast-begun.c`.
62. **A string on the stack of other code (§3, amendment 41).** Bytes with no
    record are one string wherever they are, the thread's own stack included,
    where they were one byte. A safe library that takes a `const char *` with no
    annotation stopped with `unterminated-string` when a caller that another
    compiler compiled gave it a local array. A `char` of a safe C++ function
    whose address is taken, and a struct with one that is passed on, has a
    record now, as it has in C, so its bound is still one byte through a pointer
    to a function. The flag of a question that said that its pointer is a string
    (`WeavecRtQuestionString`) is gone. Other types keep one object: declare the
    bound of a pointer to `int` that such callers give. Test
    `test/Guards/plain-callers.c`.
63. **An element that owns is an arrival too.** `memcmp(slots[i].key, …)`, where
    `key` is an owner, reads an element that the call may take (RFC 0043
    amendment 136), which has a mark of its own. The read was therefore not
    marked as an arrival, and the pointer was believed to point to one `char`: a
    correct hash table stopped with `pointer-out-of-bounds`. A pointer stored in
    a local first was not affected. The read is now asked about as any other.
    Test `test/Guards/found-bounds-owned-element.c`.
64. **An element of an array of structs is asked about once.** `b[i].x + b[i].y`
    compared each member with the bound: the end was that of the bytes read, so
    no comparison said anything of the next, and a loop over an array of structs
    had as many as it read members. Where the pointer is a whole number of
    elements from its root (`b[i]`, `b[1]`, a pointer that a loop steps), what
    is compared is now the element, `sizeof *b` bytes from its start, whichever
    member is read. The answers of the records are whole elements, and so is
    what a declared count gives, so that this stops where the comparison of the
    bytes did. It is stricter only where an array ends within an element: a
    struct read from the last bytes of a buffer that has no room for it. The
    object at the root itself is compared as before, for a block may be shorter
    than its struct (`malloc(offsetof(struct text, bytes) + n)`). A simulation
    of five bodies took 1.45 times as long as Clang's, and takes 1.03. Tests
    `test/Guards/ir-whole-elements.c`, `whole-elements.c`.
65. **A string in a struct literal.** (2026-12-27) `l->items[n] = (struct
    entry){name, directory};`, with a member `name` that says
    `WEAVEC_NULL_TERMINATED`, stopped a correct program with
    `unterminated-string`: the parameter `name` says nothing of its bound, and
    the initializer of a member that needs one was no use of it that asks. An
    initializer in a list is one now, as an assignment to the member is. Test
    `test/Guards/string-in-struct.c`.
66. **The flexible array at the end of a struct, in a call.** `memcpy(s->chars,
    text, n)` compared `n` with what the conversion `(struct string
    *)new_object(...)` had proved: one `struct string`, whose flexible array has
    no bytes. An optimized build stopped a correct program with
    `intra-object-overflow`. The bytes of a flexible array are those to the end
    of the block, which the guard of the call asks the shadow for; the member
    has no limit of its own. Accesses had this rule already. Test
    `test/Guards/flexible-member-calls.c`.
67. **What is no evidence of a bound (§8).** The fixer's `--bounds=likely` wrote
    `const char *WEAVEC_COUNTED_BY(2) p` from `p[1]` for a pointer that the
    function also gives to another one, which reads further, and
    `WEAVEC_COUNTED_BY(0)` from a comparison with 0. Programs that worked
    stopped. A constant index is evidence only for a pointer that goes nowhere
    else, and only a positive number is a count. Test
    `test/Driver/safe-fix-bounds-evidence.c`.
68. **Evidence against a bound** (§6). `weavec fix --bounds` took a loop's count
    for the bound of a pointer though another access went beyond it, and bytes
    that are compared with 0 for a text. An index that the function computes
    from the count but that may pass it (`2 * i`, `n + 1`) is evidence against
    that count now, and so is an access that no loop covers; indexes that stay
    below it (`n / 2`, `n - 1`, `n >> k`) are not. A pointer with constant
    indexes and an integer parameter right after it that is compared with a
    constant is bounded by that parameter. Test
    `test/Driver/safe-fix-not-owners.c`.
69. **What ends a kept answer** (§6, amendment 51). A script language's virtual
    machine, converted by an agent, still asked for the bound of its instruction
    pointer and its stack at each call and each return, 21 million times in
    `fib(32)`, though it released nothing. Three causes. Any local that began
    ended every answer in a function that had an array, even one of a path that
    did not run, an array of the optimizer's (the padding of a struct) or the
    array in which a caller passes the bounds it holds: an answer now ends where
    the lifetime of an array ends whose address the function gives away, because
    only its space can be another's afterwards. The runtime's checks were taken
    for functions that may release: those that only look end nothing, and the
    ones that may give a block a type (`__weavec_rt_cast`, `__weavec_rt_opens`)
    count it in `__weavec_rt_held.ended`, as a release does. And the elements of
    a flexible array member (a string object's `char chars[]`) had no short
    answer, because each block has another size: a question keeps the member's
    offset now, and the block's size gives the end. The machine's questions went
    from 35 million to 14 in `fib(32)`. Test
    `test/Guards/found-bounds-interpreter.c`.
70. **A number after an array of its type.** In `struct { uint8_t registers[48];
    uint8_t step; }`, `&s->step` is also where the array ends, and the records
    gave it the bound of the array: `++*p` in a function that was given it
    stopped. Nothing says which of the two was meant, so the bound holds both:
    the pointer may use the member, and the elements before it. A pointer that
    came there by stepping over the array may use the member too, and nothing
    after it. Test `test/Guards/byte-after-array.c`.
71. **Globals that another image may define.** The list of extents (amendment
    52) holds the address of each global as an offset from the list. The loader
    has no such relocation for a global that another image may define, and
    refused a library built with `-fPIC` that has a class with virtual functions
    or an inline variable: `unexpected reloc type`. Its entry is the offset of a
    pointer to it now, which the loader fills, and says so in the top bit of the
    size. A class's tables are not in the list any more: no program asks about
    them. Test `test/Driver/shared-virtual.cpp`.
72. **What the fixer takes for a string or a count.** A byte at a variable index
    that is compared with 0 made `weavec fix --bounds=likely` write
    `WEAVEC_NULL_TERMINATED`, also on `const uint8_t *colors`; now it does for
    `char`, or where the comparison ends a loop. And the count may be the
    parameter before the pointer: `int argc, char **argv` is
    `WEAVEC_COUNTED_BY(argc)`, and not the largest constant index. Test
    `test/Driver/safe-fix-evidence.c`.
73. **Answers for every question.** A question keeps the last answer that was a
    part of one object (section 7, amendment 69), and one that is asked at
    several offsets by turns, `*pair(cpu, op)` for a function that returns a
    pointer to one of the registers, went the long way each time: 300 ns in a
    struct of 60 members. The process now keeps 512 more of these answers, by
    the element's layout, the block's type and the offset. An entry's two words
    are written without a lock, one of them mixed with the other, so that a
    half-written entry answers nobody; they are forgotten when an image is
    unloaded, whose layouts another may replace. The same call takes 10 ns.
74. **Pointers that may stand where an array ends.** A fast unit believes a
    pointer to a struct that it reads from memory (RFC 0048 §2.1): what was
    stored there was compared. That holds for a member, a global and an element,
    and not for what no declaration of the program describes: a local that a
    lambda captured, a reference to a pointer, what a pointer to a pointer leads
    to, the parts of a `std::pair`. Each holds what a local holds, which may be
    the end of an array of structs, and `[&] { return end->name; }` read what
    follows the array. If the array is a member of an object, what follows are
    the object's other members, and no shadow tells.

    A place is now asked what it is (`PointerPlaces`,
    `lib/Frontend/SafePositions.cpp`). A member of the program's class, a
    global, and an element of an array, of an owned block or of a container of
    the library are *declared to be objects*: a pointer to a struct that is
    stored there is null or points to one, and is compared where it is stored,
    also where a function of the library stores it (`v.push_back(p)`,
    `std::fill(first, last, p)`, `std::make_unique<T>(p)`, `T(p)` in a
    constructor's initializer). Every other place may hold an end: a pointer
    that is read from one is compared where it is used, by the shadow, or by a
    question (section 2) if some class of the unit has an array of the struct as
    a member; and where it is stored in a place of the first kind, passed or
    returned. The table says `positions` of the library's classes that hold
    pointers as a local does: `std::pair`, `std::tuple`, `std::optional`,
    `std::variant`, `std::expected`, the maps (whose elements are pairs),
    `std::reference_wrapper`, `std::atomic`, the futures, and `std::span`, which
    may be made over one local.

    The comparison of a pointer that is only copied asks where it points, not
    whether what is there is alive: `items[i] = items[--n]` after
    `free(items[i])` is right though the last item is the one that was freed,
    and the pointer reaches the bytes of its own dead block alone (RFC 0058). In
    a checked unit every access is compared with the shadow, and copies are not.

    The type of an arrival is that of what the pointer is to. For `part =
    &cases.back().text` it was also given to the object that the member is in,
    whose bound was then asked with the member's type; it stops at the member
    now. Tests: `test/Guards/array-ends.cpp`, `array-ends.c`,
    `array-ends-held.cpp`.
75. **Members that walk an array** (amends 49 and 74). A cursor over structs
    (`cur`, `end`; a stack's `top`; an iterator's `at_` and `end_`) had to say
    `WEAVEC_ENDED_BY(end)`, or stopped where it was given its end: a member that
    is a pointer to a struct was taken to point to one. What the code of the
    same file as the struct does with a member says otherwise: it steps it
    (`p->cur++`, `at_ += n`), gives it a pointer that it stepped or a sum
    (`end_(data + size)`), or compares it with one of those. Such a member is a
    position (`lib/Frontend/SafeSteps.cpp`): any pointer into the array or its
    end may be stored there, and it is compared with the array's bound where it
    is read through, or is copied to where a declaration says that it points to
    an object. Every file that has the struct has read the same code, so all of
    them agree. A struct in a header whose member only a `.c` file steps has to
    say it, as before, and the report names the declaration.

    In a checked unit a copy is compared too now. Amendment 74 left it to the
    accesses, which ask the shadow; but an array that is a member of a larger
    object ends at its other members, of which the shadow says nothing. For the
    same reason a function of a checked C++ unit that only reads through such a
    pointer is compared with bounds, as one that indexes is (RFC 0047 §1.2).
    Tests: `test/Guards/stepped-members.c`, `stepped-members.cpp`,
    `test/Driver/found-cursor.c`.
76. **Arrays inside a C++ local** (amends 25 and 44). A pointer to an array that
    is a member of a local struct (`Walk w(table)`, whose constructor keeps
    `table.slots`; `Range r{table.slots, 4}`; `v.push_back(table.name)`) was
    compared with nothing once it had left the function's sight: the local was
    recorded only where it was passed to a function of the program that is no
    constructor, and what has no record was read up to the redzone after the
    whole local, over its other members. (An array that is the whole local ends
    at its redzone, and C code records a local wherever an address of it is
    taken.) In C++ a local that has an array in it is recorded now where a
    pointer or a reference to it, or to a part, is made and goes anywhere but to
    a function that only reads through it: what a constructor or a braced list
    is given, a member or another variable, a capture by reference, a function
    of the library that takes a reference to the pointer (`make_tuple(p, n)`),
    passes its arguments on (`emplace_back(table)`) or gives the pointer back
    (`std::begin(table.slots)`, `std::find`, `table.slots.data()`). A
    `std::array` is such an array, as a member and by the arrays in its
    elements. The rows of a matrix (`int m[4][4]`) are one run, as before. Test:
    `test/Guards/local-arrays.cpp`.
77. **What the caller held is a part of the question** (to amendment 49; test
    `test/Guards/held-rows.c`). A question about a pointer that the function has
    asked about before has that answer, but not where the callers of two inlined
    functions held different bounds for it: `sum(m.at[0], 3)` was given a row,
    and `sum(&m.at[0][0], 9)` beside it the matrix, and the second was compared
    with the row. Two questions are now one only if `held` is too.
78. **An answer about one number ends with it too** (§6, amendment 69).
    Amendment 69 ended the kept answers where the lifetime of an array ends. A
    function that takes a `const void *`, inlined, may be given the address of a
    number (`put(b, &length, 1)`), and its question then has the number's bound
    for an answer. In a large frame, whose locals share their space, the next
    local at that address may be a larger array (`put(b, (uint8_t[]){1, 2},
    2)`), which was compared with the bound of one byte: a false
    `pointer-out-of-bounds`. The lifetime of a local that a question of the
    function is about ends the answers now, whatever its type. Test
    `test/Guards/found-bounds-scope.c`.

## Measured gates

darwin-arm64 (Apple M-series, macOS 27), the dev compiler for the tests
and the rounds, Release compilers of main at `1f47ae9c` (M) and of this
branch (B) for times. Evidence: `build/rfc56/` (README.txt).

**S0.** (a) met: two questions about one pointer merge and a loop that
calls nothing asks once, before it; a loop that calls a function and
reloads the member asks each time round. (b) met: 2.6 to 2.8 ns for a
typed heap block and 2.5 to 2.7 for an untyped one (limit 4); a registered
global 13.8 ns and a local of a guarded frame 27.5 ns. (c) met: this
branch's fast build over main's, json49 1.001, json 0.987, cJSON 0.950, LRU
0.998, tinyxml2 1.010, the interpreter 0.999. (d) **missed**: the Safe C
json port 1.375 of the annotated port (limit 1.25), cJSON 1.165, sds 1.139,
the json port with its four member bounds kept 1.012 (amendment 1). (e)
met: tinyxml2 1.007; yaml-cpp's conversion no longer compiles on main and
was not measured.

| Gate | Result |
| --- | --- |
| G1 Tests | **Pass.** `test/Safe/found-bounds.c`, `cxx-found-bounds.cpp`, `bounds-declared.c`; `test/Guards/found-bounds.c` (the rows of §3's table and the three report forms, the dynamic objects of amendment 25), `found-bounds-members.c` (amendments 29–31, 33, 34, 36, 38), `found-bounds-held.c`, `found-bounds-lambda.cpp`, `ir-found-bounds.c`; `test/Driver/found-bounds.c`; cases `test/cases/bounds/`; `rt_test` `bound-*` and `bound-guarded-frames`. linux-aarch64 (glibc, libstdc++; a container, the `ci-release` preset): every lit test and the 57 CTest suites pass, the members' library case after amendment 38. |
| G2 The survey | **Pass.** `index-single` for a pointer with no bound 4,313 → 0; `call-args` 351 → 28 (limit 40); no other rule's count higher; functions with no error 61.5% → 71.8% (limit 71%); 874 declarations listed. |
| G3 As written | **Pass.** cJSON 136 functions marked, sds 23, http-parser 18, inih 3, tinyxml2 147 (5 templates skipped, 2 left guarded for RFC 0046's `thread-share`): tests pass in the fast and the checked build with no stop. Three stops on correct code were found and fixed on the way (amendments 24, 25, 27). |
| G4 A conversion | **Not run.** Two two-hour agent conversions (libzmq, nng) were not run in this round. |
| G5 New code | **Time passes; the benchmark fails** (855 ms, 1.07 of RFC 0055's port at 799; limit 1.05; checked 1,549 against 1,729). A fresh agent wrote the Safe C port with no bound annotation asked of it: all-safe in 6 minutes and 3 rounds (limit 7.5), 61 functions safe and 4 guarded for I/O, `check.py` 645 of 646 (the lone-surrogate case no port passes). The list went from 25 declarations to 4 with the agent's own; the fixer's likely proposals were wrong for two (a length where the capacity is the bound, a position). One false stop, fixed (amendment 36). |
| G6 Injected bugs | **Pass.** 3 of the 8 spatial injections fall in functions that are safe as written; each stops at the access. The other 5 are in functions another rule keeps guarded. |
| G7 A round | **Fail.** C: 45 probes, 11 holes, all closed in every build (amendments 29, 30); false stops f01, f02 closed (amendment 34), f06 open, p18 by design (B3). C++: 54 probes, 21 holes: 7 closed in every build, 7 closed in the fast build and open in the checked one (amendment 32), 7 open (amendment 35). |
| G8 Nothing slower | **Fail** by noise or layout in two places. Medians of nine interleaved runs, this branch over main: json49 1.010 fast and 0.977 checked, the C++ json port 1.022 and 0.975, the Safe C json port 1.004 and 1.005, LRU 1.002 and 0.988, tinyxml2 1.000 and 1.004, the interpreter 0.986 and 1.042. Fifteen runs again: the C++ json port 1.03 to 1.04 fast with one question a run, the interpreter 1.03 checked with the same code but for its extents' registration; the machine was busy (load 5 to 9) and the interpreter's fast build moved from 0.97 to 1.05 between runs. Compiles 1.007 (limit 1.02). The guarded corpus tier was not run. Three costs were found and removed on the way (amendment 37): tinyxml2's checked build had been 5.1 times Clang's (main 1.8), the interpreter's fast 1.80 (main 1.29), the C++ json port 400,000 questions a run. |
| G9 Lines | The library 35,731 lines of code (main 33,356: +2,375; 43,488 lines in all), the runtime 10,454 (main 9,609: +845; 13,328 in all). The draft expected about 900 and 400. |
