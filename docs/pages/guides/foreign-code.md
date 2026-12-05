---
title: Call code WeaveC did not compile
description: Write contracts for the libraries a safe program calls, so that every call that leaves the checked code is bounded, owned and listed.
---

A safe program still calls zlib, SQLite, OpenSSL, the C library and the operating system. None of that code was checked by WeaveC's rules, and most of it was not compiled by `weavec-cc` at all. This guide is about that edge: what a safe function may call, what you write so that it may, and what WeaveC checks there ([RFC 0057](/rfcs/0057-foreign-code-by-contract/)).

## Three kinds of code

- **Safe** code is checked when it compiles: a `WEAVEC_SAFE` function, or every function of a unit built with `-fweavec-safe` ([Safe C](/guides/safe-c/), [Safe C++](/guides/safe-cxx/)).
- **Guarded** code is anything else `weavec-cc` compiled. Every access it makes is guarded when it runs.
- **Foreign** code is code no input of the link that `weavec-cc` compiled defines: the C library, a system library, a unit built with `-fno-weavec` or by another compiler, assembly, a Rust or Go archive.

Safe code calls safe and guarded code freely. It reaches foreign code only where something says what the foreign code does with the pointers it is given. That something is a _contract_.

## What needs a contract

A function needs one when a pointer _crosses_ it: a parameter or a result that is a pointer, a function pointer or an array, or a struct passed by value that holds one. A foreign global needs one when it holds a pointer. `int abs(int)` needs nothing. In C++ a reference to a complete object and a class whose kind the rules derive (an owner, a view, a value) need nothing either; a raw pointer crosses as in C.

For the C library and the POSIX headers WeaveC covers, the contract ships with the compiler: the library table has a row for every such function and global (about a thousand), and `scripts/check-table.py` holds it to the platform's headers. `memcpy`, `fopen`, `getenv`, `qsort`, `pthread_create`, `stdout` and `environ` work in safe code with nothing from you.

For every other library, you write the contract.

## What happens without one

A unit that calls a foreign function with no contract compiles: the function might be another unit's. Its summary line counts the calls (`2 calls the link must find`). The link then looks for a definition WeaveC compiled, before the linker runs, and stops when there is none:

```text
main.o: error: 'lib_fill' is called by safe code and no code WeaveC compiled defines it [weavec-safe:foreign-call]
main.c:10:24: note: called here, in 'main'
main.c:10:24: note: say what it does with what it is given: 'WEAVEC_FOREIGN int lib_fill(char *WEAVEC_COUNTED_BY(n) out, int n);'; or compile its library with weavec-cc; or call it from a function that is not safe
note: 'weavec-cc --weavec-explain foreign-call' explains this rule
```

The note names the three ways out. There is no flag that turns the rule off.

1. **Write the contract.** The rest of this guide.
2. **Compile the library with `weavec-cc`.** Its functions are then guarded code. A shared library `weavec-cc` linked whole from its own objects carries a mark that says so, and needs no contract from the programs that load it.
3. **Call it from a function that is not safe.** Mark the caller `WEAVEC_GUARDED`. The call is unchecked, and the audit lists it with the contract it lacks.

The contract in the note is proposed from the prototype's names and types. It is a guess about code the compiler cannot see. Read the library's documentation and correct it.

## Writing a contract

A contract is the function's prototype written again, marked `WEAVEC_FOREIGN`, with [Safe C's annotations](/reference/annotations/) on its pointers. Put the contracts of a library in a header of your own that includes the library's header first: the language then checks every contract against the library's prototype, so a contract cannot drift from the types.

```c
// zlib-contracts.h
#include <weavec.h>
#include <zlib.h>

WEAVEC_FOREIGN const char *WEAVEC_NULL_TERMINATED zlibVersion(void);
WEAVEC_FOREIGN uLong crc32(uLong crc, const Bytef *WEAVEC_COUNTED_BY_OR_NULL(len) buf, uInt len);
WEAVEC_FOREIGN int compress(Bytef *WEAVEC_COUNTED_BY(*destLen) dest, uLongf *destLen,
                            const Bytef *WEAVEC_COUNTED_BY(sourceLen) source, uLong sourceLen);
```

The annotations mean what they mean on a function of your program. On a contract they are promises about the library:

