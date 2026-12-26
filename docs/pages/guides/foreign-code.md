---
title: Call other libraries
description: Safe code can call a library WeaveC did not compile once a contract says what the library does with each pointer. How to write one for zlib, SQLite or your own.
lead: A safe program still calls zlib, SQLite and the operating system. WeaveC did not compile those, so you tell it what they do with the pointers you pass.
moved:
  three-kinds-of-code: /guides/foreign-code/#what-counts-as-foreign-code
  what-needs-a-contract: /guides/foreign-code/#what-counts-as-foreign-code
  what-happens-without-one: /guides/foreign-code/#your-first-contract
  writing-a-contract: /guides/foreign-code/#what-to-write
  counts-that-go-in-and-come-back: /guides/foreign-code/#what-to-write
  buffers-a-struct-carries: /guides/foreign-code/#members-of-the-librarys-structs
  handles-and-who-releases-them: /guides/foreign-code/#handles
  callbacks: /guides/foreign-code/#callbacks-and-globals
  globals: /guides/foreign-code/#callbacks-and-globals
  variadic-functions: /guides/foreign-code/#functions-with-variable-arguments
  giving-a-build-its-contracts: /guides/foreign-code/#use-contracts-without-editing-code
  what-is-checked-when-the-program-runs: /guides/foreign-code/#what-is-checked
  reviewing-what-a-program-rests-on: /guides/foreign-code/#what-is-checked
  limits: /guides/foreign-code/#what-a-contract-cannot-do
keywords: [WEAVEC_FOREIGN, WEAVEC_FOREIGN_FIELD, third-party library, FFI, contract]
---

<!-- since 0.26.0 -->

