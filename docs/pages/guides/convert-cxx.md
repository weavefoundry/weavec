---
title: Convert existing C++
description: Make a C++ project safe a file at a time, in place. Survey the build, let the compiler write the annotations it can, then decide the few things it cannot.
lead: Keep your build, your tests and your callers. The compiler surveys the whole project, writes what it can by itself, and tells you which files to take next.
moved:
  the-loop: /guides/convert-cxx/#survey-the-build
  raw-pointers-keep-their-place: /guides/convert-cxx/#pointers-can-stay
  objects-changed-through-pointers: /guides/convert-cxx/#a-class-that-others-point-to
  owners: /guides/convert-cxx/#new-and-delete
keywords: [migrate, port, 'weavec fix']
---

<!-- since 0.26.0 -->

The steps are the same in version %VERSION%, but the counts and some of the lists you see will differ.
<!-- /since -->

## Survey the build

Here is a small project with a header, a few classes, and raw pointers in both:

```cpp title="slice.h"
#pragma once
#include <cstddef>
#include <cstring>
#include <string>

class Slice {
public:
  Slice(const char *data, std::size_t size) : data_(data), size_(size) {}
  const char *begin() const { return data_; }
  const char *end() const { return data_ + size_; }
  std::size_t size() const { return size_; }
  bool starts_with(const Slice &other) const {
    return size_ >= other.size_ && std::memcmp(data_, other.data_, other.size_) == 0;
  }

private:
  const char *data_;
  std::size_t size_;
};
```

```cpp title="log.cpp"
#include "slice.h"
#include <cstdio>
#include <vector>

class Sink {
public:
  virtual ~Sink() = default;
  virtual void write(const Slice &text) = 0;
};

class Counter : public Sink {
public:
  void write(const Slice &text) override { bytes_ += text.size(); }
  std::size_t bytes() const { return bytes_; }

private:
  std::size_t bytes_ = 0;
};

class Logger {
public:
  void attach(Sink *sink) { sinks_.push_back(sink); }
  void log(const char *text) {
    const Slice line(text, std::strlen(text));
    if (line.starts_with(Slice("debug", 5)))
      return;
    for (Sink *sink : sinks_)
      sink->write(line);
  }

private:
  std::vector<Sink *> sinks_;
};

int main() {
  Counter counter;
  Logger logger;
  logger.attach(&counter);
  logger.log("debug: starting");
  logger.log("ready");
  std::printf("%zu\n", counter.bytes());
  return 0;
}
```

A survey builds the program as usual, and records what the rules would say about it:

```console run
$ weavec-c++ -std=c++20 -O2 -fweavec-safe-survey -fweavec-ledger=ledger/ -c log.cpp
...
$ weavec audit ledger/
...
conversion: 0 of 10 functions safe (0%); 8 more have no error
fixes: 2 certain, 1 likely ('weavec fix' applies them)
...
by rule: escape 2
...
```

Eight of the ten functions could be marked safe as they are. That is typical of modern C++, and more so of code that already uses the standard library's owners.

A project with a `compile_commands.json` needs no survey build. `weavec audit` and `weavec fix` read the files and their flags from it, whatever compiler it was made for:

```sh
cmake -S . -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
weavec audit
```

## Let the compiler write its part

This edits your files, so commit first. `--dry-run` shows the changes and writes none.

```console run
$ weavec fix ledger/
weavec: fix: round 1: 2 edits in 2 files (1 certain, 1 likely); no errors after
weavec: fix: round 2: nothing to apply
weavec: fix: marked 2 files WEAVEC_SAFE_FILE
...
$ weavec-c++ -std=c++20 -O2 -fweavec-safe log.cpp -o log
$ ./log
5
```

This project is done. The fixer made two changes, and marked both files:

```diff lang="cpp"
-  const char *data_;
+  const char *WEAVEC_BORROWED data_;
```

```diff lang="cpp"
-  void attach(Sink *sink) { sinks_.push_back(sink); }
+  void attach(Sink *WEAVEC_ESCAPES sink) { sinks_.push_back(sink); }
```

