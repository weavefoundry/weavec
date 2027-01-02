# RFC 0066: What a call preserves, and an arena

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-26
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Amends [RFC 0043](0043-ownership.md) §5 and
  its amendments 135 and 139 (what a call may release, for a function of
  another file too), and [RFC 0061](0061-owners-from-uses.md) (the fixer writes
  it). Adds one header, `<weavec/arena.h>`.

## Summary

A function that adds to a table, an arena or a registry leaves what was there:

```c
struct node *node_new(struct arena *a WEAVEC_LIFETIMEBOUND, int op);

struct node *left = node_new(a, '1');
struct node *right = node_new(a, '2');  /* `left` is still there */
```

Safe C knows this where it can read the function's body. For a function of
another file it had to take the worst: `node_new` may release anything that `a`
owns, so `left` was `stale-borrow` at its next use. The header can now say it:

```c
struct node *node_new(struct arena *WEAVEC_PRESERVES a WEAVEC_LIFETIMEBOUND,
                      int op);
```

The function's body is checked against it, the callers rely on it, and `weavec
fix` writes it. `<weavec/arena.h>` is an arena made this way: typed, zeroed
objects that live until the arena is released, in safe C with nothing trusted.

## Motivation

The programs that people rewrite with a model are parsers, compilers,
interpreters and servers. Their C puts syntax trees in an arena, names in an
intern table and symbols in a hash table, and keeps plain pointers to them.
Each is made by a function in a file of its own, and each call of one ended
every pointer that the callers held.

What the error proposed, `const`, is not true: the function changes the arena.
Rust's arenas do say `&self` and change themselves through a cell, which C
cannot write without a cast that the rules reject. The two trials of
conversions both met it (an entry of a table, and a node of a list, held across
a call in another file) and both went round it by looking the entry up again.

An arena of the program's own had a second cost. One that divides blocks of
bytes has to be trusted (`WEAVEC_GUARDED`), and each project that a model
rewrites wrote it again, each time with its own mistakes in alignment and in
overflow of the size.

## Soundness

- **Bugs caught.** In the body: a release of a block that a caller may point
  into (an array of structs that `realloc` moves, a node that is evicted). In a
  caller: the use of a pointer after a call that does not say it preserves, as
  before; and with the arena, the use of an object after its arena was released.
- **Bugs deliberately not caught.** None that were caught.
- **Accepted false traps.** None: the annotation changes nothing at run time.
- **Assumptions.** Those of RFC 0043: a function that is not safe keeps what
  its declaration says.

## Detailed design

### 1. The annotation

`WEAVEC_PRESERVES` is written after the `*` of a parameter that points to
something that owns blocks, not to `const`. It says that when the function
returns:

- each block that was below what the parameter points to (owned by it, or by
  what it owns) has not been released, and
- it is still below it, or below another argument of the call.

One kind of block is left out: a **table of pointers**, whose elements are
themselves pointers. A hash table that grows moves its array of buckets and
leaves the entries, and it may do so here. An array of structs or of numbers is
not left out: a caller may well hold a pointer to an element of it, and by its
type alone (`size_t *`) nothing would say that it does not.

Anywhere else (a field, a result, a local, a pointer to `const`, a pointer to
what owns nothing) it is `bad-annotation`. It may be in the type of a pointer to
a function: a function that is given to such a pointer must say it too
(`bad-annotation` at the conversion, as for the other annotations of
parameters). It excludes `WEAVEC_DROPS` and `WEAVEC_OWNED`.

### 2. A caller

A call may release what an argument owns if its parameter points to what is not
`const` (RFC 0043 §5). If each such parameter says `WEAVEC_PRESERVES`, and the
function returns no struct that holds owners, then a pointer into what the
arguments own goes on after the call. It is then somewhere below them: not at
the place that the caller knew. A pointer to an owner (`struct node **`), which
may point into a table that grew, ends as before, and the error says why.

Where the caller can read the function's body, it uses what that shows, as
before.

### 3. The body

For a safe function that says it, amendment 139 of RFC 0043 finds the blocks
that the body and what it calls may release, by the parameter they were reached
from and by their type. It is `owner-path`, the rule for owners that a
declaration says are left alone, if:

- the body releases a block that it reached from the parameter, or one of
  unknown origin whose type may be below the parameter, unless it is a table of
  pointers;
- it calls what may release anything: a function of another file or a callback
  that does not say `WEAVEC_PRESERVES` for each argument through which it might;
- it stores what was below the parameter in a global, or returns it as
  `WEAVEC_OWNED`.

A call of a function that says `WEAVEC_PRESERVES` counts as one that releases
tables of pointers alone.

### 4. The fixer

`stale-borrow` after a call of a function that is defined in another file, or in
this one where it is not `static`, proposes `WEAVEC_PRESERVES` for each argument
through which the call may release. The fix rests on a fact (RFC 0061, amendment
20) that the file with the definition reports: the body keeps §3 for that
parameter. The fixer writes it when it has seen that; until then it is a choice,
which the note offers.

### 5. The arena

`<weavec/arena.h>` is C, in one header, with nothing to link:

```c
#include <weavec/arena.h>

