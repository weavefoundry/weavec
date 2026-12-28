---
title: Troubleshooting
description: Go from an error message or a symptom to its fix, whether WeaveC does not install, does not link, does not start, or the guarded program behaves unexpectedly.
lead: Find the message or the symptom, and what to do about it.
moved:
  a-program-built-with-weavec-cc-traps: /guides/reports/
  reading-a-report: /guides/reports/#work-from-the-top
  heap-reports: /reference/reports/#outside-an-object
  stack-and-global-reports: /reference/reports/#outside-an-object
  other-reports: /reference/reports/
  the-program-stops-at-a-free-or-delete: /reference/reports/#bad-releases
  code-that-reads-past-an-object-on-purpose: /guides/unsafe/
  code-written-for-addresssanitizer-behaves-differently: /reference/compatibility/#addresssanitizer
  the-program-is-slower-or-uses-more-memory: /guides/performance/
  filecheck-or-lit-is-missing: /reference/troubleshooting/#lit-or-filecheck-is-missing
  the-compiler-cannot-locate-clangs-headers-or-weavecs-files: /reference/troubleshooting/#the-compiler-cannot-find-stddefh-or-weavech
  the-link-cannot-find-the-weavec-runtime: /reference/troubleshooting/#the-link-prints-building-without-the-weavec-runtime
  a-program-cannot-load-libweavec_rt: /reference/troubleshooting/#the-program-cannot-load-libweavec_rt
  the-program-warns-that-the-shadow-memory-could-not-be-reserved: /reference/troubleshooting/#the-shadow-memory-could-not-be-reserved
  a-program-that-uses-sigpwr-on-linux: /reference/troubleshooting/#the-program-uses-sigpwr
  report-an-issue: /reference/troubleshooting/#report-a-problem
keywords: [false positive, link error, undefined reference, error, help]
---

A program that stopped with a report is not here: see [Read a report](/guides/reports/).

## Installing

### macOS refuses to run weavec-cc

The toolchain is not notarized yet, and a browser marks what it downloads as quarantined. Clear the mark, or install with Homebrew:

```sh
xattr -dr com.apple.quarantine weavec-%VERSION%-darwin-arm64
```

### The compiler cannot find stddef.h or weavec.h

`weavec-cc` finds its headers and runtime from where it is itself. Keep the unpacked directory whole, and put its `bin` on your `PATH` instead of copying `weavec-cc` out of it. A symbolic link is fine.

### stdio.h is not found

The platform's own headers are missing. Install `build-essential` on Debian and Ubuntu, `glibc-devel` on Fedora, or run `xcode-select --install` on macOS.

## Linking

### The link prints "building without the WeaveC runtime"

```text
weavec-cc: note: building without the WeaveC runtime (-fsanitize=address replaces the allocator): memory accesses are not guarded
```

Something on the command line cannot work with the runtime, and the note says what. The result is what Clang alone would build. It comes from:

- a sanitizer with its own allocator: `address`, `hwaddress`, `memory`, `thread`, `leak` or `kernel-address`;
- `-ffreestanding`, `-nostdlib`, `-nodefaultlibs` or `-nolibc`. Rust's `cargo` passes `-nodefaultlibs`, for one;
- a target other than 64-bit macOS or Linux.

Remove the option. If you meant it, `-fweavec-checks=none` says so and silences the note.

### The link prints "defines the allocator"

```text
weavec-cc: note: 'alloc.o' defines the allocator, which serves the program instead of the WeaveC runtime's: the heap is untracked, guards pass on it and releases are not validated
```

The program has its own `malloc` and keeps it. Locals and globals are checked, and the heap is not. Many projects have a switch for this, such as `--without-jemalloc`. Use it in the guarded build.

### Undefined symbols that start with `__weavec_rt_`

The link did not go through `weavec-cc`, or an object was compiled by another version. Link with `weavec-cc` or `weavec-c++`, and rebuild every object with the same one.

### Undefined symbols that start with `__asan_` or `__sanitizer_`

The project took its AddressSanitizer path, and called a function of ASan's that [the runtime does not have](/reference/runtime/#addresssanitizers-interface). Compile that file with `-fno-weavec-asan-compat`.

### A library such as libclang_rt.profile.a is missing

