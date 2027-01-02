# RFC 0064: Blocks with several owners

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-25
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Amends [RFC 0043](0043-ownership.md) §2 and
  §3 (an owner may be one of several, each with a share of the block; a struct
  passed by value may be lent), [RFC 0061](0061-owners-from-uses.md) (the fixer
  writes both), and [RFC 0040](0040-actionable-reports.md) (a report kind).

## Summary

C programs count references by hand, and Safe C had no way to say so: an owner
was the only one. Now a member that counts is declared to:

```c
struct obj {
  int WEAVEC_REFCOUNT refs;
  char *WEAVEC_OWNED name;
};

struct obj *WEAVEC_OWNED obj_ref(struct obj *o) {
  o->refs++;                 /* one more share of the block … */
  return o;                  /* … which the result takes */
}

void obj_unref(struct obj *WEAVEC_OWNED o) {
  if (--o->refs == 0) {      /* the share is given up; if it was the last, */
    free(o->name);           /* `o` owns the whole block */
    free(o);
  }
}
```

A `WEAVEC_OWNED` pointer to such a struct is a *share*. The callers see nothing
new: a share is moved, lost, or used after it was given up exactly as an owner
is, and a leak or a use after `obj_unref` is an error when the program compiles.
What is new is inside the two functions that count, and they are checked as they
are commonly written.

And a struct passed by value may be lent, `void show(struct value
WEAVEC_BORROWED v)`: the callee reads it and the caller keeps its owners.

## Motivation

Reference counts are how C shares a block: interpreters, object systems, caches,
buffers, connections. A program that has one could not be made safe. `weavec
fix` made it worse: it wrote `WEAVEC_OWNED` on the parameter of `obj_ref` too,
since the function returns it, and every later use of the caller's pointer was a
use after a move. What was left was `WEAVEC_GUARDED` on the functions that
count, and no check of who holds a share, where the bugs are: a share that
nobody gives up (a leak), one given up twice (a use after free, much later and
elsewhere), and a pointer kept without one.

Rust has `Rc` and `Arc`, C++ has `std::shared_ptr`, which Safe C++ knows. A
model that writes C writes the count by hand, correctly most of the time, and
needs to be told where not.

Passing a struct by value moves its owners, which is right for `push(vm, v)`
and wrong for `show(v)`. An interpreter's tagged `struct value` is passed both
ways in every file.

## Soundness

- **Bugs caught.** When the program compiles: a pointer to a counted block
  stored in an owner, returned as one or given to a function that takes one,
  with no share counted for it; a share counted that nothing holds; a use after
  the share was given up; a share given up twice, or by a function that has
  none; a decrement whose result is not tested (the last share would leak); a
  block released through a share that may not be the last; a new block given
  away before its count is set; and any other write of the count. When it runs:
  a release while the count says that others hold shares (`owner-count`).
- **Bugs deliberately not caught.** A cycle of shares, which leaks, as with
  `Rc`. A count that starts at another number than one. A count that is not
  atomic and that two threads change.
- **Accepted false traps.** `owner-count` stops a program that releases a block
  directly while its count is above one. A program that does so on purpose, at
  exit for example, sets the count first.
- **Assumptions.** Those of RFC 0043: code that is not safe keeps the count.
  And a count does not wrap around: that needs as many live shares as the type
  has values.

As everywhere, memory safety does not rest on this. A share that dangles reaches
memory of its own type ([RFC 0045](0045-type-stable-memory.md)); an owner's
link, which leaves no mark ([RFC 0058](0058-no-reuse-while-referenced.md) §4),
is exempt because of the rules, and a share is too, for the same reason.

## Detailed design

### 1. The count

`WEAVEC_REFCOUNT` is written on a member of a struct, of an integer type (or an
atomic one) that is no bit-field. A struct has one at most, its own or that of
a struct inside it (`struct str { struct header h; … }`, counted by
`s->h.refs`). Anything else is `bad-annotation`. In C++ it says nothing.

### 2. Shares

A **counted** struct is one with a count. An owner of a counted struct is a
**share**. Below, `p` is any expression that names a pointer to one: a
variable, `h->obj`, `v[i]`.

