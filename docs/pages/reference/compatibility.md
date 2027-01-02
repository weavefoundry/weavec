---
title: Compatibility
description: The platforms, languages and libraries WeaveC supports, and everything a program can notice when weavec-cc compiles it, from the allocator to preprocessor macros.
lead: What WeaveC runs on, and everything a correct program can notice about being compiled with it.
moved:
  c-c-and-clang: /reference/compatibility/#languages
  weavech: /reference/annotations/
  what-changes-in-compiled-code: /guides/build-integration/#what-changes-in-each-object
  preprocessor-macros-and-fortification: /reference/compatibility/#fortification-and-hardening
  frames-and-globals: /reference/compatibility/#frames-globals-and-locals
  zero-initialization: /reference/compatibility/#frames-globals-and-locals
  the-shadow-and-the-arena: /reference/compatibility/#address-space
  code-that-can-trap: /reference/compatibility/#working-code-that-stops
  run-time-cost: /guides/performance/
  sanitizers: /reference/compatibility/#addresssanitizer
  llvm-versions-and-platforms: /reference/compatibility/#platforms
  external-code-and-object-files: /reference/compatibility/#code-from-other-compilers
  version-changes: /reference/compatibility/#versions
keywords:
  [AddressSanitizer, ASan, UBSan, MSan, TSan, Valgrind, GCC, Windows, cross-compile, sanitizer]
---

## Platforms

|                       | Supported                                                            |
| --------------------- | -------------------------------------------------------------------- |
| macOS                 | 15 or later, on Apple silicon                                        |
| Linux                 | x86-64 and AArch64, with glibc 2.35 or later                         |
| C standard library    | The platform's                                                       |
| C++ standard library  | libc++ on macOS; libstdc++ on Linux, or libc++ with `-stdlib=libc++` |
| LLVM, to build WeaveC | 20 or later; 23 is recommended                                       |

Releases are self-contained toolchains for these platforms. The runtime is built for the machine it runs on, so `weavec-cc` guards programs for its own architecture and operating system. To cross-compile, build with `-fweavec-checks=none`.

## Languages

`weavec-cc` compiles every C and C++ standard Clang does, with Clang's extensions, and `weavec-c++` is its C++ driver. Exceptions, RTTI, threads, `thread_local`, coroutines and modules work as they do in Clang.

Objective-C, Objective-C++, OpenCL and CUDA files are compiled as Clang compiles them, without guards. They link with guarded code as usual.

## Code from other compilers

Pointers, struct layouts and calling conventions do not change, so objects from any compiler link in. Only code WeaveC compiled is guarded. What the rest does goes unchecked, with these exceptions:

- Heap blocks it allocates come from WeaveC's allocator, so guarded code that uses one is checked, and a bad `free` of one stops the program.
- A sweep looks for pointers in its memory too, so a block that only it points to is not reused.
- A guarded call to a C library function in [the library table](https://github.com/weavefoundry/weavec/blob/main/lib/Core/LibrarySpec.txt) has its pointer arguments checked against what the function will read and write.

A container grown by code that WeaveC did not compile can cause a false `container-overflow`, as it does under AddressSanitizer. Rebuild that code with `weavec-c++`, or run with `WEAVEC_RT_CONTAINERS=0`.

## AddressSanitizer

A guarded file sees what it would see under ASan: `__SANITIZE_ADDRESS__` is defined, and `__has_feature(address_sanitizer)` is true. So a project's own ASan support works:

- code marked `__attribute__((no_sanitize("address")))`, or kept from ASan with `#if`, is left alone here too;
- memory poisoned with `ASAN_POISON_MEMORY_REGION` stops the program when it is touched, as `use-after-poison`.

`-fno-weavec-asan-compat` leaves the macros undefined and keeps the guards.

`__WEAVEC__` is always defined when WeaveC is on.

## Other sanitizers

A sanitizer that brings its own allocator cannot share a program with WeaveC's runtime: `address`, `hwaddress`, `memory`, `thread`, `leak` and `kernel-address`. With one of them, or with `-ffreestanding`, `-nostdlib`, `-nodefaultlibs` or `-nolibc`, `weavec-cc` compiles without guards. It prints a note that says so when it links, and nothing when it only compiles with `-c`.

`-fsanitize=undefined` and the rest work beside the guards. A release toolchain does not carry their libraries, so add `-fsanitize-trap=undefined`, which needs none, or use a WeaveC built against a full LLVM installation. The same goes for `--coverage` and profile-guided builds ([issue 93](https://github.com/weavefoundry/weavec/issues/93)).

## The allocator

A program linked by `weavec-cc` uses WeaveC's `malloc` family and `operator new` and `delete`. A program can notice that:

- **Blocks are zero-filled**, and exactly as large as requested. `malloc_usable_size` returns the size you asked for, and the bytes after it are off limits.
- **`malloc(0)`** returns a block of zero bytes. `realloc(p, 0)` does too, and does not return null.
- **Freed blocks are reused later**, once a [sweep](/reference/runtime/#when-a-sweep-runs) finds no pointer to them. A program that frees and allocates a great deal holds more memory than it did.
- **Sweeps stop the program briefly.** On Linux they stop its threads with a signal, `SIGPWR`. A `poll`, a `sleep` or a `recv` with a timeout that this interrupts goes on afterwards, so it does not fail with `EINTR`. With 64 MiB or more of live heap, the runtime starts up to seven threads of its own to share the work.
- **Bad releases stop the program**, in guarded code and in libraries alike.
- **Allocator introspection** (`mallopt`, a private `malloc_zone_t`) sees WeaveC's allocator, not the system's.

A program that defines its own `malloc` keeps it. The link prints a note, and the heap is not checked.

## Faults

The runtime handles `SIGSEGV` and `SIGBUS` when nothing else does, to print a `memory-fault` report before the program dies of the signal as it would have. A program that installs its own handlers keeps them. `WEAVEC_RT_FAULTS=0` installs none.

## Frames, globals and locals

- **Stack frames are larger**, because of the gaps between locals whose address is taken. Deep recursion runs out of stack sooner.
- **Globals have gaps after them** and are aligned to 32 bytes. Code that walks from one global into the next stops. Globals in a named section are left as they are, so linker sets work.
- **Locals of up to 4 KiB start as zero.** Only a program that reads an uninitialized local can tell. `-fno-weavec-zero-init` turns it off.

## Fortification and hardening

On glibc, an optimized build that does not set `_FORTIFY_SOURCE` gets level 3. macOS keeps its own default, level 2.

In C++ the standard library's own checks are on: libc++'s fast hardening mode, or libstdc++'s assertions. A program that evaluates `v[v.size()]` stops, even when it does not use the value. A mode chosen on the command line is kept.

## Address space

At start-up the runtime reserves address space for its shadow and its heap without using the memory, in about a millisecond. Tools that show virtual size show a large number.

Under a limit on virtual memory such as `ulimit -v`, the reservation can fail. The program then warns that its accesses are not checked, and runs unguarded.

## Working code that stops

Some code breaks the rules of C or C++, and still works on every machine it was written for. WeaveC stops it, as AddressSanitizer does:

- string functions and hashes that read a whole word at a time, past the end;
- code that uses the spare bytes after a heap block;
- an index past an inner array's bound: `m[0][k]` in `int m[4][4]` with `k` of 4 or more;
- a read of a block that was just freed, to see what is left in it;
- memory from `new[]` released with `delete`, or from `new` with `free`;
- `new + (p - old)`, to move a pointer into a block `realloc` has moved, while the old block is still held. `-fno-weavec-colors` allows it.

If the code already avoids this under ASan, it needs no change. Otherwise mark the function [`WEAVEC_UNSAFE`](/guides/unsafe/).

## Versions

WeaveC is 0.x software. Flags, report formats and the ledger's schema can change in a minor version. [Release notes](/project/releases/) say when they do.

Rebuild every object and library with one toolchain when you upgrade. Objects call the runtime's interface as it was when they were compiled, and a mix can fail to link or to start.

`weavec.h` needs no particular compiler: elsewhere its macros expand to nothing. Copy it into a project that also builds without WeaveC.
