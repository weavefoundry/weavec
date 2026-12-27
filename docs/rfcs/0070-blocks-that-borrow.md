# RFC 0070: Blocks that borrow

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-27
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Amends [RFC 0043](0043-ownership.md) §5 (what
  a borrow is of), [RFC 0057](0057-foreign-code-by-contract.md) §3 (a contract's
  result) and [RFC 0069](0069-kept-by-another-parameter.md) §2 (a struct that
  keeps what it was given).

## Summary

An object on the heap may hold a pointer to something that it does not own:

```c
struct lexer { const char *WEAVEC_BORROWED at; int line; };

struct lexer *WEAVEC_OWNED lexer_new(const char *source WEAVEC_LIFETIMEBOUND) {
  struct lexer *lx = malloc(sizeof *lx);
  if (lx == NULL)
    return NULL;
  lx->at = source;                    /* the block is this function's: allowed */
  lx->line = 1;
  return lx;                          /* `source` says that the result has it */
}
```

The result is an owner and a borrow at once. Its owner has to release it, and
what was given has to be there as long as the owner uses it. Until now a safe
function could write this only with `WEAVEC_ESCAPES` on `source`, which each
caller then needed too; and where `WEAVEC_LIFETIMEBOUND` was accepted beside
`WEAVEC_OWNED`, nothing looked at it: the lexer could be used after the text was
freed.

## Motivation

`open`, `new` and `create` functions that take a text, a buffer, a table of
callbacks or an allocator are how C libraries make their objects. In Rust it is
`Box<Lexer<'a>>`. The trials wrote them in each program (a parser's lexer, a
decoder over a buffer, a stream over memory), and found only `WEAVEC_ESCAPES`.
The C library has one of its own, `fmemopen`: its stream uses the buffer until
it is closed.

## Soundness

- **Bugs caught.** A block that is used after what it borrows was released; one
  that refers to a local, returned or stored in a caller's object; one that was
  given a borrowed parameter and is kept beyond the call.
- **What rests on it.** Nothing at run time. A pointer in a block is a reference
  (RFC 0058): what it points to is not reused while it is there, and a local that
  a kept block refers to is placed on the heap for its scope (RFC 0048 §4). A
  mistake that these rules miss reads zeros or stops, as before.
- **Trusted.** A contract (RFC 0057) whose result borrows says so. Once an owner
  was stored in an object it is not followed: the object holds references.

## Design

### 1. Who makes such a block

A function whose result is `WEAVEC_OWNED` and that has a `WEAVEC_LIFETIMEBOUND`
parameter: the block holds a borrow of what that was given. The annotation is
inferred for a function that only its file declares, as RFC 0043 infers it for
other results. A row of the library table says it with `ptr:owned(…):over(aN)`,
where `aN` is the parameter that is borrowed; `fmemopen` is `over(a0)`.

An owner local that such a call made holds that borrow as a view does: when what
it borrows ends, a later use of the local is `stale-borrow`. Two uses are none:
a comparison with null, and `free()`, which reads nothing of the block. A
function of the program that releases it may read it, so `free(text);
lexer_free(lx);` is an error and the other order is not.

### 2. Where it may go

An owner whose block refers to a local, or to what a caller lent the function,
may not

- be stored in memory that the function did not make,
- be given to a function that may keep it: one with an owning place for it below
  another of its arguments, or whose `WEAVEC_OWNED` parameter is `WEAVEC_ESCAPES`
  too, or
- be returned, unless what it refers to is a parameter that says
  `WEAVEC_LIFETIMEBOUND`.

Each is `escape`, and says what the block refers to. A function that takes the
owner and releases it (`lexer_free`) is given it as before.

### 3. What a block may be given

In a block that the function made (a local whose every value is null or a call's
new block), a borrowed parameter may be stored in a `WEAVEC_BORROWED` member, or
given to a function that keeps it there (`WEAVEC_KEPT_BY`, RFC 0069): §2 then
says where the block may go.

### What is left out

- Owners in memory: `p->lx = lexer_new(text)` makes `p`'s block borrow too if the
  function made `p`, and that is as far as the rules follow it.
- A struct returned by value that owns such a block.
- Safe C++, whose types with view members are views already (RFC 0052).

## Alternatives

- **`WEAVEC_ESCAPES` only.** True, and useless to a caller: it needs the same
  for its own parameter, up to a string literal in `main`.
- **An annotation on the type of the owner** (`struct lexer *WEAVEC_OWNED
  WEAVEC_OVER(source) lx`), which could follow owners into memory. It is a
  lifetime parameter under another name, on every struct on the way. The
  references of RFC 0058 make what is lost there a defined value.

## Test plan

`test/Safe/blocks-that-borrow.c`, `blocks-that-borrow-given.c`,
`blocks-that-borrow-foreign.c`, `kept-by.c`, `memory-streams.c`;
`test/Guards/block-of-a-local.c`; `unittests/Core/LibrarySpecTest.cpp`.

## Measured gates

The rules decide when a file compiles. The one change to what is compiled is the
placement of a local that a block refers to when the block is given away. The
test cases, the documentation's examples and the trial projects give the same
results as before it.
