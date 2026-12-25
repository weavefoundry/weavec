# RFC 0060: Shared state in one thread

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-24
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Adds a header to
  [RFC 0044](0044-safe-cxx.md)'s language and a class clause to
  [RFC 0046](0046-thread-safety.md)'s table. The rules are unchanged.

## Summary

Safe C++ lets a function change what an object owns through its owner, or
through a borrow of it. What several `std::shared_ptr`s point to has no one
owner, so a function may only read it (`owner-path`). A program with one
thread whose objects are shared and change (an interpreter's lists and
scopes, a document's nodes, a graph) had two ways out: `WEAVEC_ALIASED`,
which refuses a class that owns a `std::variant`, or a mutex that no second
thread ever waits for.

This RFC adds a third, `weavec::cell<T>` in `<weavec/cell.h>`: a value that
is changed through any of its owners, and counts who is using it when it is
used. It is Rust's `RefCell`.

## Motivation

A fresh agent was given Safe C++ and asked for an interpreter with lists,
maps and closures. It wrote the program it would have written in any
language: a value is a `std::variant` of a number, a string, and
`std::shared_ptr`s to a list, a map and a function; a scope holds a map of
names and a `std::shared_ptr` to the scope around it. Every assignment to a
variable and every `push` was `owner-path`:

- The note said to declare the class `WEAVEC_ALIASED`. A list of variants
  cannot be: a string's bytes in a variant are a number's a statement later,
  so a borrow of one that is kept while the list changes reads memory of
  another type.
- The rule's page said to give the class a lock. The agent did, with a
  `std::shared_mutex` in each list, map and scope of a program with one
  thread, taken for each variable read, and with functions that return
  copies because no reference may leave the lock.

Rust rejects the same first version, and its answer is known to everyone who
writes it: `Rc<RefCell<T>>`. The borrow rules hold as they do everywhere
else, but are checked when the program runs.

## Soundness

- **Bugs caught.** A cell written while it is read, or used while it is
  written: `for (int n : *list->read())` with a body that adds to the same
  list through another owner. It stops the program with `library-assertion`
  and the text `a weavec::cell is written while it is read`, at the call.
  Where the two uses are in one function, the rules reject what they
  already did: a reference kept past the writer it came from, a reader used
  after its cell's last owner was reset, a writer returned from the function
  that owns the cell.
- **Bugs deliberately not caught.** A cycle of `std::shared_ptr`s is never
  freed, as in Rust. That is a leak, and not a memory error; one side is a
  `std::weak_ptr`.
- **Accepted false traps.** Two writers in use at once stop the program even
  if they would have changed different parts of the value. The program ends
  the first writer earlier, or makes two cells.
- **Assumptions.** The header is trusted, as the standard library is: its
  members are what the rules take a library class's to be. One thread uses a
  cell at a time, which the rules keep: a cell is not shareable, and not
  frozen when it is `const` (§4).

Nothing becomes less sound. The rules do not know the class: they treat
`read()` and `write()` as they treat any `const` member function of a library
class that returns a view.

## Detailed design

### 1. The class

```cpp
namespace weavec {
template <class T> class cell {
public:
  class reader; // const T &operator*() const; const T *operator->() const;
  class writer; // T &operator*() const; T *operator->() const;
  cell();
  explicit cell(T value);
  cell(const cell &other);            // copies other's value
  cell &operator=(const cell &other); // sets a copy of other's value
  reader read() const;
  writer write() const;
  T get() const;           // a copy
  void set(T value) const; // another value
};
}
```

`reader` and `writer` are views (`[[gsl::Pointer(T)]]`) that hold the
address of the cell. Any number of readers exist at once, or one writer. A
reader is copied, which makes one more; a writer is neither copied nor
moved. Each ends its use when it is destroyed.

`write()` and `set()` are `const`, because sharing is what the class is for:
a `std::shared_ptr` gives other functions only `const` ones
(`owner-path`).

### 2. The count

A cell has one word beside the value: the readers in use, or -1 for a
writer. `read()` stops the program when it is negative and `write()` when it
is not zero, with `__builtin_verbose_trap`, whose message the runtime
reports (RFC 0039 §6). With another compiler the header calls
`std::abort`. Both functions are always inlined, so that the report names
the call.

### 3. What the rules see

Nothing in the compiler names the class. It is a library's
(`<weavec/cell.h>` is in a system directory), and its members say what they
do as the standard library's do:

- `list->read()` is a view of `*list`: it ends when `list` changes, and a
  reference taken from it ends with it. `const auto items = list->read();`
  keeps it for a loop. A reference into the temporary of
  `list->write()->front()` is `stale-borrow`.
- `list->write()->push_back(x)` changes the value through a view of it, as
  through a `std::span`. A borrow of an element taken through the same
  writer ends.
- `read()` and `write()` of a cell with another owner end no borrow the
  function holds. If it is the same cell, the count stops the program.

### 4. Threads

A `const` function of the standard library is safe to call from two threads
at once, and RFC 0046 calls a library class frozen when its arguments are. A
cell's `const` functions change it. Its row in the library table says so,
with a clause that any library's class may have:

```text
class weavec::cell : unsynchronized;
```

An `unsynchronized` class is not frozen. A `const` cell is then no global,
a `std::shared_ptr<const weavec::cell<T>>` is not sent to a thread, and a
reference to a cell is not shared with one. A cell itself may be sent, by
value or in a `std::unique_ptr`.

### 5. Where the program is told

`owner-path`'s note proposes `weavec::cell` where the object is reached
through a `std::shared_ptr`, with its page, `weavec agents` and the guide on
shared ownership. `WEAVEC_ALIASED` remains for a class with no variant whose
objects refer to each other through plain pointers.

## Annotation surface

None. `resources/include/weavec/cell.h` is installed beside `weavec.h`.

## Diagnostics

No new rule or report kind. The reports are `library-assertion` with one of:

```text
a weavec::cell is read while it is written
a weavec::cell is written while it is written
a weavec::cell is written while it is read
```

## Drawbacks

- A check when the program runs is worse than one when it compiles: a
  conflict is found by the run that has it. That is so in Rust too, and the
  alternative was a mutex, whose conflict is a deadlock.
- A class of WeaveC's own in a program's types ties the program to the
  header. It is C++17 and has no other include of WeaveC's, so it can be
  copied into a program built with another compiler.

## Alternatives

- **Let `WEAVEC_ALIASED` hold a variant.** Then a borrow of the variant's
  string must end at every call that may reach the object, which is what
  `owner-path` prevents. RFC 0047 §5.2 says why it does not.
- **Exempt a program that starts no thread from locking.** A mutex that is
  not needed would cost less, and still return copies.
- **A cell that compares the values' lifetimes and not the uses.** That is
  the quarantine and the sweep: a stale read of the block a vector left is
  safe (RFC 0058) but reads what the vector no longer holds.

## Prior art

Rust's `RefCell` and `Cell`, whose `borrow_mut` panics on a conflict.
Swift's exclusivity checks of a class's stored properties. folly's
`Synchronized`, which gives the same two guards over a lock.

## Unresolved questions

None.

## Future work

A report that says where the use that excludes this one began, as Rust's
`debug_refcell` does.