Contracts come with the next version. Version %VERSION% lets safe code call any library, and trusts it with every pointer it is given. To use contracts today, [build WeaveC from source](/getting-started/installation/#build-from-source).
<!-- /since -->

The C library is ready: WeaveC knows what each of its functions does with each pointer. For any other library, you write a **contract**, which is the library's own prototype with [annotations](/reference/annotations/) on its pointers.

## What counts as foreign code

Code is _foreign_ when nothing `weavec-cc` compiled defines it: system libraries, assembly, files built with `-fno-weavec`, or a Rust or Go archive. A shared library that `weavec-cc` built whole is not foreign. Neither is the C++ standard library.

## Your first contract

This program compresses a line of text with zlib:

```c title="pack.c"
#include <stdio.h>
#include <weavec.h>
#include <zlib.h>

WEAVEC_SAFE_FILE

int main(void) {
  const char text[] = "to be or not to be, or not to be or to be not";
  unsigned char packed[64];
  unsigned long length = sizeof packed;
  if (compress(packed, &length, (const unsigned char *)text,
               sizeof text) != Z_OK)
    return 1;
  printf("%zu bytes to %lu\n", sizeof text, length);
  return 0;
}
```

It compiles. It does not link, because nothing says what `compress` does:

```console run
$ weavec-cc -g -O2 -c pack.c
$ weavec-cc pack.o -lz -o pack
pack.o: error: 'compress' is called by safe code and no code WeaveC compiled defines it [weavec-safe:foreign-call]
pack.c:11:7: note: called here, in 'main'
pack.c:11:7: note: say what it does with what it is given: 'WEAVEC_FOREIGN int compress(Bytef *WEAVEC_COUNTED_BY(*destLen) dest, uLongf *destLen, const Bytef *WEAVEC_COUNTED_BY(sourceLen) source, uLong sourceLen);'; or compile its library with weavec-cc; or call it from a function that is not safe
note: 'weavec explain foreign-call' explains this rule
```

The error proposes a contract, guessed from the names and types. Check it against the library's documentation. This one is right, so put it in a header of your own, after zlib's:

```c title="zlib-contracts.h"
#include <weavec.h>
#include <zlib.h>

WEAVEC_FOREIGN int compress(Bytef *WEAVEC_COUNTED_BY(*destLen) dest,
                            uLongf *destLen,
                            const Bytef *WEAVEC_COUNTED_BY(sourceLen) source,
                            uLong sourceLen);
```

```diff lang="c" title="pack.c"
-#include <zlib.h>
+#include "zlib-contracts.h"
```

```console run
$ weavec-cc -g -O2 pack.c -lz -o pack
$ ./pack
46 bytes to 33
```

Every call is now checked against the contract. Pass a length that `packed` does not have, and the program stops before zlib writes anything:

```console run
$ sed 's/= sizeof packed/= 4200/' pack.c > wrong.c
$ weavec-cc -g -O2 wrong.c -lz -o wrong
$ ./wrong
weavec: pointer-out-of-bounds at wrong.c:11:7: write of 4200 bytes at 0x7ffecf2c2e20
...
weavec: 0x7ffecf2c2e20 is 0 bytes inside the 64-byte bounds of the pointer at 0x7ffecf2c2e20
weavec: the contract is declared at ./zlib-contracts.h:4:20
...
```

Because your header includes the library's, the compiler compares the two declarations. If a new version of the library changes the prototype, your contract stops compiling.

## What to write

On a contract, each annotation is a promise about the library:

| You write                                                        | The library                                                                      |
| ---------------------------------------------------------------- | -------------------------------------------------------------------------------- |
| `WEAVEC_COUNTED_BY(n)`, `WEAVEC_SIZED_BY(n)`                     | Uses at most `n` elements, or bytes. It writes them only if they are not `const` |
| `WEAVEC_COUNTED_BY(*n)`                                          | The same, with the count read through the pointer `n` when the call is made      |
| `WEAVEC_NULL_TERMINATED`                                         | Reads a string                                                                   |
| Nothing, on a pointer to a struct                                | Uses one struct                                                                  |
| Nothing, on a `void *` or a pointer to a type it does not define | Gets a handle, and none of your memory                                           |
| `WEAVEC_ESCAPES`                                                 | Keeps the pointer after it returns                                               |
| `WEAVEC_OWNED` on a parameter                                    | Releases it                                                                      |
| `WEAVEC_OWNED` on a result                                       | Hands you something to release                                                   |
| `WEAVEC_LIFETIMEBOUND`                                           | Returns a pointer that is good for as long as this argument is                   |

A function that takes and returns no pointers, such as `int zlibCompileFlags(void)`, needs no contract.

## Handles

Most libraries give you a handle and expect it back. No prototype says so, and the proposed contract never guesses it, so this is the part to write with care. For a database with prepared statements:

```c accepted
struct db;
struct stmt;

WEAVEC_FOREIGN int db_prepare(struct db *db,
                              const char *WEAVEC_NULL_TERMINATED sql,
                              struct stmt *WEAVEC_OWNED *out);
WEAVEC_FOREIGN const char *WEAVEC_NULL_TERMINATED_OR_NULL
db_text(struct stmt *stmt WEAVEC_LIFETIMEBOUND, int column);
WEAVEC_FOREIGN int db_finalize(struct stmt *WEAVEC_OWNED stmt);
```

[Ownership](/guides/safe-c/ownership/) now covers statements too, and three classic mistakes no longer compile: forgetting `db_finalize`, calling it twice, and using text from a statement after it is gone.

```c rejected stale-borrow
struct db;
struct stmt;
WEAVEC_FOREIGN int db_prepare(struct db *db,
                              const char *WEAVEC_NULL_TERMINATED sql,
                              struct stmt *WEAVEC_OWNED *out);
WEAVEC_FOREIGN const char *WEAVEC_NULL_TERMINATED_OR_NULL
db_text(struct stmt *stmt WEAVEC_LIFETIMEBOUND, int column);
WEAVEC_FOREIGN int db_finalize(struct stmt *WEAVEC_OWNED stmt);

void print_name(struct db *db) {
  struct stmt *stmt = NULL;
  if (db_prepare(db, "select name from users", &stmt) != 0)
    return;
  const char *name = db_text(stmt, 0);
  db_finalize(stmt);
  if (name)
    puts(name);   // the text belonged to the statement
}
```

Finalize it whether or not the call worked:

```c accepted
struct db;
struct stmt;
WEAVEC_FOREIGN int db_prepare(struct db *db,
                              const char *WEAVEC_NULL_TERMINATED sql,
                              struct stmt *WEAVEC_OWNED *out);
WEAVEC_FOREIGN const char *WEAVEC_NULL_TERMINATED_OR_NULL
db_text(struct stmt *stmt WEAVEC_LIFETIMEBOUND, int column);
WEAVEC_FOREIGN int db_finalize(struct stmt *WEAVEC_OWNED stmt);

void print_name(struct db *db) {
  struct stmt *stmt = NULL;
  if (db_prepare(db, "select name from users", &stmt) == 0) {
    const char *name = db_text(stmt, 0);
    if (name)
      puts(name);
  }
  db_finalize(stmt);
}
```

The compiler does not know what the library's error codes mean, so an early `return` when `db_prepare` fails is `owner-leak`. If the library minds a null handle, test for one first.

In C++, hold the handle in a `std::unique_ptr` whose deleter releases it. Mark the deleter, and the function that gets the handle from the library, `WEAVEC_GUARDED`. The rest of the program uses the `unique_ptr`.

## Members of the library's structs

Some libraries take their buffers in a struct. `WEAVEC_FOREIGN_FIELD` annotates a member of a struct that you cannot edit:

```c
WEAVEC_FOREIGN_FIELD(z_stream, next_in,
                     WEAVEC_BORROWED WEAVEC_COUNTED_BY(avail_in));
WEAVEC_FOREIGN_FIELD(z_stream, next_out,
                     WEAVEC_BORROWED WEAVEC_COUNTED_BY(avail_out));

WEAVEC_FOREIGN int deflate(z_streamp stream, int flush);
```

`WEAVEC_BORROWED` lets a `z_stream` in a local hold your parameters. Leave it out if you keep the stream in a struct of your own.

Set the pointer and its count in adjacent statements, as with [a struct of your own](/guides/safe-c/bounds/#keep-a-pointer-and-its-count-together).

## Callbacks and globals

For a callback, annotate the type of the function. Yours then has to declare the same bounds. If the library keeps the context pointer, mark it `WEAVEC_ESCAPES`:

```c accepted
struct loop;
typedef void (*on_data)(void *user, const char *WEAVEC_COUNTED_BY(n) data,
                        size_t n);
WEAVEC_FOREIGN void loop_listen(struct loop *loop, on_data callback,
                                void *WEAVEC_ESCAPES user);
```

A global that holds a pointer is declared again too:

```c accepted
WEAVEC_FOREIGN extern const char *WEAVEC_NULL_TERMINATED library_version;
```

## Functions with variable arguments

A function that takes a format, and is declared with a `format` attribute, is checked as `printf` is. Integers can go through `...` anywhere. A _pointer_ through `...` with no format cannot be described by a contract of yours. For `ioctl` and `fcntl`, WeaveC knows the common requests, such as `ioctl(fd, TIOCGWINSZ, &size)`, `FIONREAD` and `F_SETLK`. Make any other such call in a small `WEAVEC_GUARDED` function.

## Use contracts without editing code

`-fweavec-contracts` includes a header of contracts in every file of a build:

```sh
weavec-cc -fweavec-contracts=zlib-contracts.h -c pack.c
```

This works for guarded code as well. An existing program does not need contracts, but with them, a buffer that is too short for the library is caught at the call.

## What is checked

**At each call,** the size the contract gives is compared with the memory you pass.

**When the call returns,** a result has the bound that the contract states. If the runtime has a record of the memory, it checks that. Otherwise it believes you.

**In [the checked build](/guides/builds/),** the runtime also watches the bytes after each buffer. If the library wrote past what its contract allows, the program stops with [`foreign-overflow`](/reference/reports/#foreign-overflow).

**At the link,** `-fweavec-summary` ends with `closed` when every call out of the program has a contract. [The audit](/guides/audit/) lists them all.

## What a contract cannot do

- Nothing proves that it is true. Review contracts as you would review `unsafe` code.
- It does not say _which_ function releases a handle. `free(stmt)` compiles, and stops the program with `invalid-free` when it runs.
- It does not say that a later call ends an earlier result, as the next `db_step` ends the text of `db_text`. Copy such a result if you need it for longer.
- It says nothing about what the library does with its own memory. To check that, [compile the library with `weavec-cc`](/guides/build-integration/) as well. Then you need no contract.
- It cannot describe a member function of a C++ class from the library. If a raw pointer crosses one, call it from a `WEAVEC_GUARDED` function.

The rule is [foreign-call](/reference/rules/foreign-call/), and the design is [RFC 0057](/rfcs/0057-foreign-code-by-contract/).
