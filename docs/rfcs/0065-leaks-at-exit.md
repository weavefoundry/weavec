# RFC 0065: Leaks at exit

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-26
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Amends [RFC 0036](0036-deterministic-heap-reuse.md)
  §5 (LeakSanitizer's interface does what it says), [RFC 0040](0040-actionable-reports.md)
  (a report kind) and [RFC 0043](0043-ownership.md) amendment 71 (`weavec_leak`
  tells the runtime too).

## Summary

`WEAVEC_RT_LEAKS=1 ./prog` reports, when the program ends, each heap block that
was never released and that nothing points to any more, by the place that
allocated it. The program then exits with status 23. The runtime finds them with
the mark its sweeps already do. Nothing changes in a program that does not set
the variable, and nothing has to be compiled again.

## Motivation

A leak in safe C is a compile error where the function names the owner. Some
owners it does not name, and the rules say so (RFC 0043 §6, specification (O3)):
an element at an index, an owner reached through a reference, an array of owners
when it is released, a cycle. Two examples, both accepted:

```c
struct item *it = &l->items[l->count++];
it->title = strdup(title);
it->title = strdup(title);          /* the first is lost */

for (…) { parts[i] = malloc(n); if (!parts[i]) goto fail; … }
…
fail:
  free(parts);                       /* and each of its elements */
```

An agent that rewrites a program into Safe C has the compiler to find most of
its mistakes, and its tests to find the rest. For these there was nothing: the
guide on testing said to keep an AddressSanitizer build for its leak check, which
is the one thing that the checked build did not replace. Code that is guarded and
not safe has no other check at all.

## Soundness

Nothing here changes what is guarded. A leak is not a memory-safety error, and
the report is a tool for tests.

- **Bugs caught.** A block that is live when the program ends, and that no
  root reaches: a root is a register, a stack, thread-specific data, a global or
  any other writable memory that is not the heap's, as for a sweep (RFC 0037 §1).
- **Bugs deliberately not caught.** A block that something still points to: a
  cache that only grows, a list that `main` keeps in a global. One whose address
  is left in memory by chance, as a dead value on the stack.
- **Accepted false reports.** A block whose address is kept only in a form that is
  no pointer (XORed, compressed, in a file). `__lsan_ignore_object(p)` names it.
- **Assumptions.** Those of the sweep.

## Detailed design

### 1. When

`WEAVEC_RT_LEAKS=1` is read before the program's constructors. The check is
the first exit handler that the process registers, so it runs last, after the
program's `atexit` functions and the destructors of every library. A program that ends by a signal, `_exit` or a report is not checked.
`__lsan_do_recoverable_leak_check()` runs one at once, without the variable, and
returns whether it found a leak; `__lsan_do_leak_check()` also ends the program
then, and nothing is checked again at exit.

If it found one, the program's output is flushed and it exits with status 23, as
under LeakSanitizer. If other threads cannot be stopped, or the memory cannot be
read, one line says that leaks were not checked, and the status is the program's.

### 2. What

The heap keeps the stack of each allocation (`WEAVEC_RT_HEAP_STACKS`, 8 frames)
unless that variable says otherwise, in programs with safe code too. This turns
the short paths of RFC 0055 off, as it does today: the variable is for tests.

A check first clears the dead part of its thread's stack, so that no frame of its
own holds an old pointer.

The threads are stopped as for a sweep, with every lock of the allocator held.
The mark is another one, though. A sweep takes every live block as a root, since
it only asks what released blocks are still referred to. Here a live block counts
only if it is reached: the roots are scanned, a live block that a word points
into is marked and put on a list, and the blocks on the list are scanned in turn.
A released block is no way to reach another, and the address just past the end of
a block is none of its own: the next slot begins there.

What is not marked is lost. Of the lost blocks only those that no other lost
block points to are reported, each with the number of blocks and bytes that it
alone kept; of a cycle, the one with the lowest address. Blocks with the same
allocation stack and type are one report.

### 3. What is left out

`__lsan_ignore_object(p)` marks the block of `p` as one that is meant to stay:
it is a root, so what it points to is not lost either. `__lsan_disable()` and
`__lsan_enable()` do this for each block the thread allocates in between.
`weavec_leak(p)` (RFC 0043 amendment 71) calls the first where the program is
compiled by `weavec-cc`. `__lsan_register_root_region` adds nothing, since every
writable mapping is a root already.

## Annotation surface

None. `weavec_leak` keeps its meaning.

## Diagnostics

A report kind, `leak`. Its place is the allocation's:

```
weavec: leak at todo.c:31:14: 2 blocks (12 bytes) of type 'char' are never released, and 1 block (5 bytes) that only they point to
    #0 0x… in xstrdup todo.c:31:14
    #1 0x… in todo_add todo.c:54:15
weavec: summary: leak at todo.c:31:14 in xstrdup (thread T0)
```

After the reports, of which there are at most 50, the largest first:

```
weavec: 3 blocks (17 bytes) leaked, from 1 place
```

In JSON each report has `"leak":{"blocks":2,"bytes":12,"below":1,"belowBytes":5,"type":"char"}`.

## Drawbacks

Another setting. A second mark in the runtime, of about 200 lines, that shares
the threads, the roots and the locks with the first.

## Alternatives

- **Do nothing**, and keep LeakSanitizer in a job of its own. Two builds, of two
  compilers, for one test run; and the second does not know Safe C's types.
- **Reject at compile time** every store into an element or through a reference
  that may hold a block. Most such stores fill a new element, and the rules
  cannot tell. RFC 0043 chose not to.
- **On by default.** Many programs leave memory to the operating system, on
  purpose, when they end.
- **Report what is still reachable, too**, as Valgrind can. It is mostly noise.

## Prior art

LeakSanitizer does this with the same conservative mark, the same roots and the
same status. It counts a cycle as "indirect" only, so that a lost ring has no
direct leak to look at; here one block of it is reported with the rest below it.
The Boehm–Demers–Weiser collector has had a leak-detecting mode for longer.

## Measured gates

The 91 converted programs of the idiom sweeps, built fast, with every check and
guarded, report no leak, as under LeakSanitizer, and print and return the same. Of
mutants of these programs, one statement, name or condition changed, 423 ran
without a memory error under both. In 416 of them both found the same number of
blocks and bytes, and a leak in 15. The other seven end inside the function that
holds the block, by `exit` or a report, where a register or the frame still has
its address in one build and not in the other.

The first of these runs missed one block in most programs: the runtime's own
variable for the start of the heap was a root, and the first slot of the smallest
class has the same address. The sweep had the same root, and never reused that
slot. It is none now.

## Unresolved questions

None.

## Future work

- A compile error for the first example above, where the function stores twice
  through one pointer with nothing in between.
