# RFC 0072: Elements that are borrowed

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-28
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Amends [RFC 0041](0041-safe-c.md) §2
  (`escape`), [RFC 0069](0069-kept-by-another-parameter.md) §1 (what may keep a
  parameter) and [RFC 0070](0070-blocks-that-borrow.md) §3 (what a block may be
  given).

## Summary

`WEAVEC_BORROWED` says of a member that what is stored in it is only borrowed.
It may now say so of the pointers that another pointer leads to, or that an
array holds:

```c
/* What `names` points to are borrowed pointers: `join` keeps none. */
size_t join(const char *WEAVEC_BORROWED *WEAVEC_COUNTED_BY(n) names, size_t n);

/* A work list: it owns its array, and none of the nodes in it. */
struct queue {
  struct node *WEAVEC_BORROWED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  size_t cap, len;
};
```

Two things follow. A function that is given the address of a borrowed pointer,
or an array of them, has to say that it keeps none of them, which closes a hole
of `escape`; and a function may make a container of what it was lent, use it,
and return it to a caller who knows what it borrows, which the rules rejected.

## Motivation

**The hole.** `escape` followed a borrowed parameter into calls, assignments and
members, and not through one more pointer:

```c
void remember(struct node **at) { last = *at; }
void visit(struct node *n) { remember(&n); }     /* accepted */
void caller(void) { struct node on_stack = {0}; visit(&on_stack); }
```

`last` was then a pointer into a frame that is gone. `on_stack` was given to a
parameter that says that it is kept nowhere, so nothing placed it where a stale
pointer is harmless (RFC 0048 §4), and what was read later were the bytes of
another frame. The same went through an array, `(struct node *[]){n}`.

**The containers.** A trial that wrote a small version control system in Safe C
needed, as each such program does, a work list of nodes for a walk, and a parser
that returns the slices of its text. In Rust they are `Vec<&Node>` and
`Vec<&str>`. Safe C had no way to say either: a member was an owner of its array
or a borrowed pointer, and the array's elements were neither, so storing `n`
there was `escape`, and `WEAVEC_ESCAPES` went up through each caller, although
nothing outlived the walk.

## Soundness

- **Bugs caught.** A borrowed pointer, or a pointer to a local, that a callee
  keeps after reading it through a pointer to it; one that a container keeps
  beyond what it points to.
- **What rests on it.** The address of a local that is given to a parameter which
  says nothing more stays in a plain frame, so `escape` has to be complete there:
  §3 is what makes it so. Beside that nothing rests on the rules at run time: a
  pointer in memory is a reference (RFC 0058), and a local that a function keeps
  is placed in typed memory for its scope.
- **Not caught when it compiles.** The elements of a local array of plain
  pointers after what they point to was released (`a[0] = n; free(n);
  a[0]->value`): the read stops, or reads zeros, as before.

## Design

### 1. Where it may stand

On the pointers that a parameter, a member or a result points to, and on the
elements of a member that is an array: `T *WEAVEC_BORROWED *p`,
`T *WEAVEC_BORROWED side[2]`. The outer pointer may be `WEAVEC_OWNED` and have a
bound as before. It stays an error on a parameter itself, which is borrowed
without it.

### 2. What it means for the function that has such a pointer

- A pointer that is loaded from an element is borrowed as long as what the
  elements are in: for a parameter `p`, for this call. It may not be kept, and it
  is returned only if `p` is `WEAVEC_LIFETIMEBOUND`. (`T *WEAVEC_BORROWED *p
  WEAVEC_LIFETIMEBOUND` with a result of type `T *` returns one of the elements;
  a result of type `T **` points among them.)
- Into an element may go what came from the same elements, and a parameter that
  is `WEAVEC_KEPT_BY(p)`. `WEAVEC_KEPT_BY` may name a pointer to borrowed
  pointers as it may name a pointer to a struct with a `WEAVEC_BORROWED` member.
- What a struct owns is a part of it. `q->items[i]` is in what `q` points to, and
  `l.items[i].text` in the local `l`, whose own block it is. So a struct with an
  owning member whose elements are borrowed (or are structs with a
  `WEAVEC_BORROWED` member) holds what is in them: it is a view, of each thing
  that was stored there.
- In a block that the function made, a borrowed pointer may be stored as an
  element (`v[i] = n`), as RFC 0070 §3 allows it for a member. The block may then
  not leave the function but in a result that says what it borrows.
- `free(v.items)` reads no element: what was borrowed may be gone by then.
- An owner of such a block may be what an out parameter points to:
  `int split(char *WEAVEC_KEPT_BY(out) text, char *WEAVEC_BORROWED *WEAVEC_OWNED
  *out)`. `*out = lines` then stores a block that refers to `text`, and the
  caller's `lines` is a borrow of what it gave, as if the function had returned
  it (RFC 0070 §2).

### 3. What it means for its caller

A pointer to pointers (`&n`, a local array of pointers, a pointer into one) that
hold something borrowed for this call, or that hold what a parameter's elements
do, may go only where the type says `WEAVEC_BORROWED` of them: to such a
parameter, to a row of the library table (which says what the library keeps), or
to a local. A call, an assignment, an initializer and a `return` are looked at
alike, and each level of pointer. Otherwise it is `escape`:

    'n' is borrowed for this call and 'remember' may keep it: the pointers that
    parameter 'at' points to are not WEAVEC_BORROWED

The address of a member may go to a parameter that says the same of the pointer
as the member does (RFC 0042, amendment 27), WEAVEC_BORROWED too:
`next(&lx->word, text)`.

A type of a pointer to a function that says it is given only functions that say
so (RFC 0069 §4).

### 4. Inference and fixes

For a function that only its file declares the annotation is inferred: a
parameter of type `T **` has it unless the body keeps what it loads there. The
inference begins with all of them and takes back those that a rule would reject,
until none is left, so that functions which call each other agree.
`WEAVEC_KEPT_BY` and `WEAVEC_LIFETIMEBOUND` are inferred after it.

A function that other files call says it. The error carries the fix, which is
certain where a file of the program shows that the body keeps none (`weavec fix`
looks in each), and a choice where no file does.

## Alternatives

- **Borrowed unless it says otherwise.** Then a body that loads `*link` and
  stores it, as each list does, needs an annotation, and what it loads is most
  often a pointer in the heap that nothing says anything of. The error at the
  caller is rarer, and names what is lent.
- **Placing each local whose address goes to a borrowed parameter.** The hole is
  closed at run time and not when the program compiles, and each `parse(&state)`
  pays for it.
- **A lifetime on the container's type.** The struct is a view of all that was
  stored in it, as one with `WEAVEC_BORROWED` members is; one name for each
  member's borrow has not been needed.

## Test plan

`test/Safe/elements-borrowed-types.c`, `elements-borrowed-calls.c`,
`elements-borrowed-containers.c`, `elements-borrowed-ended.c`,
`elements-borrowed-out.c`; `test/Driver/safe-fix-elements-borrowed.c`,
`safe-fix-elements-split.c`; `test/Guards/element-of-a-local.c`; the slots of
`slots.c`, `field-address.c`.

## Measured gates

The rules decide when a file compiles; the code that is made is the same.
