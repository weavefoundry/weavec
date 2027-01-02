# RFC 0061: Owners from uses

- **Status**: Accepted
- **Authors**: WeaveC maintainers
- **Created**: 2026-12-24
- **Tracking issue**: TBD
- **Supersedes / superseded by**: extends [RFC 0049](0049-errors-that-carry-their-fix.md) and [RFC 0043](0043-ownership.md)

## Summary

`weavec fix` writes the ownership annotations of Safe C. A block that is
released, returned with no other owner, or stored where nothing owns it says
which declaration is its owner, and the error that reports it now carries
`WEAVEC_OWNED` on that declaration as its fix. A function that releases what
a struct holds gets `WEAVEC_DROPS`, and a pointer that is left moved is
cleared after the release. Nothing new is believed: the rules check the
result, and the fixer takes back what they contradict.

## Motivation

In existing C, and in C a model writes from habit, nearly every first error
is about ownership. The error's note says what to write, but nothing writes
it. A 40-line file with a vector of strings, in the form every C programmer
writes it, has seven errors, and `weavec fix` changed nothing in it:

```c
struct vec { char **items; size_t count, capacity; };
struct vec *vec_new(void) { return calloc(1, sizeof(struct vec)); }
void vec_free(struct vec *v) {
  for (size_t i = 0; i < v->count; i++) free(v->items[i]);
  free(v->items);
  free(v);
}
```

Yet each answer is in the text: `free(v)` means that `vec_free` takes `v`. RFC 0049 found bounds from uses in this way and left owners out,
because its measurements began with C++. A person or an agent that converts a
library writes a few hundred of these annotations by hand, one round of
errors at a time.

## Soundness

Unchanged. An annotation is a claim that every safe function is checked
against, and a wrong one is an error somewhere, not a hole. A fix is
withdrawn when it brings an error that has no fix and names its declaration
(RFC 0049 §6). The errors that contradict an owner are the `owner-source`
ones, a value that is not an owner stored in one: they name the declaration
that says `WEAVEC_OWNED`. A leak, a use after a move or a slot that is not
cleared, which an annotation brings to light, is what the code does wrong and
does not take the annotation back.

Assigning null to a pointer whose block was just released changes no
behavior of a program that does not use the pointer again; one that does was
wrong, and now fails at null.

## Detailed design

### 1. What has a fix

| Error | Fix |
| --- | --- |
| `p` is released by `free` and is not an owner | §2, of `p` |
| `p`, or the result of `malloc`, owns a block and `f` does not return an owner | §2, of `f`'s result |
| `p` may still own its block, and was stored where it is only a reference | §2, of that place |
| `f` returns an owner and `s->m` is not one | §2, of `s->m` |
| `s->m` is an owner and `p` is not | §2, of `p` |
| `&s->m` points to an owner and the parameter does not say so | §2, of what the parameter points to |
| `s.m` may still own its block, since a call that was given `&s` | §3 |
| `s->m` is moved out and still holds the pointer; is left moved | §4 |

### 2. Where an owner is declared

The fix goes on the declarations the value comes from: a member, a
parameter, a global, or a function's result. An element's (`v->items[i]`,
`*p`) is the pointer one level in: `char *WEAVEC_OWNED *items`. The value of
a local is what the local is given, each of them if there are several.

When each of those is an owner already, the local takes the block out of
them, and the fix makes the local an owner: `struct node *WEAVEC_OWNED n =
l->head;`. A local that is also given a new block somewhere (`e = find(m,
key); … e = malloc(sizeof *e);`) is two things, and gets no fix. An element of an array that the local was given
by an allocation (`all = calloc(n, sizeof *all); all[0] = make();`) is what
the local's own declaration says: `struct entry *WEAVEC_OWNED *all`.

Each is **likely**, and its evidence is said: "its block is released here",
"it returns a block that nothing else owns", "a block with no other owner is
stored in it", "it is given to an owner here". One is **certain**: a
parameter that the function releases on every path (but where it found it
null) is taken. A parameter that some path keeps is not, since the release
can be the mistake. LZ4 1.9.4 has this one:

```c
LZ4F_errorCode_t LZ4F_readOpen(LZ4_readFile_t **lz4fRead, FILE *fp) {
  …
  if ((*lz4fRead)->srcBuf == NULL) {
    LZ4F_freeDecompressionContext((*lz4fRead)->dctxPtr);
    free(lz4fRead);     // the caller's variable, not the block
    return …;
  }
```

As an owner, `lz4fRead` leaks on every other path. Those errors name it and
have no fix, so the fix is withdrawn, and the error at the wrong release is
what is left.

A result is not proposed when the function also stores what it returns in a
place that is not a local (a `search` that adds a missing node and returns
it): the block's owner is that place.
Nor when the function only finds what it returns: it follows pointers from its
parameters or a global, changes nothing in memory and calls nothing that could
(`get_item(array, i)`), or gives back the pointer to `const` it was given. The
block has its owner where it was found, and the error at the caller that
releases it is the one to think about.