struct weavec_arena a = {0};
struct node *n = weavec_arena_new(&a, struct node);        /* zeroed */
int *counts = weavec_arena_array(&a, int, n_counts);       /* zeroed */
char *name = weavec_arena_strdup(&a, text);
weavec_arena_free(&a);  /* `n`, `counts` and `name` end here */
```

What it returns is `WEAVEC_LIFETIMEBOUND` to the arena, which each function
`WEAVEC_PRESERVES`. When there is no memory the program stops, so the result is
never null.

**Nothing in it is trusted.** An arena that divides blocks of bytes among types
is one that no rule can check. This one never gives a block two types: each
`weavec_arena_new` in the program is a *site*, with a key of its own (the
address of a `static` that the macro declares), and the arena keeps for each
site the array that its next object comes from. The arrays are blocks of the
heap that the runtime knows: the first conversion of one says its type, each
later one asks for it (RFC 0054), and an index is compared with its end. Arrays
get larger up to 64 KiB. What `weavec_arena_array` and `weavec_arena_strdup`
make are blocks of their own, so that their bounds are exact.

The functions are safe C in the header, which says `WEAVEC_SAFE_FILE`, and are
checked with each unit that includes it: `weavec check --deny-exempt` has
nothing to exempt. The header is one of the compiler's own, which are system
headers otherwise; what follows `WEAVEC_SAFE_FILE` in one is checked, and
reported, as the program's own code is.

With Clang or GCC alone it is a plain arena. C++ sees the struct and none of the
functions: a C++ program has containers.

## Alternatives

- **A rule for each allocator the program writes** (blocks of bytes whose parts
  the runtime records, amendment 32 of RFC 0054). It exists, and a program that
  has one goes on. It costs a question of the runtime for each object, and the
  parts have no bounds of their own where they meet.
- **Moving arrays of structs too**, those with a declared bound, which a caller
  could know from the struct's definition. It would end every `size_t *` of a
  caller whose arena has a member with sizes in it, and a caller that does not
  see the definition could not know. A function that moves such an array says
  nothing, as before, or keeps a table of pointers.
- **`const`, with an exception for what is behind a pointer.** It is what C
  itself means by `const`, and it lets the function do what its callers rely on
  it not to: `free(a->nodes[i])` compiles.

## Implementation amendments

1. **Statement expressions (§5).** `weavec_arena_new` is one, and the checker
   lost what the value of one points to if a local of its own named it. It is
   followed now (RFC 0043, amendment 146), for the program's own macros too.
2. **One error for a struct (§5).** A forgotten `weavec_arena_free` was an error
   for each owner in the arena, by names that only the header knows. A local
   struct that one function releases is reported once, with the call to write
   (RFC 0043, amendment 147).
3. **Calls given no pointer (§3).** (2026-12-27) A function that says
   `WEAVEC_PRESERVES` could not call a function of another file, or one through
   a pointer, that is given only numbers and text to read (`log_line("grown",
   n)`, `t->hash(key)`): what is not known might release something. It is given
   nothing below which it could, and what it reaches by its own means is what it
   always was. The error of a function that calls one that does release names
   it: "it calls 'prune'". Test `test/Safe/preserves-numbers.c`.
4. **Calls that are given numbers only (§3).** `count(&s->memory, n)`, of a
   function in another file whose parameter points to a struct of plain numbers,
   was said to possibly release what `s` owns, and the advice, to declare that
   parameter `WEAVEC_PRESERVES`, was an error itself, because it owns nothing. A
   function that says `WEAVEC_PRESERVES` may now call any that is given nothing
   that leads to an owner, as its callers already believed. A caller of a
   function of the file that makes such a call keeps its borrows too. Test
   `test/Safe/ownership-preserves-numbers.c`.
5. **Structures of the function's own.** A `WEAVEC_PRESERVES` function was not
   allowed to call one that ends a local structure, if what the parameter leads
   to holds one of that type: by the types, it could be that one. A local
   structure that was given nothing from outside (its owners are made here, or
   by calls that are given only such structures) is not. A `va_list` owns
   nothing, and `va_start` releases nothing. Test
   `test/Safe/ownership-preserves-structs.c`.
6. **Where a `va_list` is a `char *`.** What a `va_list` leads to is lent
   (amendment 5). On macOS and 32-bit x86 a `va_list` is a `char *`, and the
   test for its type took every owned `char *` for one, so that a function of
   another file was taken to release no text. Only a `va_list` that is a struct
   is told by its type; one that is a pointer owns nothing as it is declared.
   Test: `test/Safe/ownership-char-va-list.c`.
7. **Calls inside a function that preserves.** Its body may call a function of
   another file that is given something else: `node_new(g, db, key)` reads a
   database and makes a node of the arena in `g`. The call was an error if any
   type that it named could lead to what `g` owns. It is one now only if the
   callee is given what `g` owns, or what refers to it: a struct with a plain
   `struct graph *` in it may lead to `g` itself, so such a parameter has to say
   `WEAVEC_PRESERVES`, which it now may although its struct owns nothing itself,
   and its body is held to for what it refers to. A `void *` in what is given
   (the context of a callback) and a pointer to a struct that is only named are
   trusted to lead elsewhere, as calls of the program's callbacks are. Test
   `test/Safe/ownership-preserves-calls.c`.
8. **Two arguments that overlap (§2, §3).** `route_add(st, n)`, with an
   interface `n` that `st` owns, was a `call-alias` also where the declaration
   says `WEAVEC_PRESERVES` for both: the note asked for `const`, which a
   function that adds something cannot have. A caller may now give what overlaps
   to two parameters if one says `WEAVEC_PRESERVES`, and the other says it too,
   points to `const`, or points to what owns nothing. In turn the function's
   body is read once more as if they overlapped (as amendments 233 and 261 of
   RFC 0043 read one that the caller sees), and what is wrong there then is
   `owner-path` in the body. Where only one of the two says it, the note, and
   the fixer by the fact that its body does, name the other. Test:
   `test/Safe/ownership-preserves-both.c`.
9. **What the function takes over (§3).** `dev_send(d, p)`, which preserves `d`,
   may release the packet `p` that it owns if the queue is full. A call of
   another file's function that takes `p` was said to possibly release what `d`
   owns. It does not if nothing was stored below `p` before the call: before it
   in the source, and with no loop or label by which the call could run again.
   And the other way round, a function that preserves `d` and takes `p` over may
   release `p`, which was not counted: `p->next = d->txq; d->txq = NULL;
   pkt_drop(d, p);` was accepted in a function that preserves `d`. Test:
   `test/Safe/ownership-preserves-taken.c`.
10. **What a function made, or holds a share of (§3).** A function that says
    `WEAVEC_PRESERVES` could not release a block that it had from a function of
    another file: `t` might own one of the same type. A function that is given
    nothing that owns such a block made it, or took it from elsewhere (RFC
    0062); one whose parameters say `WEAVEC_PRESERVES` took nothing out of them.
    What is counted may be given up too: a share of its own is not the last one
    of a block that the parameter owns. What the block leads to is not the
    function's, and may not be released. Test `ownership-preserves-shares.c`.
11. **New blocks that hold shares (§3).** `tensor *WEAVEC_OWNED
    tensor_mul(tensor *a, tensor *b)` returns a new block that owns a share of
    each of its operands. A function preserves what is below its parameters if
    it returns, as an owner, a block that it made, into which it stored nothing
    but blocks that it made and shares that it counted (`t->from[0] =
    tensor_ref(a);`, or `a->refs++; t->left = a;`), or a share itself (`return
    tensor_ref(a);`). What it took out of a parameter (`t->left = a->left;
    a->left = NULL;`) is still what its caller borrows from. So `tensor_mul(d,
    d)` needs only `WEAVEC_PRESERVES` on both, which `weavec fix` writes.

## Measured gates

- **G1, the case it is for.** The tree builder of the motivation, with its arena
  in another file, has no `stale-borrow`; `weavec fix` writes the annotation in
  the shared header from the two files (`test/Driver/safe-fix-preserves.c`).
- **G2, the arena's cost.** Building and evaluating trees of 32-byte nodes, for
  each node: 58 ns with `<weavec/arena.h>`, 134 ns with one checked block for
  each node, 39 ns with `malloc` and `free` and no checks at all, and 13 ns with
  the same header and no checks. (`-O2`, x86-64 Linux.)
