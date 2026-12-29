---
title: Safe C++
description: Safe C++ is ordinary modern C++ that the compiler checks for uses after move, dangling references, escaped views and data races. How to turn it on and what it asks of you.
lead: Ordinary modern C++, checked when it compiles for dangling references, uses after a move, and data races. There is no new syntax, and no new library to learn.
moved:
  making-functions-safe: /guides/safe-cxx/#turn-it-on
  owners-borrows-views-and-references: /guides/safe-cxx/#four-words
  what-ends-a-borrow: /guides/safe-cxx/borrows/#what-ends-a-borrow
  fast-and-checked-builds: /guides/builds/
  pointers-a-function-keeps: /guides/safe-cxx/borrows/#keep-a-pointer
  what-safe-code-can-rely-on: /reference/undefined/
  building-blocks: /guides/safe-cxx/patterns/
  a-value-class: /guides/safe-cxx/patterns/#a-class-that-owns-its-data
  a-tree-with-a-parent-pointer: /guides/safe-cxx/patterns/#a-tree-with-parent-pointers
  tokens-that-are-views-and-tokens-that-own: /guides/safe-cxx/patterns/#a-lexer-that-returns-views
  a-hierarchy-walked-by-kind: /guides/safe-cxx/patterns/#a-class-hierarchy
  a-variant-and-its-visitor: /guides/safe-cxx/patterns/#a-variant
  an-index-instead-of-a-pointer: /guides/safe-cxx/patterns/#an-index-instead-of-a-pointer
  an-lru-cache: /guides/safe-cxx/patterns/#an-lru-cache
  callbacks: /guides/safe-cxx/patterns/#callbacks
  sharing: /guides/safe-cxx/patterns/#shared-objects
  what-needs-raw-memory: /guides/safe-cxx/patterns/#a-class-around-a-c-handle
  a-signal-handler: /guides/safe-cxx/patterns/#a-signal-handler
  threads: /guides/safe-cxx/threads/
  coming-from-rust: /guides/safe-cxx/patterns/#coming-from-rust
  tasks-that-own-their-input: /guides/safe-cxx/threads/#give-each-task-its-own-data
  readers-of-a-const-local-and-a-local-lent-to-one-worker: /guides/safe-cxx/threads/#lend-a-local-a-parameter-or-a-member
  a-queue-a-class-that-locks-its-members: /guides/safe-cxx/threads/#put-the-lock-and-the-data-in-one-class
  a-class-that-owns-its-worker-thread: /guides/safe-cxx/threads/#a-class-with-its-own-thread
  a-pool-that-takes-tasks: /guides/safe-cxx/threads/#a-pool
  a-snapshot-and-lockedt: /guides/safe-cxx/threads/#snapshots-and-lockedt
  what-the-rules-do-not-see: /guides/safe-cxx/#what-it-does-not-follow
---

[Guards](/getting-started/introduction/) stop a bug when it runs. In a **safe function**, the compiler also looks for the bug, and rejects the code with an error that says what to do instead.

```cpp title="grow.cpp"
#include <iostream>
#include <string>
#include <vector>

int main() {
  std::vector<std::string> names = {"Ada", "Grace"};
  const std::string &first = names[0];
  names.push_back("Edsger");
  std::cout << first << '\n';
}
```

```console run
$ weavec-c++ -fsyntax-only -fweavec-safe grow.cpp
grow.cpp:9:16: error: 'first' points into 'names', which 'push_back' may have changed [weavec-safe:stale-borrow]
    9 |   std::cout << first << '\n';
      |                ^
grow.cpp:8:9: note: changed here; take 'first' again after this, or keep an index instead of a reference
    8 |   names.push_back("Edsger");
      |         ^
grow.cpp:9:16: note: 'weavec explain stale-borrow c++' explains this rule
    9 |   std::cout << first << '\n';
      |                ^
1 error generated.
```