One block is often in several places: a list's `head` and `tail`, a node's
`next` and `prev`, `first = last = made`. One of them owns it, and the others
are references. Two members, globals or locals are such rivals if a function
stores one value in both, on one path, or links two objects both ways
(`a->next = b; b->prev = a;`). Of rivals, the owner is one that is annotated
already, else the one whose block is released, given to an owner or (a local's)
returned, else the one that a loop goes along (`p = p->next`) or starts from, or that has its first
element taken off (`l->head = first->next`).
The others get no fix. Where that does not tell, the fix is a choice that names
them. Two members of one type that are given a block each (`left`, `right`) are
no rivals, and both own.

A local that takes a new block from another local (`first = made`) and is
returned or released is the owner that keeps it. A parameter that is taken over
is not `WEAVEC_LIFETIMEBOUND` either: a result is not borrowed from what the
function owns.

A function given to a pointer whose type says nothing of its owners
(`list_new(free)`, with `void (*destroy)(void *data)`) is the evidence for that
type: `WEAVEC_OWNED` goes on its parameter or its result, in the member, the
parameter or the typedef that the type is written in; and where a pointer to a
function that says nothing is given to one that does (`all.free =
hooks->free_fn;`), in the declaration of the one given. The calls through the
pointer then want their arguments to be owners, as any call does. A new block
given to a parameter that keeps it (`WEAVEC_ESCAPES`) makes the parameter an
owner; one given to a parameter that does not is lost by the caller, and gets no
fix. `WEAVEC_OWNED` takes the place of a `WEAVEC_ESCAPES` that is there, and of
one proposed at the same time: a block that is taken over is also kept.

A function or a global of C is one thing in every unit, so the annotation goes
on each of its declarations: the header's, the definition's, and an `extern`
that another file writes for itself. Under a survey each unit lists where an
annotation goes in its own (`place`, in the ledger's `evidence`), and the fixer
writes them all as one fix. The same is done for `WEAVEC_ESCAPES` and
`WEAVEC_DROPS`.

None is proposed for what points to `const` and is stored in an owner: that
is a text the caller lends, and the program needs a copy. Nor for a library
function, an address, a literal or a pointer inside a block, nor for a member
or a variable that this unit also gives a string literal (`scheme =
"file://"`), which nothing can release. A local that walks a list (`p =
p->next`) and is stored in an owner is not made one itself.

### 3. `WEAVEC_DROPS`

When an owner in a struct is said to leak, and the last thing that could have
changed it is a call that was given the struct's address, the call may be the
one that releases it. The fix is `WEAVEC_DROPS` on that parameter, likely.
When the function's body is in this unit, the dataflow over it says so: no
owner below the parameter has a block at any of its exits. When it is not,
the function must return nothing, and there must be one such parameter; the
unit that has the body contradicts a wrong one, with an error that names the
parameter.

### 4. A pointer that is moved out

`free(s->name);` leaves `s->name` pointing to a dead block. The fix writes
`s->name = NULL;` on the next line, with braces if the statement is the whole
body of a loop or a branch.

The place is written as the statement that moved it writes it. Where the
statement does not say which place it is, nothing is written: a cursor
(`e->name`) is not what it started from (`head->name`).

It is certain when the block is released there, by the library or by a
function of this unit that releases what it is given on every path, and when
it goes to a local, since where it goes from there is this function's to say.
It is a *choice* when the block goes to another owner: the program may read
what is left as a reference to it, and null would change what it does.

```c
push(stack, s->top);   // choice: 's->top' may be read as a reference later
free(s->name);         // certain
```

None of it is certain where something after the move may still read the place,
in this function or in one of the program that borrows what it is reached from:
`stack = NULL;` before `stack = stack->next;` made every pop read through null.
What reads it then reads it from the local that took the block, and that is the
fix: `stack = n->next;`, certain where it is the value of one assignment with no
call before it, or where the flow knows that the local still has the block.
Otherwise clearing the place is a choice.

An owner that is moved out of a struct before the struct itself is released
or given away is cleared as a certain fix too: nothing reads it again.

### 5. What a survey reads

Under a survey (`weavec check`, `weavec fix`) the functions that are not safe
yet are checked as if they were, and so are read as safe by their callers:
what a function leaves in the owners it returns (RFC 0043 amendment 19) is
known of each function of the unit. The initializers of its globals are read as
a safe file's too, so that a file is not marked `WEAVEC_SAFE_FILE` and then found
to have errors in its tables.

### 6. When an owner is taken back

RFC 0049 §6 takes a likely fix back as soon as it brings an error that has no
fix. An owner is one link of a chain: what a parameter releases its callers
hold, and what they hold came from somewhere, so the first link brings an
error in every caller that the next round fixes. The likely fixes that make
owners are therefore judged when nothing is left to write. Each one that an
error with no fix names is taken out and the rules are run again. It stays
out if there are no more errors than with it, and goes back in if there are.
A function that releases its parameter on one path only (a reference count)
loses its owner this way; one that releases it on every path keeps it, and
the errors that are left are where the program has no owner to give.

What was written because of an owner goes with it: `*p = NULL;` after `T
*WEAVEC_OWNED e = *p;` cuts the list when `e` is a borrow again. Each such
fix records the declarations it was written for (`because` in the ledger),
and is taken out with any of them. If the rules still want it, they ask for
it in the next round.

A second release by a caller, after a call that took the owner (`if (push(v,
s) != 0) { free(s); … }`), is taken out (likely): the function that took it
releases it, whatever it returns.

### 7. Gates

- **G1** The vector above, the guide's `names.c`, a linked list, a hash map
  with chains, and a tree, each written with no annotation: `weavec fix`
  leaves no error that is not a real defect of the file.
- **G2** cJSON, lz4 and zlib: the ownership errors before and after, the
  annotations written, and those withdrawn. A sample of those kept is read
  by hand; a wrong one that the rules accepted is a bug in this RFC.
- **G3** No fix breaks a compile.

## Annotation surface

None is added.

## Diagnostics

The notes of the errors in §1 end in the fix, as RFC 0049 §4 says:

```text
v.c:31:8: error: 'v' is released by 'free' and is not an owner [weavec-safe:owner-source]
v.h:9:26: note: fix (likely): declare it 'struct vec *WEAVEC_OWNED v', and at v.c:28:27; its block is released here
```

## Drawbacks

- `weavec fix` now changes what a header says about ownership, which is a
  project's interface. It is what the header's callers have to know.
- The clearing store is one more line in destructors.

## Alternatives

- **Infer owners and write nothing.** An owner would then be a fact that no
  declaration shows, that changes with a body in another file, and that a
  reader cannot check. Rust, too, makes signatures explicit.
- **Names** (`_free`, `_destroy`, `_new`). They are right often and wrong
  silently.

## Prior art

RFC 0049's bounds from uses; Laertes and CRustS, which rewrite raw pointers
to owned ones after `c2rust`; Clang's `-Wunsafe-buffer-usage` fix-its; the
Clang Static Analyzer's `ownership_returns` and `ownership_takes`, which are
written by hand.

## Implementation amendments

1. **No fix makes a local an owner (§2).** The rules read it from what the
   function does (RFC 0043 amendments 34 and 38): a local that takes a block
   out of a place and releases it or gives it away is an owner as it is
   written. What §2 says of a local's sources still decides which place the
   fix writes on.
2. **A test of what goes with an owner.** `if (q->tail) q->tail->next = m;
   else q->head = m;` is how C appends to a list. The rules do not know that
   `q->head` is null where `q->tail` is, and nothing says it, so that the
   store is `owner-leak`. The likely fix asks the owner itself, `if
   (q->head)`: where the two disagree, the program stops at the null `tail`
   in place of losing a list. It is written where the assignment stands in the
   branch in which a condition finds another member of the same struct (or
   another variable) null, a pointer of the owner's type or a count that is
   zero (`!q->count`, `q->count > 0`).
3. **An owner that a function returns with (§1).** Where no declaration is to
   blame, the fix is the statement that releases it, before the `return` or at
   the end of the scope: with the one function declared before that takes only
   that type (`node_free(n);`), or that releases what the struct holds
   (`request_free(&r);`), and otherwise with `free`. A value that is returned
   and reads the block goes to a local first (`int result = (int)strlen(copy);
   free(copy); return result;`). The fix is likely where nothing can need the
   block later: it is a choice where it is stored in a place that does not own
   it, or is given to a function that keeps it or whose body is not in this
   file, and none is offered where the function releases its parameter on
   another path, as a counter of references does. Where a loop starts with the
   block (`for (T *e = l->head; e; …)`), the place is cleared after the loop,
   or, for a slot that the function does not name, first in its body. Where an
   assignment, or a call that starts a struct, overwrites an owner, the release
   goes before it: a choice while a local still borrows from the block. Test
   `test/Driver/safe-fix-release.c`.
4. **A member that was moved out before (§1).** `node_free` releases a node
   whose `next` may still own the rest of the list. Where every call in the file
   gives it a node whose `next` is null, by the flow of the function that calls,
   the fix is `if (n->next) abort();` before the release, which the rules read
   as proof, and which stops the program if a later caller forgets.
5. **An owner that a call emptied (§1).** `while (q.count) msg_free(pop(&q));`
   leaves `q.head` null, which no rule sees. Where an owner may still hold its
   block at a return, a scope's end, a release or an assignment, and since a
   block was last put there a function of the file was given what it is in that
   empties it, the fix is `if (q.head) abort();` before that. A function empties
   a member if it, or one it calls, assigns null to it, or goes along it (`q->head
   = n->next`) in a loop, its own or the caller's. Nothing is written inside that
   loop, where the rest may still be there, nor where the last call may have put
   a block there. The function that empties it is `WEAVEC_DROPS` instead where
   its own flow shows it. A real leak gets the release of amendment 3, and never
   with a function that frees one node of a list that may have more. Test
   `test/Driver/safe-fix-stop.c`.
6. **What a function finds below its parameter.** `struct row *r =
   table_row(t);` is a reference, and the errors about it (`owner-path`: it is
   released through, assigned through, or given to a function that changes what
   it owns) want `WEAVEC_LIFETIMEBOUND` on `t`. The fix is likely where the flow
   of `table_row` shows that each pointer it returns, other than null, is below
   `t`, itself or through another function of the file. It is no part of the
   language that a safe function infers: such a result is a borrow, which ends
   when what `t` owns changes, and a reference is not. The survey reads what
   functions return as a safe unit does (RFC 0041, amendment 24), so that
   `return entry ? entry->value : otherwise;` is no error in it alone. Test
   `test/Driver/safe-fix-found.c`.
7. **Where null is stored.** For `last = a[n - 1]; a[0] = last;` null goes into
   `a[n - 1]` after the second statement, not after the read: with one element
   both are the same one, and `root = a[0]`, read before, would lose it. An
   element of a local array that a call through a pointer takes is cleared
   with certainty where the function reads the array no more. Tests
   `test/Safe/fix-heap-swap.c`, `fix-embedded.c`.
8. **Annotations at the wrong side of a name.** `struct json *j WEAVEC_DROPS` is
   an error of Clang's that `weavec check` explains (RFC 0059, amendment 15).
   `weavec fix` moves such an annotation first, and goes on. And a statement that
   it wrote about a local (`free(copy);`) is taken out again where an error with
   no fix is about that local, as a likely annotation is. Test
   `test/Driver/safe-fix-place.c`.
9. **A slot that a loop starts from** (`for (e = m->slots[i]; e; e = next)`) is
   cleared after the loop where the rules see that nothing in the loop reads it
   or leaves the loop, and first in the loop only for a local that is declared
   an owner. Test `test/Safe/ownership-walk.c`.
10. **A block that is given up in one case only.** After `if (v->type == OBJECT)
    v->keys[n] = key;` the function leaves with `key` in the other case. The
    release goes there, `else free(key);`, if the function reads `key` no more.
    And an error about a node that has one link to its kind that owns and another
    that does not says that the node is taken out through the link that owns it.
    Tests `test/Driver/safe-fix-else.c`, `test/Safe/ownership-both-ways.c`.
11. **`const` for the functions of a table (RFC 0043 §5 rule 3).** A call
    through a function pointer may change every owner below what it is given,
    unless the pointer's type takes a pointer to `const`; the errors
    `owner-path` and `stale-borrow` at such a call now say the type to write
    and where. Where the unit shows every function that the pointer, or one it
    is copied to or from, is given, and each only reads what the parameter
    points to (it loads numbers from it, and compares, passes on as a pointer
    to `const` or to `...`, or steps the parameter by the pointers it loads),
    `const` in all those declarations is one likely fix. A function that is
    given the pointer, or one it loads, is read in turn. Nothing is proposed
    where the unit shows none, or one that is defined in another file or given
    to what the unit does not declare. (Where another unit gives the table a
    function of its own, that unit no longer compiles, and the fix is
    withdrawn, as every likely one.) Tests `test/Safe/ownership-table.c`,
    `test/Driver/safe-fix-const.c`.
12. **An element that is none any more.** Null after an owner was moved from
    an element to another owner is a choice, as something may read the element
    as a reference. It is likely where the function shows that the element is
    past the end now: it lowers or assigns a count beside the array (`y->n =
    T - 1`, `l->n--`), or releases the struct the array is in afterwards. And
    `return s->items[--s->n];` has a fix: the element in a local, `taken`,
    null (or `(struct T){0}`) in its place, and `return taken;`.
13. **A call that takes a block, among other tests.** In `if (!k || !v ||
    !put(s, k, v)) { free(k); free(v); return -1; }` the releases are right
    where the call was not made, and a second release where it failed, once
    `put` takes both whatever it returns (amendment 6). The fix gives the call
    an `if` of its own after the other tests, with the same block without
    those releases. Where the owner is null on every path without the call
    (`if (!k || !put(s, k)) { free(k); … }`), its release is removed.
14. **An owner through `?:`.** `x = c ? a : b;`, `T *x = c ? a : b;` and
    `return c ? a : b;` are written with an `if` (certain), as the note of
    `owner-source` asks.
15. **A member that may own a block already.** `s->name = strdup(t);` in a
    function that is given `s`: `free(s->name);` before it, for a member whose
    block holds no struct (a link may have another owner by then). It is
    likely where the function read a member of the struct before, which was
    therefore initialized, and a choice otherwise. Tests of 12 to 15:
    `test/Driver/safe-fix-elements.c`.
16. **Rivals behind calls (§2).** `c->buckets[b] = e; put_first(c, e);`, where
    `put_first` is a function of the file that stores its parameter, makes
    `buckets` and the member it stores in rivals, as two stores in one function
    do. And the member along which the program releases a chain is the one that
    the loop steps by, `next = e->next; free(e); e = next;`. An entry that is
    then returned from a lookup is not an owner because the list took it back:
    the parameter of `put_first` is. Test `test/Safe/fix-rivals-calls.c`.
17. **A function that returns a link** gets `WEAVEC_OWNED` on what is there and
    `WEAVEC_LIFETIMEBOUND` on what it is below (RFC 0043 amendment 90). Test
    `test/Driver/safe-fix-link.c`.
18. **`WEAVEC_DROPS` through another function.** A parameter that has it, and
    whose owners the function leaves to a function of another file to release,
    asks for `WEAVEC_DROPS` on that function's parameter too; the first was
    withdrawn before. Test `test/Driver/safe-fix-drops.c`.
19. **RFC 0062, and what a program in eight files taught.** Amendment 6 asked for
    `WEAVEC_LIFETIMEBOUND` at errors that RFC 0062 took away, and is gone with
    them. `free_values(&c->constants); chunk_init(c);`, where `free_values` is a
    function of another file, asks for `WEAVEC_DROPS` on its parameter, as a
    `return` after it does. A fix is blamed for an error by a name the error
    quotes only if no fix wrote what the error is about: `Parser::chunk` was
    withdrawn for an error about the parameter `chunk` of another function. Test
    `test/Convert/bytecode-vm.test`.
20. **A fix that rests on what another file shows.** `append(parent, b);
    return b;` wants `WEAVEC_OWNED WEAVEC_ESCAPES` on `append`'s parameter
    (RFC 0043 amendment 100), if its body keeps the block below `parent`,
    which only the file that defines it can say. Each unit reports such facts
    of the functions it defines in its ledger (`evidence`, level `fact`), and
    a choice may name the facts it rests on (`rests`). The fixer writes it, as
    likely, when a unit of the project reports all of them, with that file as
    its evidence; where none does (the file is not in the project, or changed
    since), it stays a choice. Test `test/Driver/safe-fix-kept.c`.
21. **An owner's result that is none.** In the same program, the function that
    returns `b` was given `WEAVEC_OWNED` on its result in the round before,
    when `append` did not take the block yet. The error of the `return` (given
    up again) names the function now, so that the annotation is judged as any
    owner is (§6) and taken out.
22. **A release after a call of another file's function.** `free(bytes);`
    before a `return` is likely if nothing may keep the block (§3), and a
    function that only a prototype shows may: its declaration says so
    (`WEAVEC_ESCAPES`, `WEAVEC_OWNED`) only once `weavec fix` has written it.
    A unit reports the fact `checked` of a function in which the rules have
    nothing to say but leaks; the release rests on it for each such function
    that the block was given to. It is written last, when no other fix is
    left: until then, what the function needs may not be on its declaration.
23. **Null after a call that took the block, for one that fills it again.**
    `archive_close(a); … archive_open(&a, …);`: `a = NULL;` after the first,
    if nothing reads `a` between.
24. **A member released with its struct.** `free(w);` where `w->out.data` may
    own a block since a known place, and nothing else was given it:
    `buffer_free(&w->out);` before it, where a function of the program
    releases what such a member owns (`WEAVEC_DROPS`), or `free(w->name);`.
25. **A member moved out before a call that initializes its struct.** `*bytes
    = w->out.data; buffer_init(&w->out);`: `w->out.data = NULL;` between, if
    the file that defines `buffer_init` reports that it reads nothing there
    (the fact `initializes`: RFC 0043 amendment 25).
26. **`WEAVEC_WHEN` on one more member.** Where the file that wrote
    `WEAVEC_TAGGED_BY` does not read a member, one that reads it under a test
    of the tag writes its `WEAVEC_WHEN`.
27. **Whether a struct's members were initialized.** `free(st->table);
    st->table = next(p);` is likely only if `st->table` holds null or a
    block. It does in a function that read it before; now also where every
    unit makes the objects of the struct's type zeroed or with a value
    (`calloc`, `= {0}`, `memset`, an assignment of the whole): a unit reports
    `zeroed` for such an object's type and those of its members, and `raw` for
    another object, and one `raw` leaves the choice.
28. **An owner assigned inside a condition.** `if (!(st->name = next(p)))
    return -1;`: `free(st->name); st->name = NULL;` before the statement: null
    where a test before the assignment ends the statement.
29. **An owner given beside what holds it.** `parse(&ps, ps.doc->root)` is
    `call-alias`: `parse` could release the tree through `ps`. Where its body,
    and those it gives `ps->doc` to, never name `root`, it is taken out for
    the call: `struct block *root = ps.doc->root; ps.doc->root = NULL;
    parse(&ps, root); ps.doc->root = root;`. A function of another file is
    asked by the fact `untouched` (of its parameter and member); since its
    declaration does not say it, `if (ps.doc->root) abort();` stands before
    the owner is put back.
30. **A call that puts a block over what a member holds.** `set_name(r, s);`,
    where `set_name` assigns `r->name` with no look at it:
    `free(r->name); r->name = NULL;` before the call, likely where a block is
    known to have been put there, or by the facts of 27.

    Tests of 22 to 30: `test/Driver/safe-fix-other-files.c`,
    `test/Driver/safe-fix-inside.c`, and the programs in `test/Convert/`.

31. **A function that fills what it empties.** `ensure(p, n)` grows `p->buffer`
    and, where it cannot, frees it and leaves null in it. That was read as a
    function that empties the member, so that the fixer wrote `if (p.buffer)
    abort();` before each call that prints: a program that stops on its first
    character. A function that also puts a block in the member does not empty
    it, and no such stop is written before a statement that reads the member or
    calls what empties it. And a stop, a release or a clearing after which the
    rules ask for the same text again, right behind it, ended nothing: it is
    withdrawn (`again` in the log) and not written eleven times over. Test
    `test/Driver/safe-fix-buffer.c`.
32. **A step that empties its own link.** For `a = a->next;`, where the node
    was given away and its link still owns the rest, the fix wrote `a->next =
    NULL;` behind the step, where `a` is the next node: the list lost its
    tail. It now reads the link first: `struct node *next = a->next; a->next =
    NULL; a = next;`. Test `test/Safe/fix-step.c`.
33. **A release goes with every owner it rests on (§6).** `struct out o = {
    buffer, n, 1 };` in a function whose parameter `buffer` was written an
    owner: the next round wrote `free(o.buffer);`, and when the parameter was
    withdrawn, for a caller that gives it an array, the release stayed, and
    freed the array. A release the fixer writes names, beside the variable,
    its member and each owner given to it; it is taken out with any of them.
    Test `test/Driver/safe-fix-lent.c`.
34. **And with every owner that a result was (§6).** Until `push(&e->undo,
    made)` is known to take `made`, a function that then returns it seems to
    return an owner, and its caller, which only fills the node in, to have to
    release it: `free(made)` stayed when the annotation of the result was
    withdrawn, and freed the list's node. The function that returns the owner
    is now one of what a release rests on, for the release of a member before
    another assignment or before its struct's too. What the fixer writes
    inside of what it wrote before no longer keeps that from being taken out.
    And `free(e->data); return -1;` is followed by null with certainty:
    nothing after the `return` reads the place. Test
    `test/Driver/safe-fix-withdrawn.c`.
35. **What a fix that is written must not change (§2).** tree, fixed and run,
    listed other files than before. Two fixes that the rules had taken for
    certain or likely were neither, and are held to more: a slot is null after
    its block went to a local only as a choice where the pointer that the slot
    is written with is then copied (`xp = *dir; for (p = dir; *p; p++) *p =
    *(p + 1);`), and another variable says that an owner is null (amendment 2)
    only if the function changes it, as it does a count; a flag that it is
    given says nothing. In the other direction, null after a *release* is
    likely where a function that is called later may read the slot: it can do
    no more with that pointer than compare it. A header that is given an
    annotation includes `weavec.h` itself, also where the source that the rules
    read included it before, or where the header includes a file that does
    under a condition (`xxhash.h`). Tests `test/Driver/safe-fix-behavior.c`,
    `safe-fix-header.c`.
36. **A place that a pointer finds (§2).** In an LRU cache a node is in a list,
    by use, and in the chain of its bucket, where `entry **p = slot(c, key);
    *p = e;` puts it. The places that hold one block are now followed through
    such a pointer: `*p` is what `slot` returns a pointer to, an element of
    `buckets` or a `chain`. The nodes are released along the list, so the list
    owns them, and the chains, and what `slot` returns a pointer to, are
    references. And a local pointer to pointers is one to references where it
    points into what a declaration says holds references, whatever the
    function then gives away through it (RFC 0043, amendment 29). Test
    `test/Driver/safe-fix-two-holders.c`.
37. **An array and the link up, and what a comparison finds (§2).** `child->
    parent = dir; dir->children[n++] = child;` pairs `parent` with the
    *elements* of `children`, so that `parent` is the reference, as it is where
    `dir->first = child` stores the node. A call that stores the block of its
    argument and also assigns the place it was in moves it (`p->left = z;
    rebalance(t, z);`): the two places are not rivals. And a parameter that is
    compared with a place, which the function then empties, is no owner: what
    is released or stored through it is the place's block (RFC 0043 amendment
    130), unless the function gives up a share of it (RFC 0064). Before, the
    fixer wrote `WEAVEC_OWNED` on it, then on what its callers looked the node
    up with, and then releases for those: the program released nodes that the
    tree still held. Test `test/Convert/file-tree.c`.
38. **An element that is no longer at its old place (§2).** The fix for
    `owner-slot` clears the element that was read. After `a[w++] = a[r];` that
    is wrong: until the loop leaves the first one out, `w` and `r` are one
    element, and `a[r] = NULL;` loses what was just kept. The program then
    dropped the start of the array, and no error said so. The fixer writes no
    such assignment where the element may be the one that the block went to;
    the compiler clears it instead (RFC 0043 amendment 136), which it does
    before the store. And where a function released its own parameter after
    `a[i] == x` found it in an array, the fix is `a[i] = NULL;` before the
    release, which is certain. Tests `test/Convert/array-list.c`,
    `test/Safe/fix-ownership.c` and `test/Driver/safe-fix-elements.c`.
39. **Three fixes that changed what the program does (§2, §4).** From the
    conversion of a key-value store:
    - A count that a call has at a *cursor* counts what is left there. A
      cursor is a parameter that steps, or a local that steps or starts beyond
      the first element. After `p = page + 16;`, `memcpy(to, p, 8);` made `page`
      `WEAVEC_COUNTED_BY(8)`, and the program stopped at the first call. Such a
      count is evidence only if the function changes it as the cursor goes on
      (`at += n; left -= n;`). And a count of bytes seen through `char *p =
      data;` is a `WEAVEC_SIZED_BY` of the `void *data`.
    - `static void free_slice(struct slice s) { free((void *)s.data); }` made
      `data` an owner in every `struct slice`, most of which are views. A
      pointer to `const` in a struct that is given by value is a choice now.
    - `compare(key_at(mid), key);` in a loop, where `compare` takes the owners
      of its arguments, was followed by `key.data = NULL;`: the next turn
      compared null. Null is written after a call only if the loop does not come
      back to it with the same place.

    Test `test/Driver/safe-fix-not-meant.c`.
40. **Tags that macros test (§2, RFC 0054 §4).** `#define IS_OBJ(v) ((v).type ==
    VAL_OBJ)` and `#define AS_OBJ(v) ((v).as.obj)` gave no evidence of the tag, or
    a fix with the macro's name in it, which did not compile and took the other
    fixes of its round along. The struct that is tested and the one that is read
    are compared as expressions, whatever macros write them, and an enumerator is
    written by its name. A read is also under the test before its `&&`. A
    literal that gives a tag and a member at once, `(Value){VAL_BOOL, {.boolean =
    b}}`, says which belong together, for a value of the tag that no other
    member has; one that stores zero says so only if nothing else does. Test
    `test/Safe/fix-tagged-macros.c`.
41. **A pointer whose address was given away is no leak to fix (amendment 3).**
    `list_add(l, &s)` with a `const void *` parameter may copy the pointer into
    the list. That `s` is not released was an error whose choice the fixer
    wrote: `free(s);`, a use after free in a correct program. The pointer counts
    as kept, and the release stays a choice that the fixer never writes. Test
    `test/Driver/safe-fix-copied-address.c`.
42. **A header includes what it is given.** The fixer writes no `#include
    <weavec.h>` in a header where the macros are defined already, and it asked
    that of the first file that includes it: another file that included it
    before `<weavec.h>` did not compile any more. The header counts only what it
    includes itself. The fixer also took a line of source that a message quotes
    for an error of the compiler if it had `error: ` in it. Test
    `test/Driver/safe-fix-include-header.c`.
43. **Lists built where they are used.** In a function that makes the nodes of a
    list and frees them, no node is given to a function, and nothing said that
    `next` owns: the error was that `head` may be used after it was moved, or is
    assigned over, and carried no fix. When the block that the error is about
    was also stored in a place that no declaration says owns (`made->next =
    head; head = made;`, `tail->next = made;`), the fix is `WEAVEC_OWNED` on
    that place's declaration. Test `test/Convert/lists-in-one-function.c`.
44. **No `free` for a block that something points into.** The fix for a local
    that goes out of scope with its block is `free(p);` before the scope ends.
    It is not offered where the function stored a pointer into the block in
    something that lives longer: the program would free what it still uses.
45. **`argv` is the system's.** The fixer writes no `WEAVEC_OWNED` for the
    parameters of `main`, whatever the program stores there, and the checker
    rejects one there as `bad-annotation`: what the system gave is no block of
    the heap, and a function that released it would stop the program.
46. **The link that a local steps along.** "`p` owns its block on some paths and
    only borrows one on others", where the borrow is `p = p->next` and `next`
    does not say that it owns, carries the fix that a store of an owner in
    `next` would: `WEAVEC_OWNED` on the member.
47. **An include above the fix.** The fixer includes `weavec.h` where the file
    does not include it above the first edit that needs its macros. One further
    down, or in a header that is included further down, had counted, and the
    edits did not compile.
48. **`free` where nothing declares it.** `strdup` is in `<string.h>`, so a file
    may own a block and not include `<stdlib.h>`. The `free(copy);` that the
    fixer wrote there did not compile, and was withdrawn with no word of the
    header. The fix now brings the include. Test
    `test/Driver/safe-fix-declares-free.c`.
49. **What is no owner.** `weavec fix` does not propose `WEAVEC_OWNED` for a
    member that the program steps (`*z->next_out++`), wherever it does, for a
    pointer that came from the strings that `main` is given, or that a caller
    gives one of those; and it stores null in a pointer that a release left, and
    compares it with null, only for the link of a list. The result of a function
    is the owner, and not a `WEAVEC_BORROWED` member that the block was also
    stored in. Test `test/Driver/safe-fix-not-owners.c`.
50. **A comparison of a number stays.** For an owner that is null in one branch
    of a test, the fixer writes the test of the owner itself, where the
    condition was of a number that counts a list's nodes. It took any number
    that the function changes for such a count, and wrote `d == NULL` for `left
    == 0`, where `left` was a length: the program did something else. A count
    starts from a constant and is changed by steps; every other number's test
    stays.
51. **Tags that were just stored.** What the fixer writes in `WEAVEC_WHEN` came
    from the tests around a member's uses. A use after `n->kind = KIND_ITEM;` in
    the same block says a tag too: the member is then of both kinds, where it
    was of the tested one before and the program stopped at the other.
52. **Releases by the program's own functions.** Before a store over an owner,
    and where a local is lost, the fixer wrote `free(p->text)`, also in a
    program that releases that member with an allocator of its own. It writes
    what the program does there now: a wrapper of one parameter (`xfree`) is
    called; for a release through a pointer or with more arguments nothing is
    written, and the note shows the program's own call. Test for 50 to 52:
    `test/Driver/safe-fix-evidence.c`.
53. **A callback's context.** A callback that frees the `void *` it is given got
    the certain fix to make the parameter `WEAVEC_OWNED`; `weavec fix` then
    carried that to the type of the pointer, the member and each other callback,
    which would own the context at every event. Where another function that is
    given to a pointer of the same type only reads its context, the note is a
    choice, and says so: leave the block to what owns it, or give this callback
    a pointer with a type of its own. Nor does the note for a share of a counted
    block propose the program's function that gives one up without a warning, if
    that function may put the block back in a list, which the loop at hand may
    be walking. Test `test/Safe/notes-ownership.c`.
54. **A block of the program's allocator.** What a pointer to a function in a
    struct returned (`mem->get(size)`) is released by the one pointer to a
    function beside it that takes a block and returns none, with the other
    arguments that the first call was given (`mem->put(mem->context, p);`).
    Where there are several, or none, or an argument is not known, no release is
    written: `free` is never proposed for such a block. Test
    `test/Safe/fix-release-beside.c`.
55. **A link to what a node is in.** (2026-12-29) `left->parent = e;
    right->parent = e; return e;`: the block of `e` was returned and stored in a
    member, and the fix proposed was `WEAVEC_OWNED` on that member. A member is
    not proposed for an assignment `a->m = b` where `b` was made by a call that
    takes `a`, or `b->n = a` is stored in an owner: `a` is below `b`. And it is
    proposed nowhere where the function that releases such a struct, calling
    itself for what its other members point to, does not mention it
    (`tree_free(t->left); tree_free(t->right); free(t);`). The file that has
    this function reports the fact `spared` with the member, for the others, as
    it does `stepped` (amendment 49). Test:
    `test/Convert/linked-expressions.test`, an expression parser in three files.
56. **The list that frees them all.** Where an entry is in a list by its use and
    in a table by its key, both owned it by what was known, and the fix was a
    choice. A loop that releases each block it finds along a list (`for (e =
    c->newest; e; e = next) { next = e->next; entry_free(e); }`) says that the
    list owns them: it comes before places that a block is only taken out of.
    What a parameter that is a pointer to a place points to (`cache_drop(cache
    *, entry **slot)`) is what the calls of a `static` function give it, so that
    it is declared as they are. Test: `test/Convert/lru-by-key.c`.
57. **A parameter whose address is given to an owner's.** `var_find(&vars,
    name)`, where `var **var_find(var **head, …)` finds a place in a list and
    `vars` is a parameter that the function only reads: the fix proposed was
    `WEAVEC_OWNED` on `vars`, so that the function took the list from its
    callers and released it, which compiled and was wrong. It is a choice now,
    unless the function releases, stores or returns `vars` elsewhere: give the
    function the address of the callers' pointer, or read the list with a
    function that takes none. Test: `test/Safe/fix-lent-address.c`.
58. **A local that owned what another no longer gives.** `where[u] = push(&heap,
    d, u);`: in a round in which `push` was taken to return a new block, `where`
    became an array of owners. Once `meld`, which `push` calls, was known to
    take the node, the annotation of `push` was taken out, and that of `where`,
    which was written for it alone, stayed, with two errors that asked for the
    first again. The fix of a local names what its owners come from now
    (`RuleFix::because`), and is taken out with the first of them. Test
    `test/Convert/pairing-heap.c`.
59. **A function that returns its parameter hands it on.** `static char
    *upper(char *line)` changes the line and returns it, and is given to the
    same pointer as one that frees its line and makes a new one. The rule of
    amendment 57, by which a sibling that only reads what it is given keeps the
    fixer from writing `WEAVEC_OWNED`, took `upper` for such a sibling.
    Returning the parameter counts as giving it on, as a store or a call does.
    Test: `test/Driver/safe-fix-functions-given.c`.
60. **What a failed test says of a tag.** Evidence E9 of RFC 0054 reads a
    union's tag from the tests that the reads of its members are under. It knew
    `if (e->kind == TEXT) …`, `&&`, `?:` and the labels of a `switch`; a program
    that says the same with an `else`, or with `if (e->kind != TEXT) return 0;`
    before the read, got a note without a fix. A test now counts on both of its
    sides: `!=` and `!`, the right operand of `||`, the third operand of `?:`,
    an `else`, and the statements after an `if` whose branch leaves (by
    `return`, `break`, `continue`, `goto` or a function that does not return).
    Where a test excludes a value of an enumeration and one other is left, the
    read is for that one. `a == X || a == Y` says both. A tag that is assigned
    between the test and the read ends what the test said. What stands after a
    test that leaves, or on the other side of one, may be under a test of
    something else (`if (e->state != OPEN) return;`): it says nothing where a
    direct test names another field, or where another member's reads name the
    value. Test: `test/Safe/fix-tagged-else.c`.
61. **A place beside what a function returns.** `node_new(tree)` puts the node
    that it made into a list of the tree and returns it, and its callers store
    it in the tree. Two places hold it, both assigned by the program, and
    nothing said which owns it. If nothing is released from the first, and the
    one that callers store it in is released, the first is a reference. What a
    callee stores through a pointer that callers give the address of a place for
    (`*at = node_new(tree);`, called with `&tree->root`) is in that place. This
    is said of functions that make the node, or got it from a call:
    `reverse(h)`, which returns the local `prev` that it stored in `h->next` in
    the turn before, passes on what it was given. Tests:
    `test/Convert/color-octree.c`, `test/Convert/stack-queue.c`.
62. **A result that nobody reads, and a release under a test.** (2026-12-31)
    `send(c, m.text);`, where `send` takes the block with some results, was an
    error that said to test the result. It carries the text now (likely): `if
    (!send(c, m.text)) free(m.text);`, with the comparison that the function's
    results ask for. `if (t->drop) t->drop(t->data); free(t);` releases
    `t->data` on one way only; the note proposed `if (t->data) abort();` before
    `free(t)`, which would stop every program that releases it. The choice is
    `else if (t->data) abort();` after that `if` (since RFC 0043, amendment 342, only for another test than that of the function itself). And a function that takes one
    node out of what a parameter owns is no longer proposed as one that releases
    all of it (`WEAVEC_DROPS`): every owner has to be null or given up where it
    returns, and the function has to be given what the lost block is in. Tests:
    `fix-untaken.c`, `fix-one-removed.c`, `test/Convert/task-channels.c`.
63. **The tag that a call is given (evidence E9).** (2026-12-31) `Expr *e =
    node(p, E_NUM); e->number = v;`: a function that makes a struct is given the
    value of its tag. A use of a member of a tagged union after such a call says
    that the member is for that value, if the call is given exactly one constant
    of the tag's type. So `weavec fix` writes `WEAVEC_WHEN(E_NUM)` on a member
    that nothing else tells about. Tests: `test/Safe/fix-tagged-made.c`,
    `test/Convert/expression-types.c`.
64. **The place where all are registered.** A program that has its objects in
    two structures (a process in the table by its number, and in the list of its
    parent's children) owns them in one, and the fixer chose the tree, from
    which something was released once, and found no program. Now: where the
    function that makes a block stores it in a place and returns it, and a
    function that is given a block takes it out of that place by comparing (`*at
    == p`) before it is released (`unhash(t, p); free(p);`), that place and its
    link own the blocks, and the others hold references; and the parameter that
    is released there is none (`WEAVEC_OWNED p`), since the table owned it. If
    the function that looks for the block returns when it is not there, its
    callers release a block that something else may still own: the fix, likely,
    is `abort();` at its end. Test `test/Convert/process-table.c`.
65. **Shares released in a loop, and structs that own what a parameter gave
    them.** `while (c && --c->refs == 0) { … free(c); … }` releases a list of
    counted blocks as `if (--c->refs == 0)` does one, and the count was not
    found there, only under an `if`. A member that a struct is made with,
    `struct version v = {.first = first};`, was declared `WEAVEC_BORROWED` where
    the parameter was not an owner yet, although the unit releases the block
    from that member: it is left for the round that declares the parameter an
    owner. And a function that counts one more owner of its parameter and
    returns it (`c->refs++; return c;`) returns a share, not a view of the
    parameter: no `WEAVEC_LIFETIMEBOUND` is written. Test:
    `test/Convert/copy-on-write.c`.
66. **A parameter that goes on as a cursor.** `q->head = p; while (p->next) p =
    p->next; q->tail = p;` uses an owner after its block was stored. The first
    error had no fix, and the second one, that `p->next` is moved out, had a
    certain one: to clear each link that the walk passes, which cut the list
    after its first node. If nothing after the store takes the block (it is not
    released, returned, or stored in an owner), the fix is now a second local
    that is taken before the store, and that the function goes on with: `struct
    node *last = p;`. It is likely. A step that it renames gets no other fix.
    And an owner that is released in a loop which its block leaves at once is
    released once, not in each turn. Test: `test/Driver/safe-fix-walker.c`.
67. **A function that gives an owner back is no destructor (§3).** For a struct
    that may still own blocks the fix wrote `WEAVEC_DROPS` on the parameter of
    the last function that was given it, also of `struct node *WEAVEC_OWNED
    pop(struct queue *q);`. A function of another file whose result is an owner
    is not asked now, unless what it returns is what the place may still own and
    leads to nothing else (`char *WEAVEC_OWNED detach(struct buf *b);` for
    `b->data`). Test: `test/Safe/fix-drops-or-gives.c`.
68. **The address of an owner that a call released** (§3). `jq = jq_init(); …
    jq_teardown(&jq);`: the last call that could change the local was given its
    address, by a parameter that is a pointer to an owner and does not say that
    it releases the block. The fix of the leak is `WEAVEC_DROPS` on that
    parameter (*likely*), as it is for a struct with owners; not for a local
    that was null until the call, which fills it. Where no fix is planned the
    note says it. Two notes say more of what is at hand: a struct that a
    function of the program takes by value is given to that function
    (`'value_free(v);'`), rather than one member of its union being released
    with `free`, which is wrong for a counted block; and a place that was set to
    null last *may have a block from before*, where the note pointed at the
    `NULL` as what made it own one. Tests: `test/Safe/notes-leaks.c`,
    `test/Driver/safe-fix-drops-owner.c`.
69. **What rested on an owner that was taken out, and what the program wrote**
    (§2, §6). `weavec fix` of jq wrote `block WEAVEC_BORROWED b` on ninety
    parameters, as `block` had an owner then, and left them when it took the
    owner out: ninety `bad-annotation` errors of its own. An annotation that the
    fixer wrote and that the rules then say is for nothing goes with what it was
    for, before the errors with and without the owner are compared. A tag's
    value whose enumerator is declared after the union, or in another file, is
    written as the number (`WEAVEC_WHEN(133)`), where the name broke the
    compile. A tag that an initializer gives (`value v = {.kind = NUMBER};
    v.as.number = d;`) says which member is used after it, as one that was
    assigned does (amendment 51), and a block that an initializer puts in a
    struct which leaves the function (`value v = {TEXT, {t}}; return v;`) says
    that the member owns it.

    Nor is a release that the program wrote taken out because a function before
    it took the block: that function may only look at it, and its declaration
    did not say so yet (`if (kind_of(v) == TEXT) …; free(text_of(v));`). Taking
    such a release out is a choice, but for a release that the fixer wrote
    itself, and the errors of a struct passed by value say first that the
    function that was given it only looks at it (`WEAVEC_BORROWED`), in another
    file too, which reports the fact `looks`. Tests
    `test/Driver/safe-fix-values.c`, `safe-fix-rested.c`.
70. **Initializers say who owns, too** (§2). Where a block is stored is read
     from assignments; a struct's initializer stores it as well (`block b = {i,
     i};`), so that the members are rivals, or the two ends of a list, and a
     function keeps what it was given there. A parameter that is put in a struct
     which the function returns is an owner if the unit releases what the member
     holds, or if the list has an end that owns: `WEAVEC_BORROWED`, which was
     proposed for the member, cannot be returned. What a walk gives (`for (i =
     b.last; i; i = i->prev) use(block_of(i));`) says nothing of the ends. A
     member that is given what another one holds, and from which nothing is
     released, taken or walked (`i->bound_by = b.first;`), is a reference, and no
     third link beside `next` and `prev`. Test
     `test/Driver/safe-fix-block-by-value.c`.
71. **A struct that is given and then used.** In `slot->hash = hash_of(key);
    slot->name = key;`, where `key` is passed by value and the declaration of
    `hash_of` does not say that it only reads it, the error is at the second
    line, and `weavec fix` wrote `key.text = NULL;` between the two as a certain
    fix: the slot lost its name. Null is offered for a member that was moved
    with its struct only if nothing copies the struct afterwards, and the note
    says what gave the struct away: `hash_of`, whose parameter may be
    `WEAVEC_BORROWED`, or another local. (A member that was *released* dangles:
    null before the copy is right.) The same holds of a loop that starts with
    the call, and of a fix that releases a member before a struct is assigned or
    ends: `if (s->in) fclose(s->in);`, with the test where the function that
    releases it takes no null. Found in the conversion of jq. Test
    `test/Safe/notes-copied-on.c`.
72. **Objects that are not zeroed, member by member.** Amendment 28 writes
    `free(c->name);` before `c->name = …;` where the function read the struct
    before, or where every object of the type is zeroed. That a function read
    one member says nothing of another: jq's `compile` reads `bc->globals`,
    which its caller set, and stores the first `bc->code` in a block that
    `jv_mem_alloc` left as it was. A release before a store now needs that the
    function read *that* member first, before it stored it itself, or that each
    function which makes such an object sets it. A file reports `unset T::m` for
    a pointer member that it makes an object without, `unset T::m in f` where
    the function `f` of the file, which it gives the object to, is the one that
    assigns it (the release is then not written in `f`), and nothing where
    another file's function is given the object. A block of an allocator of the
    program (a function that returns `void *`, in whose arguments `sizeof`
    stands) counts as not zeroed unless the file that defines the allocator
    reports that it clears what it returns, as one around `calloc` does. Test
    `test/Driver/safe-fix-unset.c`.
73. **A slot that is copied instead.** In `v = *slot; if (stays(s)) v =
    copy(v);`, the slot keeps its value where a copy of it is made: storing
    zeros in it, which was a certain fix, is a choice there. Test
    `test/Safe/notes-copied-on.c`.
74. **A release that takes no null.** A function of the program that releases an
    object may read it first (`void node_free(struct node *n) { free(n->name);
    free(n); }`). Where the block may be null at the release, and the function
    that releases is one that reads what it is given without a test, or its body
    is in another file, the release is put under a test: `if (n) node_free(n);`.
    (jq's `jv_parser_free`.) Test `test/Driver/safe-fix-same-program.c`.
75. **What keeps a block, seen from the release.** Before a release is added,
    the function is read for what took the block without saying so. A struct
    that has it keeps it when the struct is given to a function that keeps what
    it holds, in braces or as a local; when a member that owns takes the same
    member of the struct (`item->argv = given->argv;`), unless that member is
    assigned again in the body; and when the struct is copied to a new block
    (`memcpy(made, &o, sizeof o)`). Two members of one struct that have it
    (`q.tail = q.head;`) are no such thing. And the release that a round wrote
    is what is blamed where the next one finds another owner.
76. **Where a mark goes.** `WEAVEC_SAFE_FILE` and an include are written after
    the conditional that guards a whole header, and never into one that guards
    only a macro (`#ifndef _GNU_SOURCE`). A mark with which the file no longer
    compiles is taken out again, and the fixer says so. Test
    `test/Driver/safe-fix-mark-macro.c`.