Release toolchains do not carry the libraries behind `--coverage`, `-fprofile-generate`, `-fsanitize=undefined` and `-fsanitize=fuzzer`. For UBSan, add `-fsanitize-trap=undefined`. For the others, use a WeaveC [built against a full LLVM installation](/getting-started/installation/#build-from-source), or [give the linker the library](/guides/testing/#fuzzing) from one. [Issue 93](https://github.com/weavefoundry/weavec/issues/93) tracks this.

### The link stops with foreign-call or definition-mismatch

These are [rules of safe code](/reference/rules/), checked across files: see [foreign-call](/reference/rules/foreign-call/) and [definition-mismatch](/reference/rules/definition-mismatch/).

## Starting

### The program cannot load `libweavec_rt`

```text wrap
error while loading shared libraries: libweavec_rt.so.49: cannot open shared object file: No such file or directory
```

The program looks for the runtime where the toolchain was when it was linked. [Ship the runtime with it](/guides/deploy/#ship-the-runtime-with-it), or link again.

### Two WeaveC runtimes in one process

```text
weavec: error: two WeaveC runtimes in one process (<first> and <second>): build every image with one weavec-cc
```

The program and one of its libraries were built by different versions. Rebuild both with one.

### The program's allocator is not WeaveC's

```text
weavec: note: the program's allocator is not WeaveC's (…): accesses to its own blocks are not checked; preload …/libweavec_rt.so.55 to check them
```

On Linux, a program WeaveC did not link has loaded a guarded library that it did, such as a Python extension module. (A library of safe code gives no note: its checks do not depend on the program's heap.) What the library allocates is checked; what the program allocates and gives to the library is not. Preload the runtime, as the note says, to check that too. `WEAVEC_RT_NOTES=0` silences it.

### The shadow memory could not be reserved

```text
weavec: warning: the shadow memory could not be reserved; memory accesses are not checked
```

A limit on virtual memory, usually `ulimit -v`, is smaller than the range of addresses the runtime reserves. The program runs, unchecked. Raise the limit, or limit memory with cgroups.

## Running

### A safe program stops at `isspace` or `isdigit`

```text
weavec: pointer-out-of-bounds at lexer.c:7:18: read of 2 bytes at 0x7fe8efbb2912
```

The character is not one. On Linux, the macros of `<ctype.h>` index a table with one entry for each value from -128 to 255, and the C standard only defines them for `EOF` and the values of an `unsigned char`. A larger number, such as a Unicode code point, reads outside the table. Compare it with 127 first.

### The program holds more memory than before

Freed memory waits for a sweep. [Performance](/guides/performance/#what-to-change) says how to see how much, and how to change it. If it grows without end, either a pointer to freed blocks is never cleared, or sweeps cannot finish. `WEAVEC_RT_STATS=1` tells you which.

### The program uses SIGPWR

On Linux the runtime stops threads for a sweep with `SIGPWR`, or with `SIGXCPU` if the program already handles `SIGPWR`. If the program uses both, give the runtime another one:

```sh
WEAVEC_RT_SWEEP_SIGNAL=40 ./program
```

If a thread blocks that signal with a system call of its own, sweeps cannot finish. Nothing unsafe happens, but freed memory is not reused.

### Recursion runs out of stack sooner

Frames have gaps between their locals, so they are larger. Raise the stack limit, or move large arrays off the stack.

### Something behaves differently, with no report

- The code has a path for AddressSanitizer and took it. Try `-fno-weavec-asan-compat`.
- The code depended on what was in uninitialized memory. Locals and heap blocks now start as zero.

## Building WeaveC

### CMake cannot find LLVM or Clang

Install their development files as well as the compiler, and set `WEAVEC_LLVM_PREFIX` to where they are. Xcode does not have them; Homebrew's `llvm` does. If you change the setting, use a new build directory.

### lit or FileCheck is missing

The tests need `lit`, and `FileCheck`, `not` and `count` from LLVM. See the [developer guide](/contributing/development/).

## Report a problem

Open a [bug report](https://github.com/weavefoundry/weavec/issues/new?template=bug_report.yml) with a small program, the exact command, `weavec-cc --version`, and the whole report with its stacks. Remove anything private first.
