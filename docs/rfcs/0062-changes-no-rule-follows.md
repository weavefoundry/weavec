# RFC 0062: Changes no rule follows

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-25
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Amends [RFC 0043](0043-ownership.md) §5
  (`owner-path` keeps one case, `const`; what a call may change),
  [RFC 0058](0058-no-reuse-while-referenced.md) (R3) (which borrows the rules
  end and which the marks keep), and [RFC 0055](0055-a-heap-for-safe-code.md)
  §5 (one more reason for a release to take the slow path). The checked
  build, bounds, contracts and the rules on owners' values are unchanged.

## Summary

Safe C's fast build reuses a block the moment its owner releases it, because
no borrow outlives the release: the rules follow every borrow from the
parameter or the local that owns its block. That argument has four gaps. A
program with no error reads another object in each:

```c
void act(const struct ctx *c, struct table *t) {
  const struct user *u = c->t->current; /* 1: read through a reference */
  login(t);                             /* releases t->current */
  printf("%d\n", u->admin);             /* the new user's */
}
```

1. **A borrow read through a reference** has no owner the function knows.
   Nothing ends it when a parameter's owner changes, and the two may be one.
2. **A global** has its owners changed by name in a function whose caller
   holds a borrow into it, through a parameter or by the same name.
3. **Two arguments** of which one was reached through a reference may overlap;
   `call-alias` compares only what it knows, and the callee believes them
   apart.
4. **A place whose block was released** keeps the pointer until it is assigned.
   A call made in between reads it by another path.

What the rules do reject in this area is mostly correct code. A change made
_through_ a reference is `owner-path`, whatever is borrowed. That is how every
parser with a `vm` pointer, handler with an application context, and skip list
is written: `copy_string(p->vm, …)`, `store_put(ctx->store, …)`,
`update[i]->next[i] = n`. The error has no local fix.

Both have one cause: a change of an owner by a path that no rule follows. This
RFC gives such a change a meaning instead of an error:

- **What a function borrows by a path no rule follows is held while it calls.**
  Each thread has a word with a bit for each type. Before a call that may
  release a block of a type that is borrowed so, the caller sets the type's bit,
  and after it puts back the word it found.
- **A release looks at the word.** A typed release (RFC 0045) of a block that
  holds a type whose bit is set waits for a sweep instead of going back to its
  pool. A block that waits is zeroed and not reused while a pointer to it
  exists, so the borrow reads its own block, empty, as a stale reference does
  (RFC 0058). Every other release is as fast as it was.
- **A place that gave its block up is null**, or its block marked, before any
  call that could read it.
- **`owner-path` goes**, but for changes through `const`.

A program whose changes the rules all follow pays one test of a word for each
release. Nothing is asked of its author.

## Motivation

The four programs of the summary are in `test/cases/refs/`. Each compiles
without an error, and the fast build of each printed the second user's record
under the first one's name. RFC 0058 promised that a block with an owner and
borrows alone can be reused at once "on the strength of the rules". RFC 0043 §5
says why they suffice: "no safe function changes owners through a reference, so
a callee that was not handed the tree at all cannot reach it". The first
half holds. The conclusion does not: the callee is handed the tree by one path
and the borrow came by another, or the callee names a global.

Rejecting more would close the gaps. Rust does: it has no second path. But C
programs are made of second paths. Of 14 errors left in a bytecode interpreter
(eight files, in the manner of _Crafting Interpreters_) after `weavec fix`, nine
were `owner-path` at `p->vm`; an agent's answer is to thread `vm` through 40
functions beside `p`. The same shape is in most programs with a context
struct. An agent asked to write C writes this, and it is right.

## Soundness

A _change_ of an owner is a release, a move, a replacement, or a call that may
do one. The function _follows_ a pointer when every value it is given leads,
through owners alone, to a parameter's pointee or a local; it does not follow
one loaded from a reference, one that starts at a global, or what a call
returned without saying from where.

