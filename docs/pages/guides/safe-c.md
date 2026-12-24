---
title: Safe C
description: Safe C is ordinary C whose functions are checked for bounds, ownership and type errors when they compile. Mark a function, read its errors, and call it from anywhere.
lead: Ordinary C that follows a set of rules. Ownership mistakes become compile errors, and a bad index or cast stops the program.
moved:
  making-functions-safe: /guides/safe-c/#turn-it-on
  bounds: /guides/safe-c/bounds/
  found-bounds: /guides/safe-c/bounds/#when-you-declare-nothing
  borrowed-and-escaping-pointers: /guides/safe-c/ownership/#pointers-a-function-keeps
  locals-whose-address-escapes: /guides/safe-c/ownership/#the-address-of-a-local
  ownership: /guides/safe-c/ownership/
  references: /guides/safe-c/ownership/#pointers-that-only-refer
  the-rules: /reference/rules/
  what-runs: /guides/builds/
  what-safe-code-can-rely-on: /reference/undefined/
  one-of-several-types: /guides/safe-c/variants/
  converting-a-module: /guides/convert-c/
  testing: /guides/builds/
  typed-memory: /guides/safe-c/#what-it-trusts
  what-the-flag-claims: /guides/safe-c/#what-the-rules-cover
  a-constructor-and-a-destructor: /guides/safe-c/ownership/
  a-setter: /guides/safe-c/ownership/#replace-what-a-field-owns
  growing-with-realloc: /guides/safe-c/ownership/#grow-a-block-with-realloc
  moving-out-of-a-slot-pop-take-and-clear: /guides/safe-c/ownership/#containers-of-owners
  what-else-the-rules-follow: /guides/safe-c/ownership/
  writing-new-code-or-porting-from-another-language: /guides/agents/
  notes-from-conversions: /guides/convert-c/#things-that-come-up
---

[Guards](/getting-started/introduction/) stop a bug when it runs. A **safe function** goes further: the compiler checks it against a set of rules, and rejects it with an error that names the rule and says what to write.

```c title="session.c"
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct session {
  int id;
  int requests;
};

static void close_session(struct session *WEAVEC_OWNED s) { free(s); }

int main(void) {
  struct session *s = calloc(1, sizeof *s);
  if (!s)
    return 1;
  close_session(s);
  printf("%d requests\n", s->requests);
  return 0;
}
```

```console run
$ weavec-cc -fweavec-safe -c session.c
session.c:17:27: error: 's' is used after it was moved to 'close_session' [weavec-safe:owner-moved]
   17 |   printf("%d requests\n", s->requests);
      |                           ^
session.c:16:3: note: moved here; use it before this, or keep what you need from it in a local first
   16 |   close_session(s);
      |   ^
session.c:17:27: note: 'weavec-cc --weavec-explain owner-moved' explains this rule
   17 |   printf("%d requests\n", s->requests);
      |                           ^
1 error generated.
```

`WEAVEC_OWNED` is the only new thing in that file. It says that `close_session` takes over the block, so whoever calls it has nothing left to use. Without it, the compiler would have asked for it.

## Turn it on

| To make safe                      | Write                                                                  |
| --------------------------------- | ---------------------------------------------------------------------- |
| One function                      | `WEAVEC_SAFE` before its definition                                    |
| Every function in a file          | `-fweavec-safe` on the command line, or `WEAVEC_SAFE_FILE` in the file |
| All of a file except one function | `WEAVEC_GUARDED` before that one                                       |

Safe and guarded functions call each other freely, so you can go one function at a time. The annotations come from `weavec.h` and expand to nothing in other compilers, so the file still builds everywhere.

The check is fast on its own, with no code generated:

```sh
weavec-cc -fsyntax-only -fweavec-safe session.c
```

## What the rules cover

**[Bounds](/guides/safe-c/bounds/).** A pointer can say how many elements it reaches. Every access is compared with that bound, or, if the pointer declares none, with the size of the object it points into.

**[Ownership](/guides/safe-c/ownership/).** One pointer owns each heap block. It is released once, not leaked, and nothing uses the block afterwards.

**[Types](/guides/safe-c/variants/).** A union says which of its members is stored. A `void *` that becomes a struct is checked against what is really there.

**[Undefined behavior](/reference/undefined/).** Arithmetic wraps. Dividing by zero, or running off the end of a function that returns a value, stops the program. Nothing is left for the optimizer to assume.

Each rule has [its own page](/reference/rules/), with an example that is rejected and one that is accepted. The compiler prints the same page:

```sh
weavec-cc --weavec-explain owner-leak
```

The rules look at one function at a time and never try to prove your algorithm right. If one rejects code you believe is correct, the error says how to write it so that it passes. The exceptions are mistakes in the compiler, [listed below](#correct-code-that-is-rejected-today).

## Correct code that is rejected today

These are mistakes in the compiler, each with a way around it:

| What is rejected                                                                                                                  | Until it is fixed                                      |
| --------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------ |
| The loop that frees what each struct in an array owns ([issue 94](https://github.com/weavefoundry/weavec/issues/94))              | An array of pointers to the structs                    |
| A destructor that tests for null only around the fields ([issue 97](https://github.com/weavefoundry/weavec/issues/97))            | `if (!it) return;` at its top                          |
| Two cases of a `switch` that build different members of a union ([issue 113](https://github.com/weavefoundry/weavec/issues/113))  | Set the tag in each case, before the member            |
| An owner inside a struct that is a union's member ([issue 114](https://github.com/weavefoundry/weavec/issues/114))                | Make the member a `WEAVEC_OWNED` pointer to the struct |
| An owner in the initializer of a tagged union ([issue 115](https://github.com/weavefoundry/weavec/issues/115))                    | Initialize the tag alone, then assign the member       |
| `printf("%p", (void *)p)`, where `p` points to something `const` ([issue 116](https://github.com/weavefoundry/weavec/issues/116)) | `(const void *)p`                                      |

One mistake goes the other way. After a call to a `WEAVEC_DROPS` function, the compiler can miss that an owner was [moved out of a struct](https://github.com/weavefoundry/weavec/issues/112). The program then stops with `double-free` when it runs.

## When code cannot be safe

Some things are not allowed in a safe function: inline assembly, `setjmp`, making a pointer from an integer, and reading `va_arg`. Move that piece into a small helper marked `WEAVEC_GUARDED`, and call the helper:

```c accepted
WEAVEC_GUARDED static uint32_t read_register(uintptr_t address) {
  return *(volatile uint32_t *)address;
}

int ready(void) { return (read_register(0x40021000) & 1) != 0; }
```

The helper is guarded like any other code. It is also on the list of what your safe code trusts.

A `WEAVEC_UNSAFE` block is not allowed either. Put that code in a function of its own, marked [`WEAVEC_UNSAFE`](/guides/unsafe/).

## What it trusts

Safe code believes what declarations say. When it loads a pointer that is declared to reach `n` elements, it does not ask whether that is so: every safe function that stores one was checked. Guarded code is not checked against the rules, so it is _trusted_ to keep the same promises, as Rust trusts `unsafe` code.

When guarded code calls a safe function, the pointers it passes are checked on the way in. [The audit](/guides/audit/) lists everything else your safe code has to take on trust.

A library WeaveC did not compile needs [a contract](/guides/foreign-code/) before safe code can call it. The C library already has one.

## Where to go next

- Writing something new: [bounds](/guides/safe-c/bounds/), then [ownership](/guides/safe-c/ownership/).
- Converting what you have: [Convert existing C](/guides/convert-c/). The compiler writes many of the annotations for you.
- Testing and shipping it: [Fast and checked builds](/guides/builds/).
