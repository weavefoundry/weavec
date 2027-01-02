---
title: Runtime settings
description: The library that guarded programs load, the environment variables that tune it, when it sweeps freed memory, and what its counters mean.
lead: The library every guarded program loads, and the environment variables that change what it does.
keywords: [environment variables, WEAVEC_RT, quarantine, sweep, libweavec_rt]
---

The runtime holds the shadow memory, the allocator, the checked versions of C library functions, and the code that prints reports. It is one shared library, and everything WeaveC linked in a process shares it.

|                  | Library                    |
| ---------------- | -------------------------- |
| Linux            | `libweavec_rt.so.<abi>`    |
| Linux, `-static` | `libweavec_rt.a`           |
| macOS            | `libweavec_rt.<abi>.dylib` |

The number is the version of its interface. It changes when objects compiled for one runtime cannot use another. [Ship a guarded program](/guides/deploy/) covers how a program finds it.

## Reports

### `WEAVEC_RT_REPORT_LOG`

`WEAVEC_RT_REPORT_LOG=<path>` appends reports to a file instead of printing them on standard error. A set-user-ID program ignores it.

### `WEAVEC_RT_REPORT_FORMAT`

`WEAVEC_RT_REPORT_FORMAT=json` writes each report as [one line of JSON](/reference/reports/#json).

### `WEAVEC_RT_ABORT`

`WEAVEC_RT_ABORT=1` makes a program built with `-fweavec-checks=report` stop at its first failure.

### `WEAVEC_RT_HEAP_STACKS`

`WEAVEC_RT_HEAP_STACKS=<n>` sets how many frames are kept for each allocation and each `free`: 8 by default, at most 32, and `0` for none.

Keeping them costs a program that allocates constantly some CPU time, so `0` is worth trying in production. A program with Safe C code, or with [fast](/guides/builds/) Safe C++ code, keeps none unless you set this.

### `WEAVEC_RT_SYMBOLIZE`

`WEAVEC_RT_SYMBOLIZE=0` leaves addresses in a report as a module and an offset. `weavec symbolize <log>` can name them later. A set-user-ID program always does this.

### `WEAVEC_RT_SYMBOLIZER`

`WEAVEC_RT_SYMBOLIZER=<path>` names the program that turns addresses into lines, instead of `weavec-cc` on Linux and `atos` on macOS. It has to speak `llvm-symbolizer`'s protocol.

### `WEAVEC_RT_NOTES`

`WEAVEC_RT_NOTES=0` silences the note that the program's allocator is not WeaveC's.

## Memory

### `WEAVEC_RT_QUARANTINE`

`WEAVEC_RT_QUARANTINE=<bytes>` sets how much memory may be freed before a sweep looks for blocks to reuse: 64 MiB by default. The _quarantine_ is the freed memory that waits for a sweep. A smaller value holds less memory and sweeps more often. No value lets a block be reused without a sweep, so this does not change what is caught.

### `WEAVEC_RT_SWEEP_THREADS`

`WEAVEC_RT_SWEEP_THREADS=<n>` sets how many threads of its own the runtime uses to sweep a large heap, at most 7. `0` leaves the work to the thread that started the sweep. By default it uses one fewer than the number of processors, and none while the heap is under 64 MiB.

### `WEAVEC_RT_SWEEP_SIGNAL`

`WEAVEC_RT_SWEEP_SIGNAL=<n>` sets the signal that stops threads for a sweep. Linux only. The default is `SIGPWR`, or `SIGXCPU` when the program handles `SIGPWR`. The program must not use the signal itself.

## Checks

### `WEAVEC_RT_CONTAINERS`

`WEAVEC_RT_CONTAINERS=0` turns off `container-overflow`, for a program where code WeaveC did not compile changes the size of a standard container. A program with fast safe C++ code has them off, since that code does not record where a container's elements end. There, `1` turns them on for the containers that only guarded files use. The checked build has them for all.

### `WEAVEC_RT_FAULTS`

`WEAVEC_RT_FAULTS=0` installs no handlers for `SIGSEGV` and `SIGBUS`, so there are no `memory-fault` reports.

### `WEAVEC_RT_LEAKS`

<!-- since 0.26.0 -->

Version %VERSION% does not have this variable.

<!-- /since -->

`WEAVEC_RT_LEAKS=1` reports, when the program ends, each heap block that was not freed and that nothing points to any more, by the place that allocated it. If there is one, the program exits with status 23 in place of its own:

```text
weavec: leak at todo.c:27:14: 2 blocks (12 bytes) are never released
    #0 0x55d0c1a2f1c4 in xstrdup todo.c:27:14
    #1 0x55d0c1a2f3f0 in todo_add todo.c:44:15
    #2 0x55d0c1a2f8a1 in main todo.c:80:3
weavec: summary: leak at todo.c:27:14 in xstrdup (thread T0)
weavec: 2 blocks (12 bytes) leaked, from 1 place
```

A block that a global, a local of a running function or another reachable block points to is not a leak. So a program that ends with `exit(1)` from the middle of its work, or that keeps a table until the end, reports nothing for them. A program that a signal or a report ends is not checked.

This is for tests: the program keeps a stack for each allocation, and safe code's [fast allocator](/guides/builds/) is off. `__lsan_ignore_object(p)`, from `<sanitizer/lsan_interface.h>`, says that a block is meant to stay, and so does [`weavec_leak(p)`](/guides/safe-c/ownership/#blocks-that-live-until-the-program-ends). `__lsan_disable()`, `__lsan_enable()` and `__lsan_do_recoverable_leak_check()` do what they do under LeakSanitizer.

## When a sweep runs

A freed block is reused once a _sweep_ finds no pointer to it. A sweep stops the program's threads, looks through their registers and stacks, the program's writable memory and every live heap block, and returns the freed blocks that nothing points to. Blocks something still points to wait for a later one.

One runs when both are true:

- the program has freed more than `WEAVEC_RT_QUARANTINE` bytes, and more than a quarter of the live heap, since the last;
- the time since the last sweep is at least eight times as long as that sweep took.

The second keeps sweeps to about a ninth of the run time. Past twice the first limit, and half the live heap, a sweep runs at once.

## Counters

`WEAVEC_RT_STATS=1` prints the runtime's counters when the program exits. This is a program that allocated three million 128-byte blocks and freed most of them, with the lines that were zero left out:

```text
weavec: runtime: 3000007 allocations
weavec: runtime: 2970007 releases
weavec: runtime: 2542981 recycled slots
weavec: runtime: 6 sweeps
weavec: runtime: sweeps took 34 ms (longest 7 ms); the last retained 1 blocks (160 bytes)
weavec: runtime: at most 4 MiB of live slots and 68 MiB of released ones waiting for a sweep
weavec: runtime: 4 stacks recorded (0 KiB)
weavec: runtime: 1 MiB of writable memory the runtime does not track (mappings the program or its libraries made: objects an allocator of their own carves from them are not checked)
```

| Counter                                       | Tells you                                                                                                                               |
| --------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------- |
| recycled slots                                | Freed blocks that a sweep cleared for reuse                                                                                             |
| slow guards                                   | Guards the inline check could not decide, each of which took a call. Compare it between runs                                            |
| range guards, string guards                   | Checks of a run of memory or of a string                                                                                                |
| sweeps took …                                 | The total and longest pause                                                                                                             |
| the last retained …                           | Freed blocks something still points to. A number that grows is memory held by stale pointers                                            |
| at most … waiting for a sweep                 | The memory that delayed reuse cost                                                                                                      |
| does not track                                | Memory the program mapped itself. A large number means it has an allocator of its own, whose objects are not checked against each other |
| pools, typed allocations                      | [Fast safe code's](/guides/builds/) allocations                                                                                         |
| typed releases referenced                     | Safe code's freed blocks that another object still pointed to, so they had to wait for a sweep                                          |
| typed releases that a caller's borrow may see | Safe code's freed blocks of a type that a function further up still held a pointer to, so they had to wait for a sweep                  |
| bounds found                                  | How often safe code looked up [the bound of a pointer](/guides/safe-c/bounds/) that declares none, with the places that asked most      |

The counters are not synchronized between threads, so treat them as estimates. In a program with fast safe code, counting also turns off its shortest allocation paths.

## AddressSanitizer's interface

The runtime implements these functions of ASan's, with ASan's meaning:

- `__asan_poison_memory_region` and `__asan_unpoison_memory_region`, which `ASAN_POISON_MEMORY_REGION` and its opposite call. Whole groups of 16 bytes inside the region are marked;
- `__asan_address_is_poisoned` and `__asan_region_is_poisoned`;
- `__asan_handle_no_return`;
- `__sanitizer_annotate_contiguous_container` and its double-ended form, with their `verify` and `find_bad_address` queries.

It accepts and ignores `__asan_describe_address`, the fake-stack queries, `__sanitizer_print_stack_trace`, `__sanitizer_set_report_path` and the fiber hooks. LeakSanitizer's `__lsan_*` functions do what they say when the program looks for leaks, with [`WEAVEC_RT_LEAKS=1`](#weavec_rt_leaks), and nothing otherwise.