A `Slice` borrows its text, so the compiler now stops you from keeping one too long. `attach` keeps the pointer it is given, and now says so.

The fixer edits every declaration, runs the rules again on each file that includes it, and repeats until nothing changes. If one of its guesses leads to an error it cannot fix, it takes the guess back. `--only=src/` keeps it out of other people's code, and `-j8` runs eight at a time. Review the result as you would a colleague's.

## Decide what is left

On a real project some errors remain. `weavec fix` ends with an audit command that sorts them for you:

```sh
weavec audit <directory>/ledger
```

```text
conversion: 412 of 1930 functions safe (21%); 388 more have no error
choices, most errors first:
  declare 'Node' WEAVEC_ALIASED if its objects are changed through pointers other objects keep  46 errors
no fix, fewest errors first:
  table/block.cc  4 errors: pointer-cast 3, raw-owner 1
  db/memtable.cc  9 errors: raw-owner 6, union-pointer 3
ready (marked or to mark WEAVEC_SAFE_FILE):
  util/arena.h  6 functions
```

1. **Take the choices first.** Each is a design decision that settles many errors at once. Survey and fix again afterwards, since one answer often lets the fixer write more.
2. **Then the files with the fewest errors.** Add `WEAVEC_SAFE_FILE` after the includes, compile, and follow the notes.
3. **Leave what does not fit.** `WEAVEC_GUARDED` keeps one function or class out. An arena or a reference-counted class manages memory itself, so leave it guarded.
4. **Run your tests in [a checked build](/guides/builds/)** after each step.

Expect about five errors for each hundred lines of older C++. Most ask for a class to be marked, or for an owner. The few about moves and borrows are the ones to read twice, because they are often real bugs.

## Pointers can stay

You do not have to turn every pointer and length into a `std::span`. Declare what the pair means, and signatures stay the same for callers that do not use WeaveC:

| The code has                   | Declare                                                              |
| ------------------------------ | -------------------------------------------------------------------- |
| A pointer and a count          | `const T *WEAVEC_COUNTED_BY(n) p, std::size_t n`                     |
| A pointer and an end           | `const char *WEAVEC_ENDED_BY(limit) p, const char *limit`            |
| A C string                     | `const char *WEAVEC_NULL_TERMINATED s`                               |
| A member and its count         | `char *WEAVEC_COUNTED_BY(size_) data_;` next to `std::size_t size_;` |
| A function that returns an end | `const char *WEAVEC_COUNTED_BY(0) end() const`                       |

This is not required either. [With no declaration](/guides/safe-c/bounds/#when-you-declare-nothing), the runtime looks up how large the object is. `weavec fix --bounds ledger/` writes the bounds that the compiler can tell from how a pointer is used.

## A class that others point to

Older code often passes an environment, a logger or a cache around as a raw pointer, and calls functions that change it. If such a class owns something, the compiler asks you to say that it is used this way:

```cpp accepted
class WEAVEC_ALIASED Environment {
public:
  virtual ~Environment() = default;
  void log(const std::string &line) { lines_.push_back(line); }

private:
  std::vector<std::string> lines_;
};
```

It is the same for a tree whose nodes point back to their parents. Functions such as `parent->remove(*child)` then stay as they are ([shared objects](/guides/safe-cxx/patterns/#shared-objects)).

Do this for the classes that the survey names, and no others. It weakens what the rules can promise about that class: a pointer to an object that was released reads zeros in the fast build, and only the checked build notices, when it runs.

If one object owns another, say that instead, with a `std::unique_ptr` member. If it only ever needs it during a call, pass it as a parameter.

## new and delete

Safe code has neither. A member that the constructor allocates and the destructor deletes becomes a `std::unique_ptr`, and usually the destructor goes away. `std::unique_ptr<T>(new T(…))` and `p.reset(new T)` are accepted, so older code need not change to `std::make_unique`.

## Finish a file

`WEAVEC_SAFE_FILE` makes every function defined after it in that file safe, wherever the file is included. It does not reach the headers it includes, so convert a header once and every file gets it.

When all files of a target are marked, add `-fweavec-safe` to its flags. That is what turns on [the fast build](/guides/builds/).
