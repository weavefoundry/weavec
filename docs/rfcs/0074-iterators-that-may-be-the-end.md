# RFC 0074: Iterators that may be the end

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-28
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Adds a rule to
  [RFC 0044](0044-safe-cxx.md) §5. Builds what
  [RFC 0045](0045-type-stable-memory.md) §4 says of references that come from a
  library function that is not trusted. Replaces decision D6 of
  [RFC 0048](0048-safe-code-without-the-shadow.md) (iterators keep their guards)
  where a comparison shows that the iterator is at an element.

## Summary

`find` gives the end where there is nothing to find, and reading through the end
is undefined. A safe C++ function now has to look first:

```cpp
int port(const std::map<std::string, int> &ports, const std::string &name) {
  return ports.find(name)->second;  // error: [weavec-safe:iterator-end]
}
```

An iterator that a comparison shows to be at an element is read with no check.
Any other is checked when the program runs, whatever container it is of.

## Motivation

In Rust, `ports.get(name)` is an `Option`, and code that forgets the case where
there is nothing does not compile. In Safe C++ it did, and it was the one common
memory error with neither an error nor a report: the guide had to say "Compare an
iterator with `end()` before you use it. Reading through `end()` is not always
caught".

What happened depends on the container. The end of a `std::map` or a `std::list`
is a node in the container's own object, with no value after it: `it->second`
reads the member that follows the map as if it were the value. No guard sees
that, since the bytes are the program's. The end of a `std::vector` is past its
block, where a guard stops an access. But

```cpp
long use(const Point &p) { return p.y; }
long last(const std::vector<Point> &v) { return use(*v.end()); }
```

passed it on as a reference, which `use` believes to be one to a `Point`
(RFC 0048, (V1)). RFC 0045 §4 says that such a reference is guarded where it is
passed. That was not built, and no amendment said so.

## Soundness

- **Bugs caught.** When the program compiles: the result of a search, `erase` or
  `end()` that is read through before anything was asked of it, or where the
  comparison said that it is the end. When it runs: every other iterator that is
  at the end of a list, a map or a set, or outside the memory of a vector, a
  string, a span or a deque.
- **Bugs deliberately not caught.** The end of a `std::vector` or a `std::deque`
  that has room for more elements is a place for one, of the element's type,
  which holds zeros or what an element that is gone left there. An access reads
  that, and no other object: memory keeps its types ((Y2)). An iterator that was
  compared with the end of another container is not known to be at an element,
  and is checked when the program runs.
- **Accepted false traps.** None when the program runs. The error may be wrong
  where the program knows that the search finds something: `if (m.contains(k))`
  before `m.find(k)->second`. The note says how to write that: `m.at(k)`, which
  looks once and stops the program if there is nothing.

## Detailed design

### 1. Where an iterator is

The rule follows each local variable that holds an iterator, by value, through
the control flow of a function. (An iterator is a class of the standard library
with `operator*` and `operator++`, or a pointer that a container's function
returned.) The variable is in one of these states, of a container that is named
by a place (`m`, `this->entries_`):

| State | What is known |
| --- | --- |
| **element** | It is at an element of the container. |
| **maybe** | It is at an element or at the end; nothing was asked yet. |
| **end** | It is at the end. |
| **unknown** | Nothing. |

They come from the library's table, which says of each function of a container
what it returns:

| Clause | Functions | State |
| --- | --- | --- |
| `searches(…)` | `find`, `lower_bound`, `upper_bound`, `erase`; `std::find`, `std::find_if`, `std::lower_bound` and the other searches, and those of `std::ranges` | maybe |
| `ends(…)` | `end`, `cend`, `rend`, `crend`, `std::end` | end |
| `starts(…)` | `begin`, `cbegin`, `rbegin`, `crbegin` | unknown, or element after a comparison |
| `places(…)`, `puts(…)` | `emplace`, `try_emplace`, `insert_or_assign`, `emplace_hint`; `insert` of one value | element, of the `pair`'s first member too |

(`rstarts(…)` and `rends(…)` are `starts` and `ends` from the last element.
`removes(…)` says which functions take an iterator that has to be at an element,
and `keyed(…)` those for whose key `at` has the element. `std::max_element` and
the like are not searches: what they return is an element, unless the range is
empty.)

