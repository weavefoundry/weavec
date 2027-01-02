# RFC 0069: Kept by another parameter

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-27
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Amends [RFC 0041](0041-safe-c.md) §5
  (`WEAVEC_BORROWED` members, `WEAVEC_ESCAPES`),
  [RFC 0043](0043-ownership.md) §5 (what a call keeps) and
  [RFC 0048](0048-safe-code-without-the-shadow.md) §4 (kept parameters, in
  Safe C++).

## Summary

A function that starts a lexer, a cursor or a reader keeps what it is given in a
struct of its caller:

```c
struct lexer { const char *WEAVEC_BORROWED at; int line; };

void lexer_init(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) source);

int count(const char *source) {      /* borrowed for this call, as usual */
  struct lexer lx;
  lexer_init(&lx, source);           /* `lx` holds a borrow of `source` */
  …
}
```

`WEAVEC_KEPT_BY(lx)` says so. The body may store the parameter in a
`WEAVEC_BORROWED` member of what `lx` points to, and nowhere else. A caller's
struct holds a borrow of what the caller gave, as if the caller had made the
assignment. A function that only one file declares needs no annotation, and
`weavec fix` writes it on the others.

A function that keeps a parameter, or returns a pointer into one, can also be
given to a pointer to a function. The type of the pointer has to say so now, in
C and in C++: a call through one that did not could leave the address of a dead
local in memory.

## Motivation

Until now such a function had one annotation to choose, `WEAVEC_ESCAPES`: the
parameter may be stored anywhere, for ever. Each caller then needs it for its
own parameter, and so on up to `main`: the source text of a parser, borrowed by
every function on the way, had to be declared as kept by all of them. The two
trials of interpreters met it first thing (`lexer_init`, `vm_init`), and the
error they saw, "'source' is borrowed for this call and cannot be stored", named
nothing better. In Rust this is `fn new(source: &'a str) -> Lexer<'a>`, one of
the first things that a program writes.

The workaround, a function that returns the struct by value, exists
(`WEAVEC_LIFETIMEBOUND`), but it is not how C programs start their structs, and
it does not help one that sets a second text later.

## Soundness

- **Bugs caught.** The use of `lx.at` after the block that `lexer_init` was
  given is released or changed; a struct that outlives what it was given; a
  body that keeps the parameter elsewhere than it says. With §4, a hole of the
  rules before it: a function that keeps what it is given, called through a
  pointer whose type does not say so, was given the address of a local, which
  the caller left in its frame. After the caller returned, the kept pointer
  read whatever came to that frame next, and no guard stood in the way in a
  fast build.
- **Bugs deliberately not caught.** That a local whose scope has ended is still
  kept by a struct is no error when it compiles, as for a borrow that the
  function stores itself; the local is placed on the heap and the read stops
  the program.
- **Accepted false errors.** A function that keeps a parameter cannot go into a
  `std::function`, whose type has no place to say it, though each call of it may
  give what lives long enough. It can be a function pointer, a template's
  parameter, or keep a copy.
- **Assumptions.** Those of RFC 0041: a function that is not safe keeps what
  its declaration says. A pointer to a function that a system header declares is
  the library's, and its contract is the table's.

## Detailed design

### 1. The annotation

`WEAVEC_KEPT_BY(p)` is written after the `*` of a parameter that is a borrowed
pointer. `p` is another parameter of the function: a pointer to a struct that
the function may change and that has a `WEAVEC_BORROWED` member, itself or in a
struct within it (or a struct that the file does not define: its own file checks
that). Anywhere else, or with another name, it is `bad-annotation`.

It is a weaker `WEAVEC_ESCAPES`. Where a rule asks whether a parameter's address
may outlive the call (a local that is given is placed on the heap, RFC 0041 §6),
it answers yes.

In the body, the parameter is borrowed for the call, with one exception: it, or
a part of the object it points to (`c->name`), may be stored in a
`WEAVEC_BORROWED` member of what `p` points to, directly, through a local that
points into `*p`, or by a call of a function that says it keeps it there. A
global, another parameter, a member behind a pointer in `*p`, or `p` after the
function assigned it, is `escape` as before. So is what a `WEAVEC_BORROWED`
member of the parameter's own struct points to: that is somebody else's.

### 2. A caller

