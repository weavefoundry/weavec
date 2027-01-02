# RFC 0063: Owners by the result

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-25
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Amends [RFC 0043](0043-ownership.md) §2 and
  §3, and its amendments 26 and 75 (what a call takes or leaves by its result,
  for a function of another file too), [RFC 0057](0057-foreign-code-by-contract.md)
  §3.2 (a contract may say it), and
  [RFC 0061](0061-owners-from-uses.md) (the fixer writes it). What runs is
  unchanged.

## Summary

Most C functions that take or give a block do so only if they succeed:

```c
int list_add(struct list *l, struct item *it);       /* 0: the list has `it` */
int read_file(const char *path, char **out);         /* 0: `*out` is a block */
void *(*grow)(void *old, size_t size);               /* null: `old` is as it was */
```

Safe C has followed this since amendments 26 and 75, but only where it can read
the function's body. A header had no way to say it: `WEAVEC_OWNED` takes the
block whatever the function returns. This RFC adds the condition to the
annotation:

```c
int list_add(struct list *l, struct item *WEAVEC_OWNED_IF(return == 0) it);
int read_file(const char *path, char *WEAVEC_OWNED_IF(return == 0) *out);
void *WEAVEC_OWNED (*grow)(void *WEAVEC_OWNED_IF(return != NULL) old, size_t);
```

The function's body is checked against it, and each caller tests the result
before it uses, releases or leaves the block, as it does now for a `static`
function.

## Motivation

A trial in which a model converted cJSON, and every multi-file program written
to test this language, met the same two shapes.

**A function that takes a block, or fails.** With `WEAVEC_OWNED`, the failing
path must release the block inside the function, and each caller that releases
it (`if (list_add(l, it) != 0) { item_free(it); return -1; }`, which is
correct C) is a use after a move. The rule asks for another design and for a
change of every caller. `weavec fix` did worse: for the hook `grow`, given
`realloc`, it wrote `WEAVEC_OWNED` and deleted the release of the old block,
which leaks it.

**A function that fills a pointer, or fails.** `char *text = NULL; if
(read_file(path, &text) != 0) return -1;` is `owner-leak`: the call may have
left a block there, whatever it returned. The fix is a `free(text)` which does
nothing.

Rust says the first with `Result<(), Item>` and the second with
`Result<String, Error>`: the type of the result says who has the block. C says
both by the result's value and in prose. This writes the prose down.

## Soundness

- **Bugs caught.** In the body: a path that returns a success and still holds
  the block (a leak), one that returns a failure after it gave the block up
  (the caller releases it again), and one that fails with a block in `*out`
  (nobody releases it). In a caller: a release or a use of the block where the
  function has it, no release where the function does not, and a result that
  nothing tests.
- **Bugs deliberately not caught.** None that `WEAVEC_OWNED` caught.
- **Accepted false traps.** None: nothing changes at run time. A function whose
  result does not say who has the block by its sign, or by whether it is null,
  cannot use it: `return == 7` is `bad-annotation`.
- **Assumptions.** Those of RFC 0043: a function that is not safe keeps what
  its declaration says. Where one breaks it, the block is released twice, which
  the allocator traps, or never.

## Detailed design

### 1. The condition

`WEAVEC_OWNED_IF(c)` is `WEAVEC_OWNED` with a condition: everything that is so
of an owner is so of it (its pointee is typed memory, a local is not passed to
it, `free` may release it). `c` is over the function's result, written
`return`:

- `return`, `!return`;
- `return op 0`, where `op` is one of `==`, `!=`, `<`, `<=`, `>`, `>=`; `NULL`,
  `nullptr` and `false`, and an enumerator of the program whose value is zero,
  are 0 here; and `return == true`, `return != true`.

The result is a number, a `bool`, an enumeration or a pointer. The checker
reads the condition as a set of signs (negative, zero, positive; null is zero,
any other pointer positive), as amendment 75 does.