- **(K1)** While a call runs, the word of its thread has the bit of the type of
  each block into which its caller holds a borrow that the caller uses later, or
  gives to the call, unless the rules end that borrow (its use is an error), or
  the call cannot release a block of the type by a path that no rule follows, or
  the block is marked (RFC 0058): a pointer to it was stored.
- **(K2)** A function believes that what its parameters lead to through owners is
  changed by what it does to them alone. Its caller holds, by (K1), all that
  the arguments lead to so, where it cannot show them apart.
- **(K3)** A typed release that finds a bit of its block's types in the word does
  not make the block available before a sweep has found no pointer to it.
- **(K4)** While a program function runs that may read a place that this
  function emptied, the place is null or holds a pointer to a marked block.

So (R3) reads: a block that goes back to its pool at its release has its
owner's link and borrows the rules end, in every frame of the thread. For each
frame, the call it waits for is the only one that may release something, and
the word says what the frame borrows. No frame relies on another to know its
locals, and none relies on the callee.

An owner may be _moved_ out of what a caller borrows from and released by a later
call. The borrow is still not followed, and is held for that call too.

### What it rests on

RFC 0058's assumptions, and two. Code that is not safe is trusted to keep the
owners as their annotations say (Y-A1), and does not hold a borrow across a
call of safe code that changes its owner. And a thread's borrows are its own:
a program whose threads change what others borrow without a lock has a data
race, which Safe C does not find (Safe C++ rejects it, RFC 0046).
Code that switches stacks itself (`swapcontext`, a coroutine library in
assembly) is not safe code, and must not switch away from a safe function that
borrows and back into another that does; the words are the thread's, not the
stack's.

### What is not caught

A stale borrow of this kind is not reported by the fast build; it reads zeros
from its own block. The checked build stops at the access, as before.

A struct whose block is passed as a pointer to its first member, that member
having no pointer in it, converted to `void *` and then back to that type, is
taken for what the last conversion says (amendment 3).

## Design

### 1. What a call may change

For a type `T`, _owned below_ `T` are the types of the blocks that owners in a
`T` lead to, through owners alone, with every type those hold by value.
_Reached beyond_ `T` are the types owned below what the reference members of `T`
lead to, through any number of links. `const` on a pointee ends the first and
not the second. A `void *` or an incomplete type that the program defines
elsewhere reaches _any_ type; a type of a system header reaches none.

A call's changes are, for each argument whose parameter does not point to
`const`, what is owned below it: _followed_ when the argument is, or else not.
What is reached beyond its parameters is never followed. The body of a function
of the same file says more precisely what it changes in both ways, by itself and
by what it calls; a pointer parameter that it stores counts as changed. A call
through a pointer to a function is judged by its arguments. The library changes
what its rows say, and what the arguments beside a callback reach.

### 2. Types as bits

Each type has one bit of 64, from its name: `struct user`, `struct user *`,
`int32`, `char`. Units agree on it without knowing one another. Two types that
share a bit cost a release its speed, and nothing else. A `void *` borrows every
type.

The bits a _borrow_ needs are few: the type of what it points to, and, for an
argument, those of the blocks owned below it. The bits a _release_ is compared
with are many: each type its block holds by value, at any depth. So a pointer to
`user.name` (`char`) is seen by the release of a `struct user`, and a pointer to
a `struct user` is not seen by the release of a `struct item`, although both hold
an `int`. The record of a typed allocation (`__weavec_rt_type`) carries the
second set (`holds`), and its pool keeps it.

### 3. What a call holds

For each call of the program, and each library call that releases, the checker
takes the pointers borrowed across it: locals and parameters read afterwards,
pointer operands computed before it in the same full expression, and the call's
own arguments. A pointer that was loaded from a member, an element or a global
that is not an owner needs nothing for itself: its block was marked when the
pointer was stored there. What that block owns has no mark, so an argument of
this kind counts for what is below it.

The borrow's bits are then taken together with those of what the call may
release by a path the rules do not follow (§1): the types reached beyond any
argument; and, when the borrow is not followed or the argument is not, the types
owned below the argument. An argument is not compared with itself: what a callee
does through it, the callee sees to. If nothing is left, the call is as it was.