`++it` of an element gives one that may be the end, but one that the program
stepped on purpose: it is unknown for the error, and a comparison with the
container's end makes it an element again. Any other step, a call that takes the
variable by reference, and a store make it unknown. Where two paths meet with
different states it is what both allow: an element and one that nothing was asked
of give the latter.

A comparison with the end of the same container decides the state on both ways
out of a condition: `if (it == m.end()) return;`, `while (it != v.end())`, `if
(auto it = m.find(k); it != m.end())`, `it != end` where `end` is a local that
holds the end, through `!`, `&&` and `||`, and through a `bool` that is only set
where it is declared. A comparison with anything else makes the iterator unknown:
something was asked, and the rule does not know what it means. So does one whose
answer goes elsewhere than into a condition: `need(it != m.end())` may stop.

### 2. The error

`iterator-end` is an error where an iterator in the state **maybe** or **end** is

- read through: `*it`, `it->x`, `it[n]`, or
- given to `erase` or `extract` of a container.

A search whose result is read at once (`*std::find(…)`, `m.find(k)->second`) is
the same error.

### 3. References that are passed on

A reference that a library function returns and that is not trusted (`*it`,
`it->`) is guarded, for the bytes of its type, where a safe function of a fast
unit

- gives it to a function, as an argument or as the object of a member function,
- returns it, or
- stores it in memory: a member, a capture, an element of a tuple.

What receives it may then believe it, as (V1) says. An access to it in the
function itself has a guard already.

The library's own code does the same where it is not trusted. `std::sort` gives
the comparison `*first` and `*next`, and the comparison believes that they are
objects. But a comparison that is no order, `a.y <= b.y`, leads a sort out of its
range, and a second iterator may be past the end or of another container. So what
such a function gives as a reference to one that believes it, a lambda of the
program or another function of the library, is guarded there. What is not is a
reference that it read from an object of its own, which was checked where the
object was made, and an object that the callee does not read, as a comparison with
no captures.

### 4. Nodes

The iterator of a list, a map or a set holds a pointer to a node's links, and
`operator*` converts that to the node with the value, by a `static_cast` from a
base class. In a safe unit that conversion is checked, as one of the program's
own is (RFC 0054): the runtime knows whether a block of the node's type is at the
address. The end is in the container's object, which is none. Which class is the
node is read from the library's own code: the one that `operator*` converts to
on its way, whatever the library calls it, whose last member is the value.

A container with an allocator that is not `std::allocator` may have its nodes
anywhere, as `std::pmr::list` does. There, only an address in a block of another
type is an error.

The library's functions ask as well: `std::accumulate(a.begin(), b.end(), 0)` of
two lists would otherwise take the end of `a` as an element. Not a container's
own, which know where its elements are, but for those that take the iterators of
another.

The report is `iterator-end`.

### 5. What a comparison saves

In a fast unit, the calls of `operator*`, `operator->` and `operator++` on an
iterator that is at an element are trusted call sites, as those of a range-based
`for` are (RFC 0050 §2.4): they have no guard and no question, and what they
return is believed. A loop from `begin()` to `end()` then costs what it costs
without WeaveC.

This believes more than the error does, so it asks for more. All of these have to
hold:

- The comparison said that it is not the end of the container that it is an
  iterator of, or a function that `places` returned it.
- It is *inside*: at an element or at the end, and nowhere past that. What
  `begin`, a search and `places` return is inside, and a search between two
  iterators if the first is inside and the second is the end. One `++` from an
  element keeps it. Every other step does not: `it += 2` of the last element but
  one passes the end, and is then not equal to it.
- Which container it is cannot change unseen. It is a local, a parameter or a
  member of one or of `this`, not of an object that a pointer in memory leads to,
  of a mutable global, or of an aliased class (RFC 0068), whose objects change
  through pointers that no rule follows. `stale-borrow` rejects an iterator that is
  used after a change of all the others. A view, `std::span`, may itself be
  assigned while an iterator goes on, so it has to be a local that stays as it was
  made.
- Nothing else can change the iterator: no lambda captured it by reference, and no
  function or constructor of the program was given a reference to it.