It is written after the `*` of a parameter (the function takes the block if the
condition holds), or after the first `*` of a parameter that points to a
pointer (`T *WEAVEC_OWNED_IF(…) *out`: the function leaves a block there if the
condition holds). It may be in the type of a pointer to a function, and in a
contract (`WEAVEC_FOREIGN`). Anywhere else (a field, a result, a local, a
global) it is `bad-annotation`.

### 2. The body

At each `return`, for each sign that the returned value may have (as amendment
75 finds it: a constant, a comparison, a call's result):

- **A parameter that is an owner**: with the condition, it holds no block
  (`owner-leak` if it may); without it, it holds the block it was given
  (`owner-moved` if it may not, unless it was null).
- **A parameter that points to an owner**: without the condition, what it points
  to is null, or as the caller left it (`owner-leak` if it may be a block that
  the function put there).

What the block owns, where the function did not take it, is whatever the
function left there: the caller releases it with the function that releases a
whole one.

### 3. A caller

- **An owner that is given**: moved where the result says so, the caller's
  where it does not, and either until the result is tested (amendment 75). An
  argument that is no variable (`list_add(l, item_new())`) is an error: with a
  failure nothing would own it.
- **A place whose address is given**: where the result says that nothing was
  left, null, if it was null before the call (amendment 26).

A `static` function needs no annotation, as before. The annotation holds for a
function that this file defines too, and is then checked twice: here and there.

### 4. Declarations and pointers to functions

The condition is part of what a declaration says of a pointer: two declarations
of a function agree on it (`bad-annotation` in one unit, `definition-mismatch`
at the link), and a function given to a pointer has the condition of the
pointer's type (`owner-source`). The table's `realloc` takes its block if it
returns one: it is given to a pointer whose parameter says `WEAVEC_OWNED_IF(return)`,
and to one that says `WEAVEC_OWNED`, as before.

### 5. The fixer

A function whose body takes a parameter's block with some signs of its result,
and leaves it with the others, may mean one of two things: the caller has the
block again where the function fails, or nobody thought of it. Its callers say
which:

- One of them gives the block up after the call, in this file or another (the
  fact `left`): the fix writes the condition that the returns show, on every
  declaration.
- None does, and one forgets the block (the fact `forgotten`): the function
  releases it where it fails, as RFC 0061 had it.
- No caller is seen: the condition, which changes nothing of what the program
  does.

A pointer to a function that is given `realloc` gets `WEAVEC_OWNED_IF(return)`.

"Remove the release" (RFC 0061 amendment 14) is a _choice_ where the release is
under a test of the call's result and the function's body is not in the file,
until the file that has it shows that the function takes the block whatever it
returns (the fact `takes`).

## Annotation surface

One macro, `WEAVEC_OWNED_IF(condition)`, which expands to
`[[clang::annotate_type("weavec.owned", "condition")]]` under Clang and to
nothing elsewhere.

## Diagnostics

No new rule. `owner-leak`, `owner-moved` and `bad-annotation` gain the messages
of §1 and §2.

## Drawbacks

One more annotation to know. It replaces a longer way: a function that
releases the block itself when it fails, and says so.

## Alternatives

- **Reading it from the body at the link.** A header alone would not say what a
  caller must do, and a caller is checked without the other file.
- **Naming the result's meaning on the function** (`WEAVEC_FAILS_IF(return != 0)`,
  for all its parameters). Shorter where a function has two such parameters,
  but the parameter is where a reader looks, and one function may take one
  block always and another only if it succeeds.
- **Writing the condition over named constants** (`return == LIST_OK`). An
  enumerator that is zero is allowed; one that is not would need the exact
  value kept apart from the other positive ones on every path.

## Prior art

Clang's `try_acquire_capability(true, …)` states a lock's condition by the
result. SAL's `_When_(return == 0, _Post_…)` has this RFC's condition and its
spelling of the result. Cyclone and Checked C have neither. Rust returns the
value it did not take in the error.

## Unresolved questions

None that hold this back.

## Future work

Bounds by the result: `ssize_t read(…)` fills as many bytes as it returns, which
the table says of the library's functions only.

