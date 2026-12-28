# RFC 0071: Indexes that are always outside

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-28
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Adds a rule to
  [RFC 0042](0042-typed-memory.md) §3 and
  [RFC 0056](0056-bounds-without-declarations.md) §2. Nothing it says of bounds
  when the program runs changes.

## Summary

A safe function's index is compared with a bound when the program runs. Some
indexes can only fail that comparison, and the declarations show it:

```c
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) items;
  size_t len, cap;
};
void push(struct vec *v, int x) {
  v->items[v->len++] = x;      /* error: [weavec-safe:index-bound] */
}
```

The rule `index-bound` reports such an access when it compiles, with the bound
it is outside of and, where the struct shows one, the count that was meant.

## Motivation

The mistake above is an easy one to make, and an assistant that wrote a linker in
a trial of WeaveC made it: the bound names the elements in use, and the first
push is one past them. It compiled without a word. The program then stopped at
its first push, which costs a build, a run and the reading of a report, or comes
to light only in the test that reaches it. The same holds for a loop that goes on
while `i <= n`, and for `a[i + 1]` in a loop over all of `a`.

An error that comes with the compile is what makes a rule cheap to follow, for a
person and for an assistant that reads errors in a loop. The compiler has both
sides of these comparisons in its hands.

## Soundness

- **Bugs caught.** Accesses that are out of bounds each time they run, or in the
  first or the last turn of a loop that has any. All of them trap today.
- **Bugs deliberately not caught.** Every index whose place depends on a value
  that the rule does not follow: a copy of the count in a local, a conversion to
  fewer than 32 bits, a loop that may end early. The comparison when the program
  runs stays for all accesses, reported or not, so nothing rests on the rule.
- **Accepted false traps.** None. Code that never runs may hold such an access;
  what constants switch off (`if (N > 4)`) is not looked at, and the rest is an
  error that says the truth about the access. A count of 2^32 or more that is
  converted to an `int` may name an element after all; the rule takes the
  conversion to keep the number, as its writer did.

## Detailed design

### 1. What is compared

The rule reads `p[i]` in the body of a safe function, C or C++, where

- `p` is a variable or a member that is an array of a constant size, or whose
  declaration says `WEAVEC_COUNTED_BY`, `WEAVEC_SIZED_BY` or their `_OR_NULL`
  forms, and
- `i` is a constant, or a place that holds a number, plus a constant. `n++` is
  the place `n`.

An access whose address alone is taken (`&p[n]`) is none, nor is what `sizeof`
is given. The access is an error when

- the index is a negative constant,
- the bound and the index are constants, and the index is not below the bound, or
- the index is the place that the bound names, plus zero or more.

"The place that the bound names" is the member of the same object, spelled the
same (`v->items[v->len]`, `data_[size_]`), a global, or the parameter. A
parameter's bound is that of the function's start, so neither the pointer nor the
count may change anywhere in the function: `while (n-- > 0) sum += a[n];` is
right.

An array of one element at the end of a struct may run on, and is left alone.

In C, reading through a pointer declared `WEAVEC_COUNTED_BY(0)`, an end, is the
same error. (Safe C++ has `index-single` for it.)

### 2. The first and the last turn of a loop

In `for (…; i < E; i++)`, or with `<=`, the last turn has `i == E - 1`, or `E`;
with `i--` and `>` or `>=` it is `E + 1`, or `E`. `while (i < E) { …; i++; }` is
the same loop. The first turn of `for (i = E; …)` has `i == E`. An access
`p[i + k]` that each turn makes is then compared as in §1, with that value in the
place of `i`. This needs

- that the body only reads `i`, and does not change the count or the pointer:
  for a member, no store to it and no call that is given something it could be
  changed through,
- that nothing leaves the loop or a turn early: no `break`, `continue`,
  `return`, `goto` or `throw`, and no call that does not return, and
- that the access is not under a condition of its own (`i < n && a[i]`, the arm
  of an `if`).