An algorithm is a trusted call site in the same way if it is given the elements
of one container: `std::count_if(v.begin(), v.end(), test)`,
`std::ranges::find(names, name)`, or from an iterator that is inside to the end.
The table says which functions `walks` such a range, with one step at a time or by
its length, and leaves it for no answer of the callable. `std::sort` and the heap's
functions do not say so, and neither does one that writes through a third iterator,
`std::copy`.

## Annotation surface

None.

## Diagnostics

```text
ports.cpp:4:29: error: 'ports.find(name)' may be 'ports.end()', and is read through before it is compared with it [weavec-safe:iterator-end]
ports.cpp:4:29: note: keep it in a local and ask first: 'if (it == ports.end())', and leave or stop the program there; or use 'ports.at(name)', which stops the program where there is none
log.cpp:9:20: error: 'it' is 'm.end()' here, which is at no element, and is read through [weavec-safe:iterator-end]
```

The report when the program runs:

```text
weavec: iterator-end at list.cpp:12:9: an iterator at the end of its container is read through (at 0x7ffc7a10)
```

No fix is written: what to do where there is nothing is a decision.

## Drawbacks

Code that relies on a search to succeed has to say so. That is the point.

## Alternatives

- **Check only when the program runs.** libc++ has bounded iterators for spans
  and strings, and a debug mode that keeps a list of a container's iterators;
  both change the ABI. The checks here need neither. But an error that comes with
  the compile is what makes a mistake cheap, for a person and for an assistant.
- **Make every iterator that is not proven an error.** `*queue.begin()` after a
  test of the size, an iterator that a class keeps, and the parameters of an
  algorithm are right in most programs, and nothing in the function shows it.
- **Compare with `end()` in code that the compiler adds.** The container is not
  known where an iterator is a parameter or a member.

## Prior art

Rust's `Option`. `clang-tidy` has no check of this; the Clang static analyzer's
`alpha.cplusplus.IteratorRange` models containers path by path, and is a warning
that is off by default. Swift's `firstIndex(of:)` returns an optional.

## Implementation amendments

1. **What is a node (§4).** The library's code is asked which type its accessor
   converts the base of a node to. `*maybe` of a `std::optional<const P *>`
   converts the storage it is in to a type of the same size, and was taken for a
   list whose base says that it has no element: in a checked build (the default
   without optimization) `**maybe` stopped a correct program with
   `iterator-end`. A pointer is no node, whatever it is to, and neither are the
   accessor's own class, its bases and what derives from it. Test:
   `test/Guards/accessors-asked.cpp`.

## Measured gates

- `test/Safe/cxx-iterator-end.cpp`, `test/Guards/iterator-end.cpp`,
  `test/Guards/iterator-known.cpp`, `test/Guards/references-passed-on.cpp`,
  `test/Guards/ir-iterators.cpp`, `test/Guards/algorithm-ranges.cpp`.
- 24 programs that were written before the rule, by hand or by an agent, 15 of
  them in C++: nine errors, in four of them. Each was a search whose result was
  read or erased with nothing but an `assert`, or a belief about another function,
  to say that it finds something. No false one, and no program stopped that ran
  before.
- 2,000 elements, 500 times, in ms, for Clang, the compiler before this RFC, §4
  alone, and §4 and §5: a loop over a `std::list` with iterators 2.4, 1.8, 14.6,
  2.1; over a `std::vector` 0.33, 0.65, 0.68, 0.33. One million `find`s of a
  `std::unordered_map` with a comparison and a read: 8.5 before, 2.6 after.
- 20 ways to lead an algorithm out of its range, in a fast build: two stopped
  before §3, four more ran until they reached a page that is not mapped, and 14
  read or wrote other memory and went on. All stop now, at the first access.
- 100,000 elements, in ms, for Clang, before and after: `std::sort` of structs with
  a lambda 6.9, 7.7, 8.2; of structs with a string 24.9, 34.1, 34.4;
  `std::ranges::sort` with a projection 7.3, 8.2, 12.4; `std::find_if`,
  `std::count_if`, `std::accumulate`, `std::reverse` and `std::lower_bound` as
  before, or faster.

## Unresolved questions

None.

## Future work

`*queue.begin()` where `queue.empty()` was just asked needs no check when it
runs. The value of a `std::optional`, which stops the program where there is
none, could have the same error.