## Implementation amendments

1. **A struct that a function fills in (§1, §2, §3).** `if (!parser_init(&p))
   return 1;` is how C makes an object that owns several blocks, and there was no
   way to say that a failed `parser_init` leaves nothing in `p`: its caller had
   to release `p` on both paths, or was `owner-leak`. The condition may stand on
   the struct that a parameter points to:

   ```c
   int parser_init(struct parser WEAVEC_OWNED_IF(return != 0) *p);
   ```

   With the other results the function leaves no owner in it: each is null, or as
   it was. The body is checked at each `return`, as for `*out`, and a caller
   whose test says that it failed has nothing to release. On a struct that is
   passed by value, or further than one pointer away, it is `bad-annotation`.

   `weavec fix` writes it. Where a caller loses what the call may have left, the
   rules know the results with which it is there (`if (!next(&p, &token)) {
   failed = 1; break; }`, and a loop that releases the others): the fix asks for
   the condition that leaves nothing with those; the file
   that defines the function reports the results with which it leaves nothing
   (the fact `empty`), and the annotation is written if they agree. If they do
   not, the fix is the release in the caller.
   Tests `test/Safe/ownership-result-struct.c`,
   `test/Driver/safe-fix-owned-if-struct.c`.

   *Alternative:* the condition on every owner in the struct. It belongs to the
   struct's type there, which other functions fill in too.
2. **`return realloc(p, n);`** with `WEAVEC_OWNED_IF(return != NULL)` on `p` was
   an error: null was said to come back after `p` was released. `realloc` leaves
   the block where it returns null, so the wrapper does what it declares.
3. **A struct within one that the caller made (amendment 1).** `if (queue_init(
   &s->queue, 8) != 0) { free(s); return NULL; }` had one fix, to release the
   queue that was not made. The condition on `queue_init`'s parameter is proposed
   first there too, as it is where a local ends. Test
   `test/Safe/ownership-result-struct.c`.
4. **`WEAVEC_OWNED_IF(return > 0)` with `return n;` (§3).** The body was read by
   the constants that it returns, and any other value was taken to be of every
   kind. What the tests on the way to the `return` say of a local or a parameter
   is read now: `if (n > 0) { *out = p; return n; }`. An error names what the
   value may be. Test `test/Safe/ownership-result-tested.c`.
5. **An annotation after the parameter list (§1).** `int item_new(struct item
   **out) WEAVEC_OWNED_IF(return == 0);`, as an attribute of a function is
   written, was accepted and meant nothing: the errors that followed asked for
   the annotation that seemed to be there. It is `bad-annotation` now, whichever
   annotation of a type it is, and so is one on a number. In C++ a member
   function says there that it keeps its object (`WEAVEC_ESCAPES`) or does not
   (`WEAVEC_BORROWED`), which stays. Test `test/Safe/annotation-places.c`.
6. **Flags.** `ok = decode(img, f);` says with which results `img` owns a block,
   and what `ok` says was forgotten where two ways met of which one knew more:
   after `if (!ok) report();` the state is null on one of them and "as `ok`
   says" on the other. Both say what `ok` does, so what `ok` says stays. A flag
   may also be a comparison of the result with null (`ok = error == NULL`).
   Tests `test/Safe/ownership-result-flags.c`,
   `ownership-result-flags-errors.c`.
7. **A result that says what was tested.** `if (status != 0) image_close(img);
   return status;` takes the block exactly when it returns 0, and was an error
   for `WEAVEC_OWNED_IF(return == 0)`: at the one `return`, the two ways had
   met, and the function returned "any number" with the block and without it.
   What a `return` gives is a question like the condition of an `if` now, so the
   paths that a test of the same value tells apart (RFC 0043, amendment 123)
   stay apart up to it, and each is judged by the numbers that its test left
   possible. The value may be a local or a member that nothing assigns in
   between, its negation (`return !ok;`), a comparison, or a `?:` that asks for
   it (`return status ? -1 : 0;`). Arithmetic says nothing: `return -status;`
   stays an error. Test `test/Safe/ownership-result-paths.c`.