77. **The program's own way to end an object.** `free(value)` is not proposed
    for a type of which the program gives objects to a function of its own that
    may release them (`json_decref(value)`, a macro over a count): `free` would
    end an object that others have. A function may release what it is given if
    its body does, if it gives the object on to one that may, by another name or
    by address arithmetic (`container_of`) too, or if it is called and has no
    body here. The release is then that function where the program shows one, or
    a choice.
78. **A release where a function fails.** An owned parameter of a function with
    several results, which is not stored on one path, was released before that
    `return`. Its callers may release it there themselves: `if (!insert(t, key))
    free(key);`. The release is now written only if what calls the function
    shows that none does, as for `WEAVEC_OWNED_IF` (RFC 0063 §5); and of a
    `static` function the callers are asked of those functions that hand it a
    parameter of theirs and that other files see. Else it is a choice, and
    `WEAVEC_OWNED_IF`, which changes nothing that the program does, is what is
    written. (tinyproxy's `htab_insert`, cJSON's `replace_item_in_object`.)
79. **What a release reads must be set.** `char *tmp;` that only some paths
    assign is declared with ` = NULL` where a release of it is added to all of
    them. A block that the function has just made and not yet filled is released
    through a function that reads its members only after these are set to null
    (`up->next = NULL; upstream_free(up);`); where there are more than three, or
    one is a struct, the release is a choice whose text says so.