After `lexer_init(&lx, s)`, `lx` holds a borrow of `s`, exactly as after `lx.at
= s`: `free(s)` ends it, a copy of `lx` holds it too, and `return lx.at` is a
borrow of `s`. If the first argument is not a struct of the caller's own but its
parameter's, the caller keeps `s` there as well, and says so. If it is anything
else (a global, a block of the heap), `s` must be able to stay: `escape`.

A function that takes `&lx` and says nothing of what it keeps leaves in `lx`
what was there, or what lives as long as the program: a function of another
file that keeps an argument in it would say so.

### 3. Inference and the fixer

A function that no other file can see declared (it is `static`, or its file
declares it alone) is read instead: a parameter whose every store goes to one
other parameter's struct is kept by that. If another file declares it all the
same, the link compares the two declarations (RFC 0051 §5) and reports
`definition-mismatch`; the parameters' names are not compared, their positions
are.

For the others the error carries the fix, *certain*, on every declaration. If
the function also stores the parameter elsewhere the fix is `WEAVEC_ESCAPES`,
which includes it.

### 4. Pointers to functions

The type of a pointer to a function has the annotations of its parameters, in C
and in C++:

```c
typedef void initfn(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) s);
struct ops { char *(*skip)(char *p WEAVEC_LIFETIMEBOUND); };
```

A function is given to a pointer (by an initializer, an assignment, an argument
or a `return`) only if the type says at least what the function does: that it
keeps a parameter (`WEAVEC_ESCAPES`, or `WEAVEC_KEPT_BY` with the same keeper)
and that it returns a pointer into one (`WEAVEC_LIFETIMEBOUND`; in Safe C++ the
types already decide that one). Otherwise it is `escape`. Comparing a function
with a pointer gives it to nothing.

What a function asks of its callers, or does for them, is compared too, as
owners were (RFC 0043, amendment 23), each under the rule that a caller would
break:

| The function says | The type of the pointer does not | Rule |
| --- | --- | --- |
| `WEAVEC_SHARES` | Nobody releases the share | `owner-count` |
| `WEAVEC_BORROWED`, of a struct by value | Nobody releases what it owns | `owner-source` |
| `WEAVEC_LOCKED` | It is called without the lock | `lock-held` |
| `WEAVEC_UNSHARED` | It is called with what other threads have | `thread-share` |

The reverse is an error for `WEAVEC_SHARES` and `WEAVEC_BORROWED` (a share that
nobody counted, a struct that is released twice) and for `WEAVEC_DROPS` (a
struct that nobody releases). A function that says `WEAVEC_DROPS` may be given
to a pointer that does not: its callers find the struct empty.

A call through a pointer is checked by what its type says, as a call by name is
by the declaration: what is given must be able to stay, a local that is given is
placed on the heap, the result borrows.

In C++ the same holds for a lambda that becomes a function pointer and for a
pointer to a member function. A function, a lambda or a functor that keeps a
parameter and that is put into an object that hides which one it is (a
`std::function`, a `std::bind_front`) is `escape`: nothing that calls it could
know. A template that is given a function sees the type of a pointer without its
annotations, so a function that keeps a parameter is given as a lambda that
calls it and says so itself; the body of the template is then checked with that.

### What is left out