| You write                                                            | The library                                                                      |
| -------------------------------------------------------------------- | -------------------------------------------------------------------------------- |
| `WEAVEC_COUNTED_BY(n)`, `WEAVEC_SIZED_BY(n)`, `WEAVEC_ENDED_BY(end)` | reads, and writes unless the pointee is `const`, at most that much               |
| `WEAVEC_NULL_TERMINATED`                                             | reads the string and its terminator                                              |
| nothing, on a pointer to a complete type                             | uses one object of that type                                                     |
| nothing, on a pointer to an incomplete type or `void`                | is given no bytes of yours: the pointer is a _handle_                            |
| `WEAVEC_ESCAPES`                                                     | keeps the pointer after it returns                                               |
| `WEAVEC_OWNED` on a parameter                                        | releases what it is given                                                        |
| `WEAVEC_OWNED` on a result, or on the pointee of an out parameter    | gives you something you must release                                             |
| `WEAVEC_LIFETIMEBOUND` after a parameter's name                      | returns a pointer that lives as long as that argument is not changed or released |

### Counts that go in and come back

`compress` takes the capacity of `dest` through `destLen` and stores the length there. In a contract, and only in one, a count may be `*p`, where `p` is a parameter that points to an integer. The count is what `p` points to when the call is made.

```c
#include "zlib-contracts.h"

unsigned long pack(const unsigned char *WEAVEC_COUNTED_BY(n) in, unsigned long n) {
  unsigned char out[64];
  unsigned long len = sizeof(out);
  return compress(out, &len, in, n) == Z_OK ? len : 0;
}
```

If `len` were 4200, the program would stop at the call:

```text
weavec: pointer-out-of-bounds at pack.c:6:10: write of 4200 bytes at 0x16d6d6f00
weavec: 0x16d6d6f00 is 0 bytes inside the 64-byte bounds of the pointer at 0x16d6d6f00
weavec: the contract is declared at ./zlib-contracts.h:7:20
```

### Buffers a struct carries

zlib's stream interface names its buffers in the members of `z_stream`, which is the library's struct. `WEAVEC_FOREIGN_FIELD` gives a member of a struct you do not define the annotation its declaration would carry:

```c
WEAVEC_FOREIGN_FIELD(z_stream, next_in, WEAVEC_COUNTED_BY(avail_in));
WEAVEC_FOREIGN_FIELD(z_stream, next_out, WEAVEC_COUNTED_BY(avail_out));
WEAVEC_FOREIGN_FIELD(z_stream, msg, WEAVEC_NULL_TERMINATED_OR_NULL);

WEAVEC_FOREIGN int deflateInit_(z_streamp strm, int level, const char *WEAVEC_NULL_TERMINATED version,
                                int stream_size);
WEAVEC_FOREIGN int deflate(z_streamp strm, int flush);
WEAVEC_FOREIGN int deflateEnd(z_streamp strm);
```

From there the members are [typed memory](/guides/safe-c/): a safe function stores the pointer and its count together, and a pointer loaded from the member has the member's bound. `deflate`'s contract gives the library one `z_stream`; the members say what the stream's pointers reach. A member's bound is a count: a struct with a member that `WEAVEC_ENDED_BY` bounds is not given to foreign code (`bad-annotation`), because typed memory keeps a count beside a member's pointer and no end.

### Handles, and who releases them

Nothing in a prototype says who owns a handle, and the proposal never guesses. This is the part of a contract that turns a use after a release into a compile error, so write it first:

```c
struct db;
struct stmt;
WEAVEC_FOREIGN int db_prepare(struct db *db, const char *WEAVEC_NULL_TERMINATED sql,
                              struct stmt *WEAVEC_OWNED *out);
WEAVEC_FOREIGN const char *WEAVEC_NULL_TERMINATED_OR_NULL
db_text(struct stmt *stmt WEAVEC_LIFETIMEBOUND, int column);
WEAVEC_FOREIGN int db_finalize(struct stmt *WEAVEC_OWNED stmt);
```