80. **Null that undoes a store.** In `node->parent = parent; … parent->child =
    node;`, the place `node->parent->child` has given its block up and is
    assigned by the same statement, by its other name. Null right after it took
    the node out of its tree. An assignment to the same member of what has
    another name is not followed by null. (mxml's `mxmlAdd`.)
81. **What empties a member, more exactly (amendment 5).** A function counts as
    one that empties `q->head` if each of its paths that return leaves null
    there; or the test that keeps some from it names that member, or only
    whether a parameter is null. A walk empties it if it goes along links, of
    nodes, from the member itself; and what is assigned out of another object
    fills it. (json-c's `json_patch_apply_add_replace` stores null on one of its
    ways only, and a stop after it ended a program that was right.)
82. **Text that is released is no text that is lent.** A `const char *` that is
    stored is not proposed as an owner, since a program copies a text that a
    caller lends it. But `t->keys[i] = release(t->keys[i]);`, with a function
    that always releases its `const void *`, says that the member does own it:
    there the member, and the parameter that is stored in it, are proposed as
    any others. 83. **Two parameters that preserve what they own.** `add(root,
    at, n)`, where `at` is below `root`, is an error in the caller unless both
    parameters say `WEAVEC_PRESERVES`. The fixer proposed that for one only
    where the other said it already. Where neither does and the file that
    defines the function shows it of both, it writes the one, and in the next
    round the other.
84. **What is read again keeps what it has.** After `p = avail; avail += n;` the
    fixer wrote `avail = NULL;` between the two, in an allocator that cuts its
    blocks from a chunk. A step (`+=`, `++`) is a read of the place now. And a
    place in a variable that stays when the function returns, a global or a
    `static` local, gets no null after it was copied if anything in the file
    reads it: the next call would find another value there. Like a member that
    is stepped (amendment 49), such a variable is not proposed as an owner. 85.
    **The program's own allocator.** A `void *` that a function of the program
    returned was released with `free` where nothing said otherwise. If one
    function is declared beside that one, takes such a block over, and needs
    nothing else that the first was not given too, it is the release: `a =
    cell_alloc(2);` ends with `cell_free(a, 2);`. Where the other arguments are
    not constant, the error names the function and nothing is written.
86. **One caller does not speak for the others.** `free(found)`, where `found`
    is what a function of another file returned, says that the result owns a
    block. But `hash_lookup` also returns what the table keeps, and a caller
    that only read it (`return p ? p->type : 0;`) was then given a `free`. Each
    file now reports the functions of other files whose result it reads through,
    and keeps nowhere (`looked`), and a result is declared an owner by what a
    caller does with it only if no file reports that. Otherwise it is a choice,
    in `weavec check` too: what takes the block out of the table is another
    function than what finds it. What `main` does with a result says nothing,
    and neither does one of a function that is given no pointer (`xmalloc(n)`).
87. **Macros that only write a type.** `#define PATTERN regex_t *` is the type
    of every declaration that uses it, as a typedef is. An annotation of one of
    them was written into the macro, so that each `PATTERN` was an owner, and a
    function that only read one was given a release. Nothing is written into
    such a macro any more; one that writes the whole declaration (`#define
    VEC(T) struct { T *data; … }`) is annotated as before, and so is an argument
    of a macro, `void f ARGS((char *s));`, where it stands.
88. **After the name of a type.** An annotation of a pointer whose `*` a typedef
    or a macro has goes after that name: `NodeRef WEAVEC_OWNED n`, `PATTERN
    WEAVEC_OWNED *out`. Until now `weavec fix` had no fix there. Not for
    `NodeRef first, second;`, where it would be of both.
89. **What a local has there.** `p = quote(s); …; free(p); …; p = skip(line);`:
    what `free` is given came from `quote`, and both functions were declared to
    return owners. Where the source shows which values a local may have at a use
    (`valuesAt`, RFC 0043 amendment 281), only those say who the owner is. And a
    function with a `WEAVEC_LIFETIMEBOUND` parameter, whose result does not say
    that it is an owner, returns a pointer into what it is given: it is not
    declared an owner because an owner is given its result. The error says so
    now, and asks for a copy or another local; so does the one for the address
    of a local that owned a block before.

    Tests: `test/Driver/safe-fix-macro-types.c`, `safe-fix-local-reused.c`,
    `test/Safe/fix-typedefs.c`. Found by running `less` before and after its
    conversion.
90. **What the functions of a pointer preserve (RFC 0066 §4).** `job->run(s,
    job)` ends what was taken from `s`, unless the type of `run` says
    `WEAVEC_PRESERVES`, and the errors after it only told a person to write so.
    They now carry it as a fix of the pointer's type (`preservesGiven` in
    `lib/Frontend/SafeOwnership.cpp`), for each of the parameters that could say
    it. The fix rests on the functions that are given to such pointers: a file
    that gives one reports it, `given POINTER#i`, with the fact that has to be
    so of it, that it preserves its own parameter, or, for another pointer, what
    that is given (`reportGiven`, `FixPlanner::givenFact`); and the fixer writes
    the fix where one is given and each is known to, in whatever file it is
    defined (`allGiven` in `lib/Frontend/Fixer.cpp`). A function that releases
    something leaves it a choice. The functions have to say it too then, and
    that error carries a fix, which rests on the fact about the function. A
    `static` function's parameters have that fact as well. Tests
    `test/Driver/safe-fix-preserves-pointer.c`, `test/Convert/job-scheduler.c`.