- Keeping what another struct's `WEAVEC_BORROWED` members point to (`out->at =
  in->at`, `*out = *in`), which is `escape` between two parameters. It would
  need an annotation that names the member.
- `WEAVEC_KEPT_BY` in Safe C++, whose constructors and views say the same by
  their types.

## Alternatives

- **A rule by types alone**: every parameter could be kept by every struct that
  has a member of its type. No annotation, but each call of `lexer_error(&lx,
  text)` would tie `lx` to `text`, and a struct that the caller sees no members
  of would have to be tied to everything.
- **`WEAVEC_ESCAPES` on the parameter and `WEAVEC_LIFETIMEBOUND` on the
  struct.** Two existing annotations that would mean a third thing together.
  Clang's `lifetime_capture_by(p)` has the shape of `WEAVEC_KEPT_BY(p)`. It is
  there for warnings about temporaries in C++, and it does not promise that the
  parameter is kept nowhere else.
- **An error at the call through a pointer** rather than where the function is
  given to it. The call cannot know which functions the pointer may hold.

## Test plan

`test/Safe/kept-by.c`, `kept-by-annotation.c`, `function-pointers-keep.c`,
`function-pointers-callers.c`, `cxx-function-pointers-keep.cpp`; `test/Guards/kept-by.c`,
`function-pointer-keeps.c`; `test/Driver/safe-fix-kept-by.c`,
`definitions-kept-by.c`.

## Implementation amendments

1. **A struct given by value** (§1, §2). A library takes its reader as a struct
   of a function and its context (`struct source { …; void *WEAVEC_BORROWED user;
   }`), and copies it whole: `d->src = src;`. Nothing could be written that
   allowed it. `WEAVEC_KEPT_BY(d)` may now stand on a parameter that is a struct
   with `WEAVEC_BORROWED` members, before its name: `struct source
   WEAVEC_KEPT_BY(d) src`. What those members point to is kept in `*d`, so the
   caller's struct is a borrow of each. The body may store the struct, a member
   of it, or a struct made of parameters that are kept by `d`, in a member of
   `*d` or in all of it. It is inferred, and written by `weavec fix`, as for a
   pointer. A struct that is reached through a pointer (`d->src = *src;`) stays
   `escape`: the caller sees that `src` is kept, and not what it holds; the note
   says to take it by value. Tests `test/Safe/kept-by-value.c`,
   `test/Guards/kept-by-value.c`, `test/Driver/safe-fix-kept-by-value.c`.
2. **A struct that is made of a parameter's members.** `struct chunk c =
   {in.data + at, n}; *out = c;` was `escape`, where `out->data = in.data + at;
   out->len = n;` was accepted: a struct stored as a whole is what its
   initializer gave it, if nothing else may have filled it. Test
   `test/Safe/kept-by-whole-struct.c`.
3. **Cursors.** A struct with `WEAVEC_BORROWED` members that a function moves
   along (`struct bytes b = *r; b.at += n; *r = b;`) or splits (`out->at =
   r->at; r->at += n;`) needed a rewrite member by member, or was `escape`. A
   local struct that holds only what the parameter's held may be stored back in
   it as a whole. And what a member of the parameter's struct borrows may be
   kept by the struct of another parameter that the declaration names, `struct
   bytes *WEAVEC_KEPT_BY(out) r`: the caller knows what its own struct borrows,
   so that what it gave `out` ends with that, not with `r`. That is so of the
   members of the struct itself; what another struct that a member points to
   holds, a caller doesn't see, and it stays an error. Test
   `test/Safe/slices.c`.
4. **Names from a typedef, and stepped parameters.** A function declared through
   a typedef has no names for its parameters there, and `WEAVEC_KEPT_BY(p)` in
   its definition names those of the definition: the names are the typedef's, or
   else the definition's. A parameter that was only stepped (`p++`, `p += n`),
   or was assigned parts of itself, is still a part of what the caller gave, and
   may be stored where `WEAVEC_KEPT_BY` says. One whose address was taken may
   not. Test `test/Safe/parameters-assigned.c`.
5. **What a local struct holds** (§1, §3). A parser takes its text apart with
   small structs and a helper: `struct slice rest = input, line;
   take_until(&rest, '\n', &line); take_until(&line, ' ', &out->method);`. Here
   `take_until` keeps in its last argument what the first one holds, and the
   parser keeps in `*out` what `input` holds, by way of `rest` and `line`. It
   was `escape`, because the address of a local was given to a parameter that is
   kept. If no pointer in the struct that keeps it may point to a struct of the
   local's type, by the types, then what is kept is what the local holds, and
   that is followed through its initializer, its assignments, the calls that
   fill it and the functions that return a part of it. If one may, it is
   `escape` as before. The members of what a parameter points to count as a
   whole too (`v->copy = *s;`, `*out = from->lines[i];`), as each
   `WEAVEC_BORROWED` member of them did, which replaces the last part of
   amendment 1. An element of an array in the struct (`out->headers[n] = line;`)
   is a part of the struct.

   A struct taken by value is what the caller lent, unless the function stores
   something else in it. That was not looked at: `in = (struct slice){text, 3};
   return in;`, with `text` an array of the function, compiled, and the caller
   read a local that had ended (its own block, zeroed, since the array is placed
   for that). Now what is stored in such a parameter is followed as in a local,
   a borrow of another parameter is that parameter's, and one that holds
   something of the function's own may not be returned or kept: `escape`. Tests
   `test/Safe/kept-by-contents.c`, `kept-by-value-filled.c`,
   `test/Guards/slices-kept.c`.
6. **What a struct holds, and what is in it** (§1, §3, amendment 5). `p->now =
   lex(&p->lexer);` keeps in a parser the token that its lexer read, a slice of
   the text that both were given. It was `escape`: the token is of the lexer,
   and the lexer is a part of what `p` points to, which the function may not
   keep. But the token points to what the lexer *holds*, not into it. For a
   function that the file defines, that is read in its body: a parameter is used
   only to read and to write what it points to, or is given to functions of
   which the same is known; its address, and that of a part of the struct, is in
   nothing that the function returns, stores or keeps. For a function of another
   file the types say it, as in amendment 5: no pointer in the result, or in
   what keeps it, may point to a part of the struct. What a call returns, or
   keeps, is then what the struct holds, so it may be stored where that may be,
   and returned if the struct is a local that was given nothing of the
   function's own (`struct lexer l = {.source = "abc"}; return lex(&l);`).
   Neither is said of a struct with an owner: what that owns ends with it. The
   types do not see a cast (`(const char *)r->words`), so a function that keeps
   or returns the bytes of a struct that also holds a borrow is `escape` where
   other files call it, and one that only its file calls is taken to give out
   the struct itself. A pointer made from a member of a local struct
   (`{.at = word.at + 1}`) is of what the struct holds too. Tests
   `test/Safe/kept-by-held.c`, `held-as-bytes.c`, `kept-by-parts.c`.
7. **Kept by more than one, and pointers that a call fills** (§1, §2). `static
   void split(const char *line, const char **key, const char **value)` stores
   what it is given in two places, and one `WEAVEC_KEPT_BY` could not say so:
   the body was `escape`, and the advice, `WEAVEC_ESCAPES`, kept every caller
   from giving it a local's text. A parameter may now say it for each place, one
   after the other: `const char *WEAVEC_KEPT_BY(key) WEAVEC_KEPT_BY(value)
   line`. The compiler finds them where a file's functions have no other
   callers, and `weavec fix` writes one in a round. What is checked of one place
   is checked of each: in the body, at a call, and for a function that is given
   to a pointer.

   And what a caller has afterwards is a borrow whatever it is: `const char
   *key; split(line, &key, &value);` makes `key` one of what `line` points into,
   and of what is below that, as the result of a function that returns it is. A
   struct that such a call fills is too (`entry_at(table, 3, &e)`), unless it
   can hold a pointer to the table itself, which stays where it is. Both are so
   once the call has done the rest: `next_entry(table, &e)` ends what `e` was,
   and gives it anew. A local pointer that every call is given to be filled from
   the function's own storage, and nothing else, may not be returned.
8. **What a call returns of a local struct may be read.** A function that made a
   lexer on its stack, called `next(&lexer)`, which returns the token inside it,
   and returned the lexer was `escape`: the result points into the struct, and
   something may be stored through it that the struct may not keep. Nothing is
   if the function only reads members through the result, or compares it: `if
   (next(&lexer)->kind == END)`, `struct token *t = next(&lexer); if (t->kind)
   …`. A result that is copied, passed on or written through still counts. Test:
   `test/Safe/ownership-emptied-together.c`.
9. **Through a local, and names in declarations (§2, §3).** `struct state *st =
   s->state; st->head = h;` was an error where `s->state->head = h;` was none,
   for `h` with `WEAVEC_KEPT_BY(s)`: a local that is given only a block that a
   struct owns points into that struct. `s->in = s->in;`, beside a count, stores
   nothing new, however `s` was reached. And the annotation that the compiler
   infers for a function of one file names the keeper as each declaration does,
   which may have another name for it, or none. Tests:
   `test/Safe/kept-by-through-local.c`, `test/Safe/counted-pair-shrinks.c`.

## Measured gates

The rules decide when a file compiles; the only change to what is compiled is
the placement of a local that is given through a pointer that says it keeps it.
The test cases, the documentation's examples and the trial projects give the
same results as before it.
