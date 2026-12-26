# RFC 0057: Foreign code by contract

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-05
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Amends [RFC 0041](0041-safe-c.md) and
  [RFC 0044](0044-safe-cxx.md) (what a safe function may call),
  [RFC 0035](0035-guard-by-default.md) §2.5 (a call of a function with a
  contract is guarded as a call of a table row is),
  [RFC 0051](0051-nothing-undefined.md) §5 (the link's records gain two
  kinds and every enforcing unit carries one),
  [RFC 0056](0056-bounds-without-declarations.md) §5 (a library call's
  comparison is made for a contract too) and
  [RFC 0049](0049-errors-that-carry-their-fix.md) §3 (evidence for a
  proposed contract). Guarded code that calls no function with a contract,
  the rules of ownership, borrows and threads, and what a declared bound
  means are unchanged.

## Summary

A program is safe functions, guarded functions, and code WeaveC never
compiled: the system's libraries, a vendor's archive, the other language in
the process. Every guarantee WeaveC gives is about the first two. The third
is where a rewritten program spends its time (a database, a compressor, a
TLS library, the operating system), and today a safe function calls it with
nothing said and nothing checked.

On today's main, a C program whose every function is safe passes an 8-byte
local to the system's `compress` with a length of 4,200. zlib writes 4,107
bytes over the stack. There is no error when it compiles, no report when
it runs, the exit status is 0, and the audit prints `every function is
safe`. The same call from safe C++ writes 946 bytes over an 8-byte
`std::vector` in the fast build and in the checked one. Rust does not
compile either program: a call of a foreign function is `unsafe`, and the
safe wrapper a crate puts around it takes a slice.

This RFC makes the edge of the program part of the guarantee:

- **Foreign code is a third kind of code.** A function no input of the link
  that WeaveC compiled defines is _foreign_. The link decides it, exactly,
  from the records the units already carry.
- **A safe function reaches foreign code only through a contract**
  (`foreign-call`). A contract is a row of the library table, which is
  what WeaveC ships for the C library, or a declaration the program writes:
  the function's own prototype, marked `WEAVEC_FOREIGN`, with the
  annotations safe code already uses for its own functions. A call through
  which no pointer passes needs none.
- **The compiler checks every call against the contract**, in safe code and
  in guarded code: the bytes the contract lets the callee read or write lie
  inside what the caller holds, compared before the call. Ownership,
  borrows and kept addresses follow the contract's annotations through the
  rules that exist, so that a statement used after `sqlite3_finalize` is a
  compile error.
- **A wrong contract is found in the checked build**, where the bytes after
  each object the callee may write are tested when the call returns
  (`foreign-overflow`).
- **The audit states the program's edge**: every foreign function, its
  contract and who calls it, and one line that says whether the program is
  _closed_ (no call leaves the code WeaveC compiled without a contract).

A Rust project gets this by writing, or depending on, a wrapper crate of
`unsafe` code for each C library. A WeaveC project gets it from a header of
declarations that the compiler checks every call against. Calling C
libraries with no binding layer is the reason to rewrite into C or C++
rather than Rust; today it is where the guarantee ends, and this RFC makes
it where WeaveC asks less than Rust and checks more.

## Motivation

### Where the guarantee stops today

Probes on main at `528733cb` (darwin-arm64, the dev compiler; sources in
`build/rfc57/s0/`). Every function of every program is safe, and each
compiles with no error.

| Program                                                                                                                          | Foreign code                           | What happens                                                                                                                                                              |
| -------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| C: `compress(out, &n, in, 4096)`, `unsigned char out[8]`, `n = 4200`                                                             | the system's zlib                      | 4,107 bytes written over an 8-byte local. No report, exit 0, fast and checked.                                                                                            |
| C++: the same, `std::vector<unsigned char> out(8)`                                                                               | the system's zlib                      | 946 bytes written over an 8-byte heap block. No report, fast and checked.                                                                                                 |
| C: `text = sqlite3_column_text(st, 0); sqlite3_finalize(st); text[0]`                                                            | the system's sqlite3                   | Reads the released row and prints a byte: fast, checked and guarded.                                                                                                      |
| C: `adler32(1, in, 4096)`, `in` of 256 bytes, with `adler32` redeclared `const unsigned char *WEAVEC_COUNTED_BY(len) buf`         | the system's zlib                      | 3,840 bytes read past the local in the fast, the checked and the guarded build. The declared bound is not compared at the call.                                           |
| C: `lib_fill(c, buf, 64)`, `char buf[16]`; `lib_on_event(c, on_event, &app)` (the library keeps `&app`, a local)                  | a library compiled with `-fno-weavec`  | The overflow is silent and keeping the local's address is no error. Then the library's correct callback `cb(user, "bye", 3)` stops: `pointer-out-of-bounds`, no record.   |
| The same program, the library compiled by `weavec-cc`                                                                            | none: the library is guarded           | `stack-buffer-overflow` in `lib_fill`, at the write. This case is right today.                                                                                            |

For each of these `weavec-cc --weavec-audit` prints `nothing undefined:
every function is safe`, and its list of `functions that are not safe (safe
code trusts them)` is empty: a function with no body in any ledger is not
listed at all.

The guarantees page says as much under what is not caught: _functions
outside the library table are not checked at the call_ and _objects of code
built without WeaveC have no redzones; an access into them passes_. That
was a fair limit for a compiler that guards unmodified code. It is not one
for a language whose claim is that a program that compiles is safe: the
bug in the first row is the oldest one in C, it is in the safe function,
and nothing looks at it.

### What a rewrite is made of

The trial programs RFCs 0044 to 0056 measured (two JSON ports, an
interpreter, a key-value server, an LRU cache) call the C library and
nothing else, and the fifteen surveyed projects were chosen to build with
no dependency. A codebase someone would pay to have rewritten is not like
that. Of the corpus's larger projects, libpng cannot be built without
zlib, libssh2 not without a cryptography library, and curl, libgit2 and
libarchive are built against both wherever they are packaged. An agent
that rewrites a service out of Python or Go needs a database client, a
compressor and TLS before it needs a second kind of borrow.

### What Rust does with the same calls

Rust makes the crossing visible and puts the checking on the Rust side. A
foreign function is declared in an `extern` block; calling it is `unsafe`;
the ecosystem's answer is a `-sys` crate of declarations and a wrapper
crate whose safe functions take slices and owned handles and contain the
`unsafe` calls. The compiler checks none of the wrapper's claims: that
`dest.len()` is what the C function writes at most is a line a person
wrote. What Rust guarantees is that the claims are in one place, that
every call goes through them, and that the count of `unsafe` blocks says
how much to review.

WeaveC has no such place. It has half of the mechanism twice over.

### What WeaveC already has

**The library table.** `lib/Core/LibrarySpec.txt` has about 800 rows: for
each C library function, what it reads and writes through each pointer in
terms of its arguments, what it releases and what it returns owned. The
guards read
it (RFC 0035 §2.5), the ownership rules read it (RFC 0043 §2) and safe
code's library calls are compared against it (RFC 0050 §5.1, RFC 0056 §5).
A row is a contract. The table is closed: a project cannot add one.

**The annotations.** With hand-written redeclarations of four sqlite3
functions (`build/rfc57/s0/system/q2.c`):

```c
int sqlite3_prepare_v2(sqlite3 *db, const char *WEAVEC_NULL_TERMINATED sql, int n,
                       sqlite3_stmt *WEAVEC_OWNED *stmt, const char **tail);
int sqlite3_finalize(sqlite3_stmt *WEAVEC_OWNED stmt);
const unsigned char *WEAVEC_NULL_TERMINATED_OR_NULL
sqlite3_column_text(sqlite3_stmt *stmt WEAVEC_LIFETIMEBOUND, int col);
```

today's checker rejects, with no change to it, a text read after
`sqlite3_finalize` (`stale-borrow`), a second `sqlite3_finalize`
(`owner-moved`) and a return that leaves the statement open (`owner-leak`).
These are the errors a Rust wrapper's types give, from three declarations.
What is missing is that nothing asks for the declarations, nothing compares
a count they declare (the fourth row of the table above), and nothing lists
them.

### How much it asks