8. **Returns before anything took the block.** `if (p->full) return 0;` ahead of
   the statements that store the parameter was asked for what they put below it,
   since the parameter's copies were taken together for the whole function: an
   error at a return that has done nothing. A return that stands before the
   first copy of the parameter, outside loops, is asked only for what the
   function did until there. Test `test/Safe/ownership-result-early.c`.
9. **Structs that are passed by value.** `bool list_push(struct list *l, struct
   item it);` is how most C programs append to an array, and the function leaves
   what `it` owns to its caller where the array cannot grow. There was no way to
   say that: each error had only a release in the callee to offer. Now
   `WEAVEC_OWNED_IF` may stand on such a parameter, before its name: `struct
   item WEAVEC_OWNED_IF(return) it`. Each owner of the struct is then as a
   parameter that is an owner: taken with the results for which the condition
   holds, and as it was given with the others. The body is checked for each of
   them at each `return`, a caller has them again after a test (RFC 0043,
   amendment 290), a function given to a pointer agrees with the pointer's type,
   and `weavec fix` writes the condition where the body shows it, on each
   declaration. Tests: `test/Safe/ownership-result-structs.c`,
   `test/Driver/safe-fix-owned-if-struct.c`.
10. **A destructor that may refuse, and an initializer with inputs (amendment
    1).** Two shapes of C libraries could not be said. `stream_end(&s)`, which
    releases what `s` owns or returns an error and leaves it, says both: `int
    stream_end(struct stream WEAVEC_OWNED_IF(return != 0) *WEAVEC_DROPS s);`.
    With `WEAVEC_DROPS` the other results leave every owner null, also one that
    held a block before: the body is an error where one is as it was, and a
    caller whose test says so has nothing to release. Without it, the condition
    is of what the function puts there, as before. And `stream_init(&s)` with
    `WEAVEC_OWNED_IF(return == 0)`, whose struct has inputs that the caller
    sets, could only assign the whole struct: `s->state = NULL;` was said to
    lose a block. The struct holds nothing until the function succeeds, so an
    owner in it that the function has not read yet is set without a question, as
    in a function that sets every member (RFC 0043, amendment 25); a caller in
    another file that gives it a full one leaks that. Test:
    `test/Safe/ownership-result-destructor.c`.
11. **A `static` function between the caller and the block.** A function that
    other files see often only hands its parameter to a `static` one of its
    file, which takes the block where it succeeds and leaves it where it does
    not. Nobody in the file releases the block then: the public function returns
    what the other gave, and its callers, who read that result, do. So the fixer
    does not write a release into the `static` function: it reads from the
    block's way through the public one that the failure is told to those
    callers, and gives the public parameter `WEAVEC_OWNED_IF`. A `static`
    function whose own callers all end there keeps what amendment 78 of RFC 0061
    says.
12. **The other files, for `*out` and for what is kept.** `if (read_value(&at,
    &v) < 0) continue;` loses nothing where `read_value` leaves null in `v`
    when it fails. The file that has its body now says so to the fixer, as it
    does for a struct (amendment 1), which writes `WEAVEC_OWNED_IF(return >=
    0)` for the `WEAVEC_OWNED` of every declaration, in each file
    (`reportEmpty`, `failedWant`, `Fixer::addCondition`). And a parameter may be
    `WEAVEC_OWNED_IF(return) WEAVEC_ESCAPES` (RFC 0043, amendment 100): the
    block is below another argument with each result that says it was taken,
    which the body is checked for.
13. **Callers that test a result in two ways.** One caller of `record_open`
    asks for `< 0`, another for `== 0`. Each shows a condition, `return >= 0`
    and `return == 0`, and two facts are a choice (RFC 0049). Where the file with
    the body shows that both hold, the one that asks for the most holds for
    every caller, and the fixer writes that. Test:
    `test/Driver/safe-fix-inside.c`.