With these, [ownership's rules](/guides/safe-c/) hold for the statement as for a block of your own: reading `db_text`'s result after `db_finalize` is `stale-borrow`, a statement that is never finalized is `owner-leak`, and a second `db_finalize` is `owner-moved`. All three are errors when the unit compiles.

In safe C++ an owner is an object, not an annotation. Hold the handle in a `std::unique_ptr` whose deleter makes the releasing call, and mark the deleter, and the function that first takes the handle from the library, `WEAVEC_GUARDED`. Everything else uses the owner.

### Callbacks

A function-pointer parameter's type says the bounds of what the library will pass. The function you pass must declare the same bounds (the error, `call-args`, carries the fix that writes them), and the `void *` that travels with it is `WEAVEC_ESCAPES` when the library keeps it:

```c
typedef void (*on_data)(void *user, const char *WEAVEC_COUNTED_BY(n) data, size_t n);
WEAVEC_FOREIGN void loop_listen(struct loop *loop, on_data callback, void *WEAVEC_ESCAPES user);
```

A local's address passed as `user` is then `escape`: the library would keep a pointer into a frame that returns.

### Globals

A foreign global that holds a pointer is declared again the same way:

```c
WEAVEC_FOREIGN extern const char *WEAVEC_NULL_TERMINATED lib_version;
```

### Variadic functions

A variadic foreign function is callable when its declaration has a `format` attribute (the arguments are checked against the format, as `printf`'s are) or when no pointer passes through `...` (`open(path, flags, 0644)`). A pointer through `...` with no format is the one `foreign-call` reported when the unit compiles: no contract can say what `ioctl` does with its third argument. Make that call in a `WEAVEC_GUARDED` function. (In C, the same call of a variadic function that the program's own header declares, with no contract, is the [`variadic`](/reference/rules/#variadic) rule's error: the function may be another unit's.)

## Giving a build its contracts

Include the contracts' header where the library is used, or let the build do it:

```sh
weavec-cc -fweavec-safe -fweavec-contracts=zlib-contracts.h -c pack.c
```

`-fweavec-contracts=<header>` includes the header in every C and C++ unit, after the command line's own `-include` files, and may be given more than once. A contract may come before or after the library's own prototype.

Guarded code needs no contract and gets no error. Where a contract is in scope, its calls are guarded too: each pointer argument is tested against the shadow over the bytes the contract states, before the library runs. That makes `-fweavec-contracts` useful for code you have not converted: give an unmodified program its libraries' contracts, and a bug that passed a short buffer to the library stops at the call.

## What is checked when the program runs

- **At the call.** The bytes the contract lets the library use through each pointer are compared with the bound the caller holds (declared, passed, or [found](/guides/safe-c/)). A count past it stops with `pointer-out-of-bounds`, or in guarded code with the guard's own kind, and the report names the contract's declaration.
- **What comes back.** A result, a pointer stored through a parameter, and what a callback receives arrive with the bound the contract declares. Where WeaveC has a record of the memory (the library allocated it with the process's `malloc`), the declared bound is compared with the record once; where it has none (the library's static data, its own allocator), the bound is believed.
- **A wrong contract, in the checked build.** `-fweavec-safe-checks=full` watches the bytes after each buffer a contract lets the library write (and after each your own contract says it only reads), where the buffer ends its object, and stops when the call returns and they have changed:

```text
weavec: foreign-overflow at main.c:31:10: 'lib_fill_past' wrote past the 16 bytes its contract gives argument 1, at 0x16fdff240
weavec: the contract is declared at ./contracts.h:9:20
```

Run your tests in the checked build. The fast build does not make this check.

## Reviewing what a program rests on

`-fweavec-summary` says what a link found:

```text
weavec: prog: 14 objects, 14 safe; 96 types, 212 functions and 9 globals agree; 9 foreign functions by contract, 21 with nothing crossing; closed
```

`closed` means every call that leaves the code WeaveC compiled has a contract. `weavec-cc --weavec-audit <ledgers>` begins with the same statement, then lists every declared contract with where it is written, the row it means and the number of safe and guarded callers, the library table's rows the program uses by header, and every call guarded code makes with no contract. The contracts are the program's trusted statements, as `unsafe` blocks are a Rust program's: that list is what a review reads.

## Limits

- A contract is trusted. Nothing proves the library does no more than it says, and the fast build does not look. A contract that gives the library less than it writes is an overflow only the checked build reports, and only where the buffer ends its object.
- What the library does inside its own memory is not checked.
- The link's check is made by `weavec-cc`. A link by another driver or by the linker directly compares nothing; the ledger then lists the calls no link checked (`expects`).
- A shared library that was not linked whole from WeaveC's objects is foreign to the programs that call it, even if some of its code was guarded.
- A member function of a foreign C++ class cannot be declared again outside its class. Where a raw pointer crosses one, call it from a function that is not safe.

The rule's page, [`foreign-call`](/reference/rules/#foreign-call), has each form with an example that compiles; [the guarantees](/reference/guarantees/) state (F1) to (F4) and what they rest on.