A change below a parameter that points to `const`, through a pointer that a
finder returned without it, is one no caller expects. The types that it releases
are held at the change itself. (Such a change is an error since amendment 118 of
RFC 0043.)

### 4. The word

`__weavec_rt_held` is a thread-local pair of words of the runtime. `types` holds
against any release. `globals` holds against what a global leads to: a borrow
that may be into a global is put there when the callee may change one, and
the release takes of it only what the program's mutable globals reach. A program
without such globals never slows down for it.

A unit often names a struct that another defines (`struct store;`). What it owns
and refers to is not known where the call is compiled. The defining unit says it
when the program starts (`__weavec_rt_add_leads`), in a table with an entry for
each bit, and the call reads the entry. A struct that owns one that is opaque to
its own unit is completed there.

The release's test is on its short path: the two words are loaded and compared
with zero. Only if one is not zero does it read the pool's set. Another thread's
word is not read (_What it rests on_). `WEAVEC_RT_STATS=1` counts the releases
that waited, and `-mllvm -weavec-print-held` prints what each call holds.

A call that does not return (`longjmp`, in code that is not safe) leaves its bits
set, which costs speed and nothing else.

### 5. Places that gave their block up

`free(b->text); log_line(l); b->text = NULL;`: between the release and the
assignment, `log_line` may read `b->text` by a path of its own. The dataflow of
RFC 0043 knows the place as moved out, and what moved it, when a program
function is called, and when an owner of its type is read by a path that is not
followed. That move is then one that leaves no pointer to a block in use:

- a call that is a statement, and is given the place by its name
  (`free(b->text);`, `item_free(a[i]);`), is followed by a store of null to the
  place;
- otherwise (`u = b->text; free(u);`, a call whose result is used) the block is
  marked before the move.

A mark and not a bit: the pointer left behind may be taken by the callee and
kept, which outlasts the call. A function of the same file that reads no
pointer to the type, nor calls anything unknown, needs neither.

A parameter that owns its block is such a place too: its caller's still holds
the pointer while the function goes on after the release. So the function that
releases looks to itself, and no caller needs to know what it calls.

A later call matters only if it may read an owner of that type: through what
its parameters lead to, but for what an owner it is given owns, or in a global
that it or its callees name. A recursive `tree_free` has none, and stores
nothing. An owner moved out of a struct as a whole (`*a = *b;`) names no
pointer: a call before `*b` is assigned is `owner-slot`. A local struct whose
address was only lent to calls that are over (`set_text(&s, "a"); push(l, s);
print(l);`) is read by nobody else, and needs nothing;
one whose address, or that of a member, was kept is such a place
(`test/Safe/ownership-lent-struct.c`).

### 6. `owner-path`

A change through a reference, a global or an unknown result is accepted. The
rules about the owner's value stay as they are: a place that is not named is
assigned by the next statement (`owner-slot`), what is assigned over must
be null or released (`owner-leak`). Changing owners through a pointer to `const`
stays an error; it is what lets a caller keep its borrows. The `const` is of what
the pointer points to and owns, not of what that refers to: with `const struct
ctx *c`, `reset(c->t)` is a change through a reference.

### 7. The checked and the guarded build

Every release goes through the quarantine there. None of this is generated.

### 8. Safe C++

Rules end C++'s borrows by what a call may reach, and changes through references
and globals stay errors there. A C++ unit holds nothing and its releases look at
the word as C's do. One that has functions with C linkage says of its globals and
its structs that they lead to any type.

## Alternatives

- **Reject the four programs.** Every borrow loaded through a reference would
  end at every call that takes an owner of its type. Correct code has many.
