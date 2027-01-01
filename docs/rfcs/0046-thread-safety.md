# RFC 0046: Thread safety

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-11-14
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Carries out what
  [RFC 0044](0044-safe-cxx.md) (_Future work_: "Data races: sendable and
  shareable kinds for C++ types") and [RFC 0045](0045-type-stable-memory.md)
  (_Future work_: "Data races ... now with a concrete stake: reuse while
  another thread reads") deferred. For safe C++ code, replaces the
  assumptions X-A3 (RFC 0044) and Y-A5 (RFC 0045) with rules. Supersedes
  RFC 0044 §10 on globals and statics, and the sentence of its §7 that
  makes a `std::thread` only a view of what its callable captures. Extends
  RFC 0044's `owner-path`, `stale-borrow` and `escape`, the library
  table's class rows, the enforcement ledger and the audit. Adds one
  annotation, four rules and no report kind. Changes nothing at run time.

This RFC was written at the request of the project owner on 2026-11-14,
who asked a sixth time for the single change that would do most to make
an AI rewrite into C or C++ as attractive as an AI rewrite into Rust, to
be implemented next, with breaking changes and the removal of old code
welcome. The measurements in _Motivation_ were taken on main at
`9b332634` (RFC 0045 merged), darwin-arm64, Homebrew LLVM 23.1.0. The
programs, the script that builds and runs them and its output are in
`build/rfc46/probe/` (not committed). Nothing of the design has been
built or prototyped; stage S0 is where it meets code.

The owner accepted the design as drafted on 2026-11-14, before any of it
was built, and with it the six decisions that were theirs to make. They
are marked **(D1)** to **(D6)** where they are argued, and collected here.
The thresholds of §14 and the _Unresolved questions_ are still open, and
S0 is where they are settled; question 1 may reopen (D2) and question 3
(D3) with what S0 measures.

- **(D1) Safe C++ has no data races, and the rules alone say so.** A
  safe function that hands a thread something it must not have, shares
  what is not synchronized, or touches a locked member without its lock
  does not compile. Nothing at run time stands behind those rules, in
  either mode. That is how Rust does it.
- **(D2) A global is shareable, `const` or `thread_local`, in every safe
  C++ program**, threaded or not. A plain mutable global stops the
  compile, and the "move it out, change it, move it back" form RFC 0044
  accepts stays only for `thread_local`.
- **(D3) A lock belongs to a class and guards the class's other
  members.** No annotation names which lock guards what: a class has at
  most one lock member, and its members that are not themselves
  synchronized or `const` are used only while a guard object on that lock
  is alive. Locks are taken by guard objects only.
- **(D4) `const` is deep where threads read.** Sharing an object for
  reading needs its type to be one a `const` path cannot write through,
  and safe code may no longer write through a `const` path into what a
  `std::unique_ptr` owns. A local may be lent to a scoped thread; a
  parameter or `*this` may not.
- **(D5) Safe C is left out.** A safe C function may not start a thread,
  and its globals are not checked. The guarantee is Safe C++'s.
- **(D6) One annotation and about 1,450 lines.** `WEAVEC_SENDS`, on a
  parameter that hands a type-erased callable to another thread. The
  library's line limit rises from 22,300 to 23,800; the runtime is not
  touched.

## Summary

Five RFCs gave an agent Rust's loop for memory errors in C and C++ and
then made the result fast. Each of them set threads aside in one line:
"no other thread changes an owner while a safe function uses it" (X-A3),
"no thread releases or changes an object while another uses it" (Y-A5).
Rust does not assume that. It checks it, when the program compiles, and
that check is the other half of what a team means when it says a rewrite
into Rust is safe.

Today a safe C++ program with a data race compiles. Of fifteen small
programs with a race or a thread that outlives what it uses, none is
rejected for it; twelve compile, and in the fast build five of those run
clean every time, one ends a run in a segmentation fault with no report,
and the others report a `double-free` or a `heap-use-after-free`
somewhere downstream of the cause. RFC 0045 rests a fast program's
safety on its types staying put; a race moves them.

This RFC makes Safe C++ free of data races by rules checked in each
function, in the vocabulary the first five RFCs built:

- **Two more kinds of types.** A type is **sendable** if a value of it
  can be handed to another thread, and **shareable** if two threads can
  use one object of it at once. Both are structural, as _holds owners_
  and _view_ are: a `std::vector<std::string>` is sendable; a
  `std::string_view` is not; a `std::atomic<int>` and a class whose
  members are all behind its lock are shareable.
- **The thread boundary.** Where a safe function starts a thread
  (`std::thread`, `std::jthread`, `std::async`), what it gives the thread
  by value must be sendable, and what it gives by reference must be
  shareable, a `const` object that cannot change, or a local the function
  lends and keeps off until the thread has ended.
- **Locks that know their data.** In a class with a lock member, the
  other members are used only under a guard object on that lock, and a
  borrow of one ends when the guard does.
- **Globals.** Every thread can reach a global, so a global is shareable,
  `const`, or `thread_local`.

Nothing changes at run time and no object file changes. The rules are
Safe C++'s; Safe C does not get them here.

Expected result (gates, §14): every one of the fifteen programs stops
the compile with an error that names the race; at least 85% of a larger
frozen set of agent-written races do; at least 80% of correct concurrent
programs written to the guide compile unchanged; every program the rules
accept runs clean under ThreadSanitizer; and an agent porting a
concurrent specification to safe C++ finishes within 1.5 times the
rounds and time of the Rust agent.

## Motivation

### What a rewrite into Rust buys, and what is still missing here

An agent rewriting a service into Rust gets two guarantees from the
compiler: no use of memory that is gone or out of range, and no data
race. The second is not an extra. It is why a team trusts the agent's
output in a server, a build tool or a pipeline, which is where most
rewrites go and where every program has threads. RFCs 0041 to 0045 give
the first guarantee in C++ and bring the cost to between 1.04 and 1.85
times the Rust port. For the second, the guide's Rust table still says
"`Send`, `Sync`: nothing yet".

### Measured

Fifteen programs, each one bug an agent writes: two threads growing one
vector, a reader beside a writer, a class with a mutex and one member
function that forgot it, a reference returned from under a lock, a
`std::variant` switched by one thread and read by another, a detached
thread that captured a local, a worker thread whose object's members die
before it is joined. Four correct programs sit beside them (a queue with
a mutex and a condition variable, an atomic counter, tasks that own their
input, read-only data behind `std::shared_ptr<const T>`). All were built
with `weavec-c++ -std=c++20 -O2 -fweavec-safe`, in the fast and the
checked mode, and run five times each; the same sources built by Clang
with `-fsanitize=thread` and run twice are the oracle.

| | Programs |
| --- | --- |
| Stop the compile | 3 of 15, none for the race: two change what a global owns (`owner-path`), one trips `stale-borrow` on a `std::future` |
| Compile | 12 of 15 |
| Fast build, of the 12: clean in all five runs | 5 |
| Fast build: fail in some runs | 3 (one of them a segmentation fault with no report) |
| Fast build: fail in every run | 4 |
| Checked build: clean in all five runs | 3 |
| Checked build: report in some runs | 3 |
| Checked build: report in every run | 6 |
| ThreadSanitizer reports a race | 12 of 15 (one of the others crashes inside the uninstrumented library, one is a lifetime error and not a race, one did not show its race in two runs) |
| The four correct programs | compile and run clean in every build |

Three things follow.

1. **The rules say nothing.** No race stops the compile. The three
   programs that do stop are rejected for something else, and the note
   they get would not lead an agent to the lock it forgot.
2. **The reports name the damage.** When a run does stop, the kind is
   `double-free`, `heap-use-after-free`, `heap-buffer-overflow`,
   `invalid-free` or `null-dereference`, at a line of the standard
   library. An agent that reads "double-free in `std::vector::push_back`"
   does not conclude "take the lock in `drain`"; it starts looking for a
   second `delete`.
3. **The fast mode's guarantee does not survive a race.** RFC 0045 rests
   safety on a pointer reaching memory of its type and on the standard
   library's owners keeping their invariants, and states both for one
   thread (Y-A5). Two threads inside `std::vector::push_back`, in a
   trusted clone with no guard, break both, and one run of the "forgot
   the lock" program ended in a bare `SIGSEGV`. The checked mode does not
   fix this: it sees more, not all, and not the cause.

Three smaller probes of thread lifetime, which RFC 0044 §7 covers in
part: a `std::jthread` returned with a borrow of a local is `escape`; one
assigned in an inner scope whose captured local dies first, and a
`std::thread` detached with a borrow of a local, both compile.

### What Clang has, and why it is not the answer by itself

Clang's thread safety analysis (`-Wthread-safety`) checks that a member
declared `guarded_by(mu)` is used with `mu` held. Three of the programs
were annotated by hand and compiled with it, libc++'s annotations on:

- The forgotten lock is found (two warnings), once the member carries
  the attribute. Without the attribute nothing is said, and the agent
  that forgot the lock is the agent that writes the attribute.
- The correct queue gets five false warnings. `std::unique_lock`, which a
  condition variable needs, carries no annotation in libc++ 23, and a
  predicate lambda is analyzed as if it ran with no lock.
- The reference returned from under a lock is not found, with
  `-Wthread-safety-reference-return` on: the lock is held at the
  `return`.

It also says nothing about what may cross into a thread, about globals,
or about a thread that outlives a capture, and libstdc++ carries no
annotations at all (S0 confirms on the Linux container). It is a lock
checker for code already written to its annotations. What an agent needs
is the other direction: rules that start from what the code shares and
tell it where a lock is missing.

### Why this is affordable now

RFC 0044 built what the rules need: kinds of types computed from
structure, a dataflow over Clang's CFG with destructors and temporaries,
borrows that remember the owners they point into, views that carry
borrows by value, class rows in the library table, and `std::thread`
already listed as a class that holds what its callable captured. Thread
safety is two more kinds, one more thing a borrow can point into (a
guard), and a check at the places a thread starts.

## Soundness

### Confined, sent, shared, lent

In a safe C++ program every object is, at each moment, one of:

- **Confined** to one thread: the thread that made it. This is every
  object, unless one of the next three says otherwise.
- **Sent**: handed to another thread by value, at a thread start, into a
  shared object, or through a `WEAVEC_SENDS` parameter. It is then
  confined to the thread that took it.
- **Shared**: reachable by two threads at once. Its type is shareable
  (every access to it is synchronized by its own members), or it is a
  `const` object of a type that cannot be written through a `const` path.
- **Lent**: a local that a thread borrows for the thread's life, while
  the function that lent it does not use it, or (for a loan to read) does
  not write it.

### The guarantee

For a program that meets Z-A1 to Z-A5 below, under any compiler and in
both modes:

- **(Z1) What crosses by value is sendable.** A safe function gives a
  thread it starts, a shared object, and a `WEAVEC_SENDS` parameter only
  values whose types are sendable (§2).
- **(Z2) What two threads can reach is shareable.** An object a safe
  function shares with a thread by reference, pointer, view or
  `std::shared_ptr`, and every global and static it names that is not
  `thread_local`, is of shareable type or is a `const` object of frozen
  type (§2), or is a local lent as (Z3) says.
- **(Z3) A lent local is used by one side.** From a thread's start until
  the thread object is destroyed or joined on every path, a safe function
  does not use a local it lent the thread to write, and does not write,
  move or lend for writing a local it lent to read.
- **(Z4) A locked member is used under its lock.** A safe function reads,
  writes or takes the address of a locked member only where a guard
  object on the lock of the same object is alive, and no borrow of the
  member outlives that guard.
- **(Z5) A thread ends before what it borrows.** The destruction of a
  thread object is a use of everything its callable borrowed; a thread
  that borrows is not detached, returned or stored where the rules stop
  following it.
- **(Z6) So safe code has no data race.** Two accesses to one object by
  two threads, at least one of them a write, neither atomic and not both
  under one lock, are not both made by safe functions.

(Z1) to (Z5) are facts about the source. (Z6) follows from them: by (Z1)
a sent object carries no unsynchronized path back to its sender; by (Z2)
and (Z4) whatever two threads reach is written only under a lock or
through an atomic; by (Z3) and (Z5) a loan is exclusive, or read-only on
both sides, for exactly as long as the thread runs.

### What this does for the earlier guarantees

X-A3 ("no other thread destroys, moves or changes an owner while a safe
function uses it") and Y-A5 ("no thread releases or changes an object
while another uses it") stop being assumptions about safe C++ code and
become (Z6). They remain assumptions about code that is not safe. So
(X1) to (X6) and (Y1) to (Y6) hold for a threaded program whose threads
run safe code, which today they do not claim.

### Bugs caught

Each of these stops the compile. The errors are in _Diagnostics_.

```cpp
std::vector<int> v;
std::jthread a([&] { v.push_back(1); });
std::jthread b([&] { v.push_back(2); });        // thread-lent: 'v' is lent twice
```

```cpp
class Queue {
  std::mutex mu_;
  std::vector<std::string> items_;
public:
  std::size_t drain() { auto n = items_.size(); items_.clear(); return n; }
};                                              // lock-held: 'items_' without 'mu_'
```

```cpp
const std::string &first() {
  std::lock_guard lock(mu_);
  return rows_.front();                         // escape: outlives the lock
}
```

```cpp
static std::vector<std::string> Log;            // thread-share: a plain global
```

```cpp
auto state = std::make_shared<State>();         // State is a struct with a map
std::jthread a([state] { state->names[1] = "a"; });   // thread-send
```

```cpp
std::thread t([&message] { use(message); });
t.detach();                                     // escape: a detached borrow
```

```cpp
class Worker {
  std::jthread thread_;                         // escape: declared before what
  std::vector<std::string> names_;              // its thread uses
  Worker() : thread_([this] { run(); }) {}
};
```

### Bugs deliberately not caught

- **Deadlock and lock order.** Two guards taken in opposite orders hang
  and corrupt nothing. `std::scoped_lock` over both is the accepted form
  and nothing enforces it. Rust does not catch this either.
- **Races that are not data races.** Check-then-act across two locked
  calls, a counter read from one atomic and used with another, a wrong
  memory order. Each access is synchronized; the program is still wrong.
- **What code that is not safe does**: a guarded function that starts a
  thread over a safe object, a C library that calls back on another
  thread. The audit lists every place code that is not safe starts a
  thread or takes a lock (§12).
- **A reference to a shared object that died.** A raw pointer member to a
  shareable object is sendable; whether the object is still there is what
  RFC 0044 leaves to run time, unchanged.
- **Signal handlers.** X-A3's second clause stays an assumption.
- **Safe C** (D5).

### Accepted rejections

A safe function rejects correct C++ that:

- keeps state in a plain global or static (`static int next_id;`, a
  `static std::mt19937`): it becomes `thread_local`, an atomic, or a
  class with a lock (D2);
- guards a local with a local mutex (`std::mutex mu; std::vector<int>
  out;` and threads that lock `mu` before `out.push_back`): the lock and
  the data go in a class;
- writes disjoint elements of one vector from several threads (a
  parallel loop over `results[i]`): each thread returns its part (a
  `std::future`, a vector per thread), since the rules do not tell
  `results[0]` from `results[1]`;
- shares for reading an object whose type has a `mutable` member that is
  not itself synchronized, or a raw pointer member (a tree with parent
  pointers): the cache moves behind a lock, the back link becomes an
  index;
- lends a scoped thread a parameter or a member (`void scan(const Index
  &index)` that starts readers of `index`): the object is shared as a
  `std::shared_ptr<const Index>`, or the function that owns it starts the
  threads;
- has two locks in one class, locks by hand (`mu_.lock()`), or uses
  `std::unique_lock` with `std::defer_lock`, `std::try_to_lock` or
  `std::adopt_lock`; uses `std::recursive_mutex`;
- implements a lock-free structure, double-checked locking, or anything
  whose safety is an argument about interleavings: that is a
  `WEAVEC_GUARDED` class, as a custom container is (RFC 0044 §4);
- keeps a `std::function` task for another thread without saying so
  (`WEAVEC_SENDS`), or gives a pool a callable that captured `this`;
- writes through a `const` path into what a `std::unique_ptr` owns (a
  `const` member function that does `impl_->count++`) (D4).

Gate G3 bounds this price on correct programs. S0 measures it on paper
first.

### Assumptions

| | Assumption |
| --- | --- |
| **Z-A1** | Code that is not safe (guarded and unsafe functions, code WeaveC did not compile) does not hand another thread an object safe code confines, uses what safe code shares only as safe code could, and calls a `WEAVEC_SENDS` parameter's function with a callable that may be sent. |
| **Z-A2** | The standard library is as thread-safe as the standard says: `const` member functions of one object may run at once, distinct objects do not share hidden state, and the types the table marks `lock`, `guard` and `shareable` behave as their specifications say. |
| **Z-A3** | A function of code that is not safe, called through a `const` reference or pointer, writes nothing in an object of frozen type (X-A1, extended from what an object owns to all of it). |
| **Z-A4** | A thread started by code that is not safe runs safe code only on objects that are shareable or that no other thread uses. |
| **Z-A5** | A library function with state of its own that the table does not mark (§9) is not called by two threads at once. |

## Detailed design

### 1. The library table

Class rows gain five clauses, and a new entry names a library function
template by its qualified name, as class rows name classes:

```text
cclause  ::= ... | 'thread' | 'joins' '(' NAME { ',' NAME } ')'
           | 'detaches' '(' NAME { ',' NAME } ')'
           | 'lock' | 'guard' [ '(' 'shared' ')' ] | 'shareable'
entry    ::= 'function' NAME { '::' NAME } ':' 'spawns' ';'
```

| Rows | Clauses |
| --- | --- |
| `std::thread`, `std::jthread` | `thread, joins(join), detaches(detach)`, beside `erased` |
| `std::async` | `function std::async : spawns;` |
| `std::mutex`, `std::timed_mutex`, `std::shared_mutex`, `std::shared_timed_mutex`, `std::recursive_mutex`, `std::recursive_timed_mutex` (amendment 25) | `lock` |
| `std::lock_guard`, `std::scoped_lock`, `std::unique_lock` | `guard`, and `resets(unlock, release)` for the last |
| `std::shared_lock` | `guard(shared), resets(unlock, release)` |
| `std::atomic`, `std::atomic_flag`, `std::condition_variable`, `std::condition_variable_any`, `std::once_flag`, `std::stop_source`, `std::stop_token`, `std::latch`, `std::barrier`, `std::counting_semaphore` | `shareable` |

The C rows that start a thread (`pthread_create`, and `thrd_create` and
the `dispatch_async` family, which get rows) gain the clause `spawns`.
Rows of C functions that keep state of their own between calls
(`strtok`, `localtime`, `gmtime`, `asctime`, `ctime`, `rand`, `strerror`,
`setlocale`, `getenv` beside `setenv`; S0 settles the list) gain
`unshared`.

`std::recursive_mutex` gets no row: a second guard in the same thread
would be a second way to change what the first guard's borrows point
into. A class with one is not a locked class, and an error that involves
it says to use `std::mutex`.

No type or function is known by name outside the table, as RFC 0044 §2
requires of the kinds.

### 2. Sendable, shareable, frozen

Three facts about a type, computed once per unit and cached in
`SafeCxxKinds.h` beside the four RFC 0044 has.

A type is **sendable** if it is:

- a scalar, an enumeration, a pointer to a function, or an array of a
  sendable type;
- a pointer or a reference whose pointee type is shareable. This is a
  type's member or element: a reference in RFC 0044's terms. A borrow a
  function holds in a local is not judged by type; §3 and §5 follow it;
- a class of the unit's own files whose bases and non-static members are
  all sendable. A closure is such a class: its by-copy captures are its
  members;
- a library class that is not a guard, not erased and not a view, each
  of whose type arguments is sendable (`std::vector<std::string>`,
  `std::unique_ptr<Job>`, `std::optional<T>`, `std::future<T>`,
  `std::promise<T>`); one the table marks `lock` or `shareable`; or a
  `thread` class, which is a handle (what its callable borrowed is §5's
  business, not its type's);
- a library class the table marks `shared` (`std::shared_ptr<T>`,
  `std::weak_ptr<T>`) if `T` is shareable, or `T` is `const`-qualified
  and frozen.

A guard is never sendable. An erased type (`std::function`) is not
sendable by type; §8 says when a value of one may cross. A library view
(`std::string_view`, `std::span`, an iterator, `std::reference_wrapper`)
is a pointer for this purpose, and crosses only as a loan (§5).

A type is **shareable** if it is:

- a library class the table marks `lock` or `shareable`, with sendable
  type arguments;
- an array of a shareable type;
- a class of the unit's own files whose bases are shareable and each of
  whose non-static members is one of: of shareable type; declared `const`
  with a frozen type; a thread member (§7); or, in a **locked class**, a
  **locked member**. A locked class has exactly one member the table
  marks `lock` (it may be `mutable`). Its locked members are all its
  other members that are none of the first three, and each must be of
  sendable type: what one thread puts in under the lock, another takes
  out.

So `struct Stats { std::atomic<long> hits; const std::string name; };`
is shareable with no lock; a queue with a mutex, a condition variable, a
`std::queue<std::string>` and a `bool` is shareable, the last two as
locked members; a struct with a plain `int` and no lock is not.

A type is **frozen** if an object of it reached only through `const`
access is never written:

- a scalar, an enumeration, an array of a frozen type;
- a class of the unit's own files with frozen bases and members, no
  `mutable` member that is not of shareable type, and no pointer or
  reference member whose pointee is not shareable;
- a library class that is not erased and not a view, each of whose type
  arguments is frozen: containers, `std::string`, `std::optional`,
  `std::variant`, `std::unique_ptr<T>` (by the rule below);
- a `shared` library class whose pointee is shareable, or `const` and
  frozen;
- a shareable type.

**(D4)** `std::unique_ptr<T>` is frozen only if a `const std::unique_ptr<T>`
does not let safe code write its `T`. C++ lets it: `operator*` of a
`const` smart pointer returns `T &`. RFC 0044's `owner-path` already
forbids changing what an object _owns_ through a `const` path; it now
forbids every write through one, into what an owning pointer holds: in
a safe function, the result of `*p`, `p->` or `p.get()` on an owning
pointer reached through a `const` path is used as `const` (read, passed
by value or by reference to `const`, a `const` member function called on
it). An owning pointer is a library owner whose access function's
`const` overload returns a reference or pointer to a type that is not
`const`: structural, as an accessor is (RFC 0044 §6). A raw pointer
member is not one: `stats_->count++` in a `const` member function stays
legal (RFC 0044's D3), which is why a class with such a member is not
frozen.

An object is **immutable** if it is a variable declared `const` (or
`constexpr`) whose type is frozen, or what a `std::shared_ptr<const T>`
with frozen `T` points to. For the second to be true, a safe function
makes a `std::shared_ptr<const T>` only with `std::make_shared<const
T>`, or from another `std::shared_ptr<const T>`: converting a
`std::shared_ptr<T>` leaves a handle that can still write, and is
`thread-share` when `T` is not shareable.

### 3. Where a thread starts

A **thread start** is the construction of an object of a `thread` class
from a callable and arguments, or a call of a `spawns` function. At each
one in a safe function the checker looks at the callable and at every
argument, as the library will copy them:

1. **By value.** The type of each is sendable; for a closure, the type of
   each by-copy capture. Otherwise `thread-send`, with the note at the
   member or capture that is not.
2. **By reference.** Each borrow that crosses (a capture by reference,
   `this`, a pointer or a view captured or passed by value, a
   `std::ref`) is one of:
   - a borrow of an object of shareable type;
   - a borrow of an immutable object, named directly;
   - a borrow of, or into, a local the function owns, which is then
     **lent** (§5).

   Anything else is `thread-share`: what a parameter refers to, `*this`
   or a member of it when its class is not shareable, a global that §4
   would reject, a pointer loaded from memory whose pointee is not
   shareable.
3. **Erased.** A callable or argument of erased type crosses only as §8
   allows.

The thread's own code is checked like any other: a lambda is a function
of the unit (RFC 0044 §10), and inside it a by-copy capture is the
thread's own object.

A call of a C function the table marks `spawns` in a safe C++ function
is `not-modeled` (its argument is a `void *`); the note names
`std::jthread`.

### 4. Globals and statics

**(D2)** A variable with static storage that is not `thread_local` (a
global, a static member, a function's `static` local) and is declared in
the unit's own files must be immutable or of shareable type. One that is
neither is `thread-share`, reported once, at its declaration when the
unit defines it and at its first use in a safe function otherwise:

```text
error: every thread can reach the global 'Log', and 'std::vector<
       std::string>' is not safe to share [weavec-safe:thread-share]
note: make it 'thread_local' if each thread should have its own, 'const'
      if it never changes, or a class that locks its members;
      'weavec-c++ --weavec-explain thread-share' shows each
```

A `thread_local` variable keeps RFC 0044 §10's rules to the letter: it
is read in place as a reference, changed as a whole (moved out and back),
and no view is stored in it. The address of one does not cross a thread
start (it is not shareable unless its type is).

A global of shareable type is used in place. `owner-path`'s rule that
nothing is changed below a global does not apply to one: calling a
member function that is not `const` on a locked class, or storing to an
atomic, is how such an object is meant to be used, and no borrow into a
locked member outlives the guard a callee would need (§6).

Globals a system header declares (`std::cout`, `stdout`, `errno`) are
the library's and are trusted (Z-A2).

This applies in a program with no thread. That is the cost of having one
language and not two (_Alternatives_), and it is Rust's rule for
`static` and Swift 6's for global variables.

### 5. Lending a local

A local that a function owns (an object declared in it; not a reference,
not a parameter) can be reached only by its name, by the borrows the
dataflow follows, and by the callees it is passed to: `escape` (RFC 0044
§7) forbids storing a pointer to it anywhere else. So the function can
promise to keep off it. That is what makes this the one place the rules
need exclusivity, and why it is offered for locals alone.

At a thread start, each borrow of or into a local that is neither of
shareable type nor immutable is a **loan** to the thread object:

- a loan **to read**, if the local's type is frozen and the thread only
  uses it as `const`: the lambda's body makes only `const` uses of the
  capture (read from the body, as RFC 0044 §9 reads whether a lambda
  changes a capture); the argument is a `std::cref`, a pointer to
  `const`, a `std::string_view` or a `std::span<const T>`; or the
  callee's parameter is a reference to `const`;
- a loan **to write** otherwise.

The thread object holds its loans from the start until it is destroyed,
or a `joins` member function has been called on it on every path to the
point in question. A container of thread objects (`std::vector<
std::jthread>`) holds the loans of everything put in it until it is
destroyed or cleared. The result of a `spawns` function holds them until
it is destroyed.

While a loan is held, `thread-lent` rejects:

- any use of a local lent to write: reading it, writing it, passing it,
  borrowing it, lending it again;
- writing, moving, passing as not `const`, or lending to write a local
  lent to read. Reading it, and lending it to read again, are fine.

A use through a borrow or a view that points into the local is a use of
the local. The note is at the thread start.

```cpp
std::size_t total = 0;
{
  std::jthread worker([&q, &total] { while (auto s = q.pop()) total += s->size(); });
  for (auto &line : lines) q.push(line);   // 'q' is shareable: no loan
  q.close();
}                                           // the thread ends here
return total;                               // and 'total' is the function's again
```

**Lifetime (Z5).** A thread object's destruction is a use of what it
holds, so a thread object that outlives a captured local is
`stale-borrow` at the end of the thread object's scope, with the note at
the local's end. Calling a `detaches` member function on a thread object
that holds any borrow is `escape`. Returning or storing one is `escape`
already (RFC 0044 §7).

A thread object that is not a local of the function (a member, an
element of a member) cannot hold a loan. §7 says what it may borrow.

### 6. Locks

**(D3)** A locked member is tied to its class's lock by being in the
class. There is no annotation, and so nothing to forget.

- **The rule.** A safe function uses a locked member `o.m` (reads it,
  writes it, calls a member function on it, takes its address, passes
  it) only where a **guard on `o`'s lock** is held: a local of a `guard`
  class constructed from `o`'s lock member (`std::lock_guard lock(mu_);`,
  `std::unique_lock lock(other.mu_);`, `std::scoped_lock both(a.mu_,
  b.mu_);`), from its construction to its destruction or to a `resets`
  call on it (`unlock`, `release`). Otherwise `lock-held`. `o` is `this`
  or a variable named directly; through any other expression the access
  is `lock-held` with a note to name the object first. Assigning a
  pointer variable ends the guards made through it.
- **Borrows end with the guard.** A borrow of a locked member, or into
  it, points into the guard as well as into the object (RFC 0044 §6).
  It ends when the guard is destroyed or reset, and when the guard is
  passed by a reference that is not `const`, which is what a condition
  variable's `wait` does while it gives the lock away: `stale-borrow`.
  Returning such a borrow, or storing it in a member, an element or a
  pointer, is `escape`: values leave a lock by copy or by move.
- **Shared guards.** Under a `guard(shared)` (`std::shared_lock`) the
  locked members are used as `const` only, and their types must be
  frozen, since other readers hold the same guard.
- **Lambdas run where they are written**, when they are written as an
  argument for a parameter that does not keep them: the guards held at
  the call are held in the body. That covers the predicate of `wait` and
  the callable of a standard algorithm. A lambda that reaches a locked
  member captures `this` or a reference, so it is a view, and RFC 0044
  §7 already forbids keeping a view. A lambda given to a thread start, a
  `WEAVEC_ESCAPES` or a `WEAVEC_SENDS` parameter starts with no guard.
- **Helpers take the guard.** A member function that expects the lock
  held says so by taking a guard by reference
  (`void compact(std::unique_lock<std::mutex> &lock)`). Inside, that
  parameter is a guard on `this`'s lock. At each call in a safe
  function the argument must be a guard the caller holds on the lock of
  the object the function is called on.
- **Constructors and destructors** of a locked class use its locked
  members without a guard: no other thread has the object yet, or any
  more. A class with a thread member (§7) is the exception: its
  constructor's and destructor's bodies need the guard like any other
  function, since its own thread may be running; its member initializers
  do not.
- **Guards only.** Calling `lock`, `unlock`, `try_lock` or their shared
  forms on a `lock` object in a safe function is `lock-held` ("take the
  lock with a guard object"), as `new` and `delete` are `raw-owner`. A
  guard constructed with a tag (`std::defer_lock`, `std::try_to_lock`,
  `std::adopt_lock`), a guard that is moved, returned or stored, and
  `std::lock` are `not-modeled`.
- **One lock per class.** A class with two lock members is not shareable,
  and the error where it is shared says to give each lock and its data a
  class of their own. Two such classes as members of a third compose.
- A lock that is a local or a global by itself guards nothing the rules
  know. It may exist; it lends no access.

The guide gives the ten lines of safe C++ that are Rust's `Mutex<T>`:

```cpp
template <class T> class Locked {
  mutable std::mutex mu_;
  T value_;
public:
  explicit Locked(T value) : value_(std::move(value)) {}
  template <class F> auto with(F f) { std::lock_guard lock(mu_); return f(value_); }
};
```

`with` is checked where it is instantiated: an `F` that returns a
reference into `value_` is `escape` there.

### 7. A thread that is a member

The commonest shape of concurrent C++ is a class that owns its worker:
a `std::jthread` member started with `[this]`. RFC 0044 lists it among
what the rules do not see. It is accepted when all of these hold, and is
`escape` otherwise, with a note that names the one that does not:

- the class is shareable (§2), since the thread and its callers both use
  `*this`;
- the class is `final`, and neither copyable nor movable, since the
  thread holds its address and a derived class's members would die
  first;
- the thread member (a member whose type is, or holds, a `thread` class)
  is declared after every other member that is not one, so that it is
  started last and joined first.

A thread member is used without a guard in the class's constructors and
destructor, which run on one thread each, and under a guard on the
class's lock anywhere else.
A thread started with a `std::shared_ptr` to the object instead
(`[self = shared_from_this()]`) borrows nothing and needs none of this:
it is sent a shareable pointee.

### 8. `WEAVEC_SENDS`: erased callables

A `std::function<void()>` does not say what it captured, so its type
cannot be sendable. The declaration says it instead:

```cpp
void Pool::submit(WEAVEC_SENDS std::function<void()> task) {
  { std::lock_guard lock(mu_); tasks_.push(std::move(task)); }
  ready_.notify_one();
}
```

- **At a call** in a safe function, the argument for a `WEAVEC_SENDS`
  parameter is a callable whose own type is sendable and that is not a
  view (it outlives the call, so there is nothing to lend), or the
  caller's own `WEAVEC_SENDS` parameter. Otherwise `thread-send`.
- **In the function**, a `WEAVEC_SENDS` parameter may be stored in a
  member of a shareable class, given to a thread start and passed for
  another `WEAVEC_SENDS` parameter. It has `WEAVEC_ESCAPES`'s meaning as
  well (RFC 0044 §7).
- **A member of erased type in a shareable class** is assigned, and a
  container of erased values in one is added to, only from a
  `WEAVEC_SENDS` parameter or from a callable of sendable type converted
  there. With that, an erased locked member counts as sendable in §2.

A function template that takes its callable as a type parameter needs no
annotation: each instantiation sees the closure.

### 9. What stays outside

In a safe C++ function each of these is `not-modeled`, with a note that
gives the form the rules follow:

- a standard algorithm called with an execution policy (the callable
  runs on several threads at once);
- an OpenMP directive;
- a call of a `spawns` C function (§3);
- a guard used in a way §6 does not follow.

A call of a function the table marks `unshared` is `thread-share` in a
safe C++ function, with the reentrant form in the note (`localtime_r`,
`strtok_r`, `<random>`).

Coroutines stay rejected (RFC 0044; since RFC 0073 they are not sendable).

### 10. Safe C

**(D5)** Safe C has no closures to read captures from, passes a thread's
argument as `void *`, and keeps most of its state in globals. Rules of
this RFC's kind would reject nearly every existing C program's globals
and could say little at `pthread_create`. So:

- a call of a `spawns` function in a safe C function is `not-modeled`:
  the function that starts a thread is `WEAVEC_GUARDED`, and the audit
  lists it;
- nothing else changes for C. (Z1) to (Z6) are not claimed for it, and
  the guarantees page says so beside RFC 0043's O-A3.

A rewrite that needs threads and this guarantee is a rewrite into safe
C++, which is where RFC 0044 already expects it.

### 11. How it is checked

- **Kinds** (§2) in `SafeCxxKinds.h`: three cached predicates and the
  locked-class description (its lock, its locked members, its thread
  members).
- **The expression rules** (the `const` path of §2, by-hand locking,
  §9, the conversion to `std::shared_ptr<const T>`) in `SafeCxx.cpp`
  beside RFC 0044's.
- **The flow rules** in `SafeCxxFlow.cpp`. A guard is a local whose
  value records the lock it holds (an object and a member); a borrow of
  a locked member adds the guard to the owners it points into, and
  everything RFC 0044 does when an owner ends then applies. A thread
  object is a view (as today) whose loans carry a mode; each use of a
  local consults the loans live thread objects hold on it; scope ends and
  `joins` calls release them.
- **The class checks** (§7, the member each error's note points at) run
  where a class is shared, not where it is defined: a class with a lock
  that no thread ever reaches is not an error.
- **Run time.** Nothing. The guard passes do not read any of this, no
  site record or entry point changes, and `WEAVEC_RT_ABI` stays 44.
  `-fweavec-safe-checks=full` adds nothing for threads.
- **Measuring.** A hidden `-mllvm -weavec-thread-rules=0` turns the four
  rules and the extensions off, beside RFC 0043's
  `-weavec-ownership-rules`, and is not documented as an interface.
- **Budget (D6).** About 300 lines for the kinds, 700 for the flow
  (starts, loans, guards), 250 for the expression and class rules, 200
  for the table, the ledger, the audit and the driver. The library's
  limit becomes 23,800 (21,955 of 22,300 today). S0 measures again.

### 12. The ledger, the audit, explanations, the guide

- **The ledger** (`weavec-ledger` version 9): a class's `fields` gain
  the kinds `lock`, `locked` and `thread`; each class the unit's own
  files define records `sendable` and `shareable`; a function records
  the thread starts it makes. The summary line counts locked classes and
  thread starts.
- **The audit** (`weavec-audit` version 5) adds what (Z1) to (Z6) rest
  on: each function that is not safe and starts a thread or uses a
  `lock` or `guard` object; each `WEAVEC_SENDS` parameter of a function
  that is not safe; each global of the unit that code which is not safe
  defines and safe code names.
- **`--weavec-explain`** gets a page for each new rule, and C++ sections
  for the cases added to `stale-borrow`, `escape` and `owner-path`, each
  with a rejected example and its rewrite that
  `docs/scripts/check-examples.py` compiles.
- **The guide** (`docs/pages/guides/safe-cxx.md`) gains a section
  "Threads", written around what an agent ports first, each block
  compiled: tasks that own their input and return a result; readers of a
  `const` local; a local lent to one worker; an atomic counter; a queue
  class with a mutex and a condition variable; a class that owns its
  worker thread; a pool that takes `WEAVEC_SENDS` tasks; a snapshot
  shared as `std::shared_ptr<const T>`; `Locked<T>`. The Rust table gains
  the rows below, and "data races" leaves "What the rules do not see".

| Rust | Safe C++ |
| --- | --- |
| `Send` | a sendable type; `thread-send` |
| `Sync` | a shareable type, or a `const` object of a frozen type; `thread-share` |
| `thread::scope` and a borrowed local | a `std::jthread` local and a lent local; `thread-lent` |
| `thread::spawn` and `'static` | a thread object that borrows nothing; `detach` |
| `Mutex<T>` and its guard | a class with a `std::mutex` member, and `std::lock_guard`; `lock-held` |
| `RwLock<T>` | `std::shared_mutex`, `std::shared_lock` |
| `Arc<T>`, `Arc<Mutex<T>>` | `std::shared_ptr<const T>`, `std::shared_ptr<` a locked class `>` |
| `static`, `thread_local!` | a shareable or `const` global, `thread_local` |
| `Box<dyn FnOnce() + Send>` | a `WEAVEC_SENDS std::function<void()>` parameter |

- `docs/pages/reference/guarantees.md` gains a section "Threads" with
  (Z1) to (Z6) and Z-A1 to Z-A5, and narrows X-A3 and Y-A5 to code that
  is not safe; `docs/pages/reference/cli.md` the ledger's and the
  audit's versions; `docs/annotations.md` and `resources/include/weavec.h`
  the annotation; `docs/architecture.md`, `docs/roadmap.md` and
  `AGENTS.md` (the paragraph, a table row for thread safety, the reading
  order).

### 13. Cleanups and breaking changes

- A safe C++ function that names a plain mutable global no longer
  compiles (D2). `owner-path`'s note for globals ("move the global into
  a local ... and move it back") is given only for `thread_local`.
- A safe C++ function that starts a thread, locks by hand, or writes
  through a `const` path into an owning pointer may stop compiling.
- RFC 0044 §7's reading of `std::thread` (a view that may be joined and
  not stored) is replaced by §5 and §7 here; the entries "a callable
  that captured `this` ... kept by an object that outlives it" (for
  thread members) and "data races" leave the guide's and the guarantees
  page's lists of what the rules do not see.
- `weavec.h` becomes version 3.2; ledger 9; audit 5. The runtime's ABI
  and every object file are unchanged.
- The roadmap's "Now" section, still RFC 0044's, is replaced by one for
  this RFC, with RFCs 0044 and 0045 moved to _History_.

### 14. Stages and gates

- **S0, on paper and by probe, before code.** Two frozen sets, written
  by agents that have not seen this RFC and confirmed under
  ThreadSanitizer: sixty racy programs each with a fixed twin, and forty
  correct concurrent programs of the shapes the guide will teach. Each is
  read against §2 to §9 by hand, and the result is reported before any
  rule is written. The census of the standard's thread, lock and atomic
  types under libc++ and libstdc++ (what the table must name; whether a
  closure's captures and a `std::thread`'s decayed arguments are visible
  where §3 needs them). The list of `unshared` C functions. A prototype
  of loans in the dataflow on the fifteen probes. S0 may move a
  threshold below or a line of §2's definitions; it reports either as an
  amendment.
- **S1** The table's clauses and the three kinds. **S2** Thread starts
  and globals (`thread-send`, `thread-share`). **S3** Loans and thread
  lifetime (`thread-lent`, `stale-borrow`, `escape`). **S4** Locks
  (`lock-held`). **S5** Thread members, `WEAVEC_SENDS`, the `const`
  path. **S6** The ledger, the audit, explanations, the guide.
  **S7** Gates.

| Gate | Passes when |
| --- | --- |
| G1 Tests | Each rule and each case is pinned: `test/Safe/cxx-thread-send.cpp`, `cxx-thread-share.cpp`, `cxx-thread-lent.cpp`, `cxx-lock-held.cpp`, `cxx-thread-member.cpp`, `cxx-sends.cpp`, `cxx-const-path.cpp`, `cxx-globals.cpp`; a row expectation per new table row in `LibrarySpecTest`; `test/Guards/ledger.c` and `test/Driver/safe-cxx-units.cpp` for the ledger and the audit; a compiled example per rule page. |
| G2 Races stop the compile | All fifteen programs of `build/rfc46/probe/` stop with one of the four rules or a case this RFC adds to an old one. Of S0's sixty racy programs at least 85% do; each that compiles is explained in the RFC's amendments and is either a listed limit or fixed. |
| G3 Correct programs compile | The four correct probes compile unchanged. Of S0's forty correct programs at least 80% compile unchanged, and every rejection's note names a rewrite that compiles. At most 20% of the sixty fixed twins are rejected. |
| G4 The oracle | Every program of G2 and G3 that compiles as safe, and the port of G5, built by Clang with `-fsanitize=thread`, runs its tests with no report. One report is a hole in a rule; it is fixed or the gate fails. |
| G5 The loop | One concurrent specification (S0 picks it: a worker pool that indexes files, or a cache with a background eviction thread) given to a safe C++ agent and a Rust agent, as RFC 0044's G4 was: the safe C++ agent needs at most 1.5 times the Rust agent's rounds and wall time, and the port passes G4. |
| G6 Nothing at run time | With the rules on and off (`-weavec-thread-rules`), every object file of the test suites and both ports of RFC 0044 is byte for byte the same. |
| G7 Build | Compile time of the two ports' libraries and of G5's port at most 1.05 times what it is with the rules off. |
| G8 What was accepted before | RFC 0044's sets give at least their numbers (82 of 110 seeded bugs stop, at most 21 fixed twins rejected, 86 of 90 correct files compile), counting separately the files this RFC rejects for a global; the LRU and `json` ports compile, with the changes they needed listed. The corpus gate's ratchet is unchanged; the `dev` and `ci-release` presets pass on darwin-arm64 and in the Linux container. |
| H1 Hygiene | Library within 23,800 lines; the runtime's count unchanged. |

## Annotation surface

One macro is added to `resources/include/weavec.h` (version 3.2), with
its constant in `include/weavec/Frontend/SafeCheck.h` and its entry in
`docs/annotations.md`:

```c
#define WEAVEC_SENDS WEAVEC_TYPE_ANNOTATE_("weavec.sends")
```

It attaches to a parameter of erased type of a C++ function
(`WEAVEC_SENDS std::function<void()> task`) and says the function may
hand the argument to another thread and keep it. It expands to nothing
under a compiler without `annotate_type`, and changes nothing in the
build. On a parameter that is not of erased type, on anything in C, and
on a declaration that disagrees with the function's other declarations
it is `bad-annotation`.

No annotation names a lock (D3). _Unresolved question_ 3 asks whether
that holds.

## Diagnostics

Four rules are added to the table of RFC 0044 §3. Each error ends in
`[weavec-safe:<rule>]`, has a note with the accepted form, a page for
`--weavec-explain`, and tests under `test/Safe/`.

| Id | Rule in a safe C++ function | Example that triggers it |
| --- | --- | --- |
| `thread-send` | What a thread start, a shared object or a `WEAVEC_SENDS` parameter takes by value is sendable (§2, §3, §8). | `std::jthread t([state] { state->names[1] = "a"; });` for a `std::shared_ptr<State>` whose `State` has no lock |
| `thread-share` | What a thread reaches by reference, and every global that is not `thread_local`, is shareable or immutable (§3, §4); no `shared_ptr<const T>` is made from a `shared_ptr<T>`; no `unshared` library function is called. | `static std::vector<std::string> Log;` |
| `thread-lent` | A local lent to a thread is not used against the loan while the thread object holds it (§5). | `std::jthread t([&v] { v.push_back(1); }); v.push_back(2);` |
| `lock-held` | A locked member is used only under a guard on its lock; locks are taken by guard objects (§6). | `std::size_t drain() { return items_.size(); }` in a class with a `std::mutex` |

Their messages, with the notes that carry the fix:

```text
error: 'state' is copied into a thread, and 'State' can be changed by
       two threads at once [weavec-safe:thread-send]
note: 'names' is a member with no lock; give 'State' a 'std::mutex'
      member, or share a 'std::shared_ptr<const State>'

error: 'this' is shared with a thread, and 'Worker' is not safe to share
       [weavec-safe:thread-share]
note: 'names_' can be changed with no lock held; give 'Worker' a
      'std::mutex' member, make 'names_' 'const', or 'std::atomic'

error: 'v' is used while the thread 't' may be changing it
       [weavec-safe:thread-lent]
note: 't' was given 'v' by reference here; join 't' or end its scope
      first, or give each thread its own data and collect the results

error: 'items_' is used without a lock on 'mu_'
       [weavec-safe:lock-held]
note: hold one for as long as 'items_' or a reference into it is used:
      'std::lock_guard lock(mu_);'
```

Cases added to rules that exist, each pinned beside the rule's other
tests:

- `stale-borrow`: `'front' was taken from 'rows_' under the lock 'lock',
  which was released here`; and `the thread 't' is still running when
  'message', which it uses, ends`.
- `escape`: `a reference into 'rows_' is returned past the lock that
  guards it` (note: `return a copy`); `the thread 't' is detached while
  it holds a reference to 'message'` (note: `capture by value`); `the
  thread in 'thread_' uses 'this', and 'names_' is destroyed before it
  is joined` (note: `declare 'thread_' after every other member`), with
  the two sibling forms for a class that is not `final` or can be moved.
- `owner-path`: `'this->impl_' is 'const' here, and what it points to
  is written`.
- `not-modeled`: the forms of §9 and of §6's "guards only".
- `bad-annotation`: `WEAVEC_SENDS` where it does not apply.

No run-time report kind is added or changed. `docs/pages/reference/cli.md`
and `scripts/run-cases.py` need no new kind.

## Drawbacks

- **Rules with nothing behind them (D1).** Every earlier safe rule had
  a guard under it in the checked mode. These do not: a hole in
  `thread-lent`, or a wrong answer from "shareable", is a data race in
  a program the tool called safe, in both modes, and no test build
  reports it as one. Gate G4 runs ThreadSanitizer over what the rules
  accept for that reason, and it is a test, not a guarantee.
- **A program with no thread pays (D2).** Its globals become
  `thread_local` or objects passed down. On Darwin a `thread_local`
  access is a call.
- **C++ that is correct and rejected.** The list under _Accepted
  rejections_ is long, and several entries (a local mutex beside local
  data, a parallel loop over disjoint elements, readers of a parameter)
  are how C++ programmers write this today. Each has a rewrite; each is
  also a round of the loop an agent would not have spent in a language
  whose `Mutex` holds its data.
- **One lock per class, and guards only (D3).** Existing concurrent C++
  that an agent converts in place, and does not rewrite, meets these
  first.
- **Deep `const` (D4)** breaks `const` member functions that write
  through a `std::unique_ptr` (the pimpl form with a counter in the
  implementation).
- **Safe C gets nothing (D5)**, and the guarantees page has to say that
  "safe" means two things for two languages.
- **The checker grows again**: about 1,450 lines on a flow analysis that
  is two weeks old, and loans with modes are the kind of state where the
  next false error and the next missed bug both live.
- **Trust in the table.** Which library classes are locks, guards and
  shareable is a list, and a class missing from it is silently "not
  shareable" (a false error), while a wrong `shareable` is a hole.

## Alternatives

- **Clang's thread safety analysis under WeaveC's diagnostics**
  (`runThreadSafetyAnalysis` with a handler of ours). Mature for what it
  does. Measured above: it needs the annotation the agent forgot, gives
  five false warnings on a correct queue because `std::unique_lock` is
  not annotated, misses a reference that leaves its lock, and has
  nothing for libstdc++, for what crosses a thread start, or for
  globals. Its lock sets also live apart from the borrows, so it cannot
  end a borrow when a guard does. Supplying its attributes implicitly
  from the table and keeping its engine for `lock-held` alone remains
  open to S0 if the flow's own guards turn out larger than estimated.
- **A library type that holds its data** (`weavec::Mutex<T>`, as Rust
  and `folly::Synchronized` do). The cleanest model, and the first
  header WeaveC would ask a program to include to be safe. Under §6 it
  is ten lines of safe C++ any project can write, so the rules subsume
  it without requiring it.
- **`WEAVEC_LOCKED_BY(mu)` on members**, for several locks in a class.
  More of existing C++ compiles; an annotation that can be left off is
  the failure Clang's analysis has. Deferred (_Unresolved question_ 3).
- **No loans: what crosses by reference is shareable or immutable, and
  that is all.** A third less flow code, no exclusivity anywhere. It
  rejects the scoped worker that fills a local result, which both a C++
  and a Rust programmer write first. The fallback if S0's prototype
  finds loans cost more than they return.
- **Exclusive borrows everywhere**, so that `&mut` exists and sharing a
  parameter with scoped readers is sound. That is Rust's whole borrow
  checker, which RFC 0044 declined for good reasons that still hold.
- **A flag for programs with no thread** (`-fweavec-safe-threads=off`,
  with the runtime refusing to start a second thread). Sound, and it
  spares single-threaded programs the rule for globals. It makes two
  dialects of safe C++, and a library compiled in one cannot be linked
  into a program of the other. Rejected for that; _Unresolved question_
  1 keeps it open.
- **Detect races at run time** in the checked build, as ThreadSanitizer
  does. Finds only the races a test happens to run into, at five to
  fifteen times the cost, with a second shadow. It is what Go offers,
  and it is a tool for testing, not a guarantee. Useful later as the
  backstop (D1) lacks (_Future work_).
- **Speed again** (frames, views; RFC 0045's _Future work_). Perhaps
  1.73 to 1.5 on the allocating port. It narrows a gap; this closes a
  hole in the claim.
- **More of the single-threaded temporal bugs** (the 14 of 110 RFC
  0044's rules let through). Worth doing, and an increment: each of
  those still reaches only memory of its type.
- **Do nothing.** Then "safe C++" carries an asterisk exactly where
  rewrites into Rust are sold, and RFC 0045's fast mode is safe only in
  programs that have one thread.

## Prior art

- **Rust.** `Send` and `Sync` as properties of types, derived from
  structure; `thread::spawn` needing `'static` and `thread::scope`
  lending locals; `Mutex<T>` handing out its data through a guard whose
  lifetime bounds every borrow; `static` items that must be `Sync`. §2,
  §3, §5 and §6 are each one of these in C++'s spelling. What does not
  carry over is exclusivity as a property of every reference, which is
  why a parameter could not be lent here (amendment 56 lends it where
  types keep the others apart).
- **Clang's thread safety analysis** (Hutchins, Ballman and Sutherland,
  2014) and Abseil's annotated `Mutex`: capabilities, `guarded_by`,
  scoped lockables. It got right that lock discipline is checkable per
  function. It starts from annotations and leaves aliases, escaping
  references and thread starts alone.
- **SharC** (Anderson, Gay, Ennals and Brewer, 2008): sharing modes for
  C objects (`private`, `readonly`, `locked(l)`, `racy`, `dynamic`),
  inferred where possible and checked partly at run time. The closest
  ancestor of "confined, shared, lent"; its `dynamic` mode is the
  run-time backstop this RFC leaves out.
- **Cyclone** (Grossman, 2003): type-safe threads through lock names in
  types. Precise, and it needed every shared type annotated with its
  lock; putting the lock in the class buys the same association for
  nothing.
- **Swift 6**: `Sendable` checked structurally, region-based isolation
  for values that cross once, and global variables that must be
  isolated, immutable and `Sendable`, or opted out by hand. The nearest
  precedent for (D2), with the same complaint from single-threaded code
  and the same answer.
- **Java's monitors and `@GuardedBy`** (Goetz): one lock per object,
  guarding the object's fields, as a convention. (D3) is that convention
  made a rule.
- **Circle and the Safe C++ proposal** (P3390): `send` and `sync` in a
  new standard library with a `mutex<T>`. RFC 0044 declined the new
  library; the two kinds are the part that needs none.
- **ThreadSanitizer and Eraser**: happens-before and lock-set detection
  at run time. Used here as gate G4's oracle.
- **Go**: no static rule, a race detector for tests. A common rewrite
  target without this guarantee, which is the honest counterexample to
  this RFC's premise and the reason RFC 0045 came first.

## Unresolved questions

1. **Globals in programs with no thread (D2).** How many of RFC 0044's
   G3 files and how much of a real single-threaded port does the rule
   touch, and is `thread_local` an acceptable answer on Darwin, where it
   costs a call? If S0 finds the price high, the flag under
   _Alternatives_ is the fallback.
2. **Is "frozen" too narrow?** A `mutable` cache of a scalar and a
   parent pointer both make a type unshareable for reading. S0's forty
   correct programs say how often an agent writes either in data it
   shares.
3. **One lock per class (D3).** Does converting existing C++ need
   `WEAVEC_LOCKED_BY`? Rewrites likely do not; G3 on S0's set decides
   for now.
4. **Loans through views.** A `std::span` over half of a vector lends
   the whole vector. Is a split that gives two disjoint spans (a guarded
   helper the rules trust, as Rust's `split_at_mut` is `unsafe` inside)
   needed in this RFC for parallel loops, or can it wait? (Amendment 57.)
5. **Erased values that leave a locked member.** A task popped from one
   pool's queue and submitted to another is a local `std::function`,
   which §8 does not let cross. Does the flow need to remember that a
   value came out of a shareable class?
6. **`std::future` and `std::promise`.** A future from `std::async`
   holds its loans until it is destroyed; should `get()` release them,
   as `join` does? Is `std::shared_future<T>` a `shared` row?
7. **Recursive locks and by-hand locking.** Rejected here. If S0's
   programs use `try_lock` or `std::unique_lock` with a tag often, the
   flow needs branch-sensitive guards, which Clang's analysis has.
8. **`std::atomic<std::shared_ptr<T>>`, `std::atomic<T *>`.** The table
   says `shareable` with sendable arguments; a raw pointer argument is
   sendable only if its pointee is shareable. Is that enough for the
   pointer forms?
9. **Where a class's errors are reported.** At the place it is shared
   (as designed, so that an unshared class with a lock is not an error),
   or at the class, where the fix is? The note points at the member in
   both.
10. **The `unshared` list**, and whether a C++ function that calls one
    should be allowed to under a lock.
11. **libstdc++.** Whether a closure's captures, `std::thread`'s decayed
    copies and `std::async`'s result type look the same to the checker
    as under libc++, and what `std::jthread`'s stop token adds.

## Future work

- **A run-time backstop in the checked build**: a lock-set check per
  locked class, or a happens-before monitor, so that a hole in these
  rules reports as a race when a test reaches it.
- **Disjoint loans**: splitting a span or a vector's elements among
  threads, and with it parallel algorithms.
- **Several locks in a class**, and reader guards over members that are
  not frozen.
- **Channels**: a queue in the guide is enough today; a sendable-checked
  channel type in a header would be the second library WeaveC ships.
- **Safe C**: thread rules over `pthread_create` once typed `void *`
  callbacks exist (RFC 0042's _Future work_), and a rule for globals.
- **Coroutines and executors**, where a task moves between threads at
  each suspension.
- **Lock order**, from the guards the flow already sees.
- **RFC 0045's list**, unchanged: frames, views without guards, the
  allocator's path.

## Implementation amendments

These record where the implementation departs from the design above, from
building it and from what the gates found. They override the body.

1. **The library table (§1).** Besides the rows of §1: `std::future` and
   `std::shared_future` gain `joins(get, wait)`, so a future's loans end
   when its result is taken, which answers _Unresolved question_ 6 (the
   standard makes an `async` thread's completion synchronize with the
   return of the first `get` or `wait`); `std::unique_lock` and
   `std::shared_lock` gain `locks(lock)`, a member that takes the guard's
   lock again after `unlock` (straight-line re-locking, which an agent
   writes around slow work; `try_lock` stays `not-modeled`);
   `std::atomic_ref` and `std::enable_shared_from_this` (written when the
   object is made, only read by `shared_from_this`) are `shareable`;
   `class … : spawns` marks the execution policies (`std::execution::*` and
   libstdc++'s `__pstl::execution::*`), the way §9 needs to find them by
   type; `dispatch_apply` and `dispatch_apply_f` are `spawns` beside
   `dispatch_async`. The `unshared` rows are `strtok`, `strerror`, `rand`,
   `tmpnam`, `asctime`, `ctime`, `gmtime`, `localtime`, `getpwnam`,
   `getgrnam`, `gethostbyname(2)`, `setlocale` and `setenv` (not `getenv`,
   which every program calls to read its configuration; a race needs a
   `setenv`, which is listed); `rand` and `strerror` get rows for this.
   The class rows are read through two general queries, `classIs` and
   `classMember`, which replace `erasedClass`, `sharedClass` and
   `resetsClass`.
2. **Erased types and sendable (§2).** An erased library class is sendable
   when it has type arguments, none of them a function type, all sendable:
   `std::future<int>` is, `std::function<void()>` and `std::any` are not.
   As a locked member an erased type counts as sendable (§8).
3. **`WEAVEC_SENDS` is written after the type** (`std::function<void()>
   WEAVEC_SENDS task`), as `WEAVEC_ESCAPES` is after a `*`: before the
   type, `annotate_type` appertains to the declaration and does not
   compile. A local `std::function` made from a lambda in the same
   function, or from a function, and never assigned, is judged by what it
   was made from, at a thread start and for a `WEAVEC_SENDS` parameter;
   that also lets a `std::packaged_task` made from a function cross.
4. **Slot loans** (part of _Unresolved question_ 4, from S0's correct set).
   A lambda given to a thread start inside a `for` loop that uses a local
   container only as `v[i]` (an `operator[]` that is an accessor and
   returns a reference, or a C array), with `i` a by-copy capture, unchanged
   in the body, of the counter of the innermost loop around the start, a
   counter declared in the loop's init, stepped only by its increment
   (`++i`, `i++`, or `i += n` with `n` a nonzero constant, so that no two
   iterations name one element) and only read anywhere else in it, is
   lent element `i` only; so is a
   by-reference init-capture `[&mine = v[i]]`. The same capture lends the
   next element in the next iteration; any other use of the container, a
   second start in the same iteration, a nested loop, or a
   `std::vector<bool>` (whose `operator[]` returns a proxy) is
   `thread-lent`. A widening integer conversion of the index is allowed, a
   narrowing one is not. This is Rust's `chunks_mut` for the shape agents
   write first; it took the correct set from 18 to 29 of 40 with the next
   two amendments.
5. **Join loops (§5).** A range-for over a container of thread objects
   whose body does nothing but join the element (perhaps under a test of
   one of its `const` member functions, `joinable()`) ends the container's
   loans where the loop begins: nothing else runs before every thread is
   joined. Without it, no program that keeps its threads in a vector could
   use what they wrote.
6. **A thread member (§7)** needs `final` only when its class is
   polymorphic: without a virtual function the thread reaches only the
   class's own members, which a derived class's destructor leaves alone.
   Movability is read from Clang's lazily declared implicit members.
7. **Holders.** A thread object assigned to an element of a container of
   thread objects (`threads[i] = std::thread(...)`, `threads.back() = ...`)
   is held by the container. A thread object made where the rules lose it
   (passed to a function by reference to an rvalue, stored through a
   pointer) and given a borrow of a local that would be lent is `escape`.
8. **The future of a promise.** RFC 0044 made `promise.get_future()` a
   borrow into the promise, ended when the promise moved to its thread; an
   erased object a library member function returns by value shares the
   state the object holds, and takes the object's own borrows (a
   `std::packaged_task`'s captures), not a place in it.
9. **`std::shared_ptr<const T>` (§2)** may also be made from a handle no
   other handle shares: what a library function the table marks `fresh`
   returns (`function std::make_shared : fresh;`, and `allocate_shared`
   and the `_for_overwrite` forms), or `std::move` of a local made so and
   otherwise only dereferenced (`auto next = std::make_shared<T>(...);
   next->x = ...; current_ = std::move(next);`).
10. **Range-for loops.** A range-for's hidden variables read the range,
    unless the loop variable is a reference to what is not `const`.
11. **Globals (§4).** A `const` global with a constant initializer and no
    `mutable` member is immutable even when its pointers point to what is
    not shareable (`const char *const Labels[] = {"a", "b"}`): a constant
    initializer points only at constants and at other globals, which the
    rule checks in turn; one the unit does not define (an `extern`) is
    checked as if safe code named it, and the audit lists one of code that
    is not safe that a safe function reaches through such a global. A
    `mutable` member of a base counts as one of the class. A global marked
    `WEAVEC_GUARDED` is code that is
    not safe's: it is not checked, and the audit lists each safe function
    that names it (`thread-global`). An `owner-path` error on a global is
    given only for a `thread_local` one; any other is `thread-share` where
    it is declared.
12. **The `const` path (D4)** is reported once per line, as `owner-path`
    with the message of _Diagnostics_; RFC 0044's message for a change in a
    `const` member function is not repeated on the same line.
13. **Safe C (§10)**: a call of a `spawns` row in a safe C function is
    `not-modeled`, which Safe C's rules did not have; `WEAVEC_SENDS` in C is
    `bad-annotation`.
14. **The ledger (§12)** lists a locked member both as `locked` and as
    whatever RFC 0043 and 0044 called it (`owner`), one row each; a class's
    row has `kind` `class`, an empty `field`, and `sendable` and
    `shareable`. A function's `starts` counts thread constructions with a
    callable, `spawns` calls and a container of thread objects making one
    with a member the table lists under `makes(...)` (`emplace_back`,
    `emplace`); `insert`, `reserve` and `resize` start nothing.
    The audit's JSON keys are `threads`, `sends` and `threadGlobals`.
15. **The budget (D6)** was about 1,450 lines; the build is about 2,700
    (21,955 to 24,712), most of the difference amendments 3 to 10 and the
    read analysis loans to read need (whether a use only reads, through
    accessors, range-for loops and lambdas). The library's limit is
    24,750, not 23,800. This departs from (D6) as the owner accepted it.
16. **Not built.** By-hand locking stays `lock-held` and tagged guards
    `not-modeled` (_Unresolved question_ 7); `std::lock` is `not-modeled`
    through the rule for locks handed to functions; OpenMP directives are
    `not-modeled`. Neither the S0 paper review nor the census under
    libstdc++ was done before code: the gates below measured the sets as
    built, and the Linux container ran the test suites.
17. **Constructors that start threads (§6).** A constructor or destructor
    that has started a thread on some path uses the locked members under a
    guard from there on, as one of a class with a thread member does; what
    it does before the first start needs none.
18. **Guards through pointers (§6).** A guard taken through a pointer
    local (`std::lock_guard lock(p->mu_)`) holds on the object the pointer
    pointed at: assigning the pointer ends it for the members reached
    through it, and a pointer whose address is taken or that is bound to a
    reference anywhere in the function (`std::swap(p, q)`) is not followed
    to its lock (`lock-held`).
19. **The table (§1)** has two more clauses: `makes(...)` on a container
    row names the members that build an element from their arguments, and
    `function NAME : fresh;` names a function whose result shares its
    object with no other handle. `unsetenv`, `putenv`, `gethostbyaddr` and
    `getservbyname` are `unshared` like their siblings; a C function the
    table has no row for is not judged, as in RFC 0044.
20. **What is stored under a lock is checked wherever it is stored (§8).**
    The rule looked at a call on the locked member itself with an erased
    argument, and missed `entries_.push_back(Entry{1, std::move(f)})`,
    `named_[key] = f`, an assignment through a reference, an iterator or a
    member of the member, `std::swap`, a constructor's initializer, and a
    `std::shared_ptr<int>` put in a `std::any`. A member a lock guards whose
    type is sendable but for what it erases (a struct, a container, a
    `std::any`) now holds only values _made from what may be sent_, however
    the store reaches it: a `WEAVEC_SENDS` parameter, a lambda whose
    captures are sendable copies, what a lock already guards, parts that
    are each one of these, and a local or parameter that on every path
    holds only such (a second assignment is seen, also at a `WEAVEC_SENDS`
    argument and a thread start). A predicate that is called with the
    elements is not stored; the body of one that takes an element it can
    change is checked as the function's own code. A callable of a template
    that is called with the member itself (`f(tasks_)`) is refused if its
    captures could not be sent, and so is an argument beside the member of
    a function of the program that may change it. What such a function
    makes itself and stores through its parameter is not followed.
21. **`WEAVEC_SENDS` on a value that holds a callable (§8).** The parameter
    may be of any type that hides what it holds and is sendable otherwise
    (`Entry WEAVEC_SENDS entry`), not only of an erased class.
22. **A thread member that is given no `this` (§7).** The conditions on the
    class of a thread or future member (declared last, not copied, shareable)
    hold where what the thread runs reaches `*this`: a capture of `this` or
    of a member by reference, `this` or a reference to a member as an
    argument. `done_ = std::async(std::launch::async, [port] { … })` asks
    nothing of the class.
23. **A `const` global of views (§4).** One whose value is made when the
    program starts was refused if it held a view (`const std::vector<Case>`
    of a struct with two `std::string_view`s), and the note said to make it
    `const`. It is immutable if everything it reaches is but for views that
    only read, and its initializer makes them only from literals and other
    globals: it names no local, no `thread_local`, makes no view of a
    temporary (a conversion, a constructor or a braced member given one it
    does not copy), and calls only functions and constructors whose bodies
    the unit has and that do the same. For one that is not, the note names
    the member (a view, a `mutable` one) and what to do with it.
24. **Access through `std::get` (§2, D4).** What `std::get(v)` or
    `std::get_if(&v)` returns is read through a `const` path if what is done
    with it only reads. The rule looked at the parameter alone, which is not
    `const` for an object behind a `std::unique_ptr`. `std::get_if` ends no
    borrow, as `std::get` does not.
25. **Recursive locks (§6).** `std::recursive_mutex` and
    `std::recursive_timed_mutex` are locks (`lock, reenters` in the table).
    A thread that holds one can lock it again, where a second lock of a
    `std::mutex` never returns: a callback of the program, called under the
    lock, may change the members it guards through another
    `std::shared_ptr` to the object. So a call that runs the program's code
    ends the borrows into what a recursive lock guards, as it does those into
    a global (RFC 0053 §7). Copy what is needed before the call, loop by
    index, or use a `std::mutex`.
26. **What a thread leaves behind (§4, §5).** A `thread_local` ends with its
    thread, and what the thread stored in a local lent to it, or returned to
    a `std::future`, is read afterwards. So a borrow of one is stored only in
    a local of the function: not in a member, a parameter or a variable a
    lambda captured. A function returns one only as a reference or a pointer
    that is not `const`, to the whole object, of a type that is not safe to
    share, and only if it takes no reference or view and is no member
    function (`std::mt19937 &engine()`). That type is the mark its callers
    read: no global but a `thread_local` can be of it (`thread-share`), so
    what such a call returns is followed as a `thread_local` too, and a
    thread does not return it. A view, a `const` reference or a struct of one
    says nothing of the kind, and is an error (`escape`): return a copy.

    The initializer of a global, of a static member and of a member is
    checked as code (the rules on expressions, the dataflow and the lambdas
    in it), and what a `thread_local` or a member points into when it is made
    does not end before it. A `const` global of views was held to
    `frozenViews` already.
27. **Classes derived from what a pointer names (§2).** A
    `std::shared_ptr<const Shape>` may own an object of a class derived from
    `Shape`, whose `const` functions fill a `mutable` cache. So what a
    pointer, a reference or a smart pointer to a class with virtual
    functions names is frozen, shareable or sendable if the class is and
    every class the unit derives from it is; a `final` class is judged
    alone, as an object held by value is. The error names the derived class.
    The other choices were to ask that the class be `final`, which rejects
    every interface, and to judge the class alone, which is a data race. A
    unit sees only the classes its own files and headers declare: one
    derived in another source file, whose object crosses to a unit that
    starts threads as a pointer to the base, is not found. A comparison at
    the link (RFC 0051 §5) could find it, and is future work.
28. **A lock taken twice (§6).** `lock-held` rejects a guard on a lock a
    guard of the function already holds, and a call, on the object whose
    lock is held, of a member function that takes the lock itself or
    through others it calls on `*this`, where the file has their bodies:
    the thread would wait for itself (amendment 25's recursive locks do not
    count). The note for a member used without a
    lock now names the other fix, the guard taken by reference; following
    it to the letter in a helper made that deadlock.
29. **Lambdas a local names (§6).** One runs with the guards held at every
    place it is called or passed to be called; each mention of the local
    must be one of those (a copy, a capture, an object made from it, a
    thread start is not), or its body holds none.
30. **Lambdas written under a guard (§6)** inherited it wherever they went
    afterwards: a `std::function` made of one, or a class that keeps one,
    ran it once the lock was released, and a thread was given one. Such a
    lambda, if it uses what a lock guards, now holds a borrow taken under
    the guard, which what keeps the lambda holds too (`stale-borrow`,
    `escape`), and which does not cross to a thread (`thread-share`).
    Nor does a reference to a locked member.
31. **Two members under one guard (§6).** A borrow of a locked member points
    into the guard too, so that the end of the lock ends it; a change of one
    member ended the borrows into the others that way.
32. **`const` paths (§2, D4).** What an owner reached through a `const` path
    points to may be written if it is shareable: a `const
    std::unique_ptr<Store>` whose `Store` locks its members. A
    `std::future<T>` and a `std::shared_future<T>` are frozen if `T` is: a
    `const` one is waited for, or read.
33. **Guards that lock later (§5).** `std::unique_lock lock(m,
    std::defer_lock)` was `not-modeled`. The table marks the tag `deferred`:
    the guard is known and holds nothing until its `lock()`, or a
    `std::lock` (the row clause `locks`) it is given to with others, and
    what was taken under it ends where it is released, as before. The tags
    whose guard may or may not hold the lock (`std::try_to_lock`,
    `std::adopt_lock`) and a guard made from another stay `not-modeled`.
    Test `test/Safe/cxx-defer-lock.cpp`.
34. **The fix for a callable another thread runs (§8).** The error on a
    `std::function` stored in a class that locks its members named
    `WEAVEC_SENDS` and wrote nothing. Where what is stored is the function's
    own parameter, taken by value, `weavec fix` writes it on every
    declaration: certain, since the parameter is stored whatever callers
    give. Test `test/Safe/fix-sends.cpp`.
35. **Tables of callables (§2, §4).** A `const` table of commands was
    `thread-share`, as a `std::function` may hold anything. It is frozen when
    each callable is written in the global's own initializer as a function, or
    as a lambda that is not `mutable` and whose captures are frozen: no other
    code gives it one, and calls of these on several threads change nothing
    the table holds. A functor of the program, a callable from elsewhere (a
    parameter, another function's result) and a table that a constructor of
    the program fills are not read. What a body changes is checked where it is
    written. Test `test/Safe/cxx-callable-tables.cpp`.
36. **The future of a task a smart pointer owns (amendment 8).**
    `task->get_future()` holds what the task captured, as `task.get_future()`
    does, and no place in the pointer: a function may return the future of a
    task it made with `std::make_unique`. Test `test/Safe/cxx-futures.cpp`.
37. **Guards that may hold their lock (§5, amendment 33).** A guard made with
    `std::try_to_lock` or with a time to wait, and `try_lock()`,
    `try_lock_for()` and `try_lock_until()`, were `not-modeled`. Such a guard
    holds nothing until a branch says that it does: on the way a condition is
    true, or its negation false, for `if (lock)`, `lock.owns_lock()` and the
    three functions themselves, also as an operand of `&&`, `||` and `?:` and
    in a loop's condition. A use elsewhere is `lock-held`, whose note names the
    guard and the test. The table marks the tags and the times `deferred`, and
    the functions `holds(…)`. Only the condition itself counts: a `bool` that
    keeps the answer does not, since the guard may be released before it is
    looked at. `std::adopt_lock` and a guard made from another stay
    `not-modeled`. (`test/Safe/cxx-try-lock.cpp`)
38. **What a shareable class is asked (§6).** Whether a class that locks its
    members is shareable depended on what else the unit did with them: the
    pairs of a `std::map` member, which nothing had made yet, were an unknown
    type, and `e->run()` through a `std::shared_ptr` was `owner-path`. A
    library template that has not been made, and whose members each have the
    type of an argument, or that is an owner, is judged by its arguments. A
    class that derives from `std::enable_shared_from_this` was asked to be
    sendable as that base's argument, which a class with a callable in a locked
    member is not; it is asked for itself alone.
    (`test/Safe/cxx-shared-members.cpp`)
39. **Copies of references are sent (§8).** `[s]` of a `const std::string &s`
    copies the string, and the closure handed to a `WEAVEC_SENDS` parameter was
    said to hold a borrow. What is asked is the type of the copy. The notes help
    with what is left: a member that only constructors set needs no lock when it
    is `const` (`ThreadPool *const pool_`), and a shared object with a reference
    member, which is a borrow, may keep a pointer instead.
    (`test/Safe/cxx-sent-copies.cpp`)
40. **An object that locks its members, through a `const` path (§2, D4).**
    Amendment 32 let `const std::unique_ptr<Slot[]> slots_` be written through
    where a `Slot` locks its members, and RFC 0044's `owner-path` still
    rejected `slots_[i].set(std::move(text))` in a `const` member function when
    what the slot guards is an owner. That rule keeps the borrows that a caller
    took by a `const` accessor, and none points past the lock into a class that
    locks its members (§6), so it does not ask about one, as it already did not
    where the object is reached through a `std::shared_ptr`. Only a call of the
    object's own member functions is meant; the pointer to it, and what stands
    beside it, are the holder's. Test: `test/Safe/cxx-locked-const.cpp`.
41. **Containers of what may be shared (§2).** A `mutable
    std::vector<std::atomic<int>>` behind a `std::shared_ptr<const Run>` was
    told to be `const`, a `std::atomic`, or to be shared through the very
    `std::shared_ptr<const Run>` it was. It is rightly not shareable: a `const`
    function may clear the vector. The note says so, and names what is
    accepted, a `const std::unique_ptr<std::atomic<int>[]>`. A `mutable` member
    of an object that is shared as `const` is called that, and the note no
    longer asks for the `const` that is there. A `std::array` has nothing but
    its elements, so it is shareable if they are, as a built-in array is. Test:
    `test/Safe/cxx-thread-elements.cpp`.
42. **What the table says of a call (§10, §9).** A `const` member function may
    give a pointer it reads from a member to a parameter that the table says is
    only read (`std::ferror(file_.get())`); one that is written is an error as
    before. And a function that is not for a program with threads may name its
    own replacement, `unshared(std::locale::global)` of `setlocale`, where the
    note named the reentrant form of another function.
43. **What only a program with one thread may call (§10).** `setlocale`,
    `setenv`, `unsetenv` and `putenv` change what other functions of the C
    library read, and nothing takes their place: the note for `setlocale` named
    `std::locale::global`, which calls it, and for the others a WEAVEC_GUARDED
    function. Nearly every program that calls one does so before it starts a
    thread. Their rows say `alone`, and safe code may call them, in C++ and in C:
    the program asks first whether another thread runs, whoever started it, and
    stops with `use-while-shared` if one does ("'setenv' is called while another
    thread runs"). The runtime counts the threads that `pthread_create` makes,
    on Darwin by its introspection hook; the workers that Darwin makes for
    itself do not count. In C++ a function with state of its own that names no
    replacement (`getpwent`, `crypt`) is asked about too, where it was an error.
    Rust reached the same place from the other side: `std::env::set_var` became
    `unsafe`, for this reason. `dlerror` and `strsignal` keep their state for
    each thread, and `nl_langinfo` reads what only `setlocale` changes: they are
    not `unshared` any more. The note for `strerror` names
    `std::generic_category`, whose `message` returns a `std::string`. Test
    `test/Guards/called-alone.cpp`.
44. **A pointer that the library stores as one to `const` (D4).** In
    `for (const auto &kid : node.kids) stack.emplace_back(kid.get(), depth + 1)`
    the pointer is only read, when `stack` is a
    `std::vector<std::pair<const Node *, int>>`: `emplace_back` takes the
    `Node *` as it comes, which looked like a use that may write. A member
    function or a constructor of a library class now reads such a pointer if
    every pointer to that class among the class's template arguments is to
    `const`, and all of them are scalars, pointers or classes of the library.
    Test `test/Safe/cxx-const-path.cpp`.
45. **A comparison of pointers of two types reads.** `tag.get() == handle`,
    where `handle` is a `void *`, converts the first operand, and the conversion
    had counted as a use that could change the object, so that an immutable
    object behind a `shared_ptr` was said to be changed.
46. **The member that is the reason.** The note of `thread-share` and
    `thread-send` named the member of the class that is shared, though that may
    have a lock of its own, and the reason be a raw pointer in what the lock
    guards. It names the member that is the reason, and the class that it is in
    (`'catalog_' of 'Database' points to 'Storage', ...`). Test
    `test/Safe/cxx-thread-inner-member.cpp`.
47. **A locked object behind an owner (§5).** `store->put(1)`, where `store` is
    a local `std::unique_ptr<Store>` that threads were given by reference and
    `Store` is a locked class, was `thread-lent`: the call is not to a `const`
    function, and the local was taken to change. It is only read; what it owns
    is shareable. So is what a container's element or a member of a local owns,
    also in the thread's own lambda. Resetting, assigning or lending the owner
    itself still changes it. Test `test/Safe/cxx-thread-owned.cpp`.
48. **Constant tables that own what they hold (§4).** (2026-12-27) `static const
    std::map<std::string_view, Content> kinds = {{"code", Code{}}};` was
    `thread-share` when `Content` owns a string, for a `std::string_view` may
    view one: each half of a pair is now read against the argument that it is
    made from. And a table of lambdas that capture nothing was one if a lambda
    calls a function of another file: what its body does is no matter to the
    table if no caller gets a view from it. Test
    `test/Safe/cxx-constant-tables.cpp`.
49. **Classes that other files derive (§2, §3).** (2026-12-27) An object behind
    a `std::shared_ptr<Handler>`, a `std::unique_ptr<Task>` or a reference to a
    class that can be derived from may be of a derived class, and a file sees
    only its own. A derived class with an unguarded member, defined in another
    file, crossed with no error. Each unit now records the classes whose fitness
    its answers rested on (`P`: which class, whether sent, shared or read as
    `const`, and where), and of its own classes those that are not fit (`Q`: the
    class, each class of the program it is derived from, and the member that is
    the cause). The link compares them, and `weavec check` does: `thread-share`
    or `thread-send`, at the place that rests on it, with a note at the member.
    A file is noted only where an object crosses: a question that a rule asks
    for another reason notes nothing. A class of a unit that is not safe is
    recorded by nothing, and is Z-A1's trust, as is one in a library that is
    loaded later.
    Test `test/Driver/threads-derived.cpp`.
50. **A list and its iterators under one lock (§6).** (2026-12-27) A cache by
    order of use has a `std::list` and a map of iterators into it beside one
    `std::mutex`. The map was not sendable, since an iterator leads to what it
    does not own, so the class was not shareable. The iterators of a list or a
    tree of the library that is itself a member the lock guards now count as
    part of what the lock guards, in a member that keeps no other borrow. Three
    rules keep that true. An iterator stored in such a member comes from the
    list beside it, under the lock (`thread-share`, or `escape` for a
    parameter's). One that is read from such a member under a guard ends with
    the guard, as a reference into the member does. And the list keeps its
    elements while such a member exists: moving, exchanging or splicing them
    into another list, and giving the list to a function that may, is
    `lock-held`, for the other list has another lock or none. Iterators of a
    `std::vector` are not taken: they end when it grows.
    Test `test/Safe/cxx-locked-positions.cpp`.
51. **What is the cause (notes).** (2026-12-27) The note of a type that is not
    safe to share named the member of the class that was shared, and told a
    class with a lock to have one. It now follows the type to the member that is
    the cause, through pointers and to a derived class, and says what is wrong
    with it: "'handlers_' leads to 'Handler', from which 'Lambda' is derived,
    and two threads may call 'f_' of 'Lambda' at once". A function that takes a
    lock is not told to share a `weavec::cell`, which is for one thread, but to
    put the value and its mutex in one class. In a constant table (amendment 48)
    a `std::function` made from a lambda that captures nothing leaves nothing
    that threads could change, whatever its parameters are.
    Tests `test/Safe/cxx-thread-reasons.cpp`, `cxx-constant-lambdas.cpp`.
52. **What a task captured.** A `std::packaged_task` or a `std::function` that a
    pool's template makes from a lambda it was given was refused with advice
    about the task. The note now names the lambda's capture that may not be
    sent, and a member that is a container of callables is named as one, `const`
    or not. A capture that is a `std::shared_ptr` to a class that is safe to
    share is sent as the pointer is (amendment 50), whatever the lambda is given
    to. Test: `test/Safe/cxx-thread-reasons.cpp`.
53. **Reads that could change.** (2026-12-28) A `const` use of a member under a
    shared lock is an error if the member leads to an object of a derived class
    that is not safe to share, because a `const` owner of the base gives access
    that is not `const` (amendment 49). The error said that the member "is
    changed under a shared lock". It now says what is read, which derived class
    it could change, and what helps: to own a `const` base, a lock in the
    derived class, or an exclusive guard. The note for a thread member in a
    class with no lock, whose size a function asks for, says to keep the answer
    in a `const` member. And a cast to a derived class is looked through where
    the rules ask whether an object is only read: `static_cast<Derived
    &>(*all[0]).name.size()` is a read, and a change after such a cast is one.
    Tests `test/Safe/cxx-const-owner-casts.cpp`, `cxx-shared-lock-reads.cpp`.
54. **What is copied out of a `const` object.** `std::pair(a->n, a->id)`, where
    `a` is a `const std::unique_ptr<Node> &`, takes the numbers by `U &&`, a
    reference through which they could be written, and was `owner-path`; so was
    `std::tie(a->n, a->id) < std::tie(b->n, b->id)`, how two objects are
    compared. What the library makes of what it is given (a constructor, a
    function that `makes`, a member function that `takes`) holds a copy, unless
    a type in it is a reference, a callable or a class of the program whose
    constructor takes one that is not to `const`. A tuple of references that is
    only compared changes nothing. Test `test/Safe/cxx-copied-from-const.cpp`.
55. **A lock behind an owner.** §6 lets a locked member be reached through
    `this` or a variable, and nothing else, so that `std::lock_guard
    l(core_->mutex); core_->made++;`, with `core_` a `std::shared_ptr<Core>`,
    was `lock-held` at every use: how most concurrent classes in C++ are
    written. `o` may now be a path: from `this` or a variable, by members and by
    what a class that is `nullable` in the table holds (`std::unique_ptr`,
    `std::shared_ptr`, `std::optional`). A plain pointer on the way must be
    `const`. A guard and a use are of one object if their paths are the same.
    Three things follow. A guard made through an owner is a borrow of what the
    owner has (`declareGuard`): an assignment, a `reset`, a `swap`, a move or a
    call that changes the owner ends it, nothing it guarded may be used from
    there on, and its own end, which would unlock a mutex that may be gone, is
    `stale-borrow`. A lambda inherits a guard with that borrow, unless it holds
    a copy of the owner that may be older. And what is reached through a locked
    member is not "reached through a `std::shared_ptr`" (RFC 0047 §5.2): who
    holds the lock changes it, by a reference or in a loop too. A `Core &c =
    *core_;` needs no path, but gained the last of these as well. Two owners may
    have one object whose `std::recursive_mutex` a thread locks twice: a second
    guard by another path ends the borrows taken under the first (amendment 25
    says it of calls). A lambda that captures a `std::shared_ptr` by copy, and
    changes what it owns, now ends the borrows into that. Test
    `test/Safe/cxx-lock-owners.cpp`.
56. **What the caller has is lent too.** §5 lends locals alone, because only a
    function's own locals can be kept off. So `double sum(const
    std::vector<double> &values)` could not start the threads that it waits for,
    which is what `std::thread::scope` is for in Rust and how most parallel C++
    is written; the way out was to copy the data. A function has what a
    reference, a pointer or a view parameter names, and `*this`, until it
    returns: its caller waits. A thread object that is a local (or a temporary)
    ends before that, by §5's own rules, and so may be lent them. Everything
    else (a thread object in a member, one that is returned or given away, a
    coroutine, a lambda) stays `thread-share`.

    A function cannot see which of its parameters are one object. X-A2 takes
    them for apart because `call-alias` holds callers to it, but that rule lets
    a caller pass a number beside the object it is in, or two spans of numbers
    (no block can end, so nothing dangles). It could be a race. So while
    something of the caller's is lent, a use of another parameter, of `*this` or
    of a borrow of either is `thread-lent` where one side writes and their types
    may meet in a way that `call-alias` allows (`mayMeet`: what is written, or
    read, can be in the other, and holds no container). A callable that the
    function was given may change anything, and is not called. Of `*this`, a
    lambda lends the members it names; if it uses `this` otherwise (a call of a
    member function), all of the object, and only to read it. That a
    `thread_local` which a caller passes is not changed by a function that this
    one calls is X-A2, as it is without threads.

    A container of `std::future`s holds what its elements hold, as one of
    threads does (`holdsRun`); it was "kept where the rules stop following it".
    A result that `share()` was called on is lent until the end of the function,
    since a copy may wait elsewhere.

    What is lent is the object and what it owns, and no more. A
    `std::shared_ptr` inside it leads to what others may change, so what a
    thread uses of a lent object may hold none whose object is not safe to share
    (`sharesUnsent`), and none that its type hides: a callable's captures, a
    derived class's members. A view, a pointer or a callable that the thread's
    lambda captured by reference lends what it leads to; a callable must be one
    that may be sent. A loop that starts threads and is run again while they
    live has lent the same elements twice. A `std::jthread &` names a thread
    and is not its holder, so that its end ends no loan. Tests
    `test/Safe/cxx-thread-parameters.cpp`, `cxx-thread-lent.cpp`.
57. **Threads may each have a part of one array.** Question 4 of *Unresolved
    questions* was left open, and only `v[i]` of a loop's own `i` was known to
    be one thread's (amendment 4). To cut an array in two, or in blocks, is the
    first thing that a parallel program does, and Rust has `split_at_mut` and
    `chunks_mut` for it. Two views of one array are now known to share no
    element where this can be read from how they were made
    (`lib/Frontend/SafeParts.cpp`):

    - `v.first(n)` and `v.subspan(n)`, or `subspan(n, m)`, with one `n`: the
      same constant, or the same local that nothing changes;
    - `v.subspan(i * size, size)` in different turns of a loop that counts `i`
      by one, `size` being what no turn changes, where the length is `size`,
      the least of it and what is left, or what is left in the last turn alone.
      The product is one of 64 bits: one of 32 bits comes back to an offset;
    - the parts that `<weavec/parts.h>` makes: `weavec::split_at(v, n)`,
      `weavec::chunks(v, size)` in a range-based `for`, and
      `weavec::chunk(v, i, size)` by its index.

    The header is plain C++20, returns `std::span`s, and is in the library table
    by three clauses (`halves`, `parts`, `part`); `heads` and `tails` name the
    two member functions of `std::span`, and `least` is `std::min`. A part that
    is cut again is within the first one. A thread that has a part lends that
    part: another part of the same cut may go to another thread or be used by
    the function, and the whole array may not, except to cut it (`chunk` reads
    no element) and to ask for its size.

    Nothing is trusted of elements that lead elsewhere: two spans in an array of
    spans may be of one array, so parts of such an array are lent as the whole
    is. What these forms do not say stays `thread-lent`: iterators
    (`v.begin() + half`), a `rest = rest.subspan(n)` that is cut in a loop, and
    numbers such as `begin` and `end` with `out[k]` in the thread. The error's
    note names `weavec::chunk` and `weavec::split_at`. An iterator that steps
    out of its part into the next one is still in the array, and the rules do
    not see it. An `i * size` of 64 bits comes back to an offset only after more
    turns than a program can run.

    Of an array that is lent, or of a member that is an array, a `const` member
    function of the object reads the members that its body names, and those it
    calls (`membersRead`). Tests `test/Safe/cxx-thread-array-parts.cpp`,
    `test/Guards/array-parts.cpp`,
    `LibrarySpecTest.ClassRowsNameThreadsAndLocks`.
58. **A local with a lock, while no thread has it.** `struct { std::mutex mutex;
    std::map<...> total; } shared;` needs no lock before the first thread is
    given it, nor after the last one was joined: `return
    std::move(shared.total);`. The function has to use the object only by its
    members, and to capture it by reference, which is how a thread gets it. A
    lend that is marked `locked` says which thread objects have it, and is given
    up as any lend is, by a join or the end of the thread object. What was
    borrowed from it with no lock ends where a thread is given it.

    The note for a local that several threads change now sees a `std::mutex`
    among the locals and says to put the two in one struct.

    Three starts of threads were not seen, and the code after them could race:
    `t = std::thread(work)`, whose lends the assignment dropped again;
    `std::make_unique<std::thread>(work)` and other objects of the library that
    are made with a thread in them; and a pointer to a local that itself refers
    to something (`std::jthread t(&Job::run, &job)`, `job` with an `int &`).
    They lend as the others do.

    Tests: `test/Safe/cxx-thread-lock-alone.cpp`,
    `test/Safe/cxx-thread-starts.cpp`.
59. **A thread that uses its object goes nowhere (§7).** (2026-12-29) §7 asks
    that a thread member that uses `this` be joined before the object ends, and
    looked at where it is started. Under the class's lock it could then be
    returned (`return std::exchange(thread_, {});`), stored in another object,
    or detached, and outlive the object it uses; and a thread started with
    `[this]` could be stored in a parameter (`out = std::thread([this] { …
    });`). A thread, a container of threads or a future that is kept in a member
    of a class that starts one with `this` (or of which the unit does not have
    every function) is now a borrow of the object: it can be moved to a local,
    and joined there, or to a member of the same object, which §7 then asks
    about, and is `escape` anywhere else. A swap of two such is read the same
    way.

    A lambda that takes the lock itself, written while the function holds it
    (`thread_ = std::thread([this] { std::lock_guard lock(mutex_); … });`), no
    longer borrows what the lock guards. And in a lambda, `this` is the object
    of the function that it is written in: a thread that one starts was said to
    share the lambda. Test: `test/Safe/cxx-threads-of-this.cpp`.
60. **What a thread changes, its start changes (§5).** (2026-12-29) `const int
    &first = v[0]; { std::jthread t([&v] { v.push_back(1); }); } return first;`
    was accepted: a call of the lambda ends `first`, and the start of a thread
    that calls it did not. It does now, where the thread starts: for a lambda
    what its body changes, for `std::ref(v)`, a pointer or a view what it may
    change through that, and for `(&Pool::run, this)` what the body of `run`
    changes. A member function whose thread changes the object, or a function
    that starts one for what it was given, tells its callers so as for a change
    of its own, and `call-alias` counts it (`par(v, v)`, whose thread pushes to
    its first parameter while the function reads its second). Test:
    `test/Safe/cxx-thread-ends-borrows.cpp`.
61. **A thread for each element of a range (§5).** (2026-12-29) `for (Item &item
    : items) threads.emplace_back([&item] { compute(item); });` is how a range
    is worked on by threads, and was `thread-lent` at the second turn; only
    `[&items, i]` was accepted. The loan now says which variable names the
    element that was lent: that of a range-based `for` over a container, an
    array or a span, whose turns each name another element, or a reference that
    is `items[i]` at the loop's counter. While such a loan lasts, the loop may
    step, `items.size()` may be asked, and the variable may be used once it
    names another element: `item.reset(); threads.emplace_back([&item] { … });`,
    but not `item` after the start in the same turn, nor `items[0]`. A part of
    the element (`auto &data = item.data;`), a pointer to it that is `const`,
    `std::ref(item)` and the names of `auto &[key, value]` are the same. Loops
    may nest (`for (auto &row : rows) for (auto &cell : row)`): a row that the
    outer loop left shares nothing with the next. The loan is of all the
    elements again where a loop starts over what it went through before. Not for
    a range that the program or an adaptor makes, which may give one element
    twice, nor for elements that are pointers. Test:
    `test/Safe/cxx-thread-each-element.cpp`.
62. **Callables that a template gives its threads (§5).** (2026-12-30)
    `parallel_map(items, f)` and `parallel_for(n, body)` are the first helpers a
    program with threads writes, and none compiled: a callable parameter "may
    change" whatever else the function was given, so a loop that starts a thread
    for each element and gives each `f` was `thread-lent`, for a lambda with no
    captures too. In an instance of a template the type of `f` is the closure of
    a lambda that the unit has. That lambda is now read. If it holds only values
    of its own, it is no borrow of anything. If its body changes nothing that it
    captured by reference or by a pointer to `const`, and what it captured is
    frozen, or safe to share (an atomic, a struct with its lock), any number of
    threads may call it at once. If it may change something, the error is where
    the lambda captured that, in the caller, once for each such lambda, and its
    note says where the thread starts: _the lambda may change 'total' while
    other threads of 'parallel_for' run_.

    One question the instance cannot answer: whether what the lambda reads is
    what a thread changes, as in `for_each(v, [&v](Item &item) { item.n =
    v.size(); })`. If the types allow it, the instance records that the two
    arguments have to be apart. Each call records what its lambda shares with
    the others, and which of its own parameters it passes on. The two are joined
    when the unit was checked, and the error is at the capture. A call that
    gives another vector of the same type is accepted.

    Two lambdas that a function may run at the same time, as `parallel_invoke(f,
    g)` does, are asked for in the same way: they may share what neither
    changes. So is a lambda beside an object that the threads only read, if the
    lambda changes something: the caller must not have given it that object. One
    that the function takes by value holds what the caller captured, as one that
    it takes by reference does.

    What this does not do: an index that such a function gives its lambda says
    nothing about the threads, so `parallel_for(n, [&v](std::size_t i) { v[i] =
    0; })` stays an error; let the function go over the elements, `for_each(v,
    [](int &x) { x = 0; })`. Tests: `test/Safe/cxx-thread-callables.cpp`,
    `cxx-thread-callables-change.cpp`, `cxx-thread-callables-two.cpp`.
63. **Cuts at a computed place (§5).** (2026-12-30) Two parts of one array are
    apart when they are cut at one number, which had to be a constant, a
    variable that stays as it is, or a sum or a product of such: a call says
    nothing. So `auto [low, high] = weavec::split_at(v, std::min(n, v.size()));`
    gave two parts that nobody knew to be apart, while the same cut through a
    `const` local did. What one declaration makes, `auto [low, high]` or a pair,
    was cut once, whatever the number is, and its two names are now apart. The
    same holds for `for (auto part : weavec::chunks(v, pick()))`. In the next
    turn of a loop around the declaration it is another cut. Test
    `test/Safe/cxx-thread-parts-once.cpp`.
64. **Elements that are views (§3, §5).** (2026-12-30) `for (std::string_view &w
    : words)` with a thread for each element was an error when the thread stored
    another view in its element: the element was taken for what it refers to.
    Four things are told apart now.

    A thread that stores over elements that own nothing (`std::string_view`,
    `const T *`, numbers) changes those elements and nothing behind them. A view
    that was copied out of an array before is not read by a use of the array. An
    iterator over the parts of an array of `const` is as read-only as the part
    that it gives. And a function without state (`mean`, a lambda that captures
    nothing) meets nothing.

    Elements that are views of what may be changed (`struct Row { std::span<int>
    pixels; }`, `std::reference_wrapper<Node>`, `std::function`) stay an error
    where each thread is given its own, since two of them may refer to one
    object. The error was about the array, which was apart. It says so now:
    _each thread is given another 'Row', and two of them may refer to one
    object, which both threads may change_, and its note names the member and
    the form that works, `weavec::chunks` over the array that is changed.

    A use of a local reference to an element (`SV &w = p[0];`, `w.size()`) while
    a thread changes the array was not seen as one. It is an error now. Test
    `test/Safe/cxx-thread-elements-that-refer.cpp`.
65. **Views that are given by reference (§5).** (2026-12-30) `template <class
    Range> void f(Range &&range)` with a `std::span` has a reference to a view,
    and the parts of it were not known to be apart: somebody may assign the view
    between two cuts. What one declaration cuts out of it (`auto [low, high] =
    weavec::split_at(range, n)`, `for (auto part : weavec::chunks(range, n))`)
    is cut out of one array all the same, as in amendment 63. Test
    `test/Safe/cxx-thread-parts-once.cpp`.
66. **A `std::shared_ptr<const T>` of what was filled here.** (2026-12-30) `auto
    scope = std::make_shared<Scope>(); scope->up = up; return scope;`, in a
    function that returns a `std::shared_ptr<const Scope>`, moves the only
    holder, and is accepted, as `std::move(scope)` was. Given to a call by name,
    it is an error with a fix: `std::move(scope)`, where that is the last use.
    Test `test/Safe/cxx-const-shares.cpp`.
67. **What `std::visit` reads.** (2026-12-30) `std::visit([&](const auto &node)
    { … }, block->node)`, where `block` is reached through a `const` path, only
    reads the variant if each way to call the visitor takes what it is given as
    `const`, or a copy of it. An `overload` of several lambdas is asked for each
    of them. Test: `test/Safe/cxx-visited-const.cpp`.
68. **Two parameters that may meet, by their types.** (2026-12-30) A function
    that gives a thread one parameter by reference and goes on with another asks
    its callers to keep the two apart where one may lead to the other. A scene
    of `std::unique_ptr<Shape>`, which may hold any derived class, was taken to
    lead to everything, so that `render(scene, image)` was `thread-lent`. Where
    the class is polymorphic, it may lead to what the program could have put
    there and sent: an object that is not shareable is in no such class that a
    thread may use (`thread-share` says so). A plain pointer that an object
    keeps, on the other hand, may point into what the other parameter owns
    (`struct Row { const int *at; };` beside the vector), which was not asked
    before. Tests: `test/Safe/cxx-thread-scenes.cpp`,
    `cxx-thread-kept-pointers.cpp`.
69. **An interface whose functions are all `const`.** (2026-12-30) `const
    std::vector<std::unique_ptr<Shape>> &` was refused to threads where `Shape`
    has derived classes that are not known to be safe to share, though `Shape`
    has only `const` functions and each override is one. The base's declaration
    is enough, for all that a `const` function changes is found by the rules of
    each class where it is defined (amendment 49), and nothing reached through
    the base can call another. A downcast, `dynamic_cast` or `static_cast`, does
    call others: it is asked about as if it were a change. Test:
    `test/Safe/cxx-thread-const-interfaces.cpp`.
70. **Lambdas and a local with a lock that no thread has.** (2026-12-31) A local
    `struct { std::mutex mutex; std::map<…> results; } shared;` may be used
    without its lock while no thread has it (amendment 58), but not in a lambda:
    `std::erase_if(next, [&](const auto &n) { return shared.results[n].failed;
    });` after the threads were joined was an error. A lambda that the function
    calls itself, or gives to a function of the library that calls it and keeps
    nothing of it, runs where that stands: it may use the local as the function
    may there. Each place that calls a lambda with a name has to be such a
    place. A template of the program that is given the lambda may run it on
    threads of its own, so that the lock is asked for there; and so is it for a
    lambda that a `std::function` or another object keeps. Test:
    `cxx-thread-lock-lambdas.cpp`.
71. **Projections.** (2027-01-01) `std::ranges::find(parent.children, &child,
    [](const std::unique_ptr<Node> &each) { return each.get(); })` was an
    `owner-path` error in the lambda: it returns a pointer that may change what
    `each` owns, and `each` is `const`. A lambda that is the only callable given
    to an algorithm of the library which only reads returns what the algorithm
    compares and keeps nowhere. With a second callable, which gets what the
    projection returns, it is an error still, as it is for a lambda that is
    given to anything else. Test: `test/Safe/cxx-projections.cpp`.
72. **A thread that is detached.** `std::thread(job).detach()`, of a parameter
    that says `WEAVEC_SENDS` and is taken by value, is no error: what the
    callable captured goes along with the copy, and each caller is asked whether
    it may.
73. **Classes that a file only names.** A class with a hidden state, `class
    Impl; const std::shared_ptr<Impl> impl_;`, could not be shared with a
    thread, and nothing that the program could write said that it may be. Rust
    decides it from the definition, which is in the same crate. Here a file that
    only names a class of the program takes it to be safe to send and to share,
    and records what it relied on. The file that defines the class records what
    of it is not safe, and which member is the reason. The link, and `weavec
    check`, compare the two: an unsafe class is an error there, with a note at
    each of the two places, and so is one that no file WeaveC checked defines. A
    struct that a C header names (`struct sqlite3;`) is not safe to share, as
    before.

    The note for a member that is `const` already no longer advises to make it
    `const`. It names what the member leads to, and the class derived from that,
    if that is the reason.
74. **Helpers that release the lock for a while (§6).** `lock.unlock(); write();
    lock.lock();` was accepted for a guard that is a local (amendment 1), and
    refused for one that the function was given: a program that works under one
    lock, and writes files without it, had to be cut into phases. A member
    function of the class that has the lock may now do so. Its caller takes the
    guard to hold the lock after the call, so that it is an error if the guard
    may hold none where the function returns. An exception may leave it so: in a
    handler of a `try` block in which the guard was given to such a helper, the
    caller holds the lock only after a test or another `lock()`.

    What the caller borrowed under the guard ends at the call, as before. What
    it gives to the call beside the guard did not: `step(lock, items_.front())`,
    of a helper that waits on a condition variable, read an element that another
    thread may have removed meanwhile. This is a `call-alias` error now if the
    helper's body releases the guard or hands it on to what may, and if the body
    is in another file and the guard is not passed by reference to `const`.

## Measured gates

Measured on darwin-arm64 (Homebrew LLVM 23.1, the `dev` preset) on
2026-11-14; after amendments 17 to 19, G1, G2, G3 and H1 were measured
again on 2026-11-15, and only G1's and H1's figures changed. The evidence is in `build/rfc46/` (not committed): `probe/`
(the fifteen programs, `check.sh`), `s0/` (the sixty racy programs, their
fixed twins and the forty correct programs, written by an agent that had
not seen this RFC and confirmed under ThreadSanitizer and AddressSanitizer;
`validate.py`, `check.py`, `check.tsv`, `race-attribution.tsv`), `g5/` (the
two ports), `g6.py`, `tests/` (the drafts of the `test/Safe/` tests).

| Gate | Result |
| --- | --- |
| G1 Tests | **Pass.** `test/Safe/cxx-thread-send.cpp`, `cxx-thread-share.cpp`, `cxx-thread-lent.cpp`, `cxx-lock-held.cpp`, `cxx-thread-member.cpp`, `cxx-sends.cpp`, `cxx-const-path.cpp` and `cxx-globals.cpp` pin 65 errors beside their accepted forms; `test/Driver/safe-cxx-threads.cpp` the ledger, the summary line, the audit and identical objects with the rules off; `LibrarySpecTest` the new rows and clauses; each new rule page has compiled examples, and the guide's nine thread blocks compile. |
| G2 Races stop the compile | **Pass.** All fifteen probes stop with a thread rule or a case this RFC adds (`thread-lent` 7, `thread-share` 3, `thread-send` 1, `lock-held` 1, `escape` 3); none compiles. All sixty of S0's racy programs stop; 47 of them with an error their fixed twin does not get, and the other 13 at the raced object itself (a global, a reference capture handed to a pool, a buffer published by release and acquire, `std::vector<bool>` slots, two bitfields), where the twin's fix keeps a shape the rules reject. |
| G3 Correct programs compile | **Part.** The four correct probes compile. **32 of S0's 40 correct programs (80%) compile unchanged**; the eight rejected: four pools that wait for idle over tasks capturing a local by reference (with `WEAVEC_SENDS` added, which the note names, the pools compile and the callers do not), a release/acquire publication, a `std::function` member its own thread calls, an actor whose members only its thread touches, and a class with two mutexes. Each note names a rewrite. **28 of the 60 fixed twins are rejected (the gate allows 12)**: 12 keep a mutex beside the data in globals or locals rather than in a class; 4 are the pools above; 4 use a member outside the lock (a setting read without it, an accessor after the threads are joined); 2 store a `std::function` without `WEAVEC_SENDS`; 2 publish by release and acquire; and one each a `find` under a shared lock in a member function that is not `const`, `std::vector<bool>` slots, two threads writing two bitfields, and RFC 0044's `index-single` on an array given to `strtok_r`. |
| G4 The oracle | **Pass, by construction.** No racy program compiles. Every program the rules accept (the correct probes, the 32 correct programs, the 32 fixed twins, the G5 port) is ThreadSanitizer-clean in S0's validation and the port's own runs. |
| G5 The loop | **Part.** The same concurrent indexer (a pool, an index queried while it is built, a progress thread): the safe C++ agent needed 2 rounds to a clean build (round 1: `owner-moved` once, `lock-held` three times on a thread member stopped outside the destructor of a class with no lock) and its tests passed on round 2, in 2 min 40 s; the Rust agent built clean on round 1, passed on round 2, in 1 min 22 s. Rounds to passing tests 1.0 times; wall time 1.95 times (the gate asks at most 1.5). Both print `20000 2358844 sae 561 hob 554 vzb 550`; the C++ port's tests run clean under ThreadSanitizer. |
| G6 Nothing at run time | **Pass.** With the rules on and off, 332 object files (the accepted S0 programs and probes, RFC 0044's correct set and both ports, `test/cases`, `test/Guards` and `test/Safe` C++ files, each in both modes) are byte for byte the same; none differs. |
| G7 Build | **Pass.** `-O2 -c` of the `json` port's library 1.012 times, the LRU port's 1.006 times, a correct S0 program 1.006 times; `-fsyntax-only` at most 1.027 times. |
| G8 What was accepted before | **Part.** RFC 0044's sets: 82 of 110 seeded bugs stop (unchanged); 23 fixed twins rejected (21 before) and 85 of 90 correct files compile (86 before), the three new rejections all this RFC's: two write through a `const std::unique_ptr` in `for (const auto &p : owners) p->change()` (D4), one shares an unsynchronized `this` with worker threads that split the work by an atomic index; none is for a global. The LRU and `json` ports compile unchanged. `ctest --preset dev` passes (131 lit tests, the cases, the unit tests). In the Linux container (`weavec-linux:38`, LLVM 23, libstdc++) `ctest --preset ci-release` passes all 49 tests, and every program of S0 and the probes gets the verdict it gets under libc++, but two that do not compile there for a missing `#include <mutex>`: the closures' captures, the threads' decayed arguments and `std::async`'s results look the same to the checker (_Unresolved question_ 11). |
| H1 Hygiene | **Pass at the amended limit.** Library 24,712 of 24,750 lines (amendment 15); the runtime unchanged at 10,583. |