**One more.** `p->refs++`, `++p->refs`, `p->refs += n` with a constant `n`,
`p->refs = p->refs + 1`, `atomic_fetch_add(&p->refs, n)` and its relatives count
shares of `p`. `p` is borrowed for it, or a share itself, and stays what it is.
Each share counted is then taken by an owner that is given `p`: an assignment to
one, a `return` where the function returns one, an argument for a parameter that
is one, an initializer. Such an assignment may come first (`h->obj = o;
o->refs++;`, or `h->obj->refs++;`), with nothing but assignments between the
two. A share that no owner takes before `p` is another pointer, or before the
function returns, is `owner-count`.

Where `p` is null no share is needed: `if (o) o->refs++; return o;`.

**One less.** `--p->refs`, `p->refs--`, `p->refs -= 1` and
`atomic_fetch_sub(&p->refs, 1)` give up the share that `p` is, which must be
one (`owner-source`). If the count is now zero, `p` owns the block, which is
whole; if not, `p` is moved. The function finds out by a test of the result, or
of `p->refs` right after it (unless the count is atomic: another thread may have
changed it). A test before it is one too: after `if (p->refs == 1)`, `p` is the
last share, and in the other branch a decrement moves `p` without a test.

**The whole.** `free` and the library's other releases take a whole block
(`owner-count`). That is one the function has allocated and not given away, one
whose count it found to be zero, or one, and what a parameter was given: a
function that only destroys, `obj_destroy(o)`, is called by the one that counted
to zero. Where the function has not tested it, the count is compared when the
program runs, and more than one stops it: `owner-count`.

**A new one.** The count of a block that the function allocated is set before
the block is given away: to a constant that is not zero, by an assignment of the
whole struct, or by a function that is given the block (`owner-count`).

**No other write.** The count's address is taken only by the atomic operations,
and what is assigned to it is a constant (`owner-count`).

### 3. A function that only counts

`void obj_incref(struct obj *o) { o->refs++; }` leaves the share to its caller.
A `static` function needs nothing: callers see its body. Another says it,

```c
void obj_incref(struct obj *WEAVEC_SHARES o);
```

and a call of it is `o->refs++` to its caller. A function returns one share of
each such parameter on every path (`owner-count`). `WEAVEC_SHARES` elsewhere, or
of a type that is known not to be counted, is `bad-annotation`.

### 4. A struct lent by value

`WEAVEC_BORROWED` on a parameter that is a struct with owners: the call moves
nothing. In the body, the parameter's owners are references: they may be read,
and counted (`v.as.text->refs++; return v;` returns a share of each), not
released or moved. The caller goes on with the struct after the call.

### 5. The fixer

- A release of `p` under a test of a decrement of `p->m`, or of `p->m` against
  one: `m` is `WEAVEC_REFCOUNT` (certain).
- What gives a share up is `WEAVEC_OWNED`, by the evidence that RFC 0061 has for
  what is released.
- A function that returns a share it counted returns `WEAVEC_OWNED` (certain);
  one that leaves it, `WEAVEC_SHARES` (certain).
- A pointer stored in an owner without a share is a choice: `p->refs++;`, or
  the unit's function that counts and returns it.
- A by-value parameter whose owners the body leaves alone is `WEAVEC_BORROWED`
  (likely) where a caller goes on using what it passed.

## Rejected-correct-code budget

A corpus of counted types as they are written: a count in an embedded header, in
a macro (`INCREF(v)`), atomics, `if (o->refs == 1) … else o->refs--`, and a
vtable's destructor. Each is a test. What is rejected on purpose: a scheme in
which a new block has no share yet (a count from zero), and a share passed
through a `void *`.

## Alternatives

**Find the count without a declaration.** The pattern is recognizable, and the
fixer does recognize it. But what a struct's owners mean would then depend on
the body of a function in another file.

**An annotation for the two functions** (`WEAVEC_RETAIN`, `WEAVEC_RELEASE`), as
Clang's static analyzer has. Nothing would check their bodies, and a count that
a function changes in place (`o->refs++; list[i] = o;`), which is common, would
have no form.

**Count at run time.** The runtime could keep the count itself. It would be a
different program.

## Gates

- **G1.** The corpus of the section above: accepted where it is right, each
  mutation (a share too few, one too many, a test missing, a use after) rejected
  with this RFC's errors.
- **G2.** `weavec fix` alone converts an object system in the usual style, and a
  bytecode interpreter with counted strings in tagged values.
