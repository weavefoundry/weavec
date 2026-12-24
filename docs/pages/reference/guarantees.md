---
title: Safety guarantees
description: What WeaveC promises about a program it compiled, at each level, what can still get past it, and what the promise depends on.
lead: What WeaveC promises about a program, what can still get past it, and what the promise depends on.
moved:
  the-guarantee: /reference/guarantees/#guarded-code
  safe-functions: /reference/guarantees/#safe-code
  safe-c-functions: /reference/guarantees/#safe-code
  ownership: /reference/specification/#ownership
  what-gets-weaker: /reference/guarantees/#the-fast-build
  assumptions-1: /reference/guarantees/#what-it-depends-on
  fast-safe-units: /reference/guarantees/#the-fast-build
  references: /reference/specification/#references
  nothing-undefined: /reference/undefined/
  one-of-several-types: /reference/specification/#one-of-several-types
  found-bounds: /reference/specification/#found-bounds
  foreign-code: /reference/specification/#foreign-code
  threads: /reference/guarantees/#safe-code
  what-is-addressable: /reference/specification/#what-is-addressable
  what-is-caught: /reference/reports/
  what-is-not-caught: /reference/guarantees/#what-can-get-past-the-guards
  assumptions: /reference/guarantees/#what-it-depends-on
  false-traps: /reference/guarantees/#correct-programs-keep-running
  without-the-runtime: /reference/guarantees/#when-nothing-is-promised
  safe-c++-functions: /reference/guarantees/#safe-code
---

This page is the short version, in plain words. [The precise statement](/reference/specification/) gives each guarantee a label and lists every assumption behind it.

## Guarded code

This is C or C++ compiled with `weavec-cc` or `weavec-c++`, with no other options. In such a program:

**Every access goes to memory the program may use.** The program stops before a read or a write that touches a freed block, the gap around an object, a local whose scope has ended, or low memory near null. This includes what a library function such as `memcpy` or `printf` will touch.

**Freed memory stays freed.** A heap block is not reused while anything still points to it. A use after free is therefore caught however long after the free it happens, and not only when you are lucky.

**An array index stays in its array,** when the array's type says how long it is. This holds inside a struct too, so `user.name[i]` cannot reach the next field.

**Every release is a valid one.** Freeing twice, freeing the middle of a block, or mixing up `free`, `delete` and `delete[]` stops the program.

**Uninitialized memory is zero,** in locals and heap blocks.

## What can get past the guards

A guard asks whether memory may be used. It does not know which object you meant. So these can go unseen:

- **A stray pointer that lands in another live object.** Every object has one of 111 colors, and neighbors always have different ones, so a step into the object next door is caught. A jump to a distant object of the same color is not. That is a chance of 1 in 111, but someone who knows the layout can pick the object.
- **Walking from one field of a struct to the next** with pointer arithmetic. The object is the same, so the guard passes.
- **Some uses of a local after its function returned,** once another call has covered that part of the stack.
- **Memory WeaveC does not know:** mappings, another allocator's memory, and whatever a library does that WeaveC did not compile.
- **A pointer you hide,** for example by storing it XORed with another. It does not stop its block from being reused.
- **Two threads.** A block that one thread frees between another's guard and its access is not caught.
- **Leaks, deadlocks and wrong answers.**

## Safe code

In [a safe function](/guides/safe-c/), the compiler settles more before the program runs. Whatever build you ship:

**Ownership is right.** Each block is released once. Nothing uses it afterwards, and no path loses it. In C++, nothing uses an object that has been moved from, or a reference to something that changed or is gone.

**Every access stays in its object,** or in the bound that its pointer declares. This is a comparison with the object's real limits, with no chance involved. The few pointers whose limits nobody knows keep their guard, and [the audit](/guides/audit/) lists them.

**Types are what they say.** A union is read as what was stored in it. A cast to a more specific type is checked.

**Nothing is undefined.** Every operation has one result, or stops the program. [The list](/reference/undefined/) goes through each case in the C and C++ standards.

**Safe C++ has no data races.** Safe C functions cannot start threads, so threads that guarded code starts remain that code's business.

Compared with guarded code, that closes the first two gaps in the list above, and the ones about returned locals and hidden pointers. What remains is what safe code _trusts_: guarded functions that it calls, and [contracts](/guides/foreign-code/) for libraries. [The audit](/guides/audit/) lists them.

## The fast build

[The fast build](/guides/builds/) of safe code gives up the second line of defense. It relies on the rules where a guard would otherwise check as well. If a pointer to a freed block gets past the rules:

- one that is kept in memory reads its own old block, cleared. The block is not reused while the pointer is there;
- one in a local variable may read another object, always of the same type.

One mistake rests on the rules alone: a reference into storage that changes type, such as what a `std::variant` holds, used after the change. The rules reject it wherever they can see it.

Neither build lets a pointer reach memory of an unrelated type in any other way.

## What it depends on

- The whole program was compiled with `weavec-cc`, or you accept that the rest is unchecked. [Libraries built by other compilers](/reference/compatibility/) are only checked where your program calls them.
- The program uses WeaveC's allocator, as it does unless it brings its own.
- `-fweavec-checks` is `trap`, the default, or `verify`. `report` carries on after a failure.
- Code that is not safe keeps the promises its declarations make to safe code.
- Contracts are true.
- Pointers are kept whole and aligned, where the runtime can see them.
- The program does not write over the runtime's own memory. Any write that is guarded cannot.

## Correct programs keep running

A program that follows the rules of C and C++ is not stopped. Some programs break the rules in ways that usually work, and those are stopped, as they are by AddressSanitizer:

- reading a word at a time past the end of a string;
- using the spare room after a block that `malloc_usable_size` used to report;
- indexing a row of a two-dimensional array past its end, into the next row;
- releasing `new[]` memory with `delete`.

Fix them, or [mark the exception](/guides/unsafe/).

If WeaveC stops a program that does follow the rules, [that is a bug](https://github.com/weavefoundry/weavec/issues/new?template=bug_report.yml).

## When nothing is promised

Under `-fweavec-checks=none`, `-ffreestanding`, `-nostdlib`, a sanitizer with its own allocator such as `-fsanitize=address`, or on another platform, `weavec-cc` builds what Clang would, with no checks. The link says so when it was not you who asked.