Where the loop has no turn at all, there is no access. This is the only case in
which the error speaks of something that may not happen. (A loop that has none by
its constants is left alone.)

### 3. Blocks, containers and calls

A local that is only ever `malloc(E)`, `calloc(E, sizeof(T))` or
`malloc(E * sizeof(T))`, or a call of any function with Clang's `alloc_size`, has
`E` elements where `E` reads only variables declared before it that the function
does not change, members that nothing in the function changes, and `strlen` of a
text that is only read.

A container of the library whose table row has `counts(data, …)` has `v.size()`
elements: `v[v.size()]` is an error, and `v[i + 1]` in a loop over all of them, if
the body of the loop does not resize `v` and calls nothing that could. So is
`v[n]` after `std::vector<T> v(n)`, if nothing in the function resizes `v`. A
`std::string` has one element more, which is zero, and is left alone.

A call of a function of the table always uses the bytes that its row says:
`strcpy(p, s)` needs `strlen(s) + 1` of them. It is an error where the block has
fewer, by the same comparison. Where both numbers are constants, Clang has a
warning of its own.

## Annotation surface

None.

## Diagnostics

One rule, `index-bound`:

```text
vec.c:6:11: error: 'v->items[v->len++]' is always out of bounds: 'items' has 'v->len' elements [weavec-safe:index-bound]
vec.c:6:11: note: a bound says how many elements there is room for, not how many are in use: if 'items' has room for 'cap' of them, declare it 'WEAVEC_COUNTED_BY(cap)'
sum.c:3:37: error: 'a[i]' is out of bounds in the last turn of its loop, which goes on while 'i <= n': 'a' has 'n' elements [weavec-safe:index-bound]
sum.c:3:37: note: let the loop go on only while 'i < n'
vec.cpp:4:18: error: 'v[i + 1]' is out of bounds in the last turn of its loop, which goes on while 'i < v.size()': 'v' has 'v.size()' elements [weavec-safe:index-bound]
copy.c:6:3: error: 'strcpy' always writes past the end of 'p': 'p' has 'strlen(s)' elements [weavec-safe:index-bound]
copy.c:6:3: note: a text ends with a NUL, which needs a byte too: make room for 'strlen(s) + 1'
```

The note names another count when the struct has exactly one other integer
member. No fix is written: the bound is a decision about the data, and
`weavec fix` leaves decisions to the reader.

## Drawbacks

A program that is written to stop at such an access, as WeaveC's own tests are,
has to hide the index from the rule.

## Alternatives

- **Clang's `-Warray-bounds`** compares constants with the sizes of arrays. It
  knows no bound that a program declares, and is a warning, which a build prints
  among others.
- **Ask the optimizer.** After inlining and loop analysis, more comparisons turn
  out to be constant. But what it finds depends on the optimization level and on
  the version of LLVM, and a program that compiles today would not tomorrow. An
  error has to come from a rule that can be read.
- **Follow values.** Copies of a count and conditions on paths would show more.
  The cases above are common, and need none of it.

## Prior art

Rust rejects a constant index into an array (`unconditional_panic`) and says
nothing of a slice's length. Clang's `-fbounds-safety` leaves these to the check
when the program runs, and warns of some constants.

## Implementation amendments

1. **Counts that are constants with a name.** `WEAVEC_COUNTED_BY(SLOTS)`, with an
   enumerator or a macro whose value is a constant expression, was read as the
   name of a count that nobody declares, and no index was compared with it. Its
   value is the bound now (RFC 0041, amendments 38 and 39), unless a member of
   the struct, a parameter or a variable beside it has the name. The error gives
   the name and the number. Test `test/Safe/bounds-by-macros.c`.

## Measured gates

- `test/Safe/index-bound.c`, `index-bound-blocks.c`, `cxx-index-bound.cpp`,
  `cxx-container-indexes.cpp`.
- No error in the regression projects, the corpus or the documentation's
  accepted examples that is not a bug there.

## Unresolved questions

None.

## Future work

A local that is a copy of the count, and `std::deque`.
