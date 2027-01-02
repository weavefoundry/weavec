# RFC 0075: Loops in several threads

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-30
- **Tracking issue**: TBD
- **Supersedes / superseded by**: None. Builds on
  [RFC 0046](0046-thread-safety.md) (amendments 57 and 60 to 65) and
  [RFC 0066](0066-what-a-call-preserves.md) §5 (a header that is checked as the
  program's code is).

## Summary

A header, `<weavec/parallel.h>`, with the loops over arrays that programs run in
several threads:

```cpp
std::vector<Image> images = load();
weavec::parallel_for_each(images, [](Image &image) { image.blur(); });
std::vector<double> means = weavec::parallel_map(
    images, [](const Image &image) { return image.mean(); });
double sum = weavec::parallel_reduce(means, 0.0, std::identity());
weavec::parallel_sort(means);
```

No rule knows it. It is Safe C++, compiled and checked with the program that
includes it, and the lambdas that it is given are checked where they are written.

## Motivation

A program that is moved to Rust gets data parallelism with one line, `par_iter()`
of the crate `rayon`, and the compiler rejects a closure that would race. C++17
has execution policies for it. libc++ does not implement them outside an
experiment, libstdc++ needs a library beside it, and nobody checks what the
lambda does: Safe C++ rejects these calls for that (`not-modeled`).

Each program could write its own: since amendment 62 of RFC 0046, a template that
gives its callable to several threads compiles, and the body of the caller's
lambda decides. But the loop around it is where the mistakes are made: parts that
overlap or leave out the rest, a thread that is not joined when something throws,
results in the order of arrival. One tested version is better than one in each
program, and it gives an assistant a form to use without inventing one.

## Soundness

- **Bugs caught.** What the rules of RFC 0046 catch: a lambda that changes what
  it captured, unless that is atomic or has its lock; one that reads what the
  loop changes; two lambdas of one call that touch one object. They are errors at
  the capture (`thread-lent`).
- **Bugs deliberately not caught.** A `join` that gives another result when its
  calls are grouped differently, and a `start` that is not neutral, give a wrong
  sum and no undefined behavior. Deadlocks: a lambda that waits for another one.
- **Accepted false traps.** None. The header adds no check to a program.
- **Nothing is trusted.** The header says `WEAVEC_SAFE_FILE`. A mistake in it is
  an error of the program that instantiates it, or a trap, as in any other code.

## Detailed design

### 1. The functions

`Range` is an array of any kind: a vector, a `std::array`, a `std::span`, a
`T[n]`. Each function returns when all of its threads have ended. Where the
table says `item` or `part`, `f` may take its number before it: `f(i, item)`.

| Function                               | What it does                                                          |
| -------------------------------------- | --------------------------------------------------------------------- |
| `parallel_for_each(range, f)`          | `f(item)` for each element, which `f` may change                      |
| `parallel_for(count, f)`               | `f(i)` for each `i` below `count`                                     |
| `parallel_map(range, f)`               | A `std::vector` of what `f(item)` returned, in the order of `range`   |
| `parallel_reduce(range, start, f, join)` | `join` (`+` by default) of `start` and each `f(item)`, in order     |
| `parallel_chunks(range, size, f)`      | `f(part)`, a `std::span`, for each part of `size` elements            |
| `parallel_sort(range, less)`           | `std::sort`, and merges of the sorted parts                           |
| `parallel_invoke(f, g)`                | `f()` in a thread of its own, and `g()` in the caller's               |

`parallel_for` gives its lambda a number. What a lambda does with `v[i]` for a
number that it is given says nothing about the other threads, so a lambda that
writes `v[i]` is an error there. It is for work that is read by index, and
`parallel_for_each`, `parallel_map` and `parallel_chunks` are for work that
writes: `parallel_chunks(pixels, width, [](std::size_t y, std::span<int> row)
{ … })` is a loop over the rows of an image.

### 2. The threads

There is one for each processor (`std::thread::hardware_concurrency()`), and the
caller's is one of them where the function has work to give it. They are started
by `std::async` for each call and end with it. The `size` of `parallel_chunks`
says what a call of `f` is given and not how many threads there are: each thread
takes a stretch of neighboring parts.

### 3. Exceptions

An exception that `f` throws ends the work of its thread, which leaves out the
elements or parts that it had not come to. The futures keep it, and the first
one, in the order of the parts, is thrown to the caller after every thread has
ended: a `std::future` of `std::async` waits when it is destroyed. The other
threads have done all of theirs by then.

### 4. Where the errors are

In the caller's lambda, whatever the header makes of it on the way: the lambda
that `parallel_for_each` gives `parallel_chunks` calls `f`, and changes what `f`
changes. `changedCapture` follows that to the capture that the caller wrote.

## Annotation surface

None.

## Diagnostics

None of its own:

```text
count.cpp:9:36: error: the lambda may change 'n' while other threads of 'parallel_chunks' run [weavec-safe:thread-lent]
parallel.h:79:33: note: a thread starts here; let the lambda return its result or change only what it is given as an argument, or make 'n' atomic, or one struct with the lock that the lambda takes
```

## Drawbacks

- A thread for each part of each call costs some 30 µs. A loop whose whole work
  takes less than that is faster without, and the header does not measure it.
- A program that nests these calls starts more threads than there are
  processors.

## Alternatives

- **Accept the execution policies.** A row for each algorithm would say how often
  the callable runs. The programs would still not run on macOS, or without
  Intel's library on Linux.
- **A pool of threads** that lives as long as the program saves the starts. It
  needs a queue of erased tasks that borrow from the caller, which is code that
  no rule can check. The header can have one later without a change of its
  functions.
- **Iterators, as `rayon` has.** `views::filter(…) | parallel` needs ranges that
  can be split. An array covers what the trials of WeaveC needed.

## Prior art

`rayon` (`par_iter`, `join`), whose names of the operations are these; Intel's
TBB; OpenMP, whose `#pragma omp parallel for` states what is shared and checks
nothing.

## Measured gates

- `test/Safe/cxx-parallel.cpp` (the errors), `test/Guards/parallel.cpp` (each
  function against its serial form, for sizes around the number of threads, with
  exceptions, in the fast and the checked build).
- On 4 processors, `parallel_for_each` over 20 million `double`s takes 43 ms and
  the loop 130 ms; `parallel_sort` of 8 million `int`s 316 ms and `std::sort`
  856 ms. A call that has nothing to do took 430 µs, six times what it takes
  without WeaveC, for what the runtime did as each thread began and ended. It
  takes 81 µs now, and 73 µs without WeaveC (RFC 0055 amendment 16).
- The header compiles with GCC and Clang without WeaveC, and with libstdc++ and
  libc++.

## Unresolved questions

None.

## Future work

A pool, and a grain: the least number of elements that are worth a thread.