91. **In two lists at once.** A chat's membership is in a list of its room and
    in a list of its user: `join` makes it and stores it in both, `part` finds
    it, takes it out of both, `unlink_from_room(r, m); unlink_from_user(u, m);`,
    and releases it. Amendment 64 reads such a registry where a function that
    returns the node stores it, where one list has it, and where the node is a
    parameter. It reads now a function that returns nothing too, a local that a
    search found, and of several lists that a node is taken out of, the first is
    its owner (or one that owned another variable's block already); the links of
    the others are references. What a fix writes in a block is indented as the
    first statement of the function is.
92. **Links back are no rivals.** `low->left = l->left; low->left->up = low; *at
    = low;` gives one block to `*at` and to `up`, and `weavec fix` asked which
    of the two places owns it. A node is not stored in an object that it leads
    to itself but to refer to it, so that the assignment says nothing of who
    owns it. Tests `test/Driver/safe-fix-links-back.c`,
    `test/Convert/order-book.c`.
93. **A flag that says what a union holds.** `if (n->leaf) free(n->u.key); else
    free(n->u.kids);` tests a field alone, with no value, and the evidence of
    RFC 0054 (E9) read only comparisons and `switch` labels, so that each use of
    the union was an error with no fix. Where no read is under a comparison,
    every test of this kind is of one field, and each of its two values goes
    with a member of its own, they say `WEAVEC_TAGGED_BY(leaf)`,
    `WEAVEC_WHEN(true)` and `WEAVEC_WHEN(false)`. A `bool` counts, and an
    integer that the file gives nothing but 0, 1 and what comparisons give, with
    `WEAVEC_WHEN(1)` and `WEAVEC_WHEN(0)`. A test of a flag beside comparisons
    of another field says nothing. Tests `test/Driver/safe-fix-flag-tag.c`,
    `test/Convert/hash-trie.c`.
94. **A node that a function takes out by its links back.** `if (n->prev)
    n->prev->next = n->next; else l->head = n->next; … free(n);` showed the
    fixer a parameter that is released, and it wrote `WEAVEC_OWNED` on it: each
    caller then had to give up a node that the list owned, and the next round
    cleared the link or the list for it, which lost the nodes behind it. What is
    released so is the list's: the fixer writes the annotations on the link and
    on the head instead, also where another node takes the place (`with->next =
    n->next; … l->head = with;`). And a loop that saves the next node (`next =
    n->next; free(n); n = next;`) goes along the link as `n = n->next` does,
    which says which of two links owns. Test `test/Driver/safe-fix-taken-out.c`.
95. **A struct that is moved out of an array of copies.** A node of an R-tree is
    split by copying its entries to a local array and dealing them out:
    `n->entries[n->count++] = all[a];`, and later a loop over `all[i]` that
    leaves `a` out. The choice was `all[a] = (struct entry){0};`, which changes
    what the loop reads of the rest. Where a struct has one owner and nothing
    else that owns a block, and the code after it names the array by another
    index, the fix is now the owner alone, likely: `all[a].child = NULL;`. Test
    `test/Convert/r-tree.c`.
96. **A pointer to a function that a function of the file calls.**
    `host_start(h, p)`, which calls `p->ops->start(h, p)`, may release what `h`
    owns for all that the type of `start` says, so `p` could not be used after
    it, and nothing was proposed. The function of the file that is called shows
    which call in it ends the borrow (RFC 0043, amendment 202), and that may be
    one through a pointer now: the fix is `WEAVEC_PRESERVES` on the parameters
    in the pointer's type and on the functions that it is given, if each of them
    shows it (amendment 90). A call with several parameters through which owners
    may change gets them one after the other, and only if all of them will.
    Tests `test/Driver/safe-fix-preserves-within.c`,
    `test/Convert/plugin-host.c`.
97. **A pointer to a link, whoever else holds the blocks.** `a->tail =
    &a->head;`, where `a->head` owns, asks that what `a->tail` points to says so
    too. That was written only if what the function shows made the place behind
    `a->tail` the one that owns the blocks, and where the same blocks stand in a
    third place too, such as a timer's message, nothing was written, and nothing
    could be used afterwards. What a pointer points to is no holder of its own:
    the address says it. The fix is always written. Test
    `test/Driver/safe-fix-tail-pointer.c`.
98. **Several places that are given one block at once.** `w->root = w->focus =
    leaf(v);` was seen as one place that is given a block, and another that is
    given the value of an assignment. Each place of such a chain is now one that
    holds what the call made, and of two that hold it, one that is elsewhere
    given the result of a function that only finds (`w->focus =
    next_leaf(w->focus);`) is the reference, if nothing else says which owns it.
    (`valueOf`, `Holder::looks`; tests `test/Driver/safe-fix-chained-owner.c`,
    `test/Convert/pane-tree.c`.)
99. **What was written for an owner that is withdrawn.** An owner is judged when
    nothing is left to write (§6), and by then the rules had asked for more:
    with `n` of `node_close(w, n)` an owner, for instance, `keep = p->left == n
    ? p->right : p->left;` had to be an `if` whose arms clear each link. Edits
    of the aspects `slot` and `order` in the files that an owner was taken out
    of are taken out with it, the last written first, and the rules say again
    what they need. (`Fixer::askAgain`; test `test/Convert/pane-tree.c`.)
100. **A tag that functions test.** `static bool is_cons(const value *v) {
     return v->type == CONS; }`: the tests that the uses of a union's members
     are under are looked for in such a function too, whose body is that one
     `return` (`told` in `Guards`, `lib/Frontend/SafeTypes.cpp`). The condition
     of a `for` loop says what holds in its body and its step (`for (; v &&
     is_cons(v); v = v->u.cons.cdr)`), and what a local is initialized with is
     read where its declaration stands. Tests
     `test/Convert/cells-by-predicate.c`, `cells-by-macro.c`, `torrent-file.c`.
101. **A link that is left to who walks the list** (amendment 55). The release
     function of a tree that leaves a member alone said that the member refers
     to what the node is in, and `WEAVEC_OWNED` was not written there. In `while
     (m->types) { t = m->types; m->types = t->next; type_free(t); }`, or with
     `next = t->next; type_free(t); t = next;`, the nodes are released one after
     another by that member, and the function leaves it to this loop: nothing is
     said of it (`leavesThrough`). Tests:
     `test/Convert/interface-compiler.c`, `word-forest.c`.
102. **What a container keeps, and what an iterator is of.** `if (!hash_set(h,
     name, t)) { free(t); return NULL; } return t;` asks for `WEAVEC_ESCAPES`
     beside the `WEAVEC_OWNED_IF(return)` of `hash_set` (amendment 21), also
     where `t` was found in the table on another path, if the function's file
     shows that the block is in the table whenever it is taken. And
     `WEAVEC_LIFETIMEBOUND` is proposed for a function that returns a struct
     with the parameter in it (`return (struct iter){.of = h};`), as for one
     that returns the parameter.
103. **Taken out by another function.** Amendment 94 finds the list that owns a
     node where its function takes it out through the links back and frees it.
     `leave(u); free(u);` does the same with a function between, and gave `u` a
     `WEAVEC_OWNED` that no caller could give it a block for: the fixer looks
     into the functions of the file that the parameter is given to. And of the
     two links of `if (n->prev) n->prev->next = n->next; else l->first =
     n->next; if (n->next) n->next->prev = n->prev;`, which look alike, it takes
     the one that leads from the list's first node, not the one that it read
     last (`listsOf`). Test: `test/Convert/tile-map.c`.
104. **A link that the next calls do not read.** `*at = t->next; for (…)
     deps_remove(&t->needs.items[i]->needed_by, t); target_free(t);`: a target
     is taken out of its list, those beside it are told, and it is released.
     `t->next = NULL;` after the first is what the rules want, and it was a
     choice, since the calls might read the link. A function of the file that
     does not name the member, nor does any that it calls, reads it by no
     pointer; of one in another file, its own file says so (the fact `unnamed`,
     with the member), and the edit is made once it does. Test
     `test/Driver/safe-fix-build-plan.c`.
105. **Taken out by a function that found it.** `block *b = doc_at(d, at);
     b->prev->next = b->next; … return b;` takes a node out of a list, and its
     result is to be `WEAVEC_OWNED`. Amendment 94 finds the list for a parameter
     only, and the local was held to be a borrow that the function returns. A
     local that holds what a function of the file found is now looked at in the
     same way, if that function only finds (`onlyFinds`). Test:
     `test/Driver/safe-fix-block-editor.c`.
106. **A call that takes a block with some results, and accessors.** Where one
     round finds both that a release is one too many, because a call took the
     block (amendment 13), and that the call should say with which results it
     takes it (`WEAVEC_OWNED_IF(return)`), only the second is written: the
     release stays, and is right. And a result that comes from a call of the
     program whose own result is a borrow (`best = vec_at(&r->packages, i);`,
     whose first parameter is `WEAVEC_LIFETIMEBOUND`) is a borrow of what that
     call was given, which is the evidence for `WEAVEC_LIFETIMEBOUND` on `r`.
107. **Stores under a test, and a tag in another object (amendments 51 and
     60).** What the program stores under a test of the tag counts as evidence
     as what it reads there does: after `switch (v->kind) { case FLAG:
     v->as.number++; …; case NUMBER: …; v->as.number = n; }` the member `number`
     is for both values. Before, only the reads counted, and a member that was
     only stored for one value stopped the converted program there. And where
     the struct of a union has no field that could be its tag, but refers to an
     object that has one (`v->of->kind`), the note of `union-pointer` says to
     keep a copy of it beside the union. `weavec fix` does not write that: where
     the copy is set is for the program to say.

## Measured gates

- **G1** The vector: 7 errors before, none after, with 12 edits. The guide's
  `names.c`: 5 before; the one after is its leak. The tree: 3 before, none
  after. The list: 4 before, 1 after: `node_free` releases a node and says
  nothing of its `next`. The hash map: 10 before, 3 after, of two causes that
  the rules had no form for: one local that is found in the map or made
  (`e = find(…); if (!e) e = malloc(…);`), and an entry taken out through
  `e = *at` (RFC 0043 amendments 31 and 32 give them one).
- **G2** Errors that `weavec check` prints, before and after `weavec fix`:

  | | Before | After | `WEAVEC_OWNED` written | Withdrawn |
  | --- | --- | --- | --- | --- |
  | cJSON 1.7.17 | 22 | 2 | 0 | 0 |
  | zlib 1.3 | 76 | 50 | 4 | 0 |
  | LZ4 1.9.4 | 130 | 84 | 43 | 4 |
  | tree 2.3.2 | 120 | 188 | 83 | 4 |

  42 of LZ4's 84 are one union. `tree` goes up: most of its blocks are never
  released (the process ends), so an owner that is now named leaks at every
  assignment; and it inserts into sorted lists with `n->next = p; q->next =
  n;`, where `p` was read from `q->next`, which the rules see as two owners
  of one block. (With each owner judged in the round that wrote it, `tree` had
  226 left and 15 withdrawn; LZ4 had 73, with fewer owners written.) Reading what the first implementation wrote found an owner that
  is also given a literal (`scheme` in `tree`), an owner that walks a list,
  and results that are stored too; §2 excludes them now.

  With the amendments to 38 (every rule counted, with those that came since):
  cJSON 31 and 23, LZ4 93 and 65, zlib 71 and 43, `tree` 63 and 101.
- **G3** Two rounds of the first implementation broke a compile, and were
  taken back. None does now.

## Unresolved questions

None.

## Future work

- `WEAVEC_LIFETIMEBOUND` from uses in C, as E7 and E8 give it in C++.