The ten C projects of the survey call 148 distinct functions they do not
define (`build/rfc57/s0/rows/`: undefined symbols of their objects against
the table's names). 98 have a row. Of the 50 that have none, through 36 no
pointer passes (the `<math.h>` and `<ctype.h>` functions, `close`,
`socket`, `clock`), 12 take or return a pointer (`fclose`, `pclose`,
`tmpfile`, `dlclose`, `dlerror`, `freeaddrinfo`, `gai_strerror`,
`localeconv`, `atexit`, `setjmp`, `longjmp`, `__srget`), and 2 are variadic
(`fcntl`, `ioctl`). For code that calls only the C library, this RFC is a
few hundred rows WeaveC writes once (§4.3). What it asks of a project is a
contract for each foreign library the project chose to call, which is what
Rust asks, in a form the compiler reads.

### Why this, of what is left

- **The thread rules** on correct programs (51 `lock-held` errors in the
  trial key-value server as written) cost an agent minutes. They reject too
  much; they do not accept a memory error.
- **The open holes of the last rounds** (RFC 0056 G7, RFC 0053 G4) are
  narrow constructs an adversary writes. A wrong length at a library call
  is what every C program has.
- **The rules existing code still fails** (`union-pointer` 1,892, `escape`
  772, `pointer-cast` 527 on the fifteen projects) decide how much of an
  old program is safe. This decides what _safe_ means once it is.
- **Cost.** The fast build of new safe code is 0.98 to 1.28 of Clang's
  since RFC 0055.

## Soundness

### What is guaranteed that was not

For a program that meets the assumptions of the guarantees page and that
`weavec-cc` links, in both builds:

- **(F1) A closed edge.** A safe function calls, takes the address of, or
  names a global of code that no input WeaveC compiled defines only where
  a contract says what crosses, or where no pointer crosses. Otherwise the
  link fails with `foreign-call`.
- **(F2) In bounds at the call.** Before a call of a function with a
  contract, from safe code and from guarded code, the bytes the contract
  lets the callee read or write through each pointer argument lie inside
  the bound the caller holds for it (declared, passed or found) or, in
  guarded code, inside addressable memory of the shadow. Outside it the
  program stops at the call.
- **(F3) The rules cross the call.** An owner given to a `WEAVEC_OWNED`
  parameter of a contract is moved, an owned result is an owner, a result
  bound to a parameter is a borrow of the argument, and a pointer given to
  a parameter that is not `WEAVEC_ESCAPES` is not a local's address the
  callee may keep: the errors of RFC 0043 and RFC 0052 hold for foreign
  handles as for the program's own.
- **(F4) A wrong contract, in the checked build.** Where a contract lets
  foreign code write an object WeaveC allocated or laid out, and the callee
  writes past that object's end, the checked build reports
  `foreign-overflow` when the call returns.

### What it rests on

- **The contracts are trusted.** A contract is a statement about code the
  compiler cannot see. (F2) and (F3) hold if foreign code does no more with
  what it is given than its contract says (F-A1). The audit lists every
  contract and its callers: that list is the program's `unsafe`.
- **Foreign code is correct inside itself** (A2, unchanged): what it does
  to its own memory is not WeaveC's to check.
- **`weavec-cc` links the image** (F-A2). A link by another driver compares
  nothing; the ledger then lists the calls no link checked.
- **A shared library that `weavec-cc` did not link whole from WeaveC's
  objects is foreign** to the images that call it (§7.3).

### Bugs caught

Each compiles today and runs to the end. Under this RFC the first two do
not link without a contract, and with it they stop or fail to compile where
marked.

```c
#include <weavec.h>
#include <zlib.h>
WEAVEC_FOREIGN int compress(unsigned char *WEAVEC_COUNTED_BY(*destLen) dest,
                            unsigned long *destLen,
                            const unsigned char *WEAVEC_COUNTED_BY(sourceLen) source,
                            unsigned long sourceLen);

WEAVEC_SAFE int pack(const unsigned char *in, unsigned long n) {
  unsigned char out[8];
  unsigned long len = 4200;
  return compress(out, &len, in, n);   /* stops: 4200 bytes of an 8-byte local */
}
```

```c
#include <weavec.h>
#include <sqlite3.h>
WEAVEC_FOREIGN int sqlite3_finalize(sqlite3_stmt *WEAVEC_OWNED stmt);
WEAVEC_FOREIGN const unsigned char *WEAVEC_NULL_TERMINATED_OR_NULL
sqlite3_column_text(sqlite3_stmt *stmt WEAVEC_LIFETIMEBOUND, int col);

WEAVEC_SAFE int first(sqlite3_stmt *WEAVEC_OWNED st) {
  const unsigned char *text = sqlite3_column_text(st, 0);
  sqlite3_finalize(st);
  return text ? text[0] : 0;           /* error: stale-borrow */
}
```

```c
struct ctx;
struct app { int events; };
void on_event(void *user, const char *WEAVEC_COUNTED_BY(n) data, size_t n);
WEAVEC_FOREIGN void lib_on_event(struct ctx *c,
                                 void (*cb)(void *user, const char *WEAVEC_COUNTED_BY(n) data, size_t n),
                                 void *WEAVEC_ESCAPES user);

WEAVEC_SAFE void listen(struct ctx *c) {
  struct app app = {0};
  lib_on_event(c, on_event, &app);     /* error: escape (a local's address is kept) */
}
```

And one that is correct and stops today: the callback `on_event`, declared
with the bound the contract's function-pointer type states, reads the
library's `"bye"` with no stop (§6).

### Bugs deliberately not caught

- **A wrong contract in the fast build.** A contract that gives the callee
  more than the function takes is a false stop; one that gives it less than
  the function writes is an overflow the fast build does not see. (F4) is
  the checked build's.
- **What foreign code reads** past its contract, and what it writes past
  its contract inside the same object or into an object WeaveC did not lay
  out.
- **A pointer into foreign memory that foreign code released.** Where the
  library's blocks come from the runtime's allocator the checked build
  stops the use; where the library has an allocator of its own (the third
  row of the motivation's table) only a contract that binds the result to a
  handle makes it an error, and only when it compiles.
- **A function pointer that arrives from foreign code** (a field of a
  library's struct, the result of `dlsym`) is believed to be a function of
  its type, as any pointer loaded from memory is believed (RFC 0048).
- **A foreign function through which no pointer passes** that reaches
  memory by other means (an integer that names a mapping).
- **Threads foreign code starts.** A callback run on a thread of the
  library's is the thread rules' question (RFC 0046), not this RFC's.
- **Code that is not safe** calling foreign code with no contract, as
  before. It is listed.

### Accepted stops and errors

- **A correct program that calls a foreign library with no contract no
  longer links.** This is the point, and the cost: §14's G3 and G4 measure
  it.
- **A contract stricter than its function** stops a correct call. The
  report names the contract's declaration; the fix is there.
- **Guarded code gains stops.** Unmodified code that includes a contract
  header is guarded at the calls the contract covers. A bug that ran
  silently stops.

### What gets weaker

Nothing. Every call this RFC checks is unchecked today.

## Detailed design

### 1. Three kinds of code

- **Safe**: a function the rules checked (RFC 0041, RFC 0044).
- **Guarded**: a function `weavec-cc` compiled with enforcement that is not
  safe. Every access it makes is guarded.
- **Foreign**: a function or a global that no object, archive member or
  shared library among the link's inputs that WeaveC compiled defines.
  The C library is foreign. So is a unit compiled with `-fno-weavec`, an
  assembly file, and another language's archive.

Guarded code is unchanged by this RFC except in §5.2. A function of a
third-party library whose body is in the unit (an inline function of a
header, a template) is safe or guarded as RFC 0044 says; it is not foreign.

### 2. What crosses

A pointer _crosses_ a call or a global when the callee, or the code that
owns the global, may use memory the caller names or hand back memory the
caller will use. Something crosses a declaration when any of these is, or
holds at any depth:

- a parameter or a result of pointer type, function-pointer type or array
  type, or a struct or union passed or returned by value that has such a
  member;
- a variadic argument list (decided for each call, §3.6);
- for a global, a pointer type, or an aggregate with a pointer member.

In C++, a reference to a complete object type, and a class type whose kind
RFC 0044 derives (an owner, a view, a value), do not need a contract: the
type says its bound and its kind, and RFC 0052's reach is read from it. A
raw pointer in a C++ signature crosses as it does in C.

A declaration through which nothing crosses needs no contract. A foreign
function called this way is listed (§9).

### 3. A contract

#### 3.1 The declaration

A contract is a declaration of the foreign function, with no body, marked
`WEAVEC_FOREIGN`, written by the program in a header of its own after the
library's header:

```c
#include <zlib.h>
WEAVEC_FOREIGN unsigned long adler32(unsigned long adler,
                                     const unsigned char *WEAVEC_COUNTED_BY_OR_NULL(len) buf,
                                     unsigned int len);
```

The language checks it against the library's prototype (C's compatible
types, C++'s redeclaration), so a contract cannot drift from the header's
types. A unit sees a contract by including its header; the driver's
`-fweavec-contracts=<header>` includes one in every unit (an `-include`
after the command line's own).

`WEAVEC_FOREIGN` on a declaration says:

- **(C1) Access.** Through a pointer parameter the callee reads, and
  writes where the pointee is not `const`, at most the bytes its bound
  gives: the count of a `WEAVEC_COUNTED_BY`, `WEAVEC_SIZED_BY` or
  `WEAVEC_ENDED_BY`, the string of a `WEAVEC_NULL_TERMINATED`, one object
  of the pointee type with no annotation. A pointer to an incomplete type
  or to `void` with no bound is a _handle_: the callee is given no bytes
  of the caller's through it.
- **(C2) Keeping.** The callee keeps no pointer it is given past its
  return unless the parameter is `WEAVEC_ESCAPES`.
- **(C3) Owning.** The callee releases only what a `WEAVEC_OWNED` parameter
  gives it, and the caller owns only a `WEAVEC_OWNED` result or what the
  callee stores through a pointer to an owner
  (`sqlite3_stmt *WEAVEC_OWNED *stmt`).
- **(C4) Results.** A pointer result, and a pointer the callee stores
  through a parameter, has the bound its declaration states and points to
  memory that is live at least until a parameter it is bound to
  (`WEAVEC_LIFETIMEBOUND`) is changed, moved or released.
- **(C5) Nothing else.** The callee does not start a thread that uses what
  it was given unless a parameter is `WEAVEC_SENDS` (C++), and does not
  unwind or leave by a jump unless its row says so (`exits`, `unwinds`).

These are the meanings the annotations have on a function of the program.
No annotation is new but the mark.

#### 3.2 A count the callee is given by reference

Many C functions take a capacity through a pointer and store the length
back (`compress`, `recvfrom`, `getsockname`, `EVP_EncryptUpdate`). In a
contract a count may be `*p`, where `p` is a parameter of the declaration
that points to an integer:

```c
WEAVEC_FOREIGN int compress(unsigned char *WEAVEC_COUNTED_BY(*destLen) dest,
                            unsigned long *destLen, /* ... */);
```

The count is the integer `p` points to when the call is made, read once
before the call. What the callee stores there afterwards is the program's
to use as it would any integer. A null `p` is a count of zero. `*p` is
accepted only in a declaration with no body; a function of the program
takes its count by value.

#### 3.3 Members of a foreign struct

A library's struct whose members are a pointer and its count (`z_stream`'s
`next_out` and `avail_out`, `struct iovec`, `uv_buf_t`) carries buffers no
parameter names. Its definition is the library's. A contract states the
bound of a member:

```c
WEAVEC_FOREIGN_FIELD(z_stream, next_in, WEAVEC_COUNTED_BY(avail_in));
WEAVEC_FOREIGN_FIELD(z_stream, next_out, WEAVEC_COUNTED_BY(avail_out));
WEAVEC_FOREIGN_FIELD(struct iovec, iov_base, WEAVEC_SIZED_BY(iov_len));
```

From there the member is one of typed memory (RFC 0042): the checker reads
the annotation as if the field's declaration carried it
(`annotateFields`), a safe function's store of the pointer and of its count
is the checked pair (`counted-pair`), and a pointer loaded from the member
has the member's bound. A contract that takes the struct (`deflate(z_streamp
strm, int flush)`) gives the callee one object, and typed memory says what
the object's pointers reach. Foreign code that writes the members is
believed to keep the pair, as code that is not safe is today (T-A1).

`WEAVEC_OWNED`, `WEAVEC_BORROWED` and the bounds are accepted. A field that
has an annotation in its own declaration, or two contracts for one field
that differ, is `bad-annotation`.

#### 3.4 Globals

A foreign global through which a pointer crosses (`environ`, `optarg`, a
library's table of names) has a contract of the same form:

```c
WEAVEC_FOREIGN extern char *WEAVEC_NULL_TERMINATED_OR_NULL optarg;
```

A safe function that names one with no contract is `foreign-call`. The
audit's list of globals of code that is not safe (RFC 0046) says which are
foreign.

#### 3.5 Callbacks

A function-pointer parameter of a contract is the function foreign code
will call, during the call or, with the pointer kept, later. Three things
follow from what exists:

- The function passed is entered at its validating entry (RFC 0041's split
  entry), as from any code that is not safe.
- Where the contract's function-pointer type declares a bound for a
  parameter, the function passed declares the same bound, or the call is
  `call-args` with the certain fix that writes it. The bound is then
  believed where the memory has no record (§6), which removes the false
  stop of the motivation's table.
- The `void *` that travels with the callback is `WEAVEC_ESCAPES` when the
  library keeps it. The callback converts it back with RFC 0054's checked
  conversion.

#### 3.6 Variadic functions

A call of a variadic foreign function is covered when the declaration has
a `format` attribute (its arguments are checked as a `printf` or `scanf`
row's are) or when no variadic argument of the call is or holds a pointer
(`fcntl(fd, F_SETFL, flags)`, `open(path, flags, 0644)`). A pointer passed
through `...` with no format is `foreign-call` at the call, when the unit
compiles: no contract can say what `ioctl`'s third argument is. Such a call
belongs in a function that is not safe.

### 4. A contract is a row

#### 4.1 One form for every reader

For each contract a unit uses, the checker writes the row its annotations
state and attaches it to the module (named metadata `weavec.contracts`:
the symbol and the row's text). `core::LibrarySpec` parses unit rows with
the table's parser and answers for them as for its own. Everything that
reads the table today then reads contracts with no code of its own:

- the guards of a guarded caller (`GuardLibrary.cpp`);
- the comparisons of a safe caller's library calls (`boundLibraryCalls`,
  `libraryAccess`);
- the thunk of a function whose address is taken;
- the fast unit's direct call of a read-only function on what it holds.

The ownership and borrow rules keep reading the declaration's annotations
from the AST, as they do for any declared function.

A contract for a function the table has a row for is `bad-annotation`: the
table is WeaveC's contract for the C library, and a project that finds a
row wrong reports it.

#### 4.2 What the grammar gains

So that a row can say what a contract can:

- the term `*aN`: the integer argument `N` points to, read before the call,
  of the width the parameter's `bytes(W)` gives;
- results `ptr:str`, `ptr:bytes(t)` and `ptr:of(aN)`: a string, `t` bytes,
  a borrow of argument `N` (amendment 25 adds `ptr:table(M, N)`);
- the parameter flag `kept`: the callee keeps the pointer (`WEAVEC_ESCAPES`
  to the rules);
- the parameter access `handle`: no byte of the caller's is accessed, and
  null is allowed.

The table uses them where its rows could not say what the function does
(`recvfrom`'s and `accept`'s address length, `getsockname`).

#### 4.3 The table, completed

The table was written for the guards: a function has a row where an
argument needed one. Under this RFC a row is also what lets safe code make
the call, so the table gains a row for every function through which a
pointer crosses that ISO C's library declares, and that the POSIX headers
the table already covers declare, on the two platforms. Most are one
handle (`fclose (handle) -> int;`). `scripts/check-table.py` compares the
table with the declarations of the platform's headers and lists what has
no row; the hygiene gate runs it. `syscall` stays absent (§3.6; `ioctl`:
amendment 26). Each new row has its unit test, as rule 9 requires.

### 5. At the call

#### 5.1 A safe caller

Before the call, for each pointer argument the row accesses, the bound the
function holds for the argument (declared, passed in `held`, or found:
RFC 0056 §1) is compared with the row's bytes for the call's arguments.
This is RFC 0056 §5's comparison for a library call, made for every row
including a contract's; the fourth probe of the motivation shows it is not
made today for a declared count. A failure is `pointer-out-of-bounds` at
the call, and its report names the contract (§Diagnostics). A handle is not
compared. A string is checked as a string argument of a library call is.

An argument that is the address of a local, for a parameter that is not
`kept`, leaves the local in the plain frame of a fast unit: the callee is
given its bytes for the call and no longer. For a `kept` parameter the
`escape` rule applies as at any call.

#### 5.2 A guarded caller

A direct call from guarded code of a function with a contract is guarded
as a call of a table row is: each pointer argument over the bytes the row
gives, against the shadow, before the call. Guarded code has no error when
it compiles and needs no contract; where one is in scope, its calls are
checked. This is the one change to guarded code: a new guard, which is why
this RFC amends RFC 0035 §2.5.

#### 5.3 An address taken

A safe or guarded function that takes the address of a function with a
contract gets the address of a thunk that makes §5.2's guards and calls it,
as RFC 0037 §5 does for a row. Taking the address of a foreign function
with no contract through which a pointer crosses is `foreign-call`, at the
link.

### 6. What comes back

A pointer foreign code returns, stores through a parameter or passes to a
callback arrives in safe code as a pointer from code that is not safe does
today, with one addition. Where its declaration (the contract's result, the
callback's parameter, a `WEAVEC_FOREIGN_FIELD`) states a bound:

- if the runtime has a record for the memory (the library allocated it
  with the runtime's `malloc`, or it is an object WeaveC laid out), the
  declared bound is compared with the record's once, where it arrives, and
  a bound the record does not cover stops with `bounds-conversion`;
- if there is no record (the library's static data, its own allocator, a
  mapping), the declared bound is believed.

With no declared bound, RFC 0056 stands: the record's bound if there is
one, one object if not.

### 7. `foreign-call`

#### 7.1 When a unit compiles

The checker knows a callee is covered when it has a body in the unit, a row
of the table or a contract in scope, or when nothing crosses (§2). For any
other function a safe function calls or takes the address of, and any other
global it names, the unit's record (RFC 0051 §5) gains an entry of a new
kind:

- `X`: the symbol; the first place safe code uses it; and, as its
  description, the contract the planner proposes (§10).

The compile does not fail: the function may be another unit's. The summary
line counts the entries (`3 calls the link must find`), and the ledger
lists them (`expects`).

The one compile-time case is §3.6's pointer through `...`.

#### 7.2 When the image links

Every unit compiled with enforcement, guarded or safe, carries a record
(an empty one is its header), which marks the object as WeaveC's. Before a
link the driver already reads every input's record (`readLink`). It now
also:

1. collects the `X` entries. With none, it is done, and reads nothing more
   than today;
2. finds, for each `X` symbol, an input that defines it, from the symbol
   tables of the objects and archive members;
3. accepts a symbol defined by an object that carries a record, or by a
   shared library with the image mark of §7.3;
4. reports every other symbol, defined by a foreign input or by none
   (the system's libraries), as `foreign-call`, with the places and the
   proposed contract from the entry.

An LTO link reads the bitcode's records as it does today. `ld -r` joins
records, and the final link checks them.

#### 7.3 Shared libraries

The linker drops the records from an image. An image `weavec-cc` links
whose every object carries a record gets a mark (a note section,
`.note.weavec` or `__DATA,__weavec_img`, which holds the runtime's ABI).
A function defined by a marked image is WeaveC's. An image linked from a
mix is not marked, and safe code of another image reaches its functions
through contracts. An image that leaves `X` symbols for the loader (a
plugin whose host defines them) fails its link unless they have contracts:
the host is foreign to it.

#### 7.4 No flag

There is no option that turns `foreign-call` off for safe code. The ways
out are the ones Rust has: write the contract, compile the library with
`weavec-cc`, or make the call from a function that is not safe
(`WEAVEC_GUARDED`), where the audit lists it.

### 8. The monitor

A contract is the one thing in a safe program nothing checks. The checked
build tests what it can.

For each argument through which the row lets the callee write, a checked
safe unit (`-fweavec-safe-checks=full`), and guarded code under
`-fweavec-checks=verify`, calls `__weavec_rt_foreign_before` with the
pointer and the row's bytes before the call and `__weavec_rt_foreign_after`
when it returns:

- _before_ finds the object the bytes lie in from the records (a heap
  block, a local of a guarded frame, a registered global). If the bytes
  end at the object's end, the redzone that follows the object, which is
  the runtime's own memory, gets a pattern in its first bytes (at most
  32), and the call's site, the address and the argument's number are
  noted in the thread's state;
- _after_ compares the pattern. A changed byte is `foreign-overflow`.

A buffer that ends inside its object, memory with no record and a fast
unit's plain frames have no redzone to test, and are not monitored. This
is the debug heap's no-man's-land check made when the call returns rather
than when the block is freed, so that the report names the call.

### 9. The list

**The ledger** (`weavec-ledger` 17) gains, for each unit:

- `foreign`: for each function with a row or a contract the unit calls:
  the function, `"contract": "table" | "declared"`, where a declared
  contract is written, the row's text, and the calls from safe and from
  guarded functions;
- `expects`: the `X` entries;
- `uncrossed`: functions with no body in the unit that safe code calls and
  through which nothing crosses;
- `unchecked`: calls from functions that are not safe of functions with no
  body, no row and no contract through which a pointer crosses.

**The link's summary line** says what the link found: `weavec: prog: 14
objects, 14 safe; ...; 9 foreign functions by contract, 21 with nothing
crossing; closed`. Without `closed` it names the count the guarded code
calls with no contract.

**The audit** (`weavec-audit` 12) replaces `functions that are not safe
(safe code trusts them)` with three lists:

- _guarded functions safe code calls_ (today's list);
- _contracts_: each declared contract, where it is written, its row, and
  the number of safe and of guarded callers; then the table's rows the
  program uses, as a count by header;
- _foreign calls with no contract_: `unchecked`, by function, with the
  proposed contract for each.

Its first line states the program: `closed: every call that leaves the code
WeaveC compiled has a contract (12 declared, 31 of the table)`, or what is
missing. A set of ledgers no link has checked says so, and lists the
`expects` no ledger's unit defines.

### 10. Proposals

`foreign-call` carries a fix as RFC 0049's errors do, as data. The planner
proposes the contract's declaration from the foreign prototype (evidence
E10):

- a pointer followed or preceded by an integer parameter whose name is a
  count's (`len`, `n`, `size`, `count`, `length`, a suffix of the
  pointer's name): `WEAVEC_COUNTED_BY`, or `WEAVEC_SIZED_BY` for `void *`;
  a pointer to an integer with such a name: `*p`;
- `const char *` with no such neighbor: `WEAVEC_NULL_TERMINATED`;
- a pointer to an incomplete type: a handle, written as it is;
- a `void *` beside a function pointer: `WEAVEC_ESCAPES`.

Every proposal is _likely_, never certain: it is a promise about code the
planner cannot see. The note prints it; `weavec-cc --weavec-fix` does not
write a contract at any level. An agent reads the proposal and the
library's documentation and writes the declaration. Ownership
(`WEAVEC_OWNED`) and result lifetimes (`WEAVEC_LIFETIMEBOUND`) are never
proposed: the planner has no evidence for them, and they are the part that
turns a use after a release into a compile error, so the rule's page shows
them first.

### 11. C++

- An `extern "C"` function is §3's. A foreign function with C++ linkage
  that is not a member is redeclared with `WEAVEC_FOREIGN` in its
  namespace.
- A member function of a foreign class cannot be redeclared outside its
  class. If nothing crosses it by §2 (references, views, owners, values),
  it needs no contract. If a raw pointer crosses, the call is
  `foreign-call` and belongs in a function that is not safe, or the class
  in a library `weavec-cc` compiles.
- The C++ standard library is not foreign: what is trusted of it is RFC
  0044's and RFC 0050's, and its table rows and class rows stand.
- A library call that takes a raw pointer from a container
  (`compress(out.data(), &n, in.data(), in.size())`) is §5.1's comparison:
  `data()`'s result has the bound RFC 0056 finds for it.

### 12. What changes elsewhere, and what goes

- **The guarantees page**: (F1) to (F4), F-A1 and F-A2; the entry
  _functions outside the library table are not checked at the call_ is
  narrowed to calls from code that is not safe with no contract in scope.
- **The audit's statement** `every function is safe` is no longer the
  statement of a program. `closed` is, beside it.
- **The table's comment** on rows the guards did not need goes: every
  pointer-crossing function of the covered headers has a row.
- **RFC 0056's stop on a callback's data in memory with no record** (one
  object) becomes a `call-args` error with a certain fix where a contract
  declares the callback's bound.
- **Versions**: runtime ABI 53 (`__weavec_rt_foreign_before`,
  `__weavec_rt_foreign_after`), ledger 17, audit 12, records
  `weavec-defs 3`, `weavec.h` 3.6.
- **Breaking**: a program whose safe functions call a foreign function
  with no contract does not link. Guarded code that includes a contract
  gains guards.

### 13. What does not change

Guarded code with no contract in scope. The rules of ownership, borrows,
threads and types. Found bounds. The fast build's code for a call of a
table row. What a function of the program that is not safe may do: it is
guarded and listed, as before.

### 14. Stages and gates

- **S0. Measure first.** (a) The table: the rows §4.3 adds, counted, and
  the call sites of the fifteen projects and the trial programs that §3.6
  sends to a function that is not safe (expected: the `ioctl` calls of
  linenoise); more than 20 sites returns to the owner. (b) The link: with
  no `X` entry at most 0.2% of libzmq's and leveldb's link time over
  main's, and with entries at most 2% (RFC 0051's limit). (c) The
  comparison of §5.1 for a declared count: at most 1 ns a call, and RFC
  0050's programs within 1.01 of main's fast build. (d) The monitor: at
  most 25 ns for a written argument, and the checked builds of RFC 0050's
  programs within 1.02. A limit missed goes back to the owner with the
  numbers (D9).
- **S1.** The table: the grammar's additions, `check-table.py`, the rows,
  their unit tests.
- **S2.** Contracts: `WEAVEC_FOREIGN`, `*p` counts, the lowering to a row,
  unit rows in `LibrarySpec`, the comparison in safe callers, the guards
  in guarded callers, the thunks, what comes back.
- **S3.** `WEAVEC_FOREIGN_FIELD`, globals, callbacks, variadic calls.
- **S4.** `foreign-call`: the `X` entries, the marks, the link's check,
  shared libraries, LTO.
- **S5.** The monitor and `foreign-overflow`.
- **S6.** The ledger, the audit, the summary, the proposals.
- **S7.** The rule's page, a guide (`docs/pages/guides/foreign-code.md`),
  the guarantees page, the command-line reference, the annotations page,
  the roadmap.

Gates:

- **G1. Tests.** `test/Safe/foreign-call.c`, `cxx-foreign-call.cpp`,
  `foreign-contract.c` (each form of §3 and each `bad-annotation`),
  `foreign-callback.c`; `test/Guards/foreign-contract.c` (a stop at the
  call from a safe and from a guarded caller, with its report lines),
  `foreign-overflow.c`, `foreign-result.c`, `ir-foreign.c` (the row in
  the module, the comparison, no call of the monitor in a fast unit);
  `test/Driver/foreign-link.c` (the link error, an archive, a marked and
  an unmarked shared library, LTO), `foreign-audit.c`; cases
  `test/cases/foreign/`; `rt_test` `foreign-*`; a row test for each row.
  The foreign side of each test is a C file compiled with `-fno-weavec`.
- **G2. The probes.** Each program of the motivation's table: without a
  contract it does not link; with the contract of this RFC's examples it
  is a compile error or stops at the call, in the fast and the checked
  build, and the guarded caller of the fourth stops too; the callback's
  correct read does not stop.
- **G3. Nothing breaks that should not.** The fifteen projects surveyed
  with no edit: no `foreign-call` beyond S0 (a)'s sites, and no other
  rule's count higher. RFC 0056's G3 projects still pass as written. The
  corpus gate's quick tier is unchanged: no contract is in scope there.
- **G4. New code over foreign libraries.** A fresh agent writes, in Safe C
  and again in safe C++, a program over the system's zlib (its stream
  interface) and sqlite3: an archive tool that keeps compressed blobs in a
  database, about 1,500 lines, from a brief that names the rule's page and
  nothing else about contracts. A Rust agent writes the same with `flate2`
  and `rusqlite`. Measured: minutes and rounds to all-safe, closed and
  passing, and the contract's lines. The gate: at most 1.25 of the Rust
  agent's minutes. Then ten boundary bugs are injected into each port's
  calls (a capacity too large, a length too large, a statement used after
  it is finalized, a second close, a leaked statement, a local's address
  kept, a blob read after its row is stepped): each is a compile error or
  a stop at the call in both builds.
- **G5. Unmodified code with a contract.** libpng (in the corpus), guarded
  and built against the system's zlib, with G4's zlib contract given by
  `-fweavec-contracts`: its tests pass
  with no stop, within 1.02 of the time without the contract. A stop is a
  wrong contract or a real bug, and is triaged.
- **G6. Wrong contracts.** Eight contracts with a count made too large or
  a `const` added to a written parameter, called on a buffer that ends its
  object: the checked build reports `foreign-overflow` for each.
- **G7. A round.** Two fresh adversarial agents, one for C and one for
  C++, try to make all-safe, closed code read or write outside an object
  across the edge with correct contracts, and to stop a correct program.
  Every hole is rerun. The gate is none.
- **G8. Nothing slower.** RFC 0050's programs, both json ports and the
  LRU port within 1.01 of main's fast build and 1.02 of its checked
  build; compiles within 1.02 and links within S0 (b), with a Release
  compiler.
- **G9. The lines of code** the library and the runtime gain and lose,
  reported. The draft expects about 1,300 in the library, 250 in the
  runtime and 300 rows.

## Annotation surface

`resources/include/weavec.h` 3.6 adds two spellings and one form.

- **`WEAVEC_FOREIGN`**, before a function declaration with no body or an
  `extern` variable declaration: `__attribute__((annotate("weavec.foreign")))`.
  The declaration is the contract of a function or a global that code
  WeaveC did not compile defines (§3). In a unit that defines the function
  the mark is ignored and the annotations mean what they mean on any
  declaration, so that a contract header may be included by the library's
  own units when `weavec-cc` compiles them. On a definition it is
  `bad-annotation`. Its constant is `ForeignAnnotation` in
  `include/weavec/Frontend/SafeCheck.h`.
- **`WEAVEC_FOREIGN_FIELD(type, field, annotations)`**, at file scope: the
  member `field` of the struct or union `type`, defined in a header the
  program does not own, has `annotations` (a bound, `WEAVEC_OWNED`,
  `WEAVEC_BORROWED`) as if its declaration carried them (§3.3). It expands
  to a declaration that is never defined and carries
  `annotate("weavec.foreign_field", "<type>", "<field>")` and the
  annotations on a type made with `__typeof__` of the member.
- **`*p` as a count** in `WEAVEC_COUNTED_BY`, `WEAVEC_SIZED_BY` and their
  `_OR_NULL` forms, in a declaration with no body (§3.2).

Under a compiler that is not WeaveC, `WEAVEC_FOREIGN` expands to nothing
(the declaration is a plain redeclaration) and `WEAVEC_FOREIGN_FIELD` to an
empty declaration. `docs/annotations.md` gains both, and the guide a
worked contract for a library with handles, in-out counts, a stream struct
and a callback.

## Diagnostics

**Compile time and link time.** One rule, `foreign-call`, with a page in
`resources/safe/rules.md`.

At a link:

```
<input>: error: '<function>' is called by safe code and no code WeaveC compiled defines it [weavec-safe:foreign-call]
<file>:<line>:<col>: note: called here, in '<caller>' (and <n> more places)
<file>:<line>:<col>: note: say what it does with what it is given: '<proposed contract>'; or compile its library with weavec-cc; or call it from a function that is not safe
note: 'weavec-cc --weavec-explain foreign-call' explains this rule
```

with `'<global>' is named by safe code` for a global and `the address of
'<function>' is taken by safe code` for an address. When a unit compiles:

```
<file>:<line>:<col>: error: a pointer is passed to '<function>' through '...', where no contract says what is done with it [weavec-safe:foreign-call]
<file>:<line>:<col>: note: make the call in a function that is not safe (WEAVEC_GUARDED), which the audit lists
```

`bad-annotation` gains: `WEAVEC_FOREIGN` on a definition; a contract for a
function the table has a row for; `*p` where `p` names no parameter that
points to an integer, or in a declaration with a body;
`WEAVEC_FOREIGN_FIELD` that names no member, a member with an annotation of
its own, or a second contract that differs. `call-args` gains: `'<function>'
is passed where '<contract>' declares '<bound>' for parameter <n>, and
declares none` (certain fix: the bound on the function's parameter).

`test/Safe/foreign-call.c`, `foreign-contract.c`, `foreign-callback.c` and
`test/Driver/foreign-link.c` pin each.

**Run time.** One kind is added.

```
weavec: foreign-overflow at <file>:<line>:<col>: '<function>' wrote past the <n> bytes its contract gives argument <k>, at <address>
```

then the object's paragraph as a guard's report gives it, a line `weavec:
the contract is declared at <file>:<line>:<col>` (or `is a row of the
library table`), and the summary line.

```c
#include <weavec.h>
/* fill.c, compiled with -fno-weavec: void fill(char *p, unsigned n) { memset(p, 1, n + 8); } */
WEAVEC_FOREIGN void fill(char *WEAVEC_COUNTED_BY(n) p, unsigned n);
WEAVEC_SAFE int main(void) {
  char buffer[16];
  fill(buffer, 16);
  return buffer[0];
}
```

built with `-fweavec-safe -fweavec-safe-checks=full`.
`test/Guards/foreign-overflow.c` pins it; the command-line reference's list
of kinds and `scripts/run-cases.py` gain it.

A `pointer-out-of-bounds` or guard report at a call of a function with a
declared contract gains the same line naming the contract's declaration,
and its JSON a `contract` field.

## Drawbacks

- **A contract is trusted.** WeaveC deleted its last unverified
  annotations with the analysis (RFC 0036). These come back for one
  purpose: code the compiler cannot read. The monitor tests one side of
  them, in one build.
- **A program that worked stops linking** until someone writes
  declarations for a library they did not write. Rust asks the same, but
  Rust has the crates.
- **Errors at the link**, not at the call, for the common case. An
  `-fsyntax-only` round does not see them; the audit over the round's
  ledgers does.
- **A second place to keep in step with a library.** A contract can lag
  the library's next release. The prototype is checked by the language;
  the counts are not.
- **A few hundred rows** for handle-only functions that no guard needs.
- **Member contracts are awkward to spell**, because C cannot reopen a
  struct.
- **C++ members with raw pointers** have no contract form.

## Alternatives

- **Do nothing; say it on the guarantees page.** It is said there. The
  first probe is still a stack overwrite in a program the audit calls
  safe.
- **Rust's form: a foreign call only in a function that is not safe.**
  Simpler, and it is this RFC's way out. But the wrapper is then
  hand-written checks in the one kind of function the rules do not read,
  which is where Rust's FFI bugs are. A declaration the compiler checks
  each call against is less to write and less to get wrong.
- **Decide what is foreign by the header** (a system header is foreign).
  It is known when the unit compiles, which is better for the loop. It is
  also wrong both ways: a dependency compiled by `weavec-cc` and included
  as a system header (CMake's default for imported targets) would need
  contracts for guarded code, and a vendor's archive behind a project
  header would need none. The link knows. A remark for calls into system
  headers can come later if agents' rounds show the link is too late.
- **Contracts in a file of their own** (the table's row language, or
  Clang's API notes). A second language for an agent that already writes
  the annotations, with positional terms, and nothing checks a row's shape
  against the header but its arity. Rows stay the internal form.
- **Annotate the libraries' headers.** They are not the project's.
- **Compile everything with `weavec-cc`.** Right wherever it can be done,
  and this RFC's errors say so. The operating system and a closed library
  remain.
- **Run foreign code in a sandbox** (a process, or WebAssembly as RLBox
  does). It enforces what a contract only promises, at a cost per call and
  per library that no drop-in compiler can impose by default.
- **A flag that keeps today's behavior.** RFC 0056's `declared` mode is a
  second language to test; this would be a second meaning of _safe_.

## Prior art

- **Rust**: `extern` blocks, `unsafe extern` and `safe` items (2024
  edition), and the convention of `-sys` and wrapper crates. We take the
  discipline (every crossing declared, the undeclared ones listed) and
  move the check from a person's wrapper to the compiler.
- **The `cxx` crate** states a shared interface once and generates checked
  glue on both sides. A contract is that statement for a side that cannot
  be regenerated.
- **Checked C** ships headers that redeclare the C library with
  bounds-safe interface types (`itype`), so that checked code calls
  unchecked libraries with declared bounds. `WEAVEC_FOREIGN` is that
  mechanism, required instead of offered, and with ownership.
- **Apple's `-fbounds-safety`** treats unannotated system headers as
  unsafe pointers and adopts annotated SDK headers and API notes; a
  `__counted_by` on a prototype is compared in the caller, as §5.1 does.
- **Microsoft's SAL** (`_In_reads_(n)`, `_Out_writes_(n)`) is contracts on
  declarations read by a static analyzer.
- **AddressSanitizer's interceptors** and MemorySanitizer's are checks per
  library function in code; MSan's false reports on libraries it did not
  instrument are the cost of having no contract. The table is interceptors
  as data, and this RFC opens it.
- **Go's `cgocheck`** tests, when a call runs, the rule for what may cross
  into C.
- **CHERI** gives foreign code a capability bounded to what the call
  passes, enforced by hardware: what (C1) can only promise.
- **Debug heaps** (the Windows CRT's no-man's-land fill, glibc's
  `MALLOC_CHECK_`) fill the bytes after a block and test them at `free`.
  §8 tests them when the foreign call returns.

## Unresolved questions

1. **How an object is known as WeaveC's** (§7.2): the empty record's size
   and time in a guarded build, against a symbol every enforcing unit
   already references. S0 (b).
2. **A mixed shared library** (§7.3) is wholly foreign to other images.
   Whether it should instead list the functions its foreign objects
   define is left to the first project that has one.
3. **Where the monitor has a redzone** (§8): the heap's slack after a
   block's size, a guarded frame's right redzone and a global's, and
   whether any holds a word the runtime reads. Whether guarded code can
   afford the monitor in its default build. S0 (d).
4. **The bounds of a function-pointer type against the function passed**
   (§3.5): whether the same check should hold between safe functions, and
   what it finds in the corpus.
5. **A signed count read through `*p`** that is negative: it stops as a
   count too large. Whether any library means it.
6. **The table's reach** (§4.3): whether _the POSIX headers the table
   already covers_ leaves common functions to contracts a project must
   write (`<pthread.h>` is covered; `<curses.h>` is not).
7. **A foreign class's member with a raw pointer** (§11): how often an
   agent meets one, from G4's C++ port.

## Future work

- **Contracts WeaveC ships** for the libraries most programs call (zlib,
  sqlite3, OpenSSL, libcurl, libuv), each tested against the library's own
  tests under the monitor. G4's and G5's are the first two.
- **Contracts from documentation**: a mode of the fixer that proposes a
  whole header from a library's prototypes, for an agent to review.
- **Foreign code in a sandbox**, for a library whose contract nobody will
  vouch for.
- **A remark when a unit compiles** for calls of functions declared in
  system headers with no contract, if the link proves too late.
- **The thread rules** on correct programs (RFC 0046's G3), still the
  largest class of errors in new threaded code.

## Decisions to accept

Accepted as drafted on 2026-12-05.

- **D1. Scope.** Calls, addresses and globals that leave the code WeaveC
  compiled: required contracts for safe functions, guards for guarded
  functions where a contract is in scope. No sandbox, and no rule of
  ownership, borrows, threads or types changes.
- **D2. Three kinds of code**, and what is foreign is decided by the link
  from the units' records (§1, §7), not by where a declaration is written.
- **D3. A contract is a declaration**: the function's prototype marked
  `WEAVEC_FOREIGN` with the existing annotations, `*p` counts and
  `WEAVEC_FOREIGN_FIELD` (§3). The table is WeaveC's contracts for the C
  library. No contract language of its own.
- **D4. Nothing crosses, no contract** (§2), listed.
- **D5. A contract is lowered to a row** (§4), so that safe and guarded
  callers are checked by the code that reads the table.
- **D6. `foreign-call`**, at the link and for a pointer through `...`,
  with no flag to turn it off (§7).
- **D7. The monitor** in the checked build and under `verify`, and
  `foreign-overflow` (§8), subject to S0 (d).
- **D8. The table is completed** for ISO C and the POSIX headers it
  covers, by a script the hygiene gate runs (§4.3).
- **D9. Measured first.** S0's limits (§14); one missed returns to the
  owner before S1.
- **D10. Versions.** Runtime ABI 53, ledger 17, audit 12, records
  `weavec-defs 3`, `weavec.h` 3.6.

## Implementation amendments

These record where the implementation departs from the design above, from
building it and from what S0 and the gates found. They override the body.

1. **A contract's row reaches the passes in the process, not in the
   module** (§4). `lowerContracts` writes each row's text into
   `SafeUnit::contractRows`, which `core::LibrarySpec` parses with the
   table's parser as *unit rows*; nothing is added to the IR. G1's
   `ir-foreign.c` pins the comparison, the guards, the thunk and the
   monitor's calls instead of a row in the module.
2. **`WEAVEC_FOREIGN_FIELD` expands to two `typedef`s that are never
   used** (§3.4): the member's type under a name, then that name with the
   annotations and `annotate("weavec.foreign_field", "<type>", "<member>")`,
   since C++ takes no attribute after `__typeof__(...)`. A diagnostic of
   Clang's own about the member then spells its type by that name.
3. **`*p` counts are for parameters** (§3.2): on a result they are
   `bad-annotation`. A null `p` is a count of zero.
4. **`WEAVEC_ENDED_BY` in a contract is the bytes from the pointer to its
   end** (§4.1, §4.2). The grammar gains a term for it, `aE-aS`, the bytes
   from pointer argument S to pointer argument E when the call is made
   (`LibTerm::Kind::Distance`), and a contract's parameter lowers to
   `rw:bytes(aE-aS):null-if-zero(aE-aS)`. An end that lies before its start
   is no range: the term is then more than any object has, so the call
   stops. As first built the parameter lowered to an access of its first
   byte, which G7 found (a start in one object and an end in another passed
   in every mode); G6's ninth wrong contract is reported since. A struct
   with a member bounded by an end is another matter: typed memory keeps a
   count beside a member's pointer and no end (RFC 0042 amendment 2: an
   end's loads keep their guards), so nothing holds the bound foreign code
   would believe. A contract whose parameter, result or global gives
   foreign code such a member, directly or through a pointer, is
   `bad-annotation` (`givesEnded`); the member takes a count instead, or
   the call is made from a function that is not safe.
5. **Foreign globals are rows too** (§3.5, §4): `global NAME : kind;`, in
   the table (`environ`, `stdin`, `tzname`, ...) and lowered from a
   `WEAVEC_FOREIGN extern` declaration.
6. **Which C++ classes cross** (§2, §11): a class that is C-like (Clang's
   `isCLike`: no constructor, destructor, base, virtual or member function)
   crosses by its pointer members as a C struct does; every other class is
   one whose kind RFC 0044 derives, and does not. A contract on a member
   function is `bad-annotation`.
7. **A contract's thunk is named with a hash of its row** (§5.3):
   `__weavec_thunk_<name>.<hash>`, `linkonce_odr`, so that units that
   declare the contract alike share one thunk and units that differ do not.
8. **The records** (§7.1, `weavec-defs 3`) carry a flags field and three
   more kinds than the `X` of the design, each for the link's summary:
   `K` (a function the unit calls by contract, declared or the table's),
   `N` (a foreign function it calls through which nothing crosses) and `U`
   (a call from code that is not safe with no contract). Every enforcing
   unit carries a record, guarded ones too. Two safe units whose contracts
   for one function differ are `definition-mismatch` by RFC 0051's
   comparison of declarations, which reads the annotations.
9. **`-fno-weavec-definitions` does not skip the foreign check** (§7): it
   turns off RFC 0051's comparison only. D6 has no flag.
10. **What defines a symbol** (§7.2): an object or archive member with a
    record, or a shared library with the image mark. A `-l` library is
    looked for only in the command's `-L` directories; one found nowhere
    there (a system library) is foreign. The mark is put on shared
    libraries only (an executable defines nothing another link reads). On
    Darwin it is an empty section (`-add_empty_section __DATA
    __weavec_img`) with Apple's linker, and a section made from a file with
    another (`-fuse-ld=`); the first cost 200 to 400 µs less a link (S0
    (b)). A Mach-O partial link (`-r`) carries its inputs' records joined;
    one that mixes inputs with and without records is marked so.
11. **What comes back** (§6) is checked by the validating check safe code
    already makes where a pointer arrives from code that is not safe (RFC
    0048, RFC 0056): the declared bound is compared with the record once,
    and believed where there is none. No new entry point.
12. **A local lent to a contract call keeps its plain frame** (§5.1):
    `lent` (`SafeTypes.cpp`) and `lentByContract` (`GuardExpand.cpp`). In
    Safe C the address of a local given to a parameter the contract says is
    kept (`WEAVEC_ESCAPES`) is `escape`; a table row's `kept` reaches Safe
    C++'s `escape` the same way (`keeps`, `SafeCxxFlow.cpp`).
13. **The table's additions** (§4.3): 247 function rows, 19 global rows and
    22 fortified aliases (1,041 entries in all). `scripts/check-table.py`
    holds the table to ISO C23 and POSIX.1-2008 with XSI as the platform's
    65 covered headers declare them (613 functions with a row, 458 through
    which nothing crosses); the hygiene gate runs it (`table-row`). New
    clauses: `*aN` counts, `handle` (a `FILE *`, `DIR *` or locale: an
    opaque object the library made, used only through it), `kept`, and the
    declarative results `ptr:str`, `ptr:bytes`, `ptr:of`. `recvfrom`,
    `accept` and `getsockname` keep their wrappers (their in-out length is
    checked there).
14. **`-fweavec-contracts=<header>`** is applied in the compile step for C
    and C++ source only (not assembly, not a link), after the command's own
    `-include` files. The header is read before the unit's own text: a
    library's configuration macro the program defines before including the
    library's header (libpng's `ZLIB_CONST`) has to be given on the command
    line (G5).
15. **A contract adopts the library's prototype** (`adoptContract`): it may
    come before or after it, its annotations are added to the declaration
    the unit uses, and a type that disagrees is Clang's own error. A
    `noreturn` contract lowers to `exits`.
16. **A pointer through `...`** (§3.6, §7): in C, `foreign-call` is
    reported when the unit compiles only where a contract or a system
    header declares the variadic function. For one the program's own
    header declares with no contract the error is `variadic`, as on main
    (the function may be another unit's): S0 (a) counted 72 `foreign-call`
    sites by the first naming, 71 of them calls of the projects' own
    variadic functions that main already rejected, and 2 by this one. C++
    is as designed.
17. **In safe C++ a stop at a contract call on `data()`** of a container is
    the library-call guard's kind (`heap-buffer-overflow`, ...), not
    `pointer-out-of-bounds`: the container's pointer is guarded as a
    library call's argument is.
18. **The monitor** (§8), from S0 (d) and a false report found in G8's
    checked json port:
    - Only a callee with no body in the unit is watched. A library's
      inline or `available_externally` function is WeaveC's code where it
      lands, and watching it reported a correct program.
    - `__weavec_rt_foreign_before(pointer, bytes, site, function,
      argument)` answers whether it watches, and
      `__weavec_rt_foreign_after(pointer, argument, watched)` takes the
      answer. The expansion (`gateWatches`) makes both calls only where
      the shadow of the byte after the contract's bytes is a redzone's, so
      a buffer that ends inside its object costs one load and a branch.
      The Safe C json port's checked build went from 1.07 of main's to
      1.014 to 1.017.
    - `after` finds its watch by the pointer and the argument, not the
      site: sites are remade after inlining and the optimizer merges the
      `after` calls of two paths. Every `before` that is called pushes a
      watch (an empty one where there is no redzone). A watch left by a
      call that did not return (`longjmp`, an exception) is dropped with no
      report, and its bytes are put back only if they are still the
      pattern in a redzone; a full stack of eight is emptied.
    - A heap watch stops at its slot's end (the bytes after belong to a
      neighbor that may be handed out during the call). A global's redzone
      is remembered and compared, not patterned (it may be read-only).
    - For a contract the program declares, an argument the contract says
      is only read is watched too (a string past its terminator): a `const`
      that is wrong was G6's second half. The table's rows, which
      `check-table.py` holds to the headers, are watched for what they
      write only.
    - The fast build makes no call of the monitor and reports nothing.
19. **The list** (§9): the ledger (version 17) gains per unit `foreign`
    (its contracts and their rows), `expects` (what it calls with no
    contract), `uncrossed`, `unchecked` (calls from code that is not safe)
    and `defines` (its externally visible globals); the audit (version 12)
    resolves `expects` and `unchecked` against the functions and the
    `defines` of the ledgers it is given before it says `closed`. The link
    summary's count of foreign functions by contract includes the table's
    rows.
20. **A proposal may be wrong** (§10): `proposeContract` (evidence E10)
    writes a bound only where the prototype shows one (a pointer followed
    by an integer whose name says count or size, a `const char *` as a
    string) and leaves the rest for the author. It is printed with the
    link's error and kept in the ledger's `expects`; nothing writes it into
    a file.
21. **Which kept locals are `escape`** (§5.1, amendment 12). Safe C rejects
    the address of a local given directly to a parameter a contract keeps:
    `&local`, a local array, and a block-scope compound literal (G4's
    injection found the last one accepted). A local whose address reaches a
    kept parameter through a pointer variable, or through a safe function's
    own `WEAVEC_ESCAPES` parameter, is not rejected: it is a placed local
    (typed memory for its scope, RFC 0048 §5), so foreign code that uses it
    after the scope reaches a released slot of its type, and no check sees
    that use. (F3) says so.
22. **A member's pair in a checked C++ unit** (§3.3). A checked safe C++
    unit compares the stores of a function that uses a bound (RFC 0047
    §1.2), and a function that only fills a struct by an initializer named
    no member: `lib_slice s{data, 40}` stored a count its pointer's object
    did not have, and foreign code given the struct read past it, in the
    checked build and at `-O0` (the fast build stopped). G7 found it. An
    initializer of a struct with a bounded member, braced or parenthesized,
    now counts as a use (`storesBounded`), in every unit; pinned by
    `test/Guards/foreign-member.cpp`.
23. **Rows that keep a pointer** (§4.3). G7's C++ round found table rows
    whose function keeps an argument and did not say so: `setvbuf`,
    `setbuf` and `setbuffer` (the stream's buffer), `putenv`, `tsearch`
    (the key), `initstate` and `setstate`, `openlog` (the identifier),
    `aio_read` and `aio_write`. Each is `kept` now, so that a borrow or a
    local given to it is `escape`, and `setbuf`'s buffer is 1024 bytes (the
    smaller `BUFSIZ` of the supported libraries). `strtok_r`'s saved
    position is a pointer foreign code stores through a parameter (§6): it
    is believed in a fast unit, and its uses are guarded in a checked one.
24. **On ELF a partial link's inputs are read for their records** as on
    Mach-O (`readLink`'s `join`), so that `ld -r` of a mix of WeaveC's and
    foreign objects is known not to be WeaveC's alone (§7.2), and the
    records' reader skips the padding a partial link puts between its
    inputs' sections; the Linux run of `test/Driver/foreign-link.c` found
    both.
25. **A pointer into a table of the library's** (§4.2; issue 110). glibc's
    macros of `<ctype.h>` index a table from what `__ctype_b_loc` points to:
    `(*__ctype_b_loc())[c]`, with an entry for each of -128 to 255. No
    declaration of the program's bounds the pointer they load, so RFC 0056
    asked the records for its bound; the table is in the library's
    read-only data, which has none, so it was one entry long and every
    `isspace` of a safe function stopped. A row's result may now be
    `ptr:table(M, N)`: it points to a pointer into a table of the library's
    that has `M` bytes before what it points to and `N` from there on.
    `__ctype_b_loc` is `table(256, 512)`, `__ctype_tolower_loc` and
    `__ctype_toupper_loc` `table(512, 1024)`. A pointer safe code loads from
    such a result has those bounds (`libraryTable`, GuardSafe.cpp), so an
    index is compared with them like any other and one outside the table
    stops, where glibc itself reads past it. Test: `test/Guards/ctype.c`.
26. **Requests** (§3.6). Every program that draws on a terminal asks for its
    size with `ioctl(fd, TIOCGWINSZ, &size)`, and that was an error with no
    way out but an exempt function. What a pointer through `...` is does have
    an answer where the request is a constant: a row may say
    `requests(aN, w 0x5413: winsize, 0x5421: int, …)`, the numbers that
    argument N may be, the type of the object the pointer is then to, and
    whether the call writes it. `ioctl` has a row for the requests of
    terminals and sockets, and `fcntl` one for record locks, with the numbers
    of both platforms in one list, as no number means two things. The type is
    compared when the unit compiles (a `struct` of that name from a system
    header, or `int`), an object of `const` is not written, and the guard
    passes check that the object is there as they do for any argument. A
    request that is not a constant, or that no row names, stays an error,
    whose note says which types have a contract. Tests:
    `test/Safe/foreign-request.c`, `test/Guards/foreign-request.c`.

## Measured gates

darwin-arm64 (Apple M-series, macOS 27), the dev compiler for the tests,
the trials and the rounds, Release compilers of main at `528733cb` (M) and
of this branch (B) for times. Evidence: `build/rfc57/` (README.txt).

**S0.** Every limit met, so nothing went back (D9). (a) The table gained
247 function rows, 19 global rows and 22 aliases (amendment 13), and the
fifteen projects and the trial programs have 2 sites that §3.6 sends to a
function that is not safe (limit 20): linenoise's `ioctl` and leveldb's
`fcntl`. (b) The link's check with no `X` entry: libzmq 0.03% and leveldb
0.06% over main's link (limit 0.2%); with entries 0.44% to 0.5% (limit
2%). (c) The comparison for a declared count was not measurable: 0.81 ns a
call with it and without, and RFC 0050's programs within 1.01 of main's
fast build. (d) The monitor: 14.6 to 18.8 ns for a watched argument (limit
25), and the checked builds at most 1.017 of main's (limit 1.02) once the
calls are made only at a redzone (amendment 18).

| Gate | Result |
| --- | --- |
| G1 Tests | **Pass.** The tests §14 names, and `test/Guards/foreign-member.cpp`, cases `test/cases/foreign/end-past*.c` and the `Distance` term's unit tests for what G7 found. darwin: lit 241, the cases 650 (4 expected failures), 17 core and 21 frontend unit tests, `rt_test` 81. linux-aarch64 (glibc, libstdc++; a container, the `ci-release` preset): the 241 lit tests and the 60 CTest suites pass after amendment 24, the table's check there covers 74 headers (752 functions with a row, none missing), and CI's clang-tidy build is clean. |
| G2 The probes | **Pass.** Each program of the motivation's table does not link without a contract (`foreign-call`), and with one is a compile error (`stale-borrow`, `owner-leak`, `owner-moved`, `escape`, `call-args`) or stops at the call (`pointer-out-of-bounds`; `heap-buffer-overflow` from `std::vector`), in the fast and the checked build; the guarded caller of the fourth stops (`stack-buffer-overflow`); the callback's correct read does not stop. |
| G3 Nothing breaks | **Pass, with one difference in the corpus tier.** The fifteen projects surveyed with no edit: `foreign-call` at S0 (a)'s two sites and nowhere else, and no other rule's count higher (`variadic` falls from 495 to 278 in the C projects, the calls that pass no pointer through `...`); the same counts after amendments 4 and 21 to 23. RFC 0056's G3 projects pass as written in the fast and the checked build with no stop (cJSON 136 functions marked, sds 23, http-parser 18, inih 3, tinyxml2 147). The corpus gate's quick tier is main's for nine of its ten configs; lua gains two accesses, calls the new rows guard (7,529 to 7,531, 2,774 to 2,775 proven). On this machine main's own compiler and this branch's both report zlib 3 proven accesses under the recorded ratchet (2,181 to 2,178 of 4,243), so that is not this change's. |
| G4 New code | **Time fails; the injections pass in Safe C and fail in safe C++.** The archive tool (zlib's stream interface and sqlite3), each port written by a fresh agent from the brief and verified here (96 of 96 checks in the fast and the checked build, every function safe, the audit `closed`, no stop). Rust (`flate2`, `rusqlite`, `#![forbid(unsafe_code)]`): 4.5 minutes, 1 round, 631 lines. Safe C: 7 minutes (1.56; limit 1.25), 2 rounds with no rule error and no link error, 773 lines and a contract header of 45 (24 functions, 2 members). Safe C++: 6.5 minutes (1.44), 3 rounds (`counted-pair` four times, then twice), 757 lines and a header of 59 (25 functions, 2 members). The ports are about 800 lines, not the 1,500 the gate supposed. Ten bugs injected into each port's calls. Safe C: 10 of 11 are a compile error or a stop at the call in both builds (two capacities `bounds-conversion`, three lengths `pointer-out-of-bounds`, a statement used after `sqlite3_finalize` and a second close `owner-moved`, a leaked statement `owner-leak`, a local and a compound literal kept `escape`, the second found accepted and fixed: amendment 21); a text read after its row is stepped does not stop (a contract binds the result to the statement, and nothing says a step ends it). Safe C++: 6 of 10 (five counts `heap-buffer-overflow` at the call, a local kept `escape`); a statement used after it is finalized faults inside sqlite3, and a second close, a leaked statement and the stale text do not stop: safe C++ has no owner for a C handle, and the port's classes hold raw pointer members. Both agents kept zlib's stream in memory that outlives the call (`deflateInit_` keeps it) and read blobs with `sqlite3_blob_read`, since `sqlite3_column_blob`'s length is another call's result, which a bound cannot name. |
| G5 Unmodified code | **Pass.** libpng guarded against the system's zlib with a zlib contract given by `-fweavec-contracts` (and `-DZLIB_CONST`, amendment 14): 33 of 33 tests, no stop, 1.0004 of the time without the contract (median of five; limit 1.02). The contract is the reference one of `build/rfc57/g5`, not the agent's. |
| G6 Wrong contracts | **Pass.** Nine contracts (five counts, among them a `*p`, a constant, wide elements and an end; a `const` on three written parameters; one more count), each called on a buffer that ends its object: the checked build and the verify build report `foreign-overflow` for each; the fast build, which has no monitor, for none. The `const` ones needed amendment 18's watch of read arguments, the end amendment 4. |
| G7 A round | **Fail: two holes found, both closed.** C: 45 probes, one hole in four programs: a contract's `WEAVEC_ENDED_BY` was checked for its first byte only. Closed (amendment 4): three stop at the call in every build, and the fourth, a struct member bounded by an end given to foreign code, is `bad-annotation`. C++: 53 probes, one hole in two programs: a counted member stored by a braced initializer was not compared in the checked build or at `-O0`. Closed (amendment 22). No false error, false stop or false link error in either round. Left open, and outside the gate's terms: a wrong contract whose extra writes stay inside the caller's object, or that runs past an exact-fit heap slot, is not reported (the monitor patterns only a redzone that is the buffer's own, amendment 18); a function pointer parameter with no declared bound accepts a safe callback that declares a stronger one, which is then believed of the pointer foreign code passes; table rows that kept a pointer without saying so (amendment 23), with `strtok_r`'s saved position still believed in a fast unit. |
| G8 Nothing slower | **Pass.** Measured before G7's fixes, which change no guard of these programs (their ledgers' summaries are the same before and after, in both builds). Medians of interleaved runs, this branch over main: the fast builds within noise (json49 1.007, the C++ json port 1.007, cJSON 1.003 to 1.03 over three runs, LRU 0.998, tinyxml2 0.97, the interpreter 0.999), the checked builds at most 1.017. Compiles 1.013 fast and 0.999 checked in all (the LRU port 1.016 to 1.017); links within S0 (b). |
| G9 Lines | The library 38,344 lines of code (main 35,729: +2,615; 46,702 lines in all), the runtime 10,708 (main 10,499: +209; 13,672 in all), the table's file 1,854 lines (main 1,388). The draft expected about 1,300, 250 and 300 rows. |

Found on main and not changed here: safe C++ rejects
`static_cast<const unsigned char *>` of a `const void *` (`pointer-cast`)
and accepts the form without `const`; `int-to-pointer` does not see a cast
that a system header's macro makes (`SQLITE_TRANSIENT`) in safe C++; RFC
0049's libzmq conversion no longer compiles as safe, and main reports
`definition-mismatch` for six of its types whose descriptions print alike.