- **G3.** No change in code generated for functions that count, but for the
  comparison of §2 where a release was not tested.

## Implementation amendments

1. **A `switch` on the tag.** §4's `retain(v)` is often a `switch (v.type)`. A
   `case` label now says which members of the tagged unions hold nothing, as a
   comparison of the tag does ([RFC 0054](0054-one-of-several-types.md)), and
   so does `default`, or the way past the `switch`, of the labels it is not.
   Test `test/Safe/tagged-switch.c`.
2. **Where a function may keep what it is given.** A parameter that points to a
   counted struct, not to `const`, may be stored in an owner after a share was
   counted, so its callers treat it as one that may be kept
   (`WEAVEC_ESCAPES`), with nothing written. No error says so: what a function
   does with the pointer without a share is `owner-source`.
3. **A macro is one statement.** `DECREF(a->obj);`, of `do { if (--(o)->refs ==
   0) obj_free(o); } while (0)`, gives up what `a->obj` holds. The place is
   assigned after the whole of it, not inside the macro, and errors name the
   share by the macro's call.
4. **A share under its own test.** `if (--a[i]->refs == 0) free(a[i]);`, of an
   element that no rule follows by name, is a release of the last share where
   the branch is that of the same place's decrement.
5. **One undeclared count, one cause.** While a struct's count is not declared,
   everything wrong with its owners follows from that. Any fix about a pointer
   to such a struct is first `WEAVEC_REFCOUNT` on the member, alone in its
   round. Then a place whose share is given up is an owner; and what holds a
   block that a function makes and returns, and gives none up, is a reference:
   a table of interned strings stays one.
6. **The missing share is not written.** The note names the unit's function
   that counts and returns one (`count a share of it: 'obj_ref(o)'`), or the
   increment. Which is meant, that or an owner that is given away, is the
   program's to say.
7. **The comparison when the program runs** is made at the library's releases
   and at functions whose parameter is a `void *WEAVEC_OWNED`, of a local or a
   parameter. Of another function that takes the struct, the body makes it.
8. **What starts with one.** The number of a trie node's children, or of the
   steps that a task has left, is made one less and leads to a `free` when it is
   zero, too. The fixer takes a member for a count only if nothing else than one
   is assigned to it, and if the unit that allocates such structs gives it one
   somewhere. Test `test/Safe/fix-counts.c`.
9. **Objects that are never released.** Interpreters and libraries give `null`,
   `true` or an interned name a count that no count reaches (`(size_t)-1`), and
   test for it before each step: `if (v->refs != IMMORTAL && --v->refs == 0)`.
   Where a test says that the count is negative, or at least 32,767, the pointer
   owns nothing that must be given up, and needs no share to be stored in an
   owner. An object with static storage whose initializer gives it such a count
   may be stored in an owner by its address. The fixer does not take such a
   first value for another meaning of the member, and it follows a release
   through a pointer to a function (`static void (*do_free)(void *) = free;`).
   Tests `test/Safe/shares-immortal.c`, `test/Convert/counted-immortal.c`.
10. **The count in a base.** A function that is given `&r->base` may set the
    count of `r`'s block. And a pointer to a counted object that a lookup
    returned does not point into what the lookup was given, unless that may have
    such an object inside it, or in its bytes: a function that counts it and returns it
    (`obj_ref(get(list, 0))`) keeps nothing of `list`. Test
    `test/Safe/shares-in-base.c`.

11. **What was given up is still there for a moment.** `bool last = --p->refs ==
    0; pthread_mutex_unlock(&p->lock); if (last) free(p);` looks at `p` after
    its share was given up, and is right: nothing has run that could give up
    another. So a member that owns nothing may be read or written, and a lock
    given back, until a function of the program runs, a block is released, or a
    lock is given back, after which another thread may take the last share. A
    count that is `_Atomic` says nothing of the next moment. What the test found
    may be kept in a local (`last`, `left`). `weavec fix` finds a count that is
    tested through a local too.
12. **A local that finds an object and counts a share of it (§3).** `struct
    page *p = c->first; if (!p) return NULL; p->refs++; return p;`, the getter
    that every such program has, was two errors: `return p` made `p` a local
    that takes the block out of `c->first` (RFC 0043 amendment 34). (Without the
    test, the count was taken to be for `p` itself.) A local whose every give is
    of a share that the function counted, before it or in the same number, only
    borrows (`givesCounted`). Test `test/Safe/shares-found.c`.