- **Quarantine every release in a program that has an unfollowed change.** One
  line of code turned 1.0 into up to 2.1 times Clang on allocating programs
  (RFC 0058's table).
- **Mark the blocks of the borrows before the call**, and turn reuse off for
  good when a borrowed global is changed. This was built first. A mark stays
  with its block for life, and one borrow in a loop marks every block it visits:
  nearly every release of three programs in four waited for a sweep, and the
  interpreter of the motivation ran 1.54 times as long. A bit that is put back
  when the call returns costs those programs nothing.
- **Count borrows in the block**, as `Rc` does. Each borrow would pay, and C's
  borrows have no end the compiler can hook but their last use.

## Implementation amendments

1. **What a call only borrows did not move (§5).** An owner that is read out
   from below a pointer to `const` is marked before it is given away, since no
   caller expects it. `show(b->items[i])` was taken for such a move, because an
   element's type has no `const` of its own there, and a tree that was printed
   once had all its nodes released through the quarantine. An argument whose
   parameter is not an owner, by the function's declaration or the table's row,
   is not given away. Test `test/Guards/ir-refs.c`.
2. **A local that gave its block away (§1, §3).** `last = list->prev; last->next
   = n; nodes_free(list); … n->value`. `n` is a local that was the block's only
   owner, so that what other calls release was not compared with it, and once
   the block is below `last`, a reference, no rule follows it either: `n` read
   the next node that was made. A local that is read after its block was stored
   in an owner that is reached through a reference, or was given to a function
   that keeps it (its body in the file stores it, or its declaration says
   `WEAVEC_ESCAPES`; the use of what any other function took is `owner-moved`),
   and every local that points into that block, is a borrow that no rule
   follows, and the types it leads to are held while a call runs that may
   release them. Test `test/Guards/changes-stored.c`.
3. **A context that is converted back (§1).** `struct store *s = context;` was a
   borrow of a block of any type, since a `void *` says nothing, so that every
   release below a callback waited for a sweep. The conversion is checked when
   the program runs (RFC 0054): an object of the type is there. The borrow is
   one of the block of a type that the struct may be in, or, where the struct
   has no pointer in it, also of bytes.
4. **What a kept reference may change (§1).** A call `show(v, &mine)` may keep
   `mine`, or what it owns, in a member of `*v`, so that a later release through
   `v` may be of what the function borrows from `mine`. A reference to an object
   with no pointer in it (`const char *`) leads to no owner, and no longer
   counts. With both, a server that built its answers as trees through a
   callback held 42 blocks in place of 2.7 million. Test
   `test/Guards/changes-context.c`.
5. **A part of a larger object (§1, §3).** What a pointer to a struct points to
   may be a part of a larger struct: `struct shape *` of a `struct circle` that
   begins with one. `free(holder->shape)` then releases the circle, and a
   pointer to the circle's center was neither rejected nor held, since no shape
   holds a point. It read the next circle. A function given a `struct node *`
   that frees what the larger struct owns had the same gap.

   A file now knows, for each struct, which larger ones it may be a part of
   (`WholeObjects` in `SafeTypes.cpp`): those between which the file converts
   pointers, in either direction, directly, by `container_of`, or through
   `void *`. Where only another file converts, its accessor says so: a function
   that returns a `struct point *` from a `struct shape *` declared
   `WEAVEC_LIFETIMEBOUND`, though no shape leads to a point, says that a shape's
   block may hold one. Every question that a type answers asks for the larger
   structs too: what a release ends (RFC 0043, amendment 139), what an argument
   owns, what a call may change, and what is held. Tests
   `test/Safe/borrowed-from-derived.c`, `test/Guards/changes-derived.c`. Safe
   C++ has a rule instead (RFC 0053, amendment 112).
6. **From a part to the whole (§3).** `table_clear(&heap->table)` may find the
   heap with `container_of` and free what another member owns. Its caller had
   no reason to hold a pointer from that member, in another file or in its own.
   The function that goes from the part to the whole is the one that knows. So
   what it releases below such a pointer waits for a sweep, whoever borrows it,
   as what it releases below a pointer to `const` does. Not so where it was
   given the part as an owner (`WEAVEC_OWNED`): then the caller gave the whole
   away with it.

   One way is left: a pointer to the first member that is passed as a `void *`
   and converted to the whole. Test `test/Guards/changes-widened.c`.
7. **The thread's word has no guard.** The passes put none on an access to the
   word of held types (section 4), but did not know it through the intrinsic
   that gives a thread its copy, so that each call that holds something tested
   the shadow of the runtime's own memory twice.
8. **Every call that releases what was borrowed.** (2026-12-29) Where a function
   reads a borrow through one pointer and releases the block of another that may
   be the same object (`free(w->at); w->at = make(10);`, with `const int *q =
   v->at` read before), the block is held for the call that releases it. It was
   not if the function had marked the call before for another reason: the marks
   were put in the order in which the calls were found, and the release was
   looked for once more after the code of the call had changed. The releases are
   found before any mark is put. Tests: `test/Guards/changes-two-elements.c`.
9. **A block that is given (§3).** A call was held for what its arguments lead
   to beside each other: in `input(host, packet);`, `packet`, an owner, may be
   released, `host` came from a function and leads to a queue of packets, so the
   type was held, and the release of each packet went through the quarantine
   (114 ns for each in the trial that found it, where the C library takes 15). A
   block that is given has one owner, which is the argument: what `host` owns
   has others, unless `host` is, or is in, what the packet owns. So the types
   that an argument owns are held against a block that is given only where that
   may own the argument's object, by the types.
10. **What holds more than it needs to (§2, §3).** The same trial's transfer of
    1 GB sent every one of its 6.5 million releases of a packet, its bytes or a
    segment through the quarantine, for several reasons. An owner that is given
    up, or a struct with owners that is, is held for nothing itself: no one else
    owns it, and the callee borrows it from its own parameter. An owner that was
    given to a parameter that keeps it does not make every other call of the
    function a change of what it points to; only what reads it afterwards is
    held, as amendment 2 says. What an argument that points to an aliased struct
    (RFC 0068) owns is not held by its caller, for a function that borrows it
    holds it itself, and neither is the object, which always waits. A pointer
    into a struct that a file only names may be into an aliased one, so a borrow
    through it is held by the function that has it. And the bits of numbers, of
    pointers and of structs are apart now: `struct pbuf` had shared one with
    `int`, which is in most blocks. The transfer went from 6.46 million releases
    that a caller might see to 10, and from 344 to 446 MB/s. Tests
    `test/Guards/changes-given.c`, `changes-kinds.c`.
11. **The place of a call's argument, after the call (§5).** `revoke(acl,
    acl->roles[acl->n - 1]->name);` lends a member that owns to a function which
    takes that element out of the table. The mark that could empty the member
    after the call names the place a second time, and with `n` changed that was
    another element, or, for the last one, none: the program, which is right,
    was stopped with `pointer-out-of-bounds`. Where nothing has to be emptied,
    what computes the place again is taken out, with the marks and the
    annotations on the way, and before anything reads it (`dropEmptied` in
    `lib/Frontend/GuardChanges.cpp`); it was meant to be before, and the
    annotation of each member that owns kept it. Where a place is emptied, the
    rules know it by a name that the call leaves: an element of a table that is
    given up is an error (`owner-slot`). Test `test/Guards/place-after-call.c`.

## Gates

- **G1** The programs of the summary, and one for each clause of (K1) to (K4),
  read their own blocks in the fast build (`test/cases/refs/`,
  `test/Guards/`).
- **G2** The interpreter converts with `weavec fix` alone, with no error left.
- **G3** Programs cost no more than before.

## Measured gates

- **G1** holds: `test/Guards/changes-*.c`; `changes-paths.c` has 27 paths over two
  files, each with a program that read another object before.
- **G2** holds: `test/Convert/bytecode-vm.test` (33 errors, none after the fixer).
- **G3**, the best of seven runs in seconds, before this RFC and after:

  | Program                            | Before | After | Releases that waited |
  | ---------------------------------- | ------ | ----- | -------------------- |
  | Bytecode interpreter (eight files) | 2.73   | 2.88  | 0                    |
  | Key-value store with transactions  | 0.474  | 0.465 | 0                    |
  | Expression parser and evaluator    | 0.980  | 0.980 | 0                    |
  | Trees made and freed               | 0.303  | 0.304 | 0                    |

  The interpreter's 5% is the words around the calls of its dispatch loop.
