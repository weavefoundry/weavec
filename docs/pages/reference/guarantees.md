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
keywords: [memory safety, soundness, threat model, limits, false negative]
---

This page is the short version, in plain words. [The precise statement](/reference/specification/) gives each guarantee a label and lists every assumption behind it.

## Guarded code

This is C or C++ compiled with `weavec-cc` or `weavec-c++`, with no other options. In such a program:

**Every access goes to memory the program may use.** The program stops before a read or a write that touches a freed block, the gap around an object, a local whose scope has ended, or low memory near null. This includes what a library function such as `memcpy` or `printf` will touch.

**Freed memory stays freed.** A heap block is not reused while anything still points to it. A use after free is therefore caught however long after the free it happens, and not only when you are lucky.

**An array index stays in its array,** when the array's type says how long it is. This holds inside a struct too, so `user.name[i]` cannot reach the next field. The exception is an array that is the last member of its struct, which C lets run on. In code that isn't safe, an index past such an array can reach what follows the struct. In a safe unit, only a last array of one element, of none or of no size may run on, and only where nothing follows its struct.

**Every release is a valid one.** Freeing twice, freeing the middle of a block, or mixing up `free`, `delete` and `delete[]` stops the program.

**Memory starts as zero:** every heap block, and every local of up to 4 KiB, or of any size with `-fweavec-safe`. A larger local that nobody initialized holds whatever was on the stack.

## What can get past the guards

A guard asks whether memory may be used. It does not know which object you meant. So these can go unseen:

- **A large jump into another live object.** A step over the end of an object is always caught, because there is a gap around each one. A jump that clears the gap depends on where it starts:
  - From the start of a heap block, or from anywhere in a global or a local, the object it lands in must have the right color. There are 111 colors, and neighbors never share one, so about 1 jump in 111 goes unseen. For the last bytes of an object whose size is not a multiple of 16, it is 1 in 7.
  - From **the middle of a heap block**, as in `packet->body[i]` with `body` passed on to another function, the color is not compared, and any live object can be hit. The reason is that much correct code keeps a pointer that is offset from its block. If an attacker chooses `i`, compare it with the length yourself, or make the function [safe](/guides/safe-c/bounds/).
- **Walking from one field of a struct to the next** with pointer arithmetic. The object is the same, so the guard passes.
- **Some uses of a local after its function returned,** once another call has covered that part of the stack.
- **Memory WeaveC does not know:** mappings, another allocator's memory, and whatever a library does that WeaveC did not compile.
- **A pointer you hide,** for example by storing it XORed with another. A sweep does not recognize it, so its block may be reused.
- **Two threads.** A block that one thread frees between another's guard and its access is not caught.
- **Leaks, deadlocks and wrong answers.**

## Safe code

In [a safe function](/guides/safe-c/), the compiler settles more before the program runs. Whatever build you ship:

**Ownership is right.** Each heap block has one owner, which releases it once and never loses it. Nothing uses an owner after its block was released or given away, or a borrow after what it points into changed or went away.

**Every access stays in its object,** or in the bound that its pointer declares. This is a comparison with the object's real limits, with no chance involved. The few pointers whose limits nobody knows keep their guard, and [the audit](/guides/audit/) lists them. Safe C++ has a gap here today: a raw pointer that is already past its end, given to `std::next`, to a `std::function` or to a container built from a range, [may go unreported](/reference/specification/#found-bounds).

**Types are what they say.** A union is read as what was stored in it. A cast to a more specific type is checked.

**Nothing is undefined.** Every operation has one result, or stops the program. [The list](/reference/undefined/) goes through each case in the C and C++ standards.

**Safe C++ has no data races,** but for [one hole in today's compiler](/guides/safe-cxx/threads/#a-pool), in classes that keep callables. <!-- since 0.26.0 -->The same goes for [threads that Safe C starts](/guides/safe-c/threads/), where a few cases are checked when the program runs. <!-- /since -->What guarded code does with threads remains that code's business.

Compared with guarded code, that closes the gaps above about stray pointers, walking between fields, returned locals and hidden pointers. Four things remain:

- **A string without its terminator.** An index stays in its field. But `strlen` or `printf("%s")`, given a `char name[8]` that has no zero byte in it, reads on into the next field. It stops at the end of the struct.
- **A pointer that one object keeps to another** without owning it. The rules do not follow it. If its target is freed, the checked build stops at the use, and the fast build reads zeros.
- **An element moved out of a container** in C++, with `std::move(items[i])`. It holds what the move left, such as an empty string, and using it again is not reported.
- **What safe code trusts:** the guarded functions it calls, and [contracts](/guides/foreign-code/) for libraries. [The audit](/guides/audit/) lists them.

## The fast build

[The fast build](/guides/builds/) of safe code gives up the second line of defense. It relies on the rules where a guard would otherwise check as well. If a pointer to a freed block gets past the rules:

- one that is kept in memory reads its own old block, cleared. The block is not reused while the pointer is there;
- one in a local variable, or in a member of an object that is itself a local, may read another object, always of the same type.

Two threads that free the same block at the same moment can also cause this. Safe C and Safe C++ reject such a program, but guarded code can do it.

One mistake rests on the rules alone: a reference into storage that changes type, such as what a `std::variant` holds, used after the change. The rules reject it wherever they can see it.

## What it depends on

- The whole program was compiled with `weavec-cc`, or you accept that the rest is unchecked. [Libraries built by other compilers](/reference/compatibility/#code-from-other-compilers) are only checked where your program calls them.
- The program uses WeaveC's allocator, as it does unless it brings its own.
- The runtime started. If the system does not let it reserve its addresses, the program runs [with no checks](/guides/deploy/#before-you-ship). Whoever starts a program can cause that with `ulimit -v`.
- `-fweavec-checks` is `trap`, the default, or `verify`. `report` carries on after a failure.
- Code that is not safe keeps the promises its declarations make to safe code.
- Contracts are true.
- Pointers are kept whole and aligned, where the runtime can see them.
- The program does not write over the runtime's own memory. Guards do not cover it, so a wild write that happens to land there can turn later checks off.

## Correct programs keep running

A program that follows the rules of C and C++ is not stopped. Some programs break the rules in ways that usually work, such as reading a word at a time past the end of a string, or releasing `new[]` memory with `delete`. Those are stopped, as they are by AddressSanitizer. [Compatibility](/reference/compatibility/#working-code-that-stops) has the full list.

Fix them, or [mark the exception](/guides/unsafe/).

If WeaveC stops a program that does follow the rules, [that is a bug](https://github.com/weavefoundry/weavec/issues/new?template=bug_report.yml).

## When nothing is promised

Under `-fweavec-checks=none`, `-ffreestanding`, `-nostdlib`, a sanitizer with its own allocator such as `-fsanitize=address`, or on another platform, `weavec-cc` builds what Clang would, with no checks. The link says so when it was not you who asked.

A guarded program also runs with no checks if the runtime cannot reserve the addresses it needs when the program starts. It says so once, on standard error. [Before you ship](/guides/deploy/#before-you-ship) shows how to notice.