13. **A share outlives the lock under which it was counted (§3; RFC 0067 §3).**
    `lock; c = current; c->refs++; unlock; return c;` was an error at the last
    line: `c` had been read under the lock, which was given back. A share that
    is counted there keeps the block. It does so until the share is given up or
    away, and only on the paths that counted it. Test
    `test/Safe/shares-under-lock.c`.
14. **What a count is told.** A function that stores a pointer to a counted
    block that it does not own, in a parameter whose declaration says nothing,
    gives two errors: that the pointer is kept (`escape`), and that no share was
    taken. The first is left out where the second says how to write both.
15. **Helpers that count** (§2, §3). Few programs write `if (--o->refs == 0)` at
    each release: jq has `if (refcnt_dec(v.u.ptr))`, others have a `kref`, a
    struct of its own inside each object. A function whose body only gives up
    the share that its parameter is, and returns a test of what is left
    (`c->n--; return c->n == 0;`, `return --c->n;`, `if (--c->n > 0) return
    false; return true;`), says with its result whether that was the last: its
    parameter is `WEAVEC_OWNED_IF(return == 0)` (RFC 0063), or the condition
    that fits, which is the fix of its error, a likely one. Where the result
    says so, the caller has the whole block, as under `if (--o->refs == 0)`, in
    a local, a member or an element. What such a function, or one that counts a
    share for its caller, is given may be the address of a part of the object
    with the count in it: `kref_put(&c->ref)` gives up the share that `c` is. So
    may what a macro is given: in `(&l->base)->refs`, the count is `l`'s. And
    the address of the first part of what an owner points to is the block itself
    for a parameter that owns too, as it was for a local (RFC 0043, amendment
    44).

    `weavec fix` reads these helpers: a count that is tested through one is
    found as one tested in place is, a function that counts through one and
    returns its parameter returns a share, and a struct passed by value, which a
    function copies with one share more (`val copy(val v) { if (v.kind == STR)
    retain(v.u.ptr); return v; }`), is lent to it (`WEAVEC_BORROWED`). Programs
    of each form convert with no edit by hand. Tests
    `test/Safe/shares-last-told.c`, `shares-in-a-base.c`, `shares-in-a-member.c`,
    `test/Convert/counted-by-helpers.c`, `counted-in-a-value.c`,
    `counted-by-a-member.c`, `counted-base-objects.c`.
16. **A helper that makes the block** (§2, *A new one*). `v = make(V_STR); if
    (!(v->str = strdup(s))) { free(v); return NULL; }` was `owner-count`, where
    `make` allocates a value and sets its count to one: what a function of the
    file returned was one share of several. It is the only one if every path of
    that function counted the first owner of a block it made, or returns what
    such a function does (`OwnerSummary::whole`, `sharedResult`).
17. **What is no count of owners** (§5). `if (j->left > 0) { j->left--;
    queue_add(q, j); continue; } job_free(j);` counts how often a job runs
    again, and `weavec fix` took `left` for its count of owners. A count is
    tested for what the step left: in the step's own condition, after it, or,
    before it, by a comparison with 1 or 2 (`if (o->refs > 1) { o->refs--;
    return; }`). Test `test/Driver/safe-fix-ticker.c`.

## Measured gates

| Gate | Result |
| --- | --- |
| G1 | **Pass.** `test/Safe/shares.c` has 40 functions that count in the usual ways, and no error. Each of the 26 mutations of `shares-errors.c`, the 4 of `shares-slots.c` and the 9 of `shares-lent.c` is rejected. |
| G2 | **Pass.** `weavec fix` alone converts five programs that their authors would write without it: slices of shared buffers with atomic counts, an object system with `INCREF` and `DECREF`, interned names, a dynamic language's values (28 errors before) and a bytecode machine (22), with the same output at `-O0` and `-O2` (`test/Convert/shared-buffer.c`, `counted-objects.c`, `interned-names.c`, `counted-values.c`, `counted-vm.c`). |
| G3 | **Pass.** `test/Guards/owner-count.c` pins that nothing is compared where the count was tested. |