There is nothing WeaveC-specific in that file. Most safe C++ looks like this: the standard library already says who owns what, and the compiler holds you to it.

## Turn it on

| To make safe                             | Write                                                                  |
| ---------------------------------------- | ---------------------------------------------------------------------- |
| Every function a file defines            | `-fweavec-safe` on the command line, or `WEAVEC_SAFE_FILE` in the file |
| One function, or every member of a class | `WEAVEC_SAFE` before the function, or after `class` or `struct`        |
| Everything except one function or class  | `WEAVEC_GUARDED` in the same places                                    |

The marks are in `<weavec.h>`, which `weavec-c++` finds by itself. With `-fweavec-safe` alone, a file needs no include.

You need C++17 or later. Safe and guarded code call each other freely, so you can go a file at a time.

System headers are never checked, and neither is anything you include with `-isystem`. Use that for third-party headers. Your own headers are checked in each safe file that includes them.

## Four words

Four words name the things that can hold a pointer. The errors use the first three, and have another name for the last.

An **owner** is an object: a local, a member, an element of a vector, or what a `std::unique_ptr` holds. Its destructor cleans up, so safe code writes no `new` and no `delete`.

A **borrow** points into something that an owner holds: a reference, a pointer, an iterator, a `std::string_view`, a `std::span`, or a lambda that captures by reference. It ends when the thing it points into is destroyed, moved or changed, and using it after that is an error. [Borrows and lifetimes](/guides/safe-cxx/borrows/) has the details, and they are most of what there is to learn.

A **view** is an object with a borrow inside it: a struct with a `std::string_view` member, or a `std::vector` of pointers. It must not outlive what it looks at.

A **kept pointer** is a raw pointer in a member of an object that outlives the function. The errors and the design documents call it a _reference_, in a narrower sense than C++'s own. The rules do not follow it, because it may point anywhere. The runtime sees to it instead that the object it points to is not reused while the pointer is there.

## What you change

New code needs little. A few habits cover most of what the compiler will ask for:

- **Take what you keep by value, and move it in.** `void add(Item item) { items_.push_back(std::move(item)); }`
- **Take what you only read by `const &`,** or as a `std::string_view` or `std::span`.
- **Take a reference again after a change,** or keep an index.
- **Use `std::make_unique`** instead of `new`.
- **Capture by value in a callback that is kept.**

[Patterns](/guides/safe-cxx/patterns/) has complete, working examples: a tree, a lexer, a cache, callbacks, shared state.

For existing code there is [a way to convert it in place](/guides/convert-cxx/), where the compiler writes much of what is needed.

## What it does not follow

A few mistakes get past the rules. In [the checked build](/guides/builds/) each of these still stops when it runs:

- a raw pointer member whose object is gone;
- a pointer to an object of a class marked `WEAVEC_ALIASED` that was released, or a borrow of what such an object owns, when a function you called changed it through a pointer of its own;
- an index out of range, a null `std::unique_ptr`, or an empty `std::optional`. These stop in the fast build as well;
- the end of a `std::vector` that has room for more elements, read through an iterator. It gives a place for an element, which holds zeros or what an element that is gone left there. Reading what a search returned before you compare it is [an error](/reference/rules/iterator-end/), and every other end stops the program, but for a `std::deque`'s, whose room for more neither build tells from an element.

An element used again after `std::move(items[i])` is not reported by either build. It holds what the move left behind: an empty string, or a null `std::unique_ptr`, which stops the program if you use it.

Deadlocks are outside the rules, and so is a wrong answer.

## Where to go next

- [Borrows and lifetimes](/guides/safe-cxx/borrows/), for what ends a borrow and how to write around it.
- [Patterns](/guides/safe-cxx/patterns/), for code to start from.
- [Threads](/guides/safe-cxx/threads/), for how data races are ruled out.
- [Coroutines](/guides/safe-cxx/coroutines/), for tasks that wait, and generators.
- `weavec explain safe-cxx`, for the whole model on one page, in the terminal.
