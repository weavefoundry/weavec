# RFC 0053: Callables and containers by their loans

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-11-21
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Supersedes, for Safe C++,
  [RFC 0052](0052-what-a-call-may-reach.md) §5.1 (what a callable the
  function sees may change), §5.3's reading of a kept callable by its
  captures, D5's "a lambda the function can see", and §6's reading of a
  value built from borrows by the call that builds it. Answers RFC 0052's
  _Unresolved question_ 4 (virtual calls). Adds nothing to Safe C, the
  guards or the runtime.

## Summary

RFC 0052 made Safe C++'s borrows end by default at a call that could reach
them, decided from types. Its gate G4, a fresh adversarial round with the
compiler that implements it, found 71 programs of its own classes that
compile as safe C++ with no error and then write a string into a live
`long` or read another object's bytes. Two thirds share one cause: the
rules follow a callable only when they can find the lambda that made it by
the form of an expression (`lambdaOf`), and read what it changes from that
lambda's body. Every other way to hold a callable is a form the rules do
not name:

- `std::bind`, `std::bind_front`, `std::mem_fn`, a pointer to a member
  function and the object it is called on;
- a lambda in a `std::pair`, `std::optional`, `std::any`, `std::variant`,
  `std::array` or `std::vector`, behind a pointer, through `?:` or an
  identity function, or returned by a factory;
- a functor class of the program;
- a lambda whose body changes a capture through a local reference or
  pointer of its own, or whose init capture holds a view.

The rest is §6 asked of the library: `std::vector<std::reference_wrapper<V>>
{v}`, `std::pair<std::string *, int>` and `std::optional<long *>` are not
views of what they were made from; and of things RFC 0052 left aside: a
view behind a base class, a `thread_local` global, a `mutable` member, a
destructor declared `= default`.

This is the shape of the list RFC 0052 set out to replace, one level down.
This RFC removes the list for callables and containers the way RFC 0052
removed it for calls:

- **A callable is a view, and its call reaches what it holds (D1).** Any
  object of a callable type (a lambda, the library's erased callables and
  binders, a class of the program with an `operator()`, a pointer to a
  member function with its object) has loans like any view. A call of it,
  or a call it is passed to, ends the borrows into what its loans reach.
  Reading a lambda's body only narrows that: a capture every use of which
  is provably a read ends nothing.
- **The library's containers of views are views (D4).** A container,
  optional, pair, tuple, array, variant or smart pointer whose elements are
  views or pointers is a view of what it is made from, however it is made.
- **What a call cannot see is assumed to reach** what it could: a virtual
  function that is not final reaches what its object's loans reach (D5); a
  call of a function of the program reaches every mutable global (D6);
  `mutable` makes `const` shallow (D7).

Nothing changes at run time.

## Motivation

### The round (RFC 0052's G4)

Two agents, briefed as RFC 0052's round was and told what it closes, wrote
225 probes against the compiler of RFC 0052 (`build/rfc52/tc`). Every hole
below was rerun (`build/rfc52/g4/lifetimes/run-holes.sh`,
`build/rfc52/g4/types/run-holes.sh`): each compiles under `-fweavec-safe`
with no error, every function safe, and prints an impossible value in the
fast and the checked build with no `weavec:` report.

| Class | Holes | Examples |
| --- | ---: | --- |
| A callable the rules do not find | 27 | `std::bind(set, std::ref(v))`; `pr.first()` of `std::pair<L, int>`; `(*fp)()`; `(m.*pm)()`; `auto f = mk(v); f();`; `std::visit(Vis{v}, w)` |
| A callable passed beside what it changes (`call-alias`) | 7 | `run(v, mk(v))`; `run(v, [r = std::ref(v)] { … })`; `run(v, std::bind_front(&M::flip, m))` |
| A kept callable that is not a lambda (D6) | 6 | `b.f = std::bind(set, std::ref(v))`; `cb = std::bind_front(&C::flip, this)`; a functor holding `V &` kept in a `std::function` |
| A change the body makes through its own alias | 3 | `[&v] { V &r = v; r = K; }` |
| A binder of a local's address, returned or kept | 3 | `return std::bind_front(&L::set, &l);` |
| A library container of views, made from braces | 7 | `std::vector<std::reference_wrapper<V>> rs{v}; rs[0].get() = K;` |
| A value of the library holding a pointer, returned | 3 | `std::pair<std::string *, int> g(V &)` |
| A view's result, through a member or a callable | 4 | `struct P { V *p; std::string &s() const; }`; `std::function<std::string &()>` |
| `lifetimebound` on the wrong parameter, not checked | 1 | `pick(V &a [[clang::lifetimebound]], V &b) { return get(b); }` |
| A view behind a base, or a polymorphic owner | 3 | `go(Base &b) { b.run(); }` with `D : Base { V &v; }`; `std::unique_ptr<Base>` |
| A global or a `thread_local` | 4 | `thread_local V g`; `flip() { g = K; }`; `V &get() { thread_local V v; return v; }` |
| `mutable` | 2 | `struct Box { mutable V v; }; f(const Box &b) { b.v = K; }` |
| `~T() = default` taken for an owner | 1 | `struct Own { long *p; ~Own() = default; }; return Own{&x};` |

The lifetimes agent also found 19 programs the rules accept that the
checked build stops at run time (`vector<long *>{&x}` returned, an
aliasing `shared_ptr` stored past its local). RFC 0052's _Soundness_
claims them; D4 rejects them at compile time.

One more hole is not of these classes: `std::as_writable_bytes` of a span
of `std::string` writes bytes over a string's pointer, which RFC 0052's _No
object in bytes_ assumes `pointer-bytes` rejects. It belongs with RFC 0051's
and PR 78's rules over bytes and is not this RFC's.

### Why patching is the wrong fix, again

RFC 0052 found the lambda a call runs by following an expression back:
through casts, temporaries, a one-argument construction, a local's
initializer. Each hole above is a step that walk does not take. Adding
`std::pair::first`, `std::bind`'s result type, `?:`, `std::any_cast` and
the rest would be a list of the ways to hold a callable, and the next round
would find the next one, as RFC 0052's round found the 25th call.

The flow already has the general answer. A callable that captured `v` by
reference is a view of `v`: RFC 0044 made lambdas view classes, and the
flow follows their loans through every copy, member, element, pointer and
result as it follows a `std::string_view`'s. What RFC 0052 read from the
lambda's body (which captures it changes) is a narrowing of that answer,
not the answer. Taken the other way round, a callable the function cannot
read is no longer a callable the rules miss: it is a view whose call
reaches what it points to, as RFC 0052 §4.1 already says of a view of the
program's class.

### What it costs, and what S0 measures first

The default is stricter than RFC 0052's where the body cannot be read, and
where it can, a capture the body only reads must be proven so. RFC 0052's
prototype measured the strictest form once: when every call of a callable
the function could not see ended every borrow of what is not the
function's own local, it gave 16 errors in 157 correct files (4 of them
the design, loops over stored callbacks). This RFC's default is narrower
than that (what the callable's loans reach, not everything foreign; lent
and kept callables stay as RFC 0052 has them), and RFC 0052's G2 left
little room: 1.84 new errors per thousand safe functions against D8's 2.
S0 measures both forms of D1 (with and without the narrowing) on the same
corpus before anything else is built, and returns to the owner if D8's
limit is exceeded.

### Measured: S0 (`build/rfc53/s0/`)

A prototype of §1 to §8 on RFC 0052's branch (`prototype.diff`, 435 lines
in `SafeCxxFlow.cpp` and `SafeCxxKinds.h`), each decision behind a switch,
measured against RFC 0052's compiler (`build/rfc52/tc`) on RFC 0052's G2
corpus (`measure.py`: 10,413 safe functions in the RFC 0044 and RFC 0046
files, interp and kv made safe, tinyxml2, yaml-cpp, the json port, libzmq's
and nng's conversions) and on the 71 holes and 19 programs the checked
build stops (`holes.sh`, 90 programs).

| Decisions | New errors | Per thousand | Programs rejected (of 90) |
| --- | ---: | ---: | ---: |
| RFC 0052 | — | — | 0 |
| D1 (narrowed) and D2 | 0 | 0.00 | 62 |
| D1 without the narrowing, and D2 | 16 | 1.54 | 62 |
| D1 to D7, as drafted | 247 | 23.72 | 72 |
| … without D4 | 155 | 14.89 | 70 |
| … without D5 | 161 | 15.46 | 71 |
| … without D7 | 102 | 9.80 | 70 |
| … without D3, or without D6 | 247 | 23.72 | 70, 69 |
| D1, D2, D3, D6, D7 read at the caller | 2 | 0.19 | 69 |
| … and D4 | 18 | 1.73 | 71 |
| … and D5 as §6 now has it | 18 | 1.73 | 72 |

So:

- **The narrowing (Unresolved question 1) buys 16 errors and no hole.**
  Without it, every lambda that captures `this` is taken to change all of
  `*this`, and RFC 0046's thread pools pass one beside a member (16
  `call-alias`); with it, a body that names members changes those members,
  as RFC 0052 amendment 4 reads it. Keep it.
- **D1, D2, D3 and D6 cost nothing** on this corpus and reject 67 of the
  90 programs between them. A callable read by its loans is the default
  the code was already written to: none of the corpus's lambdas, binders or
  `std::function`s holds a borrow across a call of it that the call could
  change.
- **D7 as drafted cost 145 errors**, all `owner-path` in tinyxml2's and
  yaml-cpp's own `const` member functions over their `mutable` caches,
  because the prototype read `mutable` into what a `const` member function
  of the class itself may do. Read only at the caller (a `const` call on an
  object with `mutable` owners ends the caller's borrows into it, and asks
  nothing of the class), it costs 2 (tinyxml2, `owner-path` in a derived
  class calling its base's `const` function) and closes the 2 `mutable`
  holes. §7 is amended to say so.
- **D4 costs 16** for 2 more programs: 5 `escape`s of a local's address
  kept in a container of pointers (libzmq's timer map, whose entries hold
  a `void *`, which reaches everything), and borrows of kv's `Executor`
  through a container of views. It fits D8 with D1 to D3, D6 and D7
  (1.73), with little room.
- **D5 as drafted cost 86 for one program.** Taking every polymorphic
  class to hold a borrow made every `std::unique_ptr<Expr>` a parser
  returns a view of the parser (interp's 80), and every virtual call a
  barrier (RFC 0044's shapes). §6 now has the narrower form: a polymorphic
  object holds the loans of what it was made from and none by default.
  Its first prototype still cost 52 (a member function's result taken to
  borrow its object whatever its type, a polymorphic argument taken to
  reach what its container points to, a socket's member calls taken to
  store their pointers); with those read as §6 says, it costs nothing
  (18 with every decision, as without D5) and rejects one more program, a
  view behind a base passed to a function. It does not reject a view
  returned as a `std::unique_ptr<Base>` by a function, which the caller
  cannot see (_Unresolved question_ 3).

The 18 programs every decision, D5 as §6 has it, still accepts are 2 of
D5's (a `unique_ptr<Base>` and a `unique_ptr` of a view, returned by a
function), 13
of D4's form the prototype does not reach yet (a `std::array` or
`std::optional` of reference wrappers made from braces, `vector<long *>{&x}`
returned, a pointer member assigned past its local's scope, an aliasing
`shared_ptr` stored, an out parameter of `optional<reference_wrapper>`,
`pair`, `vector` and `optional` of pointers returned), a lambda in a
`std::array`, a lambda reached through a pointer passed beside what it
changes, and a function's `static` returned by reference (D6).

RFC 0052's own G2 left 20 new errors against main; with D1 to D4, D6 and
D7 the two RFCs together give 38 in 10,413 functions against main (3.6
per thousand), which D8 as written does not limit, since each RFC is
measured against the one before.

## Soundness

### What is guaranteed that was not

(X3) _No stale borrow_ holds for every callable a safe C++ function holds,
not only for lambdas it wrote: a safe function does not use a borrow after
a call of a callable value, or a call that value is passed to, whose loans
reach the borrow's owner, unless every use the callable can make of that
owner is a read. It does not keep a callable whose loans reach anything but
owners, and does not pass one beside what its loans reach.

A container, optional, pair, tuple, array, variant or smart pointer of the
library that holds views or pointers is a view of what it was made from,
and is not returned or kept past it.

A borrow into a mutable global ends at every call of a function of the
program; a borrow reached through an object of a polymorphic class ends at
a call of a virtual function of it that is not final.

### What it rests on

RFC 0052's assumptions unchanged, with X-A2 read for every callable: a
callable code that is not safe gives a safe function (lent, as RFC 0052
§5.2 has it) does not change what the function's other parameters reach.
A safe caller is checked for it, now for every callable type.

### Bugs caught

The 71 holes above but `as_writable_bytes`, as `test/Safe/cxx-loans-*.cpp`,
and the 19 programs the checked build stops. Among them:

```cpp
using V = std::variant<std::string, long>;
void set(V &v) { v = 1L; }
void bound(V &v) {
  auto f = std::bind(set, std::ref(v));    // a view of 'v'
  std::string &s = std::get<std::string>(v);
  f();
  s[0] = 'Z'; // stale-borrow: 's' was taken from 'v' before the call of 'f',
              // which may change what 'f' holds, 'v'
}
```

```cpp
void paired(V &v) {
  auto g = [&v] { v = 1L; };
  std::pair<decltype(g), int> p{g, 1};      // a view of 'v'
  std::string &s = std::get<std::string>(v);
  p.first();
  s[0] = 'Z'; // stale-borrow
}
```

```cpp
void wrapped(V &v) {
  std::vector<std::reference_wrapper<V>> refs{v};   // a view of 'v'
  std::string &s = std::get<std::string>(v);
  refs[0].get() = 1L;
  s[0] = 'Z'; // stale-borrow
}
```

```cpp
struct Base { virtual void run() = 0; virtual ~Base() = default; };
struct D : Base { V &v; explicit D(V &v) : v(v) {} void run() override { v = 1L; } };
void go(Base &b) { b.run(); }
void through(V &v) {
  D d(v);                                   // a view of 'v'
  std::string &s = std::get<std::string>(v);
  go(d);       // reaches what 'd' holds, through the 'Base &' it is bound to
  s[0] = 'Z';  // stale-borrow
}
```

### Bugs deliberately not caught

- **Threads**, as RFC 0052 left them: what a thread start gives a thread is
  the next RFC's.
- **Shared ownership** (RFC 0044 §8): a change through another holder of a
  `std::shared_ptr`, including one a kept callable captured.
- **Bytes** (`std::as_writable_bytes`), which is RFC 0051's and PR 78's.
- **Code that is not safe**, trusted with X-A1 and X-A2 as today.

### Accepted rejections

- **A local callable that only reads what it captured, where the reading
  cannot be proven.** `auto print = [&v] { log(v); };` passes `v` to a
  function of the program by `const &`; a read. `auto size = [&] { return
  helper(v); };` where `helper` takes `V &` is not, and ends borrows into
  `v` at each call of `size`. The fix is a `const &` capture
  (`[&v = std::as_const(v)]`) or a `const` parameter.
- **A virtual call on a polymorphic object made from a borrow.** The
  borrows into what it was made from end at the call, whatever the
  override does. The fix is to take the borrow after the call, or call
  through a `final` class.
- **A borrow into a mutable global across a call.** The fix is to copy out
  what is needed, or make the global `const` or a locked class.

## Detailed design

Everything is in `lib/Frontend/SafeCxxFlow.cpp` and `SafeCxxKinds.h`. No
rule is added; `stale-borrow`, `call-alias` and `escape` gain cases.

### 1. A callable's loans (D1)

A **callable type** is a lambda's class, a library class the table marks
`erased` with an `operator()`, a class (of the program or the library: a
binder) with an `operator()`, or a pointer to a member function together
with the object it is called on. An object of one is a view: its loans are
what its members point to (RFC 0044's view classes, RFC 0052 §6's
borrowing classes, read structurally for the library's binders), wherever
it is held, in a local, a member of a local, an element, a temporary, a
call's result, or behind a pointer.

- **Its call.** A call of `operator()` on it (directly, through a pointer,
  as `std::invoke`, through `.*` or `->*`) ends the borrows `Into` what its
  loans reach, with `Ends::Into` at the depth of each loan, as RFC 0052 §4.1
  does for a view of the program's class.
- **A call it is passed to.** A call given it (any parameter, any callee,
  the library's included) ends the same borrows, unless the parameter keeps
  it (§3).
- **Narrowing by a body that can be read.** When the callable's value is a
  lambda the function wrote (RFC 0052's `lambdaOf`, every instance of a
  generic one), a capture by reference every use of which in every
  instance's body is a read ends nothing at the call. A read is what RFC
  0046's `constUse` already decides for a loan to a thread: read, copied,
  passed by value or by reference to `const`, given a `const` member
  function of an owner. A local of the body that aliases a capture (a
  reference or pointer initialized from it) is the capture.
- **Its result.** What a call of a callable returns points into what its
  loans reach and into its arguments, by RFC 0052 §3.

S0 measures D1 with the narrowing and without it.

### 2. `call-alias` for callables by their loans (D2)

RFC 0052 §5.2 compares what a lambda's body changes with what is passed
beside it. This compares what any callable's loans reach (narrowed as in
§1) with the other arguments and the object, for every callee.

### 3. Kept callables by their loans (D2)

RFC 0052 §5.3's rule, read from loans: a callable of any type that is kept
holds no loan but of owners (a `std::shared_ptr`, a `std::weak_ptr`). So
`b.f = std::bind(set, std::ref(v))`, `cb = std::bind_front(&C::flip, this)`
and a functor holding a reference, stored in a `std::function` member, are
`escape`. RFC 0052's amendment 6 stands: a callable a local of the function
keeps is one the function sees.

### 4. A call given a callable is the program's (D3)

RFC 0052 amendment 3 trusts the library's functions with what a view they
are given points to. A library function given a callable calls it with the
other arguments (`std::invoke(&M::flip, m)`, `std::visit(Vis{v}, w)`,
`std::mem_fn(f)(m)`, an algorithm): for §4.1 such a call is a function of
the program's, and reaches what its view arguments point to.

### 5. The library's containers of views (D4)

A library class that holds views or pointers of the program's (by a
template argument that is a view or borrowing class, a pointer or a
reference wrapper; by structure, through the blocks an owner keeps) is
borrowing (RFC 0052 §6): tracked by the flow, a view of each argument it is
made from that its elements could point to or into, from braces (an
`initializer_list` constructor, an aggregate `std::array`), from a
converting construction or assignment, as a result and through an out
parameter. A member function of it that gives access to an element
(`operator[]`, `front`, `get`, `*`, `->`) gives a borrow at where the
container's loans point, as well as into the container.

### 6. Polymorphic objects (D5)

A polymorphic class of the program that is not `final`, and a library
template of one (a smart pointer to a base), is followed by the flow, with
the loans of what it was made from and **none by default**:

- A conversion keeps the loans of what it converts: a `D &` bound as a
  `Base &`, a `std::unique_ptr<D>` converted to a `std::unique_ptr<Base>`.
- A call of a virtual member function that is not `final` on such an
  object, or a call of a function of the program it is passed to, reaches
  what the flow knows its loans reach, as a view of the program's class
  does under RFC 0052 §4.1; nothing more, so an `Expr &` taken from a
  container reaches nothing the container's own loans do not.
- A member function's result of such a type borrows its object only if
  the result's type could (RFC 0052 §6's `mayBorrow`), and a call of its
  member functions stores nothing of its arguments (it is not a view).

So a view behind a base the function made is followed through every
reference and smart pointer to it. One a function returns as a
`std::unique_ptr<Base>` is not: the caller cannot see the derived class,
and taking every such result to borrow its arguments cost 80 errors in S0
(_Unresolved question_ 3). This answers RFC 0052's _Unresolved question_ 4
for what the function can see.

### 7. Globals, `mutable`, owners (D6, D7)

- A borrow whose root is a global that is not `const` (a namespace-scope
  variable, a `static` member, a `thread_local`, a function's `static`), or
  that a function of the program returned with no argument it could point
  into, ends at every call of a function of the program and at every
  change through another such result.
- A `const` call on an object of a class with a `mutable` member that
  holds owners (a `const` member function, or passing it by `const`
  reference) ends the caller's borrows into the object as a call that is
  not `const` does. It asks nothing of the class's own `const` member
  functions (`owner-path` stands as RFC 0044 has it), which S0 measured
  to cost 145 errors over tinyxml2's and yaml-cpp's caches.
- A class of the program is an owner of what its pointers point to only if
  its destructor is user-provided; one declared `= default` is not.

### 8. Fixes to RFC 0052's implementation

These bring the code in line with RFC 0052 and need no decision:

- §3's "a safe function is checked against the same reading": a safe
  function that returns a borrow of a parameter without
  `WEAVEC_LIFETIMEBOUND` when another parameter has it is `escape`.
- A member function of a borrowing class returns where its object points,
  as a view class's does (`P::s()` above).

### 9. What does not change

Run time, Safe C, the ledger and its version, the annotations, RFC 0052's
§2 to §4 and §6 for values the program builds.

### 10. Fixes the errors carry

| Error | Fix | Certainty |
| --- | --- | --- |
| `stale-borrow` at a call of a local callable that only reads a capture the rules cannot prove it reads | capture it by `const &` (`[&v = std::as_const(v)]`) | likely (E9: no use in the body changes it, as `constUse` reads it) |
| `stale-borrow` at a virtual call | none written; the note names `final` | — |
| `escape`, a kept binder or functor holding a borrow | none written; the note names capture by value and `std::weak_ptr` | — |

### 11. Stages and gates

- **S0. Measure.** A prototype of §1 (with and without the narrowing), §3,
  §5 and §7 on RFC 0052's branch, against RFC 0052's G2 corpus (the 157
  files, `test/Safe`, RFC 0049's conversions, the json port, RFC 0051's
  trial programs), with `build/rfc52/s0/impl/measure.py`. Report the holes
  rejected, the new errors per thousand safe functions and which a fix
  covers; return to the owner if D8's limit is exceeded.
- **S1.** Callables by their loans, `call-alias` and kept callables (§1 to
  §4).
- **S2.** The library's containers of views (§5).
- **S3.** Polymorphic objects, globals, `mutable`, owners (§6, §7), and
  §8.
- **S4.** The fixes (§10), the rules' pages, the guide's "Borrows" and
  "Callbacks", the guarantees page ((X3), (X6)), the roadmap.

Gates:

- **G1. RFC 0052's round.** Its 71 holes of these classes and its 19
  programs the checked build stops are rejected, pinned by
  `test/Safe/cxx-loans-*.cpp`.
- **G2. Correct code.** As RFC 0052's G2, within D8's limit, each new error
  listed with its fix or the reason there is none.
- **G3. The loop.** As RFC 0052's G3: RFC 0051's trial programs made safe by
  a fresh agent in no more than 1.5 times RFC 0051's time.
- **G4. A fresh round** on the lifetimes and types classes finds no hole of
  RFC 0052's or this RFC's classes.
- **G5. Compile time** within 1.03 of RFC 0052's, with a Release compiler.
- **G6. Same code** as RFC 0052's, modulo the ledger and main's own
  variation between runs.

## Annotation surface

None.

## Diagnostics

No new rule. New messages under existing rules:

- `stale-borrow`: `'<b>' was taken from '<o>' before the call of
  '<callable>', which may change what '<callable>' holds, '<o>'`.
- `stale-borrow`: `'<b>' points into '<o>', which the virtual call to
  '<f>' may reach through '<object>'`.
- `stale-borrow`: `'<b>' points into the global '<g>', which the call to
  '<f>' may change`.
- `call-alias`: `'<callable>' holds a borrow of '<o>', which is passed with
  it`.
- `escape`: `'<callable>' is kept by '<keeper>' and holds a borrow of
  '<o>'`.

Each is pinned by a `test/Safe/` test with its note.

## Drawbacks

- **More correct code is rejected**, and how much is the open question S0
  answers. The narrowing keeps RFC 0052's precision for lambdas the function
  wrote whose captures are only read; it loses it where a capture is passed
  to a function of the program by non-`const` reference that only reads.
- **Virtual calls end the borrows** into what a polymorphic object was
  made from. S0 found none in the corpus; and a view returned behind a base
  by a factory is not followed (_Unresolved question_ 3).
- **Globals.** A borrow into a mutable global no longer survives a call of
  the program's. Safe code has few: RFC 0046 makes every global shareable,
  `const` or `thread_local`.

## Alternatives

- **Extend `lambdaOf`.** Follow pairs, optionals, binders, pointers and
  factories to the lambda. That is the list again; rejected for RFC 0052's
  reason.
- **Reject every callable but a lambda in safe code.** Simple and sound,
  and it rejects `std::function` members, binders and functors, which the
  guide recommends and the trial programs use.
- **Read the bodies of functors and factories in the unit.** It can be
  done (the same unit), and it makes a function's verdict depend on the
  bodies of others, which every rule of WeaveC avoids (RFC 0035 §6).

## Prior art

- **Rust.** A closure is a value whose type carries its captures' borrows;
  `Fn`, `FnMut` and `FnOnce` say whether calling it reads, changes or
  consumes them, and a `&mut` capture is a unique borrow for the closure's
  life. D1 is the same default with the borrow read from loans, and the
  narrowing stands in for `Fn` where the body shows it.
- **C++ Core Guidelines' lifetime profile** (P1179): a lambda's points-to
  set is its captures', and a call of it invalidates what non-`const`
  captures point to.

## Unresolved questions

1. **The narrowing.** Is `constUse` enough to prove a capture is only read,
   or should a lambda the function wrote be read as RFC 0052 reads it
   (what it changes) with the aliases of §1 added? S0 measures both.
2. **Function pointers.** A pointer to a function of the program holds no
   loans; its call reaches only its arguments and the globals (D6). Is
   that enough, or is a call through one a barrier for what its arguments
   reach?
3. **Interfaces returned by factories.** D5 follows a view behind a base
   only from where the function made it. A `std::unique_ptr<Base>` a
   function returns may hold a derived class's reference to an argument
   (RFC 0052's G4 `t09`); taking every such result to borrow its
   arguments cost 80 errors in S0. Should a function that returns one say
   what it borrows (`WEAVEC_LIFETIMEBOUND` on the parameter), with no
   borrow assumed otherwise, as X-A1 already assumes of code that is not
   safe?

## Future work

- **Threads**, as RFC 0052's _Future work_ has them.
- **Bytes**: `std::as_writable_bytes` and the spans of bytes over objects
  that hold pointers, with RFC 0051's and PR 78's rules.
- **A variant of trivially destructible alternatives** (RFC 0052
  amendment 12).

## Decisions to accept

Accepted on 2026-11-22 as S0 measured them: D1 with the narrowing
(_Unresolved question_ 1), D5 as §6 has it, D7 read at the caller.

- **D1. Callables by their loans:** a call of any callable value, or a call
  it is passed to, ends the borrows into what its loans reach; a lambda's
  body the function wrote narrows only by proof that a capture is read.
- **D2. `call-alias` and kept callables by loans**, for every callable
  type.
- **D3. A library function given a callable** is the program's for RFC
  0052 §4.1.
- **D4. The library's containers of views are views** of what they are made
  from, however they are made.
- **D5. A polymorphic object holds the loans of what it was made from**,
  none by default; a virtual call that is not final, or a call it is
  passed to, reaches those. (S0: the drafted form, every polymorphic class
  holding a borrow, cost 86 errors for one program; this one costs none.)
- **D6. A borrow into a mutable global** ends at every call of a function
  of the program.
- **D7. `mutable` makes `const` shallow for a caller; `= default` is no
  owner's destructor.**
- **D8. The cost limit** stays RFC 0052's: at most 2 new errors per
  thousand safe functions on G2's corpus, each with a fix or a stated
  reason, measured against RFC 0052's compiler. S0 returns to the owner if
  the design exceeds it.

## Implementation amendments

These record where the implementation departs from the design above, from
building it and from what the gates found. They override the body.

1. **A callable that holds only views of `const` reaches nothing (§1).** A
   binder or functor whose borrowing members all name `const` objects that
   are not views, callables or classes with `mutable` owners
   (`std::bind(print, std::cref(v))`) only reads: its call, a call it is
   passed to and `call-alias` end nothing for it (`CxxKinds::readsOnly`).
   What its call returns still points where its loans reach.
2. **A callable's loans reach the callables they name (§1, §2).** A lambda
   behind a pointer another lambda captured (`[gp] { (*gp)(); }`) runs
   where the outer one runs: the reach of a call includes the loans of
   every callable local its own loans name (`reachOf`).
3. **D4, as built (§5).** An array made from braces (the elements of a
   `std::array`) points where its elements do. A block of pointers an owner
   keeps (`std::vector<T *>`'s) borrows what they point to, and a class
   made from a list copies its elements: `std::vector<long *>{&x}` borrows
   `x`, not the array the braces made. A member call through a pointer to
   a class that borrows and owns nothing (`o->get()` of an optional of a
   reference wrapper) points where the class does. A pointer read from a
   member or an element of a local of a library class the flow follows (a
   `std::pair`, an optional, a container of pointers) points where the
   local's loans do (`heldIn`). A pointer member of a class of the program
   stays a reference (RFC 0044 §8), tested where it is loaded: reading the
   loans of a local of such a class cost 7 errors in G2 (yaml-cpp's
   iterator values and simple keys, libzmq's endpoints) for no hole. Only
   the address of a local assigned to one is followed, so the struct does
   not outlive it (`Keep k; { long x; k.p = &x; }`).
4. **Out parameters (§5).** A safe function that stores a borrow of a
   reference parameter in a view that another parameter refers to (`o =
   std::ref(std::get<std::string>(v))` for an `optional<reference_wrapper>`
   out parameter) is `escape` unless the first parameter says
   `WEAVEC_ESCAPES`, as RFC 0048 §4 asks of every kept address. A caller
   then takes the out parameter's local to borrow what it passed for the
   kept parameter: at it, and into it unless the local's type points at
   it (RFC 0052 amendment 2). A raw pointer kept this way stays a
   reference.
5. **Assigning a shared pointer (§5).** A local assigned a shared pointer
   that the aliasing constructor made holds that pointer's borrow, and no
   longer the one it held.
6. **D6's results are at a global, and the callee is checked (§7).** A
   reference or pointer a function of the program returns with nothing it
   could point into is at "the globals", depth 0, which a call may assign
   but not destroy. Taking it to be inside one cost 7 errors in G2: a
   reference to a singleton (`Logger &l = Logger::instance(); l.set(…)`)
   was ended by its own member calls. In exchange, a safe function returns
   no reference or pointer into a global that is not `const` (`escape`:
   `std::string &name() { return std::get<std::string>(g); }`), which
   closes the `thread_local` result of the round.
7. **_Unresolved question_ 3: the callee says it (§6).** A safe function
   returns a value with a borrow of a parameter only if the value's type
   shows it as its callers read it (a member could name what the parameter
   reaches) or the parameter is `WEAVEC_LIFETIMEBOUND`; a shared pointer
   made from a shared pointer parameter shares its ownership. A caller
   reads a value a `lifetimebound` parameter gives as borrowing at the
   argument and into it, whatever the value's type. So a
   `std::unique_ptr<Base>` factory of a derived class that holds a
   reference is told to mark it, and its callers see the borrow
   (`t09`). This costs nothing on G2's corpus.
8. **_Unresolved question_ 2.** A pointer to a function holds no loans, as
   drafted; the round's `c19` (`call(&g)`) is rejected through the
   function the callable reaches. No probe of G4 needed more.
9. **A member of a local that is changed takes borrows only if it is
   followed (RFC 0052 §7).** `cfg.client_command.assign(args.begin(),
   args.end())` copies strings into a vector of owners: the local `cfg`
   does not borrow `args`. (RFC 0052 widened every such local; amendment 7
   above made it visible as one error in kv.)
10. **One report for a store.** A store a callee's parameter keeps
    (`registry.keep(&local)` of a class that borrows) is reported as kept
    by the callee, and not again as a store in its object.
11. **Messages (Diagnostics).** As built: a callable whose body the
    function did not write "may change what '\<callable>' holds, '\<o>'"; a
    lambda it wrote "changes '\<o>'", as RFC 0052 has it. A virtual call is
    "the virtual call to '\<f>' may reach through '\<object>'", and its note
    names a `final` class. A call through a pointer to a member function
    is "the call through a pointer to a member function". A borrow into a
    global "points into the global '\<g>', which the call to '\<f>' may
    change". `call-alias` keeps RFC 0052's "'\<callable>' may change '\<o>',
    which is passed with it". New `escape`s: "what is returned holds a
    borrow of '\<p>', which its type '\<T>' does not show"; "what is returned
    points into the global '\<g>', which a call of the program may change";
    "'\<o>' would keep a borrow of the parameter '\<p>', which is lent for
    the call only".
12. **§10's E9 is not built.** With the narrowing, a lambda whose every use
    of a capture is a read (`constUse`) already ends nothing, so each
    remaining error at its call has a use that is not a read (a function
    taking the capture by reference that is not `const`), where a `const &`
    capture would not compile. The note says what to do; no fix is
    written. The other two rows of §10 are notes, as drafted.

The rest were made after G4's round (`build/rfc53/g4`), whose agents had
the compiler as amendments 1 to 12 left it. Each closes holes of the round
in this RFC's classes, or brings code in line with RFC 0044 and 0052; they
cost nothing on G2's corpus, and amendment 22 removes 7 of its errors.

13. **D7 through every object (§7).** `mutable` is read through bases,
    through the library's classes of a class with a `mutable` owner (a
    `std::optional`, `std::vector` or `std::pair` of one), and in a `const`
    global; a capture of such an object is never narrowed as read only.
    What a call changes only through a `mutable` member ends the caller's
    borrows and asks nothing of `owner-path`, as §7 says (read into the
    class's own `const` functions, the wider reading gave 30 `owner-path`
    errors in yaml-cpp and tinyxml2; read at the caller, it removed
    tinyxml2's two of S0 and gave one other).
14. **A binder of a view of an erased callable is not read only (§1).** A
    functor over a `const std::function *` calls what the function holds.
15. **D6, as built (§7).** The program's code also runs in a constructor,
    destructor or assignment the program wrote, of a local, a temporary or
    an object a library function makes, copies or destroys (`push_back`,
    `reset`); in a call through a pointer to a function; and in a library
    function given a function (`std::invoke(flip)`, an algorithm's
    comparator). Each ends the borrows into the globals. A view a function
    of the program returns with nothing it could point into (a struct of a
    reference to a function's `thread_local`) is at the globals too.
16. **A view of a view (§1, §5; RFC 0052 §4.1).** What a call reaches
    through a view, a callable or the object of a member function includes
    what the local views it names point to, transitively: a holder of an
    `M &`, given to a function or called, reaches what `M` refers to.
17. **What erases its contents gives copies of them (§5).**
    `std::any_cast<T>(a)` by value points where `a`'s contents do.
18. **An assignment is no accessor (RFC 0044 §6).** C++23's libc++ gives
    `std::pair` and `std::tuple` `const` assignments and `swap`s, which made
    the assignment that is not `const` look like one that only gives
    access. A function that returns nothing, or an assignment, is never an
    accessor, whatever twins it has (read on the instantiation, since
    libstdc++'s `swap` returns an `enable_if<…>::type` as written). The
    round's holes that use `std::bind_front` are pinned for libc++ only:
    libstdc++'s does not compile them.
19. **Libraries' objects of references and destructors (§5).** An
    assignment of a library object of references (`std::tuple<V &>`)
    changes what they refer to; a library call that runs a destructor or
    assignment the program wrote (`reset` of an optional of a view) reaches
    what the object's views point to; so does the destructor of a local or
    a temporary of the program's class.
20. **A library object that holds a callable runs it (§1, §4).** A range
    adaptor and its iterators (`std::views::transform`'s, `filter`'s), or
    anything of the library whose type arguments hold a lambda or functor
    of the program with state, or an erased callable, run it at a library
    call given or called on them, unless the call only accesses an element
    (it has a `const` twin): a vector of lambdas gives one and runs none.
    A deleter, comparator or hash without state holds no loan, and a
    library callable counts only through what it holds
    (`std::reference_wrapper<V>` has a call operator for every `V`).
21. **Types deeper than the search follows (RFC 0052 §2).** A class
    nested more than 64 levels deep is taken to borrow and to write
    through what it holds; it was taken to borrow nothing.
22. **A C library's struct is no view (§5).** `std::unique_ptr<std::FILE,
    Closer>` owns a `FILE`, whose pointers point into what the C library
    keeps (X-A1): a C struct of a system header is not a view for D4. This
    removes kv's 7 errors of S0 (its `Logger` holds one).
23. **A lock holds no borrow, and an erased object only what it can (RFC
    0052 §2).** glibc keeps a mutex in a list, through pointers of its
    own, and a `std::function`'s storage is untyped, so a class with
    either was a view, and an object that referred to one was ended by its
    own call. A library class the table calls `lock` or `shareable` with no
    type arguments holds no borrow and reaches nothing; an erased class
    reaches what its type arguments let it give out: a callable the
    callables and what its call returns by reference, a future its result,
    a thread nothing, `std::any` everything.
24. **What an object keeps of its arguments (§5).** An object that a
    constructor or a `makes` function (`std::make_pair`,
    `std::make_unique`) of the standard library makes from a reference
    keeps a borrow of the argument only if the part made from it can: a
    part of the argument's own type is a copy. The parts are the class's
    type arguments, one for one where each is held in the object (a pair, a
    tuple, a variant's alternative, an expected and what
    `std::unexpected` gives it); an aggregate's are its members, and a
    class of the program keeps what its constructors' parameters could.
    The same is asked of the element that `push_back`, `emplace`,
    `try_emplace` and their siblings make. Two things were accepted that
    are not now: a `std::variant` or `std::expected` whose view alternative
    was made from a string of the function, which a container's own
    pointers hid; and a node container's elements, which are behind
    pointers to a base that is no element (`std::map`, `std::list`).
25. **What the standard library's templates change (RFC 0052 §4).** A
    template takes what it is given by a forwarding reference or by one
    that is not `const` and may change nothing: a view's constructor, a
    copy into an element, `std::ranges::find`. A constructor, or a function
    that makes an element or an object, changes an lvalue it is given only
    if a class of the program among what it makes takes one by a reference
    that is not `const`. A function of `std::ranges` changes the elements
    of its range and not the range, and a view, or a function the table
    calls `reads`, neither, if no callable it is given takes an element it
    can change. A range of the program is still taken to change.
26. **Places in a container (§5).** An iterator into the container it is
    given to (`erase(it)`, `insert(it, x)`, `splice`) is a place, and no
    borrow the container keeps; elements copied from another range point
    where its elements do; a container assigned a list written in braces
    keeps what the elements point to, and not the braces' array; and what
    is stored through a reference into a local container (`m["a"] = s`) is
    kept by the container, which was missed. An inserter
    (`std::back_inserter`, the table's `inserts`) changes its container
    when it is assigned or given to an algorithm, which was missed too, and
    not when it is made.
27. **Member functions of the standard library return nothing of a `const`
    argument (RFC 0052 §3).** `m["key"]` and `m.at(key)` point into the map,
    whose keys and values may have one type.
28. **A borrow under a guard names its member (RFC 0046 §6).** It is ended
    by a change of that member or of the whole object, and not of another
    member under the same lock.
29. **A `std::string_view` writes no characters (RFC 0047 §5.2).** The rule
    of writable borrows read its first type argument, which is not
    `const`, and ended every view of a string that a parameter owns at the
    next call of the program. It reads what `data()` points to.
30. **A copy of a kept callable (RFC 0052 §5.3, §8).** A callable in a
    member or a global was checked where it was stored, and owns what it
    uses. So a member function may return a copy of one, or of an object
    that holds one, which was rejected as a capture of the member. A local
    may hold a callable that borrows (`Handler h([&x] {…})`), and a
    function that copies one out of its object or an argument gives its
    caller that borrow, which was missed: `return h.callback();` dangled.
31. **A lent callable inside a class (RFC 0044 §7).** A `const
    std::function<…> &` parameter may hold borrows of its caller's locals,
    and was kept unseen once it was a member of a class of the program
    (`entries.push_back({1, task})`, a local `Entry` first, a function that
    takes an `Entry` by value). What such an object is made from is read
    through braces, constructors, copies and locals.
32. **A reference to a polymorphic object points into its owner (§6).** D5
    let a call on a holder of a polymorphic object return "by its type
    only": meant for a result by value, it was applied to `*p`, `p->…`,
    `p.get()` and `shapes[0]` too, and a borrow of `*p` outlived
    `p.reset()`. A reference or pointer result points into the object it is
    taken from, whatever its class. And an object of a class of the program
    with virtual functions that is not `final` may be of a derived class,
    whose members the search of the types does not see: it reaches
    everything (`const std::string &label() const` of a base that has no
    string); a base subobject or a member of the class is of just the class.
33. **What a class of the library holds (§5).** The library's classes were
    read as the program's, by their members, and `pthread_mutex_t`'s, a
    tree node's or a path's pointers made a view of any class with a
    `std::mutex`, a `std::map` or a `std::filesystem::path`. A library
    template with a destructor to run is what its type arguments are; a
    library class that is no template is what its public members are
    (`std::from_chars_result` still points into its text); only one with no
    destructor to run, or that Clang marks `gsl::Pointer`, is read by its
    members. An object made from a view that none of its members could name,
    nor what the view points to, copied it: `std::make_unique<Scan>(text)`
    for a `Scan` with a `std::string` is returned as a
    `std::unique_ptr<Base>`. The notes of `stale-borrow` and `escape` on an
    object of the program's class name the member that holds the borrow.
34. **Views of ranges.** An iterator of a view of a range
    (`std::views::filter(v)`'s) is into what the range owns, and pointed
    only at it, so that the change of a vector in a loop over a view of it
    was accepted. The view itself refers to the range, which it reads again,
    and stays valid; one that keeps the position its `begin()` found (the
    table's `caches`) holds a borrow of what the range owns after that
    call. A view of the elements of a range's elements (the table's
    `flattens`: `std::views::join`) finds them in those, so that a change
    of one of them (`v[0].push_back(x)`) ends its iterators. A local reference that keeps a temporary view alive
    (`auto &&view = v | …`, the hidden variable of a loop) is that view.
    A reference to an object that could hold no view (the stream
    `out << text` returns) borrows nothing from a view beside it.
35. **Temporaries of default arguments.** Clang's CFG does not say when one
    ends: a local that keeps a borrow of one (`const std::string &r =
    pick(m)`, whose second parameter defaults to a temporary) is stale after
    the statement.
36. **A polymorphic object kept (§6, D5).** One made from a borrow of a
    local, or of a parameter lent for the call, and stored in a library
    object that outlives the function (a container or a smart pointer of a
    base, a member or behind a parameter) is `escape`, as a view is.
    A reference or a pointer a member function returns to such an object
    (`Base &b = *p;`, an element) borrows what it was taken from, as any
    other does: §6's exception is for a result by value, and was read for
    both, so that `p.reset()` left `b` usable.
    One passed by value to a function of the program that keeps it is still
    not seen: such a parameter is as often used and dropped; nor is one in
    a member of a class made for the call (`{std::make_unique<D>(n), 1}`;
    since amendment 57 it is).
37. **Destructors use what their object borrows (§5).** One the program
    wrote runs at the end of the scope: an object whose borrow has ended by
    then (its vector grew, its lock was released) is `stale-borrow` there.
38. **What the library makes of a lambda (§1)** (`std::views::filter(f)`)
    reaches what the lambda's body changes, not each object it captured,
    as the lambda does by itself: `items_ | std::views::filter([this] …)`
    was `call-alias`.
39. **What a lambda's body leaves behind (§1; RFC 0052 §5.1).** A call of a
    lambda gives the views it captured by reference what the function can
    see it store there. What the function cannot see is an error in the
    body: a borrow of a local of the body, or one taken under a lock of it,
    left in a captured view (`[&] { std::string s = …; last = s; }`), and a
    borrow of a parameter stored in a member of the object the lambda
    captured. A store in an element counts (`views[0] = …`,
    `std::get<0>(pair) = …`). An assignment no condition guards replaces
    what the view held, when the function calls the lambda itself. A
    library function given the lambda may hand it an object it made for the
    call, as a function of the program may: an element of a view that makes
    its elements (`std::views::transform(name)`), what a projection or the
    lambda's last call returned, or what an element was converted to
    (`const std::string &` from a `const char *`).
    `std::ranges::equal(a, b)` assigns neither range: what an algorithm of
    `std::ranges` that has a result takes by a forwarding reference is no
    out parameter.
40. **A view in a class with a destructor (§5).** A member of a library class
    (a `std::string_view`) in a class of the program whose destructor does
    something was taken for the owner's own block, so that an object made
    from a borrow held none: `Timer t(name); name.clear();` was accepted.
    Only a library class keeps its blocks behind a class of its own.
    Destroying an object runs a destructor of the program only if it, a
    member, a base or what a library object holds has one, or is of a
    polymorphic class; a constructor the program wrote is no reason.
41. **A class with a call operator is not always a callback (§1).** A matrix
    whose elements are `m(i, j)` has a call operator, and `a * a` was
    `call-alias`: the first `a` might be called, and change the second. One
    that holds no borrow and no callable, passed by value or as `const`, can
    change no more than the copy. Test `test/Safe/cxx-loans-elements.cpp`.
50. **What a `const` owner's containers give is only read (RFC 0046, D4).** `(*o)->find(key)`
    in a `const` member function, where `o` leads through a `const
    std::unique_ptr`, calls the overload of `find` that is not `const`, and
    was `owner-path`. A member function the table or its `const` twin says
    only gives access changes nothing itself, so what matters is what is
    done with the iterator, reference or pointer it returned. The flow
    follows it as it follows a lambda's reference to its capture (RFC 0052,
    amendment 19): through locals, copies, steps, comparisons, conversions to the
    `const` form, range-based `for`, the table's `reads` functions and the
    algorithms of the library given only such iterators. A use it cannot
    follow is a write. The other choice was a certain fix that writes
    `std::as_const`; a rule that reads the uses needs no change to correct
    code, so the fix is only in the error's note, for a use that writes or
    is not followed. Test `test/Safe/cxx-const-owner-reads.cpp`.
51. **A member function is read for what it changes (§5, RFC 0052 §4).**
    `auto &a = pool<A>(); auto &b = pool<B>();` was `stale-borrow`: any
    member function that is not `const` could change all of the object. A
    call of a member function whose body the unit has, that is checked
    itself, not virtual (or `final`), not a coroutine and not the library's,
    now ends what its body ends: the flow runs over the body once, with
    `*this` as its root, and records each change (a member, how deep, and
    what kind: an insertion that moves pointers ends less than a `clear`)
    and the part of the object each `return` names. The caller applies the
    changes at its object, in place of a change of all of it, and gives the
    result those loans in place of the whole object's. Nothing else a call
    may do is read from the body: its arguments, its callables, globals and
    the views in the object are judged by types as before. Functions that
    call each other are read again until nothing more is found (at most 16
    rounds, 24 calls deep); past that the call is judged by types. A first
    assignment under `if (!slot)`, to a class the table marks `nullable`,
    ends no borrow, since there was nothing to borrow from: that is how a
    pool is made on first use. This is the second fact, after RFC 0043's
    owners in a result, that a function's check takes from another's body; a
    body in another unit gives none, so moving a body out of a header can
    make a caller an error, never the reverse. The declarations stay enough
    for soundness. The survey (RFC 0047 §7) reads the bodies of functions
    that are not safe yet in the same way. Tests
    `test/Safe/cxx-member-effects.cpp`, `cxx-member-effects-through.cpp`,
    `test/Driver/safe-fix-mark.cpp`.
52. **What a class template's own type is taken by (RFC 0044 §7).** A
    callable a function takes by value is one it keeps, but not where a
    template deduced it (`F f`, which is called). A member function's
    parameter of its class's own type (`bool push(T value)` of a `Queue<T>`)
    is an element, and was taken for the second: the error said to take it by
    value. It is kept. Test `test/Safe/fix-sends.cpp`.
53. **What an algorithm stores, and what a comparison runs (§1, §5).**
    `std::ranges::find_if(rooms_, [&](const auto &room) { return room->name
    == name; })` was `escape` when the elements could hold a borrow: `rooms_`
    is given to a reference parameter that is not `const`, beside a lambda
    that borrows `name`. An algorithm of the standard library assigns no
    element itself but where the table says so (`fills`, `writes`); what a
    lambda it runs stores is read from the lambda (RFC 0052, amendment 23).
    And `found == handlers.end()`, for a container of `std::function`s, was
    taken to run the handlers: a comparison of library objects that hold
    callables runs none. Test `test/Safe/cxx-loans-algorithms.cpp`.
54. **A step runs nothing of the program (D6, §5).** `for (const auto &p :
    people) if (p.name.size() > best.size()) best = p.name;`, with `best` a
    `std::string_view`, was `stale-borrow` when the elements' class had a
    constructor or destructor the program wrote: the iterator's `++` was
    read as a call that may destroy an element, since the class is one of
    its type arguments, and `end()` of a global container as one that may
    change any global. An iterator, a `std::span` or another trivially
    copyable view of the library names the elements it leads to and holds
    none, so its member functions run no code of theirs; nor does an
    operator of two of them, nor a member function of a container that
    changes nothing, is given a number at most and returns a place or a
    number (`begin`, `size`, `at`). A callable of the program among the type
    arguments (a map's comparator) may still run. An algorithm that writes,
    fills or moves elements runs their class's code also when it is given
    pointers to them, or iterators whose class names a pointer (libc++'s).
    Test `test/Safe/cxx-steps.cpp`.
55. **Nor does taking a place (D6).** `std::begin(v)`, `std::next(it)`,
    `std::size(v)` and `std::ranges::end(v)` were still read as calls that
    make or destroy elements, and ended every borrow into a global when the
    elements' class had a constructor the program wrote. The table marks
    these functions `reaches`: they return a place, a position or a number,
    and run no code of the elements' class. Given an object of a class of
    the program they call its `begin()`, which may change a global. A copy
    or a move that the compiler wrote, of a class none of whose parts has a
    copy, a move or a destructor the program wrote, changes no global
    either: the class's other constructors do not run. Test
    `test/Safe/cxx-steps-free.cpp`.
56. **A polymorphic object passed by value (§6, D5).** `NodePtr id(NodePtr
    node) { return node; }`, and a function that returns a tree made from the
    trees it was given, were `escape`: what the parameter was made from was
    read as a borrow of the parameter that the result's type does not show.
    §6 gives a polymorphic object no loans by default; that now holds for a
    parameter, a member and an element that is moved from too. The caller,
    which knows what it passed, follows it: a result that is a holder of a
    polymorphic object has the loans of each such object the call was given
    by value. Before, it lost them, and `p = id(std::make_unique<Ref>(x))`
    could be used after `x` had ended. Test
    `test/Safe/cxx-polymorphic-values.cpp`.
57. **A class that holds a polymorphic object (§6, D5).** Amendment 36 left
    one unseen "in a member of a class made for the call", and a tree with a
    member `std::vector<std::unique_ptr<Node>>` was followed only where a
    function changed the member itself: `scene.add(std::make_unique<Ref>(x))`,
    `return {std::make_unique<Ref>(x)};` and `tree = wrap(...)` lost the
    borrow of `x`. A class of the program with a member that is or owns a
    polymorphic object is now followed as a smart pointer to one is, with no
    loans by default. A base counts for its members, not for its class. A
    reference to such an object is a plain reference: an insertion that
    leaves the elements of a `std::map` in place leaves it. A call of its
    member functions reaches what the objects were made from, unless the
    body, read as amendment 51 has it, calls and destroys none of them
    (`void add(NodePtr n) { nodes_.push_back(std::move(n)); }`). Test
    `test/Safe/cxx-polymorphic-members.cpp`, `cxx-polymorphic-calls.cpp`,
    `cxx-polymorphic-parts.cpp`.
58. **A lambda that holds no borrow (RFC 0052, amendment 20).** A function
    may assign what it is given by a reference that is not `const`, and a
    lambda given so to a member function of a view (`cache.get(key, load)`,
    for `F &&load`) was taken to hold a borrow of the object afterwards, and
    was `call-alias` or, in a loop, `stale-borrow`. No function assigns a
    lambda that captured something: only its own body stores in its
    captures. One none of whose captures can hold a borrow holds none. Test
    `test/Safe/cxx-loans-plain-lambda.cpp`.
59. **An object that points into itself (§5; RFC 0044 §7).** The rule asked
    this only of `this`: `void f(C &c) { c.view = c.text; }` was accepted, and
    a `C` returned by value then had a view of the characters its original
    kept in itself, in a frame that returned. A view stored in what a
    parameter names, or in a parameter taken by value, is `escape` too when it
    points into the same object, however it is stored (assigned, added to a
    container, passed to a function of the program that may store it). In a
    local the borrow is followed, and ends with a move. A view of one
    parameter stored in another (`c.view = d.text`) is reported whatever else
    the class of `d` holds.

    An iterator of a `std::list`, a `std::map` or a `std::set` that is a
    member of the same object may be stored there (the textbook LRU cache): an
    element has a block of its own, which goes along when the object moves.
    The table says which containers (a class that `adds` with `insert` or
    `push_front`). Once the element is released the iterator is a reference
    (RFC 0058). The end of such a container is in the object itself, so a
    local of a class that keeps such iterators lives in typed memory
    (RFC 0048 §5). Test `test/Safe/cxx-own-parts.cpp`.
60. **What an adaptor makes (amendment 34).** The members of a view were read
    for what its result may borrow, and those of a cache are a library's own:
    libc++'s `v | std::views::filter(f)` pointed into the elements before its
    first `begin()`, and into the adaptor's own object when that held a
    number. A view that a function of `std::views` (or `|`) makes refers to
    the range it is given by name. It copies another view, a callable, a
    number and the adaptor, with what they borrow, and moves a temporary.
    Test `test/Safe/cxx-ranges.cpp`.
61. **What is moved from is empty (§6, D5), and `std::swap` runs only moves
    (§7, D6).** The temporary of `scene.push_back(std::make_unique<Ref>(x))`
    is destroyed at the end of the statement, and that ended the borrows of
    `x`, though the container had taken the object. An owning pointer (the
    table's `apart`) made for a call is empty afterwards when it is moved into
    another, added to a container of them (`takes`), or given by value to a
    function whose body, checked in this unit, hands it on, on every
    way through it. Inside a `try` it is not known. `std::swap(p, q)` (the
    table's `swaps`) and an addition of a `P` to a container of them run only
    the moves, copies and destructor of `P`: where the program wrote none of
    those, a constructor of its own (`explicit P(std::string)`) no longer
    ends the borrows of globals. `emplace` may run any. Test
    `test/Safe/cxx-temporaries-taken.cpp`.
62. **A constructor runs what it is given (§6, D5; RFC 0052 §4.1, D4).** A
    call of a constructor was asked nothing of the views and the polymorphic
    objects among its arguments, so `Runs s(std::move(p))` with
    `{ p_->f(); }` for a body changed the string that `*p` refers to under a
    `std::string_view` of it. It is asked now as any call is, also through
    `std::make_unique` and `emplace_back`, unless its body, read as amendment
    51 has it, calls and destroys no such object and changes nothing its
    views point to: most constructors only keep what they are given. The same
    reading of the body stands for a function that is not a member
    (`void keep(NodePtr p, std::vector<NodePtr> &v)`), and for a call on
    `this` in a class of views (`next()` that only counts). Test
    `test/Safe/cxx-constructor-changes.cpp`.
63. **The first object of a member (amendment 62).** `Hold(NodePtr p) { a =
    std::move(p); }` ended every borrow that the object `p` owns could reach,
    as an assignment to an owning pointer destroys what it owned before. In a
    constructor it owned nothing: a member of the class itself, null when the
    body starts, is assigned by a statement of the body, and nothing before
    it names the member or uses `this` as a whole. That assignment runs
    nothing, as the initializer `a(std::move(p))` does. `if (!p) return;`
    before it leaves only where there is nothing to destroy. Test
    `test/Safe/cxx-constructor-changes.cpp`.
64. **What a function stores of what it is given (§5; RFC 0052 §3).** A class
    that holds a view, a reference or a pointer could store there whatever
    view one of its member functions was given, so that `line("x" + s)`, with
    `void line(std::string_view text) { out << text; }` in a class with a
    `std::ostream &out`, was `escape`, and so was every `parser.accept(op)`
    given a temporary. Where the body is in the unit and checked, it says it:
    amendment 51's reading also records which parameters' borrows, and which
    places in `*this`, the body stores outside its own locals: in a member, in
    what a parameter refers to, through a local that writes through what it
    holds, in a lambda, or by a call of a function that does. A view passed by
    value to a parameter that is not among them ends with the call; an object
    whose member function is given an out parameter (`name.print(words)`)
    lends it the places recorded, and no others. A function that is declared
    only, is virtual and not `final`, or is a constructor is believed to store
    all it is given, as before. Tests `test/Safe/cxx-only-lent.cpp`,
    `cxx-stored-in-callee.cpp`.
65. **A view of callables (§1).** A `std::span<const std::function<...>>`
    passed by value was taken for a callable the function keeps, and so
    `run(request, handlers_)` was `escape`. It is a view, of the place the
    callables are in, and is followed as one: a member it is stored in holds a
    borrow of the vector. Test `test/Safe/cxx-views-of-callables.cpp`.
66. **The whole object beside its element (§6; RFC 0052 §5).** A simulation
    steps each of its units with itself: `for (Unit &unit : units)
    unit.step(*this);` was `call-alias`, and `stale-borrow` for the loop,
    whatever `step` does. A function given an object as a whole, whose body
    the unit has, leaves a member of it alone if the body, and the functions it
    gives the object or calls on it, name only other members: then the borrows
    into that member go on, and the call may be given one. A use of the object
    as a whole for anything else (an assignment, a reference bound to it, a
    function not seen, a virtual one) may change every member. Test
    `test/Safe/cxx-whole-object.cpp`.
67. **Views in braces, and copied from a range (§5; RFC 0052 §6).** `for
    (std::string_view op : {"-", "!"}) keep(op);` said that `op` points into
    the array the compiler made for the braces, and `std::copy(words.begin(),
    words.end(), std::back_inserter(all))` that the views copied point into
    `words`. A copy of a view points where the view does: into what the braces'
    elements, or the range's, do. Test `test/Safe/cxx-braces-of-views.cpp`.
68. **Through a pointer to a member (§1).** `(this->*f)(text)`,
    `std::invoke(f, this, text)` and what `std::mem_fn` or `std::bind_front`
    make of `f` ended the borrows a call of the member function may end, but
    stored nothing: a view of a local could be left in the object. They store
    what they are given in the object as a call by name of a function that is
    declared only does; where `std::invoke` is given `&P::keep` itself, the
    body of `keep` says it (amendment 64). `this->*p`, with a pointer to a
    data member, is a part of its object, of which every member may be the one
    it names. (And `std::bind` is not the C library's `bind`: a function
    template has no row of the table.) Test
    `test/Safe/cxx-member-pointers.cpp`.
70. **A table of callables (§1, §3).** A program that runs commands keeps them
    in a table, and gives each the object they change. A `const` member of an
    object is where it was, and holds what it held, after any change of the
    object, which nothing can assign: a borrow of the member, or of what it
    holds directly, does not end with one, and a call may be given the object
    beside it. (It ends with its object. What a pointer in the member owns
    may change.) The lambda that captures `this` and is kept in the object's
    own table stays `escape`, as a copy of the object would hold a callable
    into the original; its note names the class and says to give the callable
    the object, in a `static const` table (RFC 0046, amendment 35), or to call
    a copy of it. Test `test/Safe/cxx-callable-tables.cpp`.
71. **An object and a part of it (§2; RFC 0043 §5).** `call-alias` asked for a
    borrow into what the callee may change. `f(a.s, a)` passes a part of `a`
    itself, whose characters the callee may be reading when it assigns `a.s`:
    it was accepted. An object and a member of it that owns something are not
    passed together to a function of the program that may change either of
    them, unless the unit has the callee's body and it never names that member
    of the object (`sort(items_)`, a member function that works on what it is
    given), nor lets the whole object go elsewhere. The library is trusted
    with such arguments, but not to keep a callable it runs from what the
    callable changes: `task_(*this)` may assign `task_`. And a
    `std::function<void(const T &)>` that a member template of the program
    takes by value is kept, as one a plain function takes is (§3): only a
    parameter whose type is a template parameter is the callable itself.
    Test `test/Safe/cxx-parts.cpp`.
72. **Visitors (RFC 0052 §5.1).** A lambda's body that calls a member function
    on the `this` it captured changed the whole object. It changes what that
    function's body does (amendment 51), also while that is being read: a
    recursive `evaluate` that visits its operands. And an object that is only
    the lambdas it derives from (the `overloaded{...}` a `std::visit` is given)
    changes what those lambdas do, instead of being a view that writes through
    all it captured. Test `test/Safe/cxx-visitors.cpp`.
73. **Inside an element (amendment 51; the table's `rehashes`).** A hash table
    that grows ends its own iterators and leaves its elements where they are.
    An iterator of what an element holds (`table[1].begin()`) is as good as a
    reference to it. One of a view of a range may keep an iterator into each,
    and ends, as does an object of the program that holds more than one
    pointer. A reference to a polymorphic object is no iterator either
    (`auto &slot = pools_[type]; if (!slot) slot = ...;`, for one pool while
    another is in use). Test `test/Safe/cxx-rehash.cpp`.
74. **Names inside a lambda (RFC 0052 §5.1).** What a body changes was read
    from the places it names: a change through a local of the body that names
    a part of `this` (`auto &all = lines; all.clear();`), through a choice of
    two, or through what a nested lambda returns, was missed, and a borrow
    into the member outlived it. The read follows a reference, a pointer and a
    view the body declares to what it was made from, a pointer that is
    assigned to what it is given, both sides of a choice, and a call to its
    object, its arguments and, where the unit has the body, to the members
    the result is in. A copy of a container is another container. Test
    `test/Safe/cxx-lambda-aliases.cpp`.
75. **What a parameter's reference names (RFC 0052 §4.1).** For an
    `Adder &a` that holds a `std::vector<...> &lines`, a call given `a` ended
    the borrows into the elements of `a.lines`, as one through a `std::span`
    does, and not a reference to an element. What the class names as a whole
    may change as a whole: a borrow that an object the class leads to can own
    ends (`endsThrough`), for a parameter as it did for `this` and for a
    local. Test `test/Safe/cxx-reach-named.cpp`.
76. **Which object a kept pointer reaches (RFC 0047 §5.2, W).** What a local
    reference was made from is looked at (`auto &items = room->items;` changes
    the room, whose class may be `WEAVEC_ALIASED`), and what a reference member
    names is no part of the object that holds it: an aliased `Holder` made
    changes through its `Room &` pass. Test
    `test/Safe/cxx-reached-members.cpp`.
77. **A predicate is only asked (amendment 20, §1).** A callable whose calls
    all return a number or nothing, which a function of the standard library
    takes by value, gives no element and is kept by nothing:
    `std::erase_if(nodes, [&](const auto &n) { return n->name == name; })`
    stored `name` in `nodes` where the elements could hold a borrow, and the
    iterator `std::remove_if` returns held what the predicate captured. A
    view an adaptor makes (`std::views::filter`) holds its predicate still,
    since its type is made for it. A range whose elements erase what they hold
    (a `std::vector` of `std::function`s) was not seen as filled: a callable
    that `std::fill` copies into it is kept, as one that is assigned. Test
    `test/Safe/cxx-predicates.cpp`.
78. **A store through an owner in a lambda (RFC 0052 §5.1).** `n->kind = s`,
    for a `std::unique_ptr` the lambda is given or captured, stores in what
    the pointer owns, and so in the pointer: these were read as a store
    through a plain pointer, whose target nothing followed, and a view of a
    local stayed in a member. So does one in what a plain pointer the lambda
    captured points to (`at->kind = s`), and one in a member of the object it
    captured (`[&] { root.kind = s; }()`), which the body alone, checked as a
    function, does not see end. What a pointer kept in memory points to
    (`holder->node->kind`) is not followed, as nowhere else: it is a
    reference. What is stored is compared by the type of the part it is
    stored in, not of the element that has it. Tests
    `test/Safe/cxx-lambda-stores-owned.cpp`, `cxx-lambda-stores-behind.cpp`.
79. **An object made from its parameters (RFC 0052 §6).** A constructor
    whose body is empty and which gives each member that can hold a borrow
    one of its parameters makes what a list of the arguments would: a
    reference member refers to the argument, a view member points where the
    argument does, and a call of the object no longer ends what its other
    members hold (a scanner's text, by a call that fills the table of names it
    refers to). An object that refers to one that holds views and owns
    nothing (`Parser(Lexer &)`) borrows it: such an argument was read as a
    view, of which only a copy is kept, so the parser could be used after its
    lexer ended. A token copied out of a parser that refers to a lexer
    points where the lexer's views do, and so does one that a lambda cuts from
    a view it captured by reference and steps. An element a container makes with
    `emplace_back` from an object it refers to borrows the object, not what it
    owns, so that a second one can be made. Test
    `test/Safe/cxx-refers-to-view.cpp`.
80. **A map made from pairs (§5).** `std::map<int, std::string_view>
    names{{1, text}}` makes its own pairs from the parts of the list's, whose
    class none of its members names, and was read as holding nothing: what a
    view's elements hold is looked at too. Test
    `test/Safe/cxx-maps-of-views.cpp`.
81. **Callables inside structs, made in place and copied (§1, §5.1).** A
    struct of the program with a `std::function` in it does not say in its
    type what the callable holds. A borrow a lambda captured is now followed
    through every way such a struct is made or copied: in place
    (`commands.emplace_back("quit", [&n] { … })`, `try_emplace`, an
    optional's `emplace`), by a constructor, by `new`, `std::make_unique` and
    `std::make_shared`, and out of a local, an element of a local container or
    a pair of its iterators. Stored where it outlives the borrow, it is
    `escape`; a local container that took one holds what it holds, and ends
    with it. A function of the program given such a struct by reference may
    copy it: the unit's body says whether it does, and when there is none the
    call is `escape`, as passing the callable to a parameter that keeps it
    is. In a function that stores a copy of what a `const Made &` parameter
    names there is no error: each caller is asked.
    (`test/Safe/cxx-callables-in-structs.cpp`)
82. **A member that refers to its own object (§5).** A class whose member
    holds a reference to the object the member is a part of
    (`rules_.push_back(Rule{*this})`, for a `Rule` with a `Game &`) could
    change that object where no borrow is seen to end: the rule reads what a
    member of `*this` points to as another object. It is `escape` where it is
    stored, also in a constructor and also in a function that says
    `WEAVEC_ESCAPES`; the object is given to the call that uses it. A pointer
    in such a struct is kept as a plain one is (`links_.emplace_back(this)`).
    A thread's `this` stays RFC 0046's, and an aliased class owns nothing such
    a borrow points into (RFC 0047 §5.2). (`test/Safe/cxx-own-reference.cpp`)
83. **A callable that captured the object it is kept in (§3, RFC 0052
    §5.3).** A table of commands made of lambdas that capture `this`, in a
    member of the same object, is what most programs write first, and the
    table does end with the object it uses. It is accepted where nothing can
    part the two: the class deletes its copy operations or its moves, is not
    aliased, and holds no lock and no thread. Its _own_ members are those that
    hold, by value, a `std::function`, a container of them, or structs with
    one, with no destructor of the program in them. Three rules keep it sound.
    - A lambda that captures `this` and is kept in an own member changes no
      own member, by itself or by a function it calls; one whose body the
      unit does not have is refused. So a callable does not end while it
      runs, and a loop over the table may call its elements.
    - What a call of a callable in an own member reaches is the object, all
      of it but its own members, and what the object's views point to. The
      flow has a root for it (`Root::except`), and finds it wherever such a
      callable is called: from an element, an iterator, a structured binding
      or a pointer, from a copy, in an algorithm, through a function of the
      program given the table or an element whose body calls one (or is not
      in the unit), and in a `const` member function of the object that does.
      The borrows into the object's other members end there.
    - A copy of such a callable is a borrow of the object. It may go to
      another own member of the same object and to a local that ends before
      it; stored elsewhere, returned, or exchanged with a table of another
      object, it is `escape`. One in an object that is reached through a
      pointer kept in memory is `owner-path` where it is called.

    A class with no copy or move of its own that nothing in the unit copies
    gets the deleted operations as the fix of all its errors (likely,
    `weavec fix`). A local of such a class lives in typed memory (RFC 0048
    §4). A survey reads the default initializers of classes too.
    (`test/Safe/cxx-own-callables.cpp`, `cxx-own-callables-calls.cpp`,
    `cxx-own-callables-changes.cpp`, `test/Driver/safe-fix-copies.cpp`,
    `test/Guards/own-callables.cpp`)
84. **Views into the object's own parts (amendment 59).** A table of interned
    names (`std::unordered_map<std::string_view, int>` beside the
    `std::deque<std::string>` its keys point into) and a lexer that owns the
    text its views point into are common, and amendment 59 refused both, as a
    copy of the object points into the original. A view kept in a member T of
    `*this`, into another member S of it, is accepted if what the unit knows
    of the class shows that it stays good as long as the object does:
    - the class is not copied or moved: amendment 83's test;
    - S and T are private members of the class, it has no friends and is
      neither aliased nor locked, and no function names S or T of another
      object, by a pointer to member or by a structured binding; no nested
      class and no uninstantiated template names them;
    - T holds views, pointers and references to `const` objects only, no
      iterators, nothing that hides what it holds, and ends with no code of
      the program; no other member could change what S owns;
    - the unit has the body of each function of the class, and each is
      checked. By amendment 51's facts none makes a change of S that ends the
      view (a deque, a list, a map or a set grows; so does a vector, for what
      its `std::unique_ptr`s own), except where T is empty on every path: at
      the start of a constructor, and after T was cleared or assigned `{}`,
      until something may store in it again. What a function of the class
      does through another one on `*this` is that one's to answer for;
    - none returns a way to change S, or a reference to or an iterator into T,
      or stores a view of either outside `*this`. A view that is returned is a
      borrow of the object for the caller, who reads that from its type.

    If only the class's copies are left, `weavec fix` writes the deleted
    operations (likely); otherwise the note says the first thing that is
    missing ("empty 'ids_' before 'clear' changes 'names_'"). A default
    member initializer is checked too, which it was not: `std::string_view
    view = text;` in a class that is copied was a hole, and so was a member
    declared before the one it takes a view of.
    (`test/Safe/cxx-own-views.cpp`, `cxx-own-views-changes.cpp`,
    `cxx-own-views-callers.cpp`, `test/Driver/safe-fix-copies.cpp`,
    `test/Guards/own-views.cpp`)
85. **A callable kept by a local (amendments 1 and 23, RFC 0052 §5.3).** A
    lambda that captured by reference could be stored in no variable after it
    was made, so the recursive lambda (`std::function<void(const Node &)> walk
    = [&](const Node &n) { … walk(*k); };`), a local table of commands and a
    list of jobs were all rejected, and what was accepted was read wrongly: a
    `std::function` was taken for the lambda it was initialized with also after
    another one was assigned to it or swapped into it, and a call of one was
    trusted, as calls of the library's functions are, not to change what one
    argument reaches while another points into it (`walk(root, root.name)`).
    A local, or an object, element or member of one, now keeps any callable,
    and its loans say what the callable holds:
    - storing a lambda in a local gives the local's borrow the lambda's loans,
      and so does whatever the library does with a callable or an object that
      holds some: `push_back`, `emplace`, braces, `std::swap`, `std::copy` into
      an inserter. The local is checked as any view is: it does not outlive
      what it points into, it is not returned, and it is stored nowhere that
      outlives the function. A lambda's body sees what its function put in the
      locals it captured;
    - a local `std::function` whose every use calls it, reads it, captures it
      or assigns a lambda to it outside any lambda holds one of those lambdas.
      A call of it runs their bodies, itself included. Of any other local, a
      call may change all that it holds (amendment 1);
    - a callable that a call runs, or that is handed to a function that may run
      it, does not change what holds it: `todo` whose lambda calls
      `todo.push_back(…)`, or `f` whose lambda assigns `f`, destroys the
      closure that runs (`call-alias`). Two callables given to one function, or
      held by one container it is given, do not change what the other points
      into;
    - a call of an erased callable passes its arguments as a call of a function
      of the program does;
    - calling a callable of a parameter ends no borrow of the callables beside
      it: the caller answers for that (RFC 0052 §5.2), so
      `for (const auto &run : callbacks) run();` over a parameter is accepted.

    Inside a lambda, the locals of the function around it still keep nothing:
    when the lambda runs is not known.
    (`test/Safe/cxx-local-callables.cpp`, `cxx-local-callables-errors.cpp`,
    `test/Guards/local-callables.cpp`)
86. **An object with iterators into its own lists moves, and is not copied
    (amendment 59).** A function that built an object with an iterator of its
    own `std::list` in one of its members could not return it: the borrow named
    the local. Where the object is moved part by part (it is returned by name,
    or initializes a local of its type, and no class in it has a move
    constructor that the program wrote), an iterator that amendment 59 lets it
    keep goes along: it is not returned as a borrow, and in a local it is one of
    the new object.
    A copy was not looked at, and an LRU cache copied by its implicit copy
    constructor kept iterators into the list of the original, which `splice`
    then linked into its own. Copying, member by member, an object of a class
    with a list or a tree in one member and iterators of it in another is
    `escape`: by a copy constructor or assignment that the program did not write,
    of the object itself or of one that holds it, and by a function of the
    library that makes an element or an object from it. A class that copies
    itself says how. (`test/Safe/cxx-own-iterators.cpp`)
87. **A position in another container (§5).** `a.erase(b.begin())` was accepted:
    it takes an element of `b` out of `a`. Where a member function of a
    container of the library takes an `iterator` or a `const_iterator`, what it
    is given does not point into another variable or member of the same class:
    `call-args`. After a parameter that is a container (`a.splice(at, b,
    first)`), positions are in that one. The elements of two ranges of one
    container (`v[0].erase(v[1].begin())`) are not told apart, and an iterator
    loaded from memory is not asked. (`test/Safe/cxx-other-position.cpp`)
88. **A constructor changes what it took a view of (§6).** `View(std::string &s)
    : text(s) { s += "…"; }` returned an object whose view was stale at once:
    the caller's borrow starts after the call. A member that keeps a borrow of
    what a parameter owns is followed to the end of the constructor, and a
    change of that by the library, by an assignment, or by a member function
    whose body the unit has read, is `stale-borrow`, unless the member is
    assigned again afterwards. A call of a function the unit does not have the
    body of ends nothing here: a parser that keeps two tokens of a lexer it was
    given (`now(lexer.next()), then(lexer.next())`) is what most such
    constructors are. (`test/Safe/cxx-kept-then-changed.cpp`)
89. **What a view finds, and who has a place for one (§6, amendment 64).** A
    pointer that a member function returned pointed where every view it was
    given does, so `const Item *item = bag.find(command.object());` was
    `stale-borrow`: `item` "points into a temporary `std::string`". A pointer
    or reference to a type that what a view names could not hold is not there
    (the characters of a `std::string_view` hold no `Item`); a
    `[[clang::lifetimebound]]` parameter still says that it is. A view passed
    to a member function that is declared and not seen was kept by its object,
    whatever that is (`quote(s)` in a printer with a `std::ostream &`). It is
    only lent when neither the object, nor what it leads to by a reference or
    pointer that may change it, nor another argument taken so, has a place for
    a copy of the view. And a call through a pointer to a member function
    keeps, as a call of the function by its name, no argument that it takes by
    reference. (`test/Safe/cxx-view-arguments.cpp`)
90. **Chains of calls keep in the one local (§5.3, amendment 85).** In
    `graph.add("a", f).add("b", g)` the second call's object is what the first
    returned, and its callable was kept by "what `add` keeps". It is kept by
    the local the chain starts from when nothing leads from that to another
    such object: no pointer or reference member, no shared pointer, no callable
    that returns one. A struct with a callable that a local's member function
    takes by value (`queue.add({"a", [&] { … }})`) is kept by the local too,
    which then holds its borrows; before, one given in braces was an error, and
    one in a variable was not followed after the call, a hole.
    (`test/Safe/cxx-fluent.cpp`, `cxx-registrars.cpp`)
91. **What an object refers to takes what the object is given (§5).** A view
    given to a local that has a reference to where views are kept
    (`struct Names { std::vector<std::string_view> &all; void add(…); }`) was
    only the local's borrow, and outlived what it points into in `all`. The
    call stores it where the object's own borrows point: a local container
    holds the borrow, and one that outlives the function is `escape`. So does a
    call that is given such an object as an argument, and a callable given to an
    object that has no place for one (a registrar on a bus). Where the unit has
    the function's body, only what it stores outside `*this` counts; otherwise
    the types say what could be. (`test/Safe/cxx-registrars.cpp`)
92. **What the library's templates give to a constructor (RFC 0048 §4).** The
    parameter of a constructor that keeps an address says so
    (`WEAVEC_ESCAPES`), and a local given to the constructor lives in typed
    memory. One given to it by `std::make_shared<Task>(pool)` or
    `tasks.emplace_back(pool)` did not, and the program stopped with
    `stack-escape`. The library templates that are called are read for the
    constructors of the program that they run: an argument of the type of a
    parameter that keeps is kept. Where the function's code is made before
    those templates have their bodies, the constructors of the classes in the
    callee's type stand for them, which can only place a local more.
    (`test/Safe/cxx-kept-forwarded.cpp`, `test/Guards/kept-forwarded.cpp`)
93. **What a result points into (§5).** A reference or pointer that a member
    function returned was a borrow of every argument whose type could hold one,
    so `cache.get("a")` of a cache with string keys was a borrow of the
    temporary `"a"`. Where the unit has the function's body, the result points
    into an argument only if the body shows that it may. Three more facts are
    read. An rvalue reference to an object with no views is given up by the
    caller: a result that is no rvalue reference does not point into it, which
    the callee is held to ("what is returned points into 's', which its caller
    gives up"). A defaulted assignment returns its object. A `std::function`
    made from a function pointer, a variable or not, holds nothing. The other
    way around, a `const` member function that returns a reference or pointer
    that is not to `const` (`std::unique_ptr`'s `operator->` and `get`) read its
    object, so that a lambda with `w.v->clear()` ended no borrow, and a thread
    with it only read `w`: what is done with the result now counts as done to
    the object. (`test/Safe/cxx-results-apart.cpp`, `cxx-shallow-const.cpp`)
94. **Callbacks that change something else (§1).** The loop of an entity
    registry, `registry.each<Position>([&](auto id, auto &at) { … })`, whose
    body asks the registry for another component or posts to a queue beside it,
    was `call-alias`.
    1. A lambda that uses a captured struct only by its members changes only
       the members that it does not just read, so `world.events.push(e)`
       leaves `world.registry` alone, and what a view among its members points
       to only if it names that member.
    2. A lambda that only adds to maps with stable elements (the table's `adds`
       and `rehashes`, and member functions whose bodies end nothing but
       iterators) moves no element. Passed beside the object, it is accepted if
       the body of the callee is in the unit and is as good with each call of
       that parameter ending the iterators into the object: the body is read
       again with those ends, and must only call the parameter, or hand it to a
       function for which the same holds. A range-based `for` over a
       `std::unordered_map` holds an iterator across the call, and is still an
       error; one over a copy of the keys is not.
    3. An object that is followed only for the polymorphic objects it owns is
       changed as an owner is, and what a member function's body does not store
       of a lambda it is given by reference the object does not keep.
    4. Which locals only refer to objects, and survive what moves none, is read
       through a struct of the program and the library's classes that hold
       objects of their type arguments (the table's new class clause `values`:
       `std::tuple<Position *, Weapon *>`), but not through iterators.

    (`test/Safe/cxx-callback-adds.cpp`, `cxx-callback-members.cpp`,
    `cxx-callback-parts.cpp`, `cxx-callback-again.cpp`)
95. **A callback that looks into the object (§1).** Any lambda with a capture
    into an object that the callee changes was `call-alias`, also where it named
    the object itself: `table.each([&](Row &row) { n += table.size(); })`. Such
    a lambda looks into the object anew when it is called, and is accepted. What
    can be stale is a borrow it holds from before the call, by copy or, which
    was a hole, by reference (`[&] { return *it; }`): it is an error if it
    points into what the body of the callee changes.
    (`test/Safe/cxx-callback-reads.cpp`, `cxx-accepted-forms.cpp`)
96. **A lambda that captured a copy of a callable (§3).** `[f = other] { f(); }`
    holds what `other` captured, but was taken to own it where it was stored in
    another object (`bus.on = [f] { f(); }`), so that a local captured by
    reference was used after its scope. The callables a lambda captured by copy,
    alone or in a struct, are now judged as if they were stored themselves. With
    libc++, whose `std::function` takes its callable by value, the same was
    missed where one is returned, and a callable in a struct where an iterator
    of a `std::vector` leads to it. An algorithm that fills an output
    (`std::copy`) stores nothing in the range it reads.
    (`test/Safe/cxx-copies-of-callables.cpp`)
97. **Moving a member out of a parameter (RFC 0044 §5).** `state_ =
    std::move(other.state_); id_ = std::exchange(other.id_, 0);`, the move
    assignment that everybody writes, was `stale-borrow`: `other` is a borrow
    of its caller's object, and the move of a member ended it. The parameter
    itself names the object, which is still there, and what of it was moved is
    known by name (`owner-moved`). Such a move now ends what points into the
    member, and any other reference to the object, but not the parameter.
    (`test/Safe/cxx-moved-members.cpp`)
98. **How deep a result is (RFC 0052 §3).** What a function returned was one
    step inside the argument it could point into. `std::span<const int>
    row(const std::map<int, std::vector<int>> &m, int k)` points two steps in,
    so `m[1].push_back(4)`, a change one step in, did not end it, and the span
    was read after its vector moved: an accepted use after free. So did a
    reference, a `std::unique_ptr` of an object with such a view in it, and a
    reference that a callable of `std::views::transform` gave. The loans of
    such a result (of a function of the program whose body does not say where
    it points, of a constructor of the program, by whatever function of the
    library it is run, and of a view that calls something) now say that they
    may be deeper, if the root can own what the result names. A change of an
    object in the same root, at any depth, then ends the borrow if the object
    can own, by its type, what the borrow names: `rows[0].name += "x"` ends a
    `std::string_view` that `nameOf(table, 1)` gave, and neither a `Row &` nor,
    if it changes `cells`, the view. The changes that `facts` lists have their
    types with them.

    `std::as_bytes(ints)` gave a view of nothing, because bytes are no `int`: a
    view of `std::byte` made by the library now points where its argument does.
    (`test/Safe/cxx-results-deep.cpp`)
99. **Calls through a pointer (RFC 0044 §6).** A call through a pointer to a
    function had no parameters, so that nothing it was given was changed, moved
    or asked about: `f(names); use(first);`, where `f` is a `void
    (*)(std::vector<std::string> &)`, was accepted, and `f(names,
    names.front())` too. A parameter is now made from the function type for
    each argument. A call `(this->*handler)(items_.front())` is `call-alias` as
    `clear(items_.front())` is, if the type of the member function is not
    `const`; and the calls that `std::invoke` and what `std::mem_fn` made pass
    on, to a pointer or a callable with one call operator, are read as these
    calls. What such a call changes of its arguments is what its type says, not
    everything. (`test/Safe/cxx-called-through-pointers.cpp`)
100. **A view kept where nothing shows it (§7).** A member function that stored
    a `std::string_view` parameter in a `std::any`, or in a `std::function` by
    a functor or a binder that holds it, was accepted, and its callers saw
    nothing: only a lambda that captured one was `escape`. All are now, unless
    the parameter says `WEAVEC_ESCAPES`. With that, an object has no place for
    a view (amendment 89) in a callable of its own: a class with a
    `std::function` and a stream keeps nothing of the `std::string_view` its
    handlers are given, called by name or through a pointer, where the fix was
    to declare that the caller's string escapes.
    (`test/Safe/cxx-kept-hidden.cpp`)
101. **What a step of a view of a range may change (§1, §4).** A step of a loop
    over `rows | std::views::filter(keep)` was taken to change all that the
    view's callables reach, whatever they do: of two nested loops over views,
    `for (const Row row : rows_of(sheet)) for (int value : row.values())`, the
    inner one ended the outer, though each lambda reads a `const Sheet &`. The
    callables are in the view's type, so what a step may change is now read
    from them. What a callable *holds* it leaves as it is if what it names is
    `const` (with nothing in it that `const` does not cover: `mutable` owners,
    views that write, callables) or owns nothing, or if it is a lambda whose
    body changes nothing it captured, read in the function that wrote it, once.
    Another lambda that a lambda captured, or an object of a class with a call
    operator that is not polymorphic, is read in the same way, by its type.
    What it is *given* it leaves if each parameter is a value that writes
    through nothing, or a reference to `const`. A `mutable` call operator, a
    callable that the library erases (a `std::function`, `std::cref` of one),
    and a range or iterator class of the program are taken to change
    everything, as before. Globals follow §7 as before.

    The other way round, a step's change was one level too deep: an iterator of
    a view points *into* the range, and so into what the view's callables
    captured too, so that `auto all = std::views::iota(0, 3) |
    std::views::transform([&rows](int i) { rows.clear(); return i; });` could
    be stepped while a reference to an element of `rows` was held, if the
    lambda was made in a member function. What a callable holds is now changed
    itself, not only what is in it; the views and iterators the loop steps are
    left out, as they are the view's own.

    `range | adaptor` calls nothing that the adaptor holds.
    (`std::views::filter(f)` still counts as a call of `f`, as any function
    given a callable does.) An error for a step nobody wrote names the loop, "a
    step of the loop over 'all', whose callable may change 'rows'", and no
    longer `__begin2`.

    Tests: `test/Safe/cxx-view-loops.cpp`,
    `cxx-view-loop-callables.cpp`, `cxx-view-loop-functors.cpp`,
    `cxx-view-loop-pointers.cpp`.
102. **`mutable` parts and the library's `const` functions (§7).** A call of a
    `const` member function of a class with a `mutable` owner ends the caller's
    borrows into the object. A library class has one if an element does, so
    that `for (int next : tasks_[task].dependents) submit(shared_from_this(),
    next);` ended where the class has a `mutable` member of its own
    (`std::enable_shared_from_this<Run>` names `Run`), and `for (const Run &run
    : runs)` in a `const` function ended at its own `begin()`. A `const` member
    function of the library changes such a part only by calling a function of
    the element's, so one that calls none (amendment 54's, those of a smart
    pointer, and those of a class the table calls `shareable`) leaves the
    borrows. One that compares, hashes or copies elements ends them as before.
    Test: `test/Safe/cxx-mutable-elements.cpp`.
103. **Functions that call each other (amendment 51).** What a function does
    with what it is given is read from its body, and one that comes back to
    itself again until that no longer grows. A function read on the way was
    read anew for each path to it, and after sixteen readings nothing was known
    of it, so in a class of functions that print a tree through one another, a
    second `enclosed([&](Printer &self) { self.print(*node.left, own); })` was
    `escape`, where the first of the same shape was not. Such a function is now
    read once in each round of the one whose facts it needed, which goes on as
    long as any of them says more than in the round before; then all of them
    are known. The work is the number of functions times that of the rounds.
    Test: `test/Safe/cxx-mutual-calls.cpp`.
104. **Which classes keep callables that capture their object (amendment 83).**
    An object that is not copied may keep a callable that captured `this`, and
    a call of one that it keeps then changes the object. Such a class was one
    with any lambda that captures `this`, and so a command with a
    `std::function` given by its constructor, whose `const` function passes
    `[this](const RowView &row) { return keep_(row); }` with a member of its
    own, was `call-alias`: that lambda was the only one. A `const` member
    function stores nothing in a member that is not `mutable` (and a `mutable`
    one never keeps such a callable), so neither its lambdas nor its missing
    body count. A copy of a `std::function` that somebody else made still
    captures nothing of the object (RFC 0052 §5.3).

    And what is passed beside such a callable may be a member that owns
    nothing, such as a pair of numbers: it is where it was however the object
    changes, so passing it by reference is no `call-alias`. A member that owns
    something, and an element of one, are.

    The note that proposes a parameter in place of the capture keeps the
    object's `const` and its grammar. Test: `test/Safe/cxx-kept-by-const.cpp`.
105. **The note on an object whose callables borrow (amendment 64's facts).**
    `history.execute(sheet, make())`, where an observer of `sheet` adds to a
    local, is `escape`: a function that this file does not see may copy the
    sheet, and with it the callable, into the history, or into something that a
    command shares. That everything named here ends before the local does not
    show that it does not, so the rule stays. The note now also names what the
    callable can hold where it changes the local, a
    `std::shared_ptr<weavec::cell<int>>`, and that a function whose body the
    file has is read. Test: `test/Safe/cxx-observed-lent.cpp`.
106. **A view of `const` that leads to a polymorphic object (§6, D5).** `struct
    Context { const Source &cells; std::span<const Range> args; };` changes
    nothing by its types, and a function given one may call `cells.read(i)`,
    whose object the caller made from its vector. A direct call of `c.cells`
    ended the caller's borrows of the vector already; a call given `c` did not,
    nor did a lambda that captures `c`. A call of the program now reaches what
    the objects that such a view leads to were made from, as far as the caller
    knows them: a parameter's object has no loans, as before. A borrow into the
    same thing passed in the call, in `c` itself (`evaluate(Context{e, all})`)
    or beside it, is `call-alias`. A function whose body the unit has and which
    calls none of them ends nothing, and neither does a lambda that uses only
    the other members. Test: `test/Safe/cxx-polymorphic-named.cpp`.
107. **What the members of an object may do to one another (§5, §6).** Found by
    writing a build tool of 5,000 lines in Safe C++ (a graph, a scanner, a
    writer, observers), where these were most of the errors on correct code:
    - *A polymorphic object the function was handed.* What a class derived from
      it might hold was taken to be in it: a `const FileSystem &` member made
      each call of `scan.visit(1)` one that could change anything that `scan`
      refers to, and a `std::ostream &` a loop over a `const Graph &` one that
      `add` ends. Of an object that a parameter or a member refers to, the
      function knows no more than its class says, and neither did its caller
      when it made it from borrows that it still has (§6); its class is
      what is read. One that the function made itself, or was given back by a
      call, is judged by what it was made from, as before.
    - *A struct of references.* `struct Context { const Graph &graph;
      FileSystem &files; };` is how a program passes several things at once. A
      change through one reference member of a parameter ended borrows of what
      the others refer to. The members are apart if a change through the one can
      end, by their types, nothing of the other, or if whoever made the struct
      gave it two objects that are: that is now checked where it is made, in
      braces and in a constructor's initializers, and is `call-alias` (`Ctx
      c{v, v[0]}`; a class with `rows_(rows), first_(rows[0])`). It is the rule
      of two arguments, for two members. That check also closes a hole: a class
      whose constructor bound both, and whose member function changed the one
      and read the other, compiled. A lambda that changes `context.files` ends
      borrows of that member, and is passed beside `context.graph`. A plain
      pointer among the members is a reference (RFC 0058).
    - *Nothing can be stored in a struct that holds only references*, to objects
      that keep no views: a call that is given one leaves no borrow in it.
    - *Types that cannot meet.* Two arguments of which the one could end nothing
      that the other names, by their types (a `Scope` that owns names, and a
      `Source`), may be parts of one object.
    - *Pointers that are copied.* A pointer that a function reads from a
      container and puts in a pair, an optional or another container points
      where it did, and not into the container: `std::pair<Edge *, int>
      next(ready.front(), 1); ready.pop_front();`. The same read into a plain
      local was accepted.
    - *Assignment of a container.* `rule.bindings = block();` copies or moves
      the elements: they point into nothing of the container they came from.
    - *A copy that leaves a lock* (RFC 0046 §6) of a struct, an optional or a
      container of plain pointers is a value: `std::optional<Task *> pop()`.
    - *Advice.* An error about a view kept through a parameter names
      `WEAVEC_ESCAPES`, and the function that says it is accepted; no copy is
      offered for an argument that the callee keeps; and `WEAVEC_SENDS` on a
      template's `T item` says nothing of the instantiations whose type hides no
      callable, so that the fix which writes it is right for all.
    - *`extern char **environ;`*, as its manual page says to declare it, is the
      global of the library's row, whether or not a header declares it.

    Tests: `test/Safe/cxx-members-apart.cpp`, `cxx-polymorphic-held.cpp`,
    `cxx-popped-pointers.cpp`, `cxx-locked-values.cpp`, `cxx-environ.cpp`,
    `test/Driver/safe-fix-sends-template.cpp`.
108. **A view that is only lent (amendments 64 and 89).** A caller that does not
    see the body of a function takes a view it gives to be kept, if the object
    has a place for one. Two kinds of function keep none, and could not say so.
    - *`std::string_view intern(std::string_view WEAVEC_BORROWED text);`*, of a
      table whose views are of its own strings: the function keeps nothing of
      what `text` views. Its body is checked (`escape`), and its callers may
      give it a temporary. The annotation is for a view passed by value;
      elsewhere it is `bad-annotation`, as a pointer or reference with no
      annotation is lent already. The note of the caller's error names it.
    - *A virtual function* is called where its class is not known, so nothing
      about the object shows what an override does with a view. It keeps none
      unless its parameter says `WEAVEC_ESCAPES`, which each override, and the
      function it overrides, then says too: `observer.message("done: " + name)`
      compiles, and an override that stores its `text` in a member does not.
      This was accepted before, at the price of an error at each caller.

    A constructor is neither: what it is given, its object shows. Test:
    `test/Safe/cxx-lent-views.cpp`.
109. **What a function is given is apart (§2; RFC 0043 §5, RFC 0044 §9).** A
    function believes that its parameters are apart (X-A2). Four calls that
    break this were accepted:
    - *An object beside what it refers to*: `sum(task, v)`, for a task that was
      made from `v` and clears it; the same behind a `std::unique_ptr`, in a
      class with a `std::vector<int> &` in it, and in a constructor or a braced
      struct that binds both (amendment 107 looked only at what the members
      refer to, not at what that refers to). It is `call-alias`, unless the
      unit has the callee's body and that changes nothing it is given.
    - *An element beside its container*: `fill(v[0], v)`, `root.kids[0].add(root)`.
      The callee may read what the element owns through the container. The
      other order was an error already.
    - *Two elements that may be one*: `join(v[i], v[j])`. Elements at different
      constants, or at `i` and `i + 1`, are two, and so are two members of
      different names in a class that is not part of itself. `std::swap` and
      the rest of the library are trusted with them.
    - *Two objects that refer to one*: a parser and a checker with one list of
      errors. Programs are made like this, so it is no error to pass the two,
      or to keep them in one class. The callee does not believe them to be
      apart: a change through one ends the borrows into what the other refers
      to, if the types say that both may refer to an object that owns what the
      borrow names. Of a view that a call on the parser returned it is not known
      what it is into: if the parser refers to something else that owns such
      data (its text), it is taken to be of that. This is trusted, as part of
      X-A2.

    Nothing of this is asked of what owns nothing a borrow could be into: two
    objects may count in one integer, and write to one `std::ostream`, which
    may now be passed beside an object that writes to it. And a constructor
    whose body the unit has, and which calls nothing unknown, stores nothing in
    its other arguments, so `Builder builder(graph, *runner, observers);` does
    not make `runner` a borrow of what the observers write to. Test:
    `test/Safe/cxx-arguments-apart.cpp`.
110. **What only reads stays so (amendment 109).** A `Graph` that was given
    `load(options.manifest)`, by a `std::string_view`, may hold that view. `run(
    options, graph)` was an error, as the graph holds objects of a program's
    polymorphic class, which could write. But not through this: what a function
    takes from a view that writes nothing cannot be used to write. A loan says
    so (`Loan::reads`), and amendment 109 skips it. One that was taken from a
    reference to what is not `const` counts as before.
111. **What a program's own classes show.** Found by converting an editor and
    its commands (GNU ed in Safe C++), each an error on correct code:
    - *A member that holds no view* is no part of what a reference member beside
      it refers to: in a `Command &` with `Text &text; Flags print;`, a change
      of the text leaves a borrow of `command.print` alone, as it did in a
      `Command` passed by value.
    - *An accessor that returns a member or its argument*, `name.empty() ?
      name_ : name`, pointed into the whole object, and the error named a
      member that has nothing to do with it. Amendment 51's facts now keep the
      parts of `*this` that such a function returns; what its argument names is
      added where it is called, as before.
    - *An iterator of a list that a member function finds* (`last_ = seek()`)
      is what amendment 59 allows, as is one that the function gets itself.
      The note of the error for other iterators no longer says that a class
      which cannot be moved "breaks when it is moved".
    - *A library object that owns what it holds* copies an argument of the type
      of one of its template's arguments: the deleter of a `std::unique_ptr`,
      which was taken for a borrow of the temporary it is made from. What the
      deleter's own members point to is borrowed.
    - *A handle of the C library* holds no borrow by its type: a struct that the
      headers only declare (`DIR`), or whose members all have reserved names
      (`FILE`, whose buffers are `char *`). A class with a file kept, by its
      type, the name it was made with. What a handle does keep, the table says
      (`kept`).

    Test: `test/Safe/cxx-parts-apart.cpp`.

112. **A part of a larger object (§6).** The rules read what a call may change
    from types, and a `Base &` may be a part of a `Derived`. For a polymorphic
    base they expect any class (D5). For another they expected none, so
    `trim(derived)`, with `static_cast<Derived &>(base).items.clear()` in a
    function that takes a `Base &`, left a reference into `items` alive. Nor
    could the caller know of it, when `trim` is in another file.

    The place that can know is the conversion. Safe code converts a base to a
    derived class only where whoever sees the base can tell: it is polymorphic,
    or names the class (`Base<Derived>`), or the rest of the derived class owns
    nothing that a borrow can be into. The rest is `pointer-cast`, and the note
    gives the base a virtual destructor. A `const` conversion is no exception,
    since a function may return a reference to what it finds there.

    A class that names a class derived from it reaches what that one does:
    `table.reset()`, inherited from `Resets<Table>`, may change the table's
    rows, and its body says which.

    What is left is a base that becomes a `void *` first and is then read as
    the derived class. The run-time check of that conversion passes, as the
    object is there, and no rule connects the two. Test
    `test/Safe/cxx-derived-owners.cpp`.

113. **What a file does not see of a class (§5).** Whether a class holds views
    is read from its members, and two files of one program could read it
    differently. Both of these compiled as safe, and read a freed string:

    - *A class that is only named.* A file that has a
      `std::vector<Holder<std::string_view>>` member and calls nothing of it
      never makes `Holder<std::string_view>`, so the class seemed to hold no
      view. Before the rules run, the compiler now completes the template
      classes that the members of the unit's classes name
      (`SafeComplete.cpp`). One that cannot be completed, or a template that
      never ends, is left as it was, and nothing is reported of it: a program
      that compiles without WeaveC still does.
    - *A hidden implementation*: `struct Impl; std::unique_ptr<Impl> impl;`. The
      file that defines `Impl` sees the views in it, and one that includes the
      header does not. So a function that stores a view there says so, with
      `WEAVEC_ESCAPES` on the parameter, and the store is an error without it.
      A class with a hidden part and a function that says so is a view for
      whoever includes it, with the loans of what it was given.

    A part is hidden if another file defines it, one that the class's own file
    does not include. One that is defined below the class in the same header
    needs no annotation. Tests `test/Safe/cxx-hidden-parts.cpp`,
    `cxx-unnamed-parts.cpp`.

114. **What a call only does with what it is given (§3, §4).** From a server that
    was written with these rules:

    - *A function that only reads* (`int fd() const { return fd_; }`) ended a
      `std::span` into the string of another object, since any call of the
      program may change what the types allow. If the file has the body, and all
      that is in it are reads, arithmetic and calls of functions like it, it
      ends nothing.
    - *A view that is only lent* (`WEAVEC_BORROWED`) was kept, by a library
      function that looks for it (`map.find(name)`), or by a lambda that passes
      it on as lent.
    - *A lambda that is given to a function* beside something with a place for a
      view leaves its captures there only if its body does so, if it returns
      nothing and is given nothing that it could hand them to.
    - *A struct with references and numbers* alone has no place for a borrow, in a
      lambda's body as anywhere else.
    - *A function of the file that takes a view by reference* (`void
      execute(Writer &)`) keeps what its body keeps.

    Test `test/Safe/cxx-only-looks.cpp`.

115. **A range of views is copied (§5).** `wanted.insert(wanted.end(),
    step.args.begin(), step.args.end())` left borrows of `step` in `wanted`,
    since that is where the iterators point. A container whose elements are of
    the type that the iterators point at copies them, and holds what they hold.
    The same goes for `assign` and for a constructor. Two arguments of the type
    are a range; a `std::unique_ptr`, which is given one pointer, is none.
    Test `test/Safe/cxx-copied-elements.cpp`.
116. **A function that keeps nothing of its object, and trees whose nodes know
    each other (§5, §7).** An agent converted TinyXML, a document of nodes with
    owning links down and plain links up, whose classes are `WEAVEC_ALIASED`.
    Most of the errors that it could not explain came from one assumption:
    what an aliased class is given, it may keep.
    - The assumption is gone where the rules check the opposite. A function
      that stores a pointer to anything but an aliased class without
      `WEAVEC_ESCAPES` is an error in its own body, so its callers believe
      that it does not (`set_value(buffer)`, `edit(&step)`, `read(file)`). The
      exceptions stay: a view that a parameter refers to, and a holder that is
      not aliased. For an aliased class, whose functions may keep an address
      without a word, a body in the same file that keeps none is believed; so
      is that of a constructor, for a temporary.
    - `WEAVEC_BORROWED` says it where no body is in sight. After a member
      function's parameter list, it keeps nothing of its object but in what it
      returns: neither the address nor a view of a part (`parse(p, context)`,
      `clone()`). On a reference or a pointer to an aliased class, the function
      keeps no address of it. Both are checked in the body, and hold for the
      functions that override the one that says it. This is no new annotation:
      it says of the object what amendment 108 says of a view.
    - `nullptr` is no object to borrow from, and an object that a library
      function returns by value, of the type of the argument, is that one's,
      moved (`n.next = std::exchange(rest->next, nullptr)`). A name for one of
      two places (`auto &link = c ? before->next : first`) is each of them.
    - A constructor whose body only assigns members (`Handle(T *n) { node = n;
      }`) is read as one that initializes them.
    - A body that only looks (amendment 114) may have a loop, and locals that
      are numbers or pointers, and may compare values of the library. Such a
      function changes nothing of an argument that is not `const`, so that a
      template that finds a node may serve both a `const` function and its
      twin.
    - `FILE *` from a function of the program is no object of the thread's own
      (RFC 0046, amendment 26): the C library makes them.
    Which records switch with a type is found once for each type, by a worklist:
    the recursion was exponential in the classes that name each other, and took
    3 s for one file of the conversion.
    Tests `test/Safe/cxx-keeps-nothing.cpp`, `cxx-tree-edits.cpp`.
117. **A member that can own nothing of the kind (RFC 0052 §2).**
    `Row &row = find(app, id); write(app.log, row); row.value` was
    `stale-borrow`: `find` does not say where in `app` the row is, so that a
    change of any member ended it. A member that cannot own what the borrow
    names, by the search of types that decides what a call reaches, leaves it
    alone. A polymorphic object, a callable and what holds characters may own
    more than their types show, and end it as before.
118. **What a member function changes through what its object refers to
    (amendment 109).** `void list() { list(options_.roots); }`, where
    `options_` is an `Options &` and the other `list` clears it, was accepted:
    the call names its object by `this`, a pointer, and the search of what a
    call may change through an object asked for the object's class where it had
    a pointer's type. The same call as `l.list(l.options_.roots)` was an error.
    It now is one by `this` and by any pointer. A `const` member function was
    exempt too (RFC 0044 amendment 3, RFC 0052 amendment 3), although `const`
    does not reach through a reference member: `void clear() const {
    options_.roots.clear(); }`. It ends what it reaches as another does, unless
    the unit has its body and that changes nothing so. A pointer member and a
    `std::shared_ptr` are as they were: safe code changes no owner through a
    pointer kept in memory (`owner-path`).

    What this would reject and is correct: an object that was given its options
    as `const`, and draws on something polymorphic
    (`explicit Printer(const Options &options)` with a member
    `std::unique_ptr<Surface>`). A borrow that a call takes for a parameter that
    is a reference or a pointer to `const` is one that only reads, if what it
    names has no `mutable` owner, and it stays one in the object that is made:
    a call of that object changes nothing through it. A class handed another
    object that may change the options is seen where both are handed over
    (amendment 107).

    A handle of the C library (`FILE`) leads to nothing of the program's,
    whatever its members are. Test `test/Safe/cxx-through-this.cpp`.
119. **A constructor that hides a borrow (RFC 0052 §3).** `explicit
    Editor(Options &options) : surface_(std::make_unique<Text>(options)) {}`,
    where `Text` keeps the reference and `surface_` is a
    `std::unique_ptr<Surface>`: a caller sees a class that borrows nothing, and
    `return Editor(options);` of a local dangled. A function that returns such
    an object, and a member function that stores one, had to say so; the
    constructor was taken to be followed by its caller, which holds only if the
    class (a member that could be such a reference) or the parameter shows it.
    One that shows neither is `escape`, and asks for `WEAVEC_LIFETIMEBOUND` on
    the parameter, after which a caller holds the borrow as long as the object.

    Making an object from an lvalue counted as a change of it wherever a
    constructor takes a reference that is not to `const`
    (`std::make_unique<Text>(options)` ended every borrow into `options`). A
    constructor whose body the unit has, and that changes nothing it is given,
    does not. Test `test/Safe/cxx-constructor-hides.cpp`.
120. **What a formatter is given (§6).** A `std::formatter` of the program's
    returns `std::format_to(context.out(), …)`, or what the formatter that it is
    derived from returned for a part of the object. Both were errors: the result
    was taken for a borrow of `context`, which its type does not show, and the
    formatted part for one that `context` keeps. The library makes a context for
    the call: its members return a copy of what the library put in it, and it
    keeps nothing of what is formatted. The table says so (`class
    std::basic_format_context : context`, the parse context, and the buffer
    that libc++'s `out()` writes to, which an older one refers to its owner from
    with a `void *`). An iterator
    into a buffer of the function's own is still not returned. Test
    `test/Safe/cxx-formatters.cpp`.

121. **An assignment that the compiler wrote reaches nothing (§3).** `t.cb = c`,
    where `Callback` holds a `std::variant` and a `void *`, was a call that might
    change whatever the `void *` led to, `t` itself included. A copy or a move
    that the compiler wrote, of a class none of whose parts is copied, moved or
    destroyed by a function of the program (amendment 55), runs nothing that
    could. Test `test/Safe/cxx-sibling-members.cpp`.
122. **A container is not what a member beside it leads to (§3).** In
    `d.used.push_back(it->second)`, where `it` is into `d.vars` and both hold
    `double *`, the object of the call stood for `d.used` and for all that `d`'s
    pointers lead to, and so did the iterator: the call ended it. A member
    function of a container of the library changes the container. Where the
    call's object is written as a member of an object that the function names,
    with no pointer or reference on the way, only that member changes. Test
    `test/Safe/cxx-sibling-members.cpp`.
123. **What a local owns (§3).** `auto p = std::make_unique<Parser>();
     p->add(&x);` was an `escape`, and `Parser p; p.add(&x);` was not. The
     callee's object is the local's here too: through members, elements of the
     library's containers and what a `std::unique_ptr` points to, and no pointer
     or shared pointer. This holds for classes whose borrows are plain pointers.
     A container of objects that hold borrows, changed itself
     (`words.pop_back()`), leaves what those point to, as amendment 122 has it
     for a member. Amendment 122 went too far: `for (Text &t : texts)
     t.words.clear();`, with a `std::span<Text>`, ended no borrow into the
     words, since what a reference refers to was taken for what the variable's
     own pointers lead to. Only a borrow through the variable that is named is
     left out. Tests `test/Safe/cxx-says-kept.cpp`, `cxx-loaded-structs.cpp`,
     `cxx-constructor-changes.cpp`.
124. **What a member function returns.** Four things about a value that the type
     of a result does not show, or that a body here does: (a) a member function
     that returned an object of a class with virtual functions made from what
     `*this` holds or refers to (`return std::make_unique<Names>(scope_);`, a
     `std::unique_ptr<Evaluator>`) was accepted, and its callers saw no borrow.
     This was a hole: the evaluator read a scope that had ended. It is `escape`
     now, unless `[[clang::lifetimebound]]` stands after the function's
     parameter list; and callers read that attribute for such a result, which
     they did not. If the body is here and returns only borrows of what the
     object refers to, the borrow is of that; otherwise it is of the object. (b)
     A call operator of the program's own class is read as a function with a
     name is, in place of as a callable that may give out anything. (c) What a
     function called on `this` returns, `catalog_.table(name)`, is what that
     body reached and nothing in `*this` (`root_ =
     std::make_unique<Scan>(table(name));`). (d) A class whose only views are
     iterators into its own list keeps no other view that it is given: an
     iterator's link to its own type was followed to a depth and then called a
     maybe. Tests `test/Safe/cxx-made-from-members.cpp`, `cxx-lru-pools.cpp`.
125. **A parameter that says it is kept.** What is returned may hold a reference
     to a parameter marked `WEAVEC_ESCAPES` in a type that does not show it: the
     caller knows that the address may be kept (its local is placed in typed
     memory, and a block waits for a sweep), as if it had been stored in a
     member. What the parameter's object owns may still not go there. The note
     proposes `WEAVEC_ESCAPES` where the class is `WEAVEC_ALIASED`. Test
     `test/Guards/refs-returned.cpp`.
126. **Polymorphic objects copied and hidden (§6; amendments 36, 100, 119).** A
     `std::shared_ptr<const Function>` may hold a borrow that its type does not
     show, so a copy of one is as good as what it was copied from; but what was
     copied out of a view counted as a borrow *of the view*: `Value
     first(std::span<const Value> args) { return args[0]; }`, where a `Value` is
     a variant with such a pointer, was `escape`, in an interpreter on nearly
     every built-in function. What a function of the program, a function
     pointer, a `std::function` or a library constructor
     (`std::vector<Value>(first, last)`) returns or stores from a parameter that
     leads only to polymorphic objects (a reference, a pointer, a span, an
     iterator, an array) now holds what those objects were made from, not the
     place they stood in. A member function that takes one by `const &` may copy
     it too, which had been missed. A view given to an element of a library
     container whose class has no place for it (`parts.emplace_back(text)`)
     gives nothing. The converse was missed where the borrow is a *view*: a
     function that puts a `std::string_view` or a span that it was given into a
     polymorphic object in a member, in its constructor or behind a parameter
     (`out = std::make_shared<Name>(text)`) hides it from its callers, as
     amendment 100 says of an erased one. It is `escape` now, and asks for
     `WEAVEC_ESCAPES` (`WEAVEC_LIFETIMEBOUND` on a constructor); callers hold a
     class by what its constructors mark so, though its members do not show it.
     And an object that refers to the *whole* of what it was made from keeps
     that borrow when what this owns changes: `Printer printer(out); out <<
     "done";` ended `printer`. That is so for an object of a class that the call
     names (`Printer printer(out)`, `std::make_unique<Printer>(out)`), if all
     that its members name is something that the argument cannot own; and for
     what a function returns of a reference to a library class that lends
     nothing it owns (a `std::ostream &`; not a `std::ostringstream &`, which
     has `view()`). A lambda that returns a polymorphic object returns what its
     body makes it from, read as a member function's body is: `P made =
     std::make_shared<Ref>(x); return made;`, with `x` captured, had been
     missed, and `std::visit([&](const auto &node) { return eval(node, at); },
     expr.node)` was `escape`. And what a member function is given by a lambda
     that captured `this` is asked of the class, not of the pointer; a number
     keeps nothing of what it was read from. Tests
     `test/Safe/cxx-polymorphic-copies.cpp`, `cxx-polymorphic-hidden.cpp`,
     `cxx-polymorphic-whole.cpp`, `cxx-lambda-results.cpp`,
     `cxx-lambda-visits.cpp`.
127. **Views made of the elements of a range are of what the elements own.**
     (2026-12-27) A container of views that a range of owners fills
     (`std::vector<std::string_view> names(lines.begin(), lines.end())`,
     `assign`, `insert`, `std::copy` and `std::ranges::transform` with an
     inserter or an iterator, `std::ranges::to`) held a borrow of the elements
     themselves, as the iterators did, which only a change of the range ended.
     `lines[0] = other;` changes no element's place and frees what `names[0]`
     points to: a read after it was accepted. Such views now hold a borrow of
     anything in the range that their type could name, as the result of a
     function of the program does (amendment 98), and so does a view that the
     body of a lambda stores of what it is given (`[&](const Node &node) {
     names.push_back(node.tags[0]); }`). A container of the elements' addresses
     (`std::vector<const Node *>`) is not one of these. Test
     `test/Safe/cxx-views-of-elements.cpp`.
128. **A handler is reached with the `try` block's locals ended.** (2026-12-27)
     RFC 0044 §10 gives each call that may throw an edge to the handlers, with
     what was moved and ended by then. Clang's CFG puts no destructor and no end
     of a lifetime on such an edge, so a handler (and what follows it) read a
     view of a local of the block as if it were alive (`try { std::string s =
     text(); v = s; may_throw(); v = "ok"; } catch (...) {} return v[0];`), and
     took a lock that a guard in the block had given back to be held. On the way
     to the handlers every local that the block declares ends now, the last
     declared first. Also: a pointer local assigned through a reference or a
     pointer to it (`const char *&at = p; at = other.c_str();`) holds what it is
     assigned, as a view did. Test `test/Safe/cxx-exception-edges.cpp`.
129. **A view returned from a reference parameter is seen by its callers.**
     (2026-12-27) RFC 0044's amendment 4 says where a caller takes a view that a
     function of the program returns to point: into the object of a member
     function and where the views passed by value do, and into the reference
     arguments only where there is neither, so that `map.find(std::string("k"))`
     is not tied to its key. Nothing held a function to it: `std::string_view
     lookup(const Table &table, std::string_view key)` returned what `table`
     owns, `std::string_view name(const std::string &s) const` its argument, and
     a caller read the view after either was gone. Now, where every caller has
     the body (a function that is `static`, `inline`, in its class, a template
     or a lambda, and is not virtual), a caller reads it: the result is also of
     each reference argument that some `return` gives a borrow of, or whose type
     holds views or callables, which the body cannot name; and of any whose type
     could lend it if the body is not understood, or for a `std::function` or a
     pointer to a function. Any other function says `WEAVEC_LIFETIMEBOUND` on a
     reference parameter that a view it returns points into, if it is a member
     or has a view among its other parameters; `escape` otherwise, which `weavec
     fix` writes. An argument given by reference whose type holds views and owns
     nothing the result could name (a token) counts as one given by value: the
     result is of what its views point to. A function that marks a parameter
     returns a borrow of its object only if it marks that too. Test
     `test/Safe/cxx-results-of-references.cpp`.
130. **Member functions of aliased classes that keep nothing.** (2026-12-27) A
     function that takes an object of an aliased class as `WEAVEC_BORROWED`
     could call none of its member functions that does not say `WEAVEC_BORROWED`
     too, not a getter (`return id_;`), and `editor.document().root()` asked
     each caller to say that it keeps the editor. What a member function that is
     not virtual, and whose body the unit has, keeps of its object is now read
     from the body, as it is for a parameter. Test
     `test/Safe/cxx-aliased-getters.cpp`.
131. **A callback beside a member that nothing else uses.** (2026-12-27)
     `list(names, [this](const std::string &name) { out_ << name; });`, with a
     member `std::ostream &out_`, was `call-alias`, for `list` is called on the
     object that refers to the stream. It is none if the body of `list` is in
     the unit and does not use the member, as for a member that the object has
     in it (amendment 66). A handler that is kept in a map of the object may
     write what the map holds to a stream (`std::cout << name << '\n'`): what
     `operator<<` returns to be changed is not what it was given as `const`. And
     `std::as_const` changes nothing. Test
     `test/Safe/cxx-callbacks-beside-members.cpp`.
132. **What a rope in Safe C++ was refused.** (2026-12-27) A text rope, a B-tree
     whose nodes say `WEAVEC_ALIASED`, was written in Safe C++ from its
     description. Of 34 errors 19 were false, from four causes, each of which
     other programs have too. An element that is moved from another (`kids[i] =
     std::move(kids[i + 1])`) is another place, seen through the `std::move`. A
     call whose body the unit has, and whose facts say that its result holds
     nothing it was given, gives nothing: a result behind a base class
     (`std::unique_ptr<Base>`) was of every argument. It is of one still that
     may carry a borrow where no type shows it: a polymorphic object, an erased
     one, a callable with such a capture. A container of objects that a
     constructor of the program made is changed by adding one, and what the
     elements refer to is not (`views.push_back(View(root))`), unless a copy, a
     move or the end of an element runs code of the program, or the constructor
     is given something it may change (`rows.emplace_back(table)`). And a loop
     over pointers, in braces, in a named `std::initializer_list`, a
     `std::array` or a local array, iterates the pointers: a change of what one
     of them points to does not end it. The pointers in a local array are
     followed for that, so that what is read through one (`v[0]->data()`) is a
     borrow of the object it was made from; that was a use after free which no
     error told. An array that the function names otherwise than to index or
     iterate it may have been given other pointers, and its elements are
     references as before. Tests `test/Safe/cxx-moved-children.cpp`,
     `cxx-callback-results.cpp`, `cxx-views-pushed.cpp`,
     `cxx-loops-over-pointers.cpp`, `cxx-pointer-arrays.cpp`.
133. **Members of what a pointer owns are apart.** (2026-12-27) `for (auto &s :
     node->names) node->lines.push_back(s);` was a `stale-borrow` with a
     `std::unique_ptr<Node> node`, and none with a `Node &node`: a loan says
     which member of its root it went through, and said nothing of the members
     of an object that the root owns. It says now which member of the first
     object below the root whose member the function names, and at which level
     that object is. Two loans of one root whose members are of one class, at
     one level, and different, do not overlap: the two objects are one, or
     neither is in the other, since a class does not hold itself but through an
     owner, which would be a level more. A member of a union is not told from
     another. Nor is anything said below a call that may have gone deeper than
     its type shows (amendment 98). What a member function whose body the unit
     has changes of its object is that member too (`node->add(s)`). A
     `std::shared_ptr` is followed the same way, for what else may share its
     object is another root. Test `test/Safe/cxx-members-of-owned.cpp`.
134. **What is moved out of an element or a pointee.** (2026-12-27) `std::string
     &s = node->next->text; auto taken = std::move(node->next); taken.reset();`
     was accepted, and `s` read what was freed: amendment 17 of RFC 0052 lets a
     borrow go with a pointer that is moved, and did so only where the pointer
     had a name of its own. A borrow through a pointer in an element, a pointee
     or a member goes where the pointer is moved to now, and stays borrowed
     where it was too, for `v[i]` may have been another. Where nothing says what
     the pointer was moved to (`consume(std::move(v[0]))`), the borrow ends, as
     it does when a local is moved so. `std::get<0>(pair)` is `pair.first`: a
     borrow taken by one name did not end at a change by the other. Tests
     `test/Safe/cxx-moved-parts.cpp`, `cxx-owned-elements.cpp`.
135. **What a callback changes beside the object it is passed with.**
     (2026-12-27) A lambda that captured a pointer, or an owning one, changed
     all of what the pointer leads to: `for (auto &name : node->names)
     add(name);` was rejected for an `add` that appends to `node->lines`, where
     the same loop over a `Node &` was not. The members that the body changes
     count now, as in amendment 94. A callback beside the object,
     `node.each([&](auto &name) { node.lines.push_back(name); })`, is accepted
     if the callee's body, which the unit has, uses none of the members that the
     callback changes (amendment 131 said so for reference members of `*this`
     only). The other way, two holes. A callee may borrow all that the object it
     is given owns, and only a change at the level of the object itself, or
     above, counted: `Node &same = *node; each(node, [&](auto &) {
     same.names.clear(); });`, where `each` takes the owning pointer, was
     accepted, and read what was freed. A change below counts now, through a
     reference, a pointer, an iterator or an owner. (Through a pointer that an
     object keeps in memory nothing changes an owner: `owner-path`.) And a body
     that does `const auto &all = node.names;` was taken to leave `names` alone,
     as it changes nothing in it; for a callback beside it (RFC 0068, amendment
     4), it looks at it. Tests `test/Safe/cxx-callback-beside.cpp`,
     `cxx-callback-below.cpp`.
136. **An element of a `std::array` of pointers (§5).** (2026-12-27)
     `std::array<Sink *, 2> v = {&a, &b}; v[0]->append("x");` was an
     `owner-path`: the rules asked whether the place that `v[0]` names holds a
     view by the type of what the pointer points to, not the pointer's, and so
     took `v[0]` to be in `a` as well. The same with `*optional`. It is in the
     array, as an element of a vector is in the vector, and `v[0]->append`
     changes what the array was given. Test `test/Safe/cxx-pointer-arrays.cpp`.
137. **Two members of a member (§5).** (2026-12-27) `for (auto &job :
     state_.jobs) state_.graph.add(job)` was `stale-borrow`: a place in an
     object knew one member below its root, so both were in `state_`. A place
     now has a second, for a member that lies in the object's own bytes, and two
     places with different ones are apart. A change of `state_` as a whole, by
     an assignment, a move or a function whose body does not say what it
     changes, still ends both. Test
     `test/Safe/cxx-members-of-members.cpp`.
138. **An owner made from `this` (§5).** (2026-12-27) `weak_from_this()` and
     `shared_from_this()` of `std::enable_shared_from_this` give an owner of the
     object, which is no place in it. Their result was a borrow of the object,
     and `state_.owner = weak_from_this()` was an `escape`. It holds
     what the object holds. Test `test/Safe/cxx-weak-from-this.cpp`.
139. **What an object does not keep (§7).** (2026-12-27) `client.wait(id,
     [&](int) { … })`, where `wait` takes a `const std::function<void(int)> &`
     and `Client` keeps no callable and nothing that could hide one, left
     `client` with a borrow of the lambda, and the next use of it was
     `stale-borrow`. A function that can only call what it is given gets what
     the call returns and what it stores through its parameters: if those are
     numbers, or nothing, the object keeps nothing. And the position that
     `entries_.erase(first)` is given is one the container has: nothing is
     stored there. Tests `test/Safe/cxx-lent-callbacks.cpp`,
     `cxx-erase-callables.cpp`.
140. **A value that is a view or an owner.** Found by porting a Markdown parser
     from Rust, whose text is a `Cow<str>`: a member function that returned
     `struct Cow { std::string_view text; std::string own; }`, made from a text
     that the object only refers to, returned a borrow of the object, for a
     `Cow` can own what the object owns. What the value of a class that a member
     function returns borrows is now read from its body, as what a view borrows
     is (amendment 51): of what the views in the object point to, or of the
     parts of the object that the body names. Not where the body is not in the
     unit, nor of a value that holds a callable, a polymorphic or an aliased
     object, nor of an object that may keep views of itself (amendment 84). A
     function with `&&` that returns by value (`std::move(parser).finish()`)
     gives nothing of its object, which its caller gives up: its body is checked
     for it (`escape`: "what is returned points into 'source_', which the caller
     of a function with '&&' gives up"). Test:
     `test/Safe/cxx-view-or-owner.cpp`.
141. **A helper of the same object.** A call of a member function on `this`
     whose class has a member that changes what it refers to
     (`std::vector<std::string> &out_`) ended each borrow of what the object
     refers to, by the types of all members, even where the body shows that the
     function changes only `out_`. The facts of a body now say through which
     members it changes what they refer to, and only what those lead to ends.
     Test: `test/Safe/cxx-members-joined.cpp`.
142. **Which alternative of a variant.** Clang marks `std::variant` as an owner,
     and the rules took one made from a string to own the characters, or to view
     them, by the marks alone. The table now says that a class holds one of its
     arguments (`alternatives`), and which one a value becomes is asked as the
     standard asks it: the one that `std::in_place_type`, `std::in_place_index`
     or `emplace` names, or the one that the converting constructor or
     assignment chooses. `Text(std::move(s))` with `using Text =
     std::variant<std::string_view, std::string>` owns its characters;
     `Text(std::in_place_type<std::string_view>, s)` is a view of `s`, which was
     accepted where `s` ended. Test: `test/Safe/cxx-variant-alternatives.cpp`.
143. **What the views in an object point to is not in the object.** A view
     copied out of a parameter's object (`auto word = item.word; item.grow();`)
     ended with each change of the object, for a caller could give an object
     whose view points into itself: a local may hold one, a member may not (§7).
     A function now takes the two to be apart, and the caller answers for it: a
     local that holds a borrow of a part of itself, or that leads to a local
     that does, is not given to a function of the program that may change it,
     nor changed by a lambda while it does (`call-alias`: "'item' holds a borrow
     of 'item.name', a part of itself, and 'use' may change it"). Such a borrow
     is now also kept where it is stored in an element of a container or an
     array and is of another one, so that a change ends it. In the same way the
     members of a struct that a function is given are apart, views as well as
     references (amendment 107): `context.out += "x"` leaves what was read from
     `context.text`, and the caller is not to give a struct of which one member
     may change what another points into (`Context{out, out}`), however the
     struct was filled. An assignment to the only member of a local that can
     hold a borrow replaces what the local held. Not taken apart: an object of a
     class that may keep views of itself (amendment 84) or has a part that may,
     aliased objects, positions in lists and trees, callables, and what a
     function that is not seen returns. Tests:
     `test/Safe/cxx-points-into-itself.cpp`, `cxx-context-members.cpp`.
144. **Members that the class joins.** `current_ = Token{reader_.line()};`
     stores in one member a view of what another refers to. A function of the
     class that held `current_.text` and changed the reader through `reader_`
     was accepted, unless it called a member function to do it. Which members
     the views in a member point into is now read from the functions of the unit
     that store something in an object of the class, its own and those that are
     given one by reference: a change through `reader_` ends borrows of what
     `current_` views if one of them joins the two, and leaves them if none
     does. A function whose body another file has is taken to join none (X-A2).
     Tests: `test/Safe/cxx-members-joined.cpp`, `cxx-context-members.cpp`.
145. **A parameter that is only lent (amendments 108 and 129).**
     `std::unique_ptr<Document> parse(std::string source, const Extensions
     &extensions = {});`, whose document has views of its own text, was taken to
     return a borrow of the extensions, by the types, and nothing could be
     written that says otherwise: Rust's types say it by the lifetimes.
     `WEAVEC_BORROWED` may now stand on a reference too (`const Extensions
     &WEAVEC_BORROWED extensions`), and says the same of it as of a view passed
     by value: nothing of it outlives the call, in the result either. The body
     is checked, that of each override too (`escape`: "a borrow of
     'extensions.name' is returned, and its function says that it is only
     lent"). On a parameter whose class is aliased it says what it said
     (amendment 116). An annotation that is Safe C's (`WEAVEC_PRESERVES`,
     `WEAVEC_OWNED`) is `bad-annotation` on a reference, and on a function that
     this unit only declares and calls, as it is where one is defined: it was
     accepted there and said nothing. Test: `test/Safe/cxx-lent-references.cpp`.
146. **What a local lambda is given.** A member function that hands its
     `std::string_view` parameter to a lambda of its own (`const auto add =
     [this](std::string_view part) { out_ += part; };`) was taken to keep it in
     the object, if the object refers to anything that could hold a view. The
     lambda's body says what it stores, and where; a member that is an object of
     the library and holds no view keeps none. Test:
     `test/Safe/cxx-lambda-given-views.cpp`.
147. **A view of an object's own part, stored elsewhere.** A member function
     that stored a view of what its object owns in what the object only refers
     to (`sink->push_back(buf_);`, with `std::vector<std::string_view> *sink`)
     was accepted, and so were its callers, whose types do not show that the
     sink now depends on the object. That is `escape` now, in member functions,
     destructors and constructors, in functions that are given the object, and
     through lambdas and helpers. A view that the object itself only holds goes
     on, as its caller answers for it, and so does one into a parameter of the
     function, which the caller sees. Test:
     `test/Safe/cxx-own-parts-kept-elsewhere.cpp`.
148. **Callables in an object that a call runs.** A lambda that stores what it
     is given in a captured local was followed where the function called it, or
     passed it on, but not where it stands in a member of an object whose
     function then runs it (`Emitter e{[&](std::string_view s) { last = s; }};
     e.emit();`). Each call of a member function of such an object, and each
     call that is given it, counts as a call that runs the lambda. Test:
     `test/Safe/cxx-emitters-keep-views.cpp`.
149. **Places of a list by their elements** (§5; amendment 59). A class may keep the
     iterators of its own list or tree. A map of them by the address of the
     element (`std::unordered_map<const Node *,
     std::list<std::unique_ptr<Node>>::iterator>`) keeps nothing more: the
     pointer is a reference, as one in a member is. The note of the error had
     recommended the map. Test: `test/Safe/cxx-own-place.cpp`.
150. **A pair of accessors that make a range** (§7, D7). A member function that has
     a `const` twin only gives access, and changes nothing. `blocks_ |
     std::views::transform(f)` was taken to change `blocks_`, which it is given
     as one that may be changed; a pipe of the library only makes a view. Test:
     `test/Safe/cxx-accessor-ranges.cpp`.
151. **Views of pointers** (§5, D4). What a call may reach is asked by the type that
     a borrow names, and a pointer type stood for what it points to. For a view
     whose elements are pointers that is one step too far: `std::span<Node
     *const>`, an iterator of a `std::vector<Node *>`, a `Node *const &` or a
     `Node **` that a function of the program gave were taken to be into a
     `Node`, which no vector of pointers holds, so that a change of the vector
     by a call left them. A use after the vector had grown was accepted. A
     pointer now names what holds pointers of its type too (`holdsPointer`).
     Test: `test/Safe/cxx-views-of-pointers.cpp`.
152. **Graphs of types are searched once.** Two questions about types (whether
     an object may hold a borrow of what another leads to) followed each path
     through the classes, to a depth. For classes that all point to each other,
     as those of a compiler do, that took time with a high power of their
     number: 34 s for one file of the trial, of 600 lines. They look into each
     class once now (0.8 s, of which 0.6 s are Clang's). Test:
     `test/Safe/cxx-graph-of-types.cpp`.
153. **Members that the class joins, by their parts** (amendment 144). A
     constructor that makes two members from one argument joined them, whatever
     parts it gave them: `Parser(Document &d) : source_(d.source),
     names_(d.names)` made a change of `names_` end what was read of `source_`,
     two members of `d` that are apart. So was what a view in `d` names, which
     is not in `d` (amendment 143). They are joined now if one is a part of the
     other, or if the other could change more than itself. And a call that is
     given a member (`change(doc_)`) did not ask what the class joins, so that a
     view of `source_` lived on where `doc_` is the document that it is of. It
     ends. Test: `test/Safe/cxx-members-from-one.cpp`.
154. **A function that changes nothing it is given.** A call of a function of
     the program was taken to change each argument that it may change by its
     type, `Node &`, whatever its body does. A function that walks a tree and
     calls itself for each child gave its own children so, and with a pointer
     that came out of memory: anything the class refers to might have changed,
     and the loop over the children ended with the first call (`for (Block
     *child : tree_.children(&block)) visit(*child);`, from a compiler's value
     numbering). Where the unit has the body, it is asked, as it is for a
     constructor (amendment 62): a function that runs nothing it was made with,
     changes nothing that a parameter names or points to, and stores no borrow
     outside its locals and `*this` leaves its arguments as they are
     (`leavesArguments`). A function that calls itself is read as every other
     is, with what is known of it so far, again until nothing grows. What an
     object of an aliased class changes through a pointer that it keeps is RFC
     0068's, as before.
155. **The member that ends a borrow is named.** A lexer that keeps a
     `Diagnostics &` beside the text it reads ends each token at the next one:
     the token's `std::string_view` may be of a message, by its type, and the
     lexer may change those. The note now says which member it is, where only
     one can be (`reachingMember`), and the way out: without the member, and
     with the object as an argument of the calls that need it, the tokens stay.
156. **Callables that are made of others.** A function that is given a
     `std::function` by reference to `const`, with no `WEAVEC_ESCAPES`, may keep
     no copy of it, and its callers go by that. The copy was looked for by its
     type alone: `kept_ = std::bind(task, 1)`, `kept_ = Functor{task}`, `kept_ =
     [again = wrap(task)] { again(); }` and a list of them hold the same
     captures, and were accepted. What a value holds of such a parameter is
     followed through what is made of it now, and through a function of the
     program that returns a callable (`negated(task)`), whose result is taken to
     hold what its reference arguments hold. Where the parameter is a struct, a
     container, or an object of a class of the program that has a call operator,
     its type does not say which callables it holds, and the caller answers: it
     gives a function that may keep a copy none that holds a borrow of its
     locals. Tests `test/Safe/cxx-callable-copies.cpp`,
     `cxx-functors-of-callables.cpp`, `cxx-callables-returned.cpp`.
157. **What is lent for a call is lent, whatever the callee could keep.** Of a
     function whose body the unit does not have, the rules asked whether its
     object could keep the callable that it is given, and took it to if so:
     `cluster.run(on_event)` was an error for a `cluster` that holds timers.
     With amendment 156 every way to keep one is an error where the function is
     defined, so its callers ask nothing. For the same reason `WEAVEC_BORROWED`
     on a parameter of a constructor, a view or a reference, means what it says
     elsewhere: the object that is made is no borrow of it. The constructor is
     held to that in its body, in what its members are made of, and in what a
     base or another constructor is given. Tests
     `test/Safe/cxx-callables-only-lent.cpp`, `cxx-lent-to-constructors.cpp`,
     `cxx-lent-callbacks.cpp`.
158. **Nodes taken out, and `std::get`.** `auto node = peers.extract(it);` gives
     a handle that owns its element. It was a borrow of `peers`, as the iterator
     is, and ended with the next change of the map. It holds what the elements
     hold, and nothing of where they were. `std::get` of a `const` pair, which a
     structured binding over a `const` map calls, is the accessor that it is
     without the `const`: it had been taken to change what the elements lead to.
     Tests `test/Safe/cxx-extracted-nodes.cpp`, `cxx-get-const.cpp`.
159. **Variables that are declared `const`.** A call that may change what its
     arguments refer to ended every borrow into an object that one of them leads
     to. A local, a global or a member of a local that is declared `const`, of a
     type that is `const` with all that it owns (RFC 0046, D4: no owner of a
     pointer to something that may change, no `mutable` member), is changed by
     nobody while it lives: casting the `const` away is an error. Only its end
     ends borrows into it. A reference to `const` promises nothing of the kind.
     Test `test/Safe/cxx-const-variables.cpp`.
160. **Views given to a member function of a base class.**
     `node.sync(request.name)`, where a class may be derived from `Node`, was an
     error for a caller that only borrows the name: an object of a derived class
     may have a place for a view. A function that is not virtual is written for
     `Node`, though, and has to go out of its way to reach one: by a virtual
     function that keeps it, which says `WEAVEC_ESCAPES`, or by a downcast. So
     its callers ask only what `Node` itself has a place for, and its body may
     store such a parameter, or give it to be kept, nowhere outside its own
     locals. A virtual function is judged as before. The note of `owner-path`
     for `for (const auto &client : clients) client->close();` says to write
     `auto &client`. Tests `test/Safe/cxx-places-for-views.cpp`,
     `cxx-places-in-derived.cpp`, `cxx-const-loop-owners.cpp`.
161. **Objects that refer to others are not views of them.** `struct Connection
     { Server &server; int fd; std::string in; };` refers to its server, and a
     `Connection &c` into a list of them was held to point into the server too.
     So each loop `for (Connection &c : connections) read(c);` ended at its first
     call, as `read` may change what `c` leads to, and the server was one of the
     things that `c` was. What such an object refers to is found through the
     object, each time that it is used: a reference to the object borrows the
     object alone. (A copy of it, or a member taken out, borrows what it did.)
     Test `test/Safe/cxx-loops-refer-on.cpp`.
162. **How libc++ writes a binder.** `std::bind(task, 1)` with libc++ is a
     `std::__bind<const std::function<void()> &, int>`, whose first argument
     says how the function was *given*, and not what the binder holds, which is
     a copy. Amendment 156 took it for a reference, and let a function keep such
     a copy. A class row of the library table may say `decays`: the arguments of
     the template are read without their references.
163. **What `std::bind` keeps, and what `std::shared_ptr<void>` hides.** `f =
     std::bind(run, Session{store})` was accepted for an `f` that outlives
     `store` if `Session` has a destructor: a class of the standard library
     whose destructor does something is read by its type arguments, and
     libstdc++'s `std::_Bind<void (*(Session))(Session &)>` has them in one
     function type, which was read as a function's. The row `decays` says how to
     read it (amendment 162). A `std::shared_ptr<void>`, made from any other,
     destroys what it owns and does not say what that is: it holds a borrow as a
     `std::any` does, so it is not kept beyond what its object refers to. Tests
     `test/Safe/cxx-loans-bound.cpp`, `cxx-destroyed-hidden.cpp`.
164. **Members that only read (amendment 118).** An object that a constructor
     makes from a reference to `const` does not change what that names, and its
     later calls leave it alone. An aggregate made with braces is the same now,
     member by member: `Job{&config, name, out}`, with `const Config *` and
     `std::string_view` members, changes `out` alone.
165. **Views of one object, given together (amendment 109).** `update(read,
     write)`, with a `std::span<const Name>` and a `std::span<Name>` of one
     array, was accepted, and so was `update(read, names[0])`; the callee takes
     its parameters to be apart, so a view it reads of a name was not ended by
     the assignment of that name. Of two arguments that are views, one of which
     the callee may change something through, and whose types may lead to one
     object, a caller now says that they are apart, as it does of an object and
     a view of it: `call-alias`. That holds for the library's views and
     containers of them, for a program's struct that has them beside a plain
     reference, and for one given by value.
166. **Two objects that refer to one.** Two structs of the program that each
     hold a view may be passed together, as before: programs are made like this,
     and it is the callee that answers (amendment 109), which reads what one
     struct's member leads to as what the other's may be. A member that is a
     view of the library's is such a member too now, in an element, an optional,
     a map, a tuple, a `std::reference_wrapper` or behind a `std::unique_ptr`.
     Tests for both `test/Safe/cxx-views-of-one.cpp`,
     `cxx-views-of-one-held.cpp`.
167. **The elements of a tuple are parts of it.** (2026-12-28) A member of a
     struct was a part of its own, and `std::get<1>(t)` was not:
     `f(std::get<0>(t), std::get<1>(t))` was `call-alias`, and moving
     `std::get<0>(t)` moved `t`. An element of a `std::tuple` or a `std::pair`,
     by index or by type, is now read as the member of the library's class that
     keeps it, and a name of a structured binding as the part that it names, a
     member of an element included (`for (auto &[key, p] : map)`, with `p.first`
     and `p.second`). Two elements of one tuple within another are told apart
     unless their types are the same at both levels. `std::tuple_cat` gives a
     tuple that is a view of what the elements are views of, not of the tuples
     it was given. An object that a coroutine's parameters lead to no longer
     hides what a scope's tasks hold beside it (RFC 0073). Tests
     `test/Safe/cxx-tuple-elements.cpp`, `cxx-binding-parts.cpp`,
     `cxx-tuple-cat.cpp`. A tuple is known by its form: a class template of the
     library with one parameter, a pack of types. A library class that only has
     bases, as libstdc++'s `std::shared_ptr`, is none
     (`cxx-copied-shared.cpp`).
168. **What a callable captured that its result cannot be of.** (2026-12-28)
     `[&] { return term.get(entity, row); }` returns a `std::tuple<Position &>`,
     and was a borrow of the captured `row`, a number of the enclosing function.
     A result whose types name program objects is no longer a borrow of a
     captured number, nor of a view that owns nothing, that is unrelated to all
     of them. Characters, `std::byte`, `void` and types that are only declared
     are related to everything, as the member of a class that holds a number is
     to the class. And a struct that is made of numbers only is a copy where it
     is given by value: a lambda that passes one on keeps nothing (amendment
     126). Test `test/Safe/cxx-lambda-numbers.cpp`.
169. **Assigning an element from another.** (2026-12-28) `v[i] =
     std::move(v.back()); v.pop_back();` was `call-alias`, for `i` may be the
     last. An assignment that the compiler writes, all of whose members run
     nothing of the program, may be given the object itself; it may not be given
     a part of it, so the class must own none of its own kind (a tree's node),
     or both sides be spelled as elements of one container. A class with an
     assignment of its own is asked as before. Test
     `test/Safe/cxx-element-assignments.cpp`.
170. **Views in a struct within a struct.** (2026-12-28) Amendment 143 tells the
     members of an object of views apart, and its callers answer for it. It did
     so only at the first level. The members of a struct that is such a member
     are now told apart too (`Mut(cols.values[r], cols.changed[r])`), and a
     caller is asked about them: `Vw v{s, s[0]}; clear(v);`, where `clear` takes
     a copy of `v`, was accepted, and is `call-alias`. Test
     `test/Safe/cxx-nested-view-members.cpp`.
171. **Constructors say what they keep.** (2026-12-28) A constructor that stores
     the address of what it is given in a pointer member says `WEAVEC_ESCAPES`
     (RFC 0048 §4). One that stored it in a struct (`h{&options}`,
     `std::make_unique<Impl>(&options)`) did not have to, since a caller follows
     an object whose type could borrow. That left two holes: a class whose
     member is of a type that only its own file sees (`struct Impl;`, amendment
     113) shows a caller nothing, and `v.emplace_back(options)` makes the object
     where no caller sees it. A caller's local was read after it was gone.
172. **What amendment 171 asks and gives.** (2026-12-28) Such a store is
     `escape` in the constructor, unless the class is a view for every file that
     sees it. The parameter says `WEAVEC_ESCAPES`, and a caller's local then
     lives in typed memory; or `WEAVEC_LIFETIMEBOUND`, which a constructor may
     now say of a pointer member too, and the object is a borrow of what it was
     given: made by a caller, by `std::make_unique` or in a container. The mark
     allows a store in the object or in what it owns, not in a global, in
     another parameter or in what a shared pointer names. In return, a caller
     takes a constructor that says nothing to keep nothing, unless its class is
     a view that it can see: `return Game(options);` of a class with a hidden
     part or a polymorphic member is no borrow of `options`. Tests
     `test/Safe/cxx-hidden-pointers.cpp`, `cxx-constructors-that-keep.cpp`,
     `cxx-constructors-that-borrow.cpp`.
173. **Operators with no implicit object.** A call of a member operator
     (`object(a, b)`) has the object as its first argument, and the rules took
     the rest to be the parameters' only where the operator has an implicit
     object. C++23's `static operator()` and `static operator[]` have none, and
     the call has the object all the same: each argument was taken for that of
     the parameter before it, and the last for nobody's. `const auto &s =
     pick(1, v); v.clear(); use(s);` was accepted, and so was a change of `v` in
     a loop over `std::views::zip(std::views::iota(0), v)` with a library whose
     adaptors are static, as libc++'s are. An operator with an explicit object
     (`this Self &&self`) is the opposite: its object is a parameter. One
     function says which it is, for every rule (`objectArguments`). (Test
     `test/Safe/cxx-static-operators.cpp`.)
174. **What a lambda made of its own.** A lambda may return a reference into
     what it captured by copy (`[v] -> const std::string & { return v[0]; }`):
     it is a part of the lambda, which its caller has, and a caller takes the
     result to point into it. A capture with an initializer (`[v =
     std::move(v)]`) is the same, but its variable is declared in the lambda,
     and the function that returned a reference into it was told that it does
     not outlive the function. It is accepted now. (Test
     `test/Safe/cxx-lambda-returns-its-own.cpp`.)
175. **Values that a library function is given.** Two correct calls were errors.
     `std::vector<T> copy(first, last)` keeps its allocator, which a default
     argument makes, and `T` may point to anything: the source was said to point
     into a temporary allocator. A default argument that a function of the
     library gives itself is stored in nothing the caller passes. And
     `std::fill(first, last, value)` takes `value` by a reference, which was
     read as one more place that the call fills, so that what `value` came from
     was said to be stored in it. An argument that a function only reads is no
     such place. Test: `test/Safe/cxx-ranges-given.cpp`.
176. **A view that writes nothing, kept where a callable reaches it.** A walk
     that calls itself through a `std::function` and lists the names it visits
     (`out.push_back(name)`, a `std::vector<std::string_view>`) was rejected:
     what the list holds was put among what the callable reaches, and a call of
     it was taken to change that. §1 says that a call reaches nothing through a
     view of `const`; a borrow now says so itself where it is kept (amendment
     110's `reads`): one that a lambda stores as a view that writes nothing, or
     takes from such a view or from a reference to `const`, is not changed by a
     call of the lambda, or of what holds it. A list of pointers, or of
     references, is as it was. Test `test/Safe/cxx-recursive-visitors.cpp`.
177. **Copies of types that contain themselves.** Whether making an object from
     another may change that one is asked of the classes of its parts (amendment
     22), and was answered with yes below eight levels, which a type that
     contains itself always reaches (a function value with an environment of
     values). Each class is now asked once. Nor does a `std::unique_ptr` or a
     `std::shared_ptr` make what it owns. The same test. And the note of an
     object that is returned with views of its own part (*points into itself*)
     names the way that works: both are made in a constructor, of a class that
     nothing copies.
178. **A borrow into what a member function leaves alone.** In a loop over
     `targets_.at(name).deps`, `get(d)` was `call-alias`, since `get` is not
     `const`: the body of `get` adds to `done_`, and to nothing in `targets_`,
     so that `d` stays. If the unit has the body, a borrow into a member is
     ended only by a call that may change that member, as `stale-borrow` said
     already. A call that may run a polymorphic object of the class, or change
     what it is given, is an error as before. Test
     `test/Safe/cxx-memoized-members.cpp`.
179. **Accessors that make an iterator of the program's.** (2026-12-29) A member
     function with a `const` twin only gives access (§7, D7), and `Iterator
     begin() { return Iterator(head_.get()); }` was taken to change what `head_`
     owns, since the constructor takes a pointer to something it could change. A
     constructor whose body changes nothing it is given, of a class that owns
     nothing and does nothing when it ends, gives access as `return
     head_.get();` does, if the object is what the function returns. Test:
     `test/Safe/cxx-program-iterators.cpp`.
180. **What an accessor of a temporary returns** (§5). `std::string &s =
     *list.begin();` was an error, as the iterator is gone at the end of the
     statement: what a member function returns points where the views in its
     object do *and* into the object, and only a body that shows that the
     result is in the object said otherwise. A body now also says that the
     result is what a pointer or a view in the object leads to (`return
     at_->value;`: `MemberFacts::returnsHeld`), and the result is then a borrow
     of that alone. A class that owns something is left as it was: its pointer
     may lead into what it owns (`at = own.get()`). Test:
     `test/Safe/cxx-program-iterators.cpp`.
181. **Iterators and views that a program writes** (§5). `Cursor(const Slot *at,
     const Slot *end) : at_(at), end_(end) {}`: the object is a borrow of what
     the constructor stores a pointer into, and each such constructor had to say
     `WEAVEC_LIFETIMEBOUND`, or a caller's cursor was one of nothing. Where the
     class owns nothing, gives access as an iterator does (`*it`, `it->x`,
     `++it`, `row[i]`, or `begin()` for a range-based `for`) and every caller
     sees the constructor's body, the compiler reads there that a parameter is
     stored in a pointer or a reference member, and takes it as said
     (`lib/Frontend/SafeCursors.cpp`). A constructor that is only declared has
     to say it as before. Test: `test/Safe/cxx-own-cursors.cpp`.
182. **Elements made from numbers, beside callables, and by `new`** (amends 98,
     132 and 171). An element that a container makes from its arguments
     (`rows.emplace_back(n)`) keeps of each what its class could, and three
     cases were not followed: an argument that is a number, which a member `int
     &id` or a `std::reference_wrapper<int>` refers to; an element that also
     holds a callable (`std::pair<std::string_view, std::function<…>>`), whose
     container was asked only for callables, and not asked at all where the
     callable is an argument that says itself that it is kept; and an object
     made by `new` that a smart pointer adopts at once (`row.reset(new
     Row(text))`), which now holds what `std::make_unique`'s does. A `std::any`
     or a `std::function` has a copy of what it is given. A number is no
     callable that a container of them could keep (`all.emplace_back(++last,
     std::move(f))`), and what is in a container is no news to it
     (`all.insert(all.begin(), value)`). Test:
     `test/Safe/cxx-elements-made.cpp`.
183. **Pointers that are moved** (amends 98 and 132). `std::move(p)`,
     `std::forward`, `std::as_const` and `std::exchange(p, nullptr)` of a
     pointer point where `p` does: what was kept of `std::move(p)` was kept of
     nothing. A member function of a class template keeps what it is given as
     one of the template's own types (`void push(T value)`, `U &&`) if its body
     stores it: `T` may be a pointer, and no annotation could say so, for the
     author of the template does not know it. A lambda that copied something
     with a pointer in it (`[c]`, a `std::vector<const char *>` or a
     `std::shared_ptr<const char *>`) borrows what the pointer does, and a
     reference to a local pointer, or a lambda that captured one by reference
     and uses it before it gives it another place, is stale when the pointer is.
     Test: `test/Safe/cxx-moved-pointers.cpp`.
184. **A call of a lambda ends what its body ends** (amends 1, 94 and 106). A
     lambda that the function wrote was taken to change all of what it captured
     by reference and does not only read, so that the usual helper, `auto make =
     [&](int v) { all.push_back(std::make_unique<Node>()); return
     all.back().get(); }`, ended the node before with each node that it made,
     where a member function with the same body does not (amendment 51). Its
     body is read as a member function's is: each change of a captured variable,
     or of `*this`, is recorded with the part that it is of and with what it
     ends, and a call ends that. What the lambda returns, if its body returns a
     part of what it captured or was given, is that part. A pointer or a view
     that every call assigns, and that is good where the body returns, is good
     after the call (`[&] { text += "x"; at = text.data(); }`). The old rule
     holds where the body does not say: for a type that has a reference or a
     view that writes in it, a callable, a class with virtual functions or an
     aliased one, for a lambda that is reached in its own body, and for what a
     lambda that is only passed may give. And a pointer or a reference to a
     struct that has pointers itself (`struct Node { Node *next; }`), or a
     container of such pointers, is no iterator: `all.push_back(…)` of a
     `std::deque<Node>` leaves it. Tests: `test/Safe/cxx-lambda-ends.cpp`,
     `cxx-plain-references.cpp`.
185. **What an object is made from.** `job_ = Job([&count] { ++count; });` was
     no error where the constructor of `Job` took the lambda by a forwarding
     reference, or by one to `const`: the value was looked up as if it were the
     lambda, and a class of the program shows no borrow. What it holds is now
     what its constructor was given. Three correct programs were errors, too: a
     pointer to a function that `std::make_unique<Job<F>>(f)` copies was taken
     for a borrow of `f`, where `Job` has a member with virtual functions in it
     (a function is never gone); `std::apply([&](auto &...part) { … }, parts_)`
     and `std::visit` were taken to store the lambda in the tuple, if that held
     callables; and so was a function of the program that is given a lambda,
     beside an object, and whose body only calls it. Test:
     `test/Safe/cxx-callables-made.cpp`.
186. **A callable that captures the object which keeps it.** `Button b;
     b.onClick([&] { b.setLabel("on"); });` was `call-alias`: the lambda points
     to `b`, which `onClick` changes. Where the callee's body, which the unit
     has, runs no callable, only keeping it is no conflict; what the lambda
     changes is asked where one runs instead. A call of a member function whose
     body may call what its object holds, as `b.click()`, and a function that is
     given the object, is `call-alias` if a lambda that the object keeps changes
     a member that owns something and that the callee uses *while it runs one*:
     in the expression that runs it, in a loop around it, or by a pointer, a
     reference, an iterator or a view that it made of the member. The same
     question found what no rule did: `o.fs.push_back([&](std::string_view) {
     o.fs.clear(); }); o.fire();`, whose loop walks what the lambda clears,
     stopped only when the program ran. What a lambda changes is known for each
     member of an object (`b.label`), also through a function whose body says
     it, a pointer or a reference to the object and the `std::unique_ptr` that
     owns it. And `auto job = std::make_unique<Job>(); job->run = [&] {
     ++job->runs; }; return job;`, where the callable refers to the variable
     `job`, which is gone, was no error; it is `escape`, as it is of an object
     that is a local itself. A lambda that calls a member function of its
     object, `[this] { flip(); }`, changes what the references among the
     members lead to as well, if the function does (`text_ = "";`, of a
     `std::string &text_`): a borrow of that survived the call. Test:
     `test/Safe/cxx-callbacks-of-their-object.cpp`.
187. **An object handed on.** `helper(*this)`, `self.change()` of a reference to
     the object, `helper(this)`, `helper(&object)` and `(object.*change)()` may
     change what the members of the object refer to (`std::string &name_`), as
     `change()` may: a borrow into that ends. A pointer to an object leads there
     as a reference to it does; the flow followed only the reference, and only
     of an object that is no `*this`. A function whose body the file has, which
     uses such a member in no way that could change what it refers to, ends no
     borrow into it. And of a member that is a smart pointer, a body that writes
     to what it owns (`*object.name = "x"`, which calls a `const` function)
     changes that; it was taken for a read of the pointer (amendment 66).
     `std::invoke(&C::change, object, a)` (the table's `invokes`) is checked as
     the call that it makes, `object.change(a)`. A writable borrow of the
     characters of a member (RFC 0047, amendment 10) lives across a call of a
     member function whose body changes other members only. Test:
     `test/Safe/cxx-object-handed-on.cpp`.
188. **What a `std::any` holds.** `std::any_cast<T>(value)`, by value, is a copy
     of what the object holds, and borrows what that does. It is no part of
     `value`: `return std::any_cast<std::shared_ptr<Service>>(made);` was
     `escape`. Where the function does not know what the object holds, a view is
     one of what its caller knows. The note of a callable that is kept and
     captures a parameter by reference (`flag("verbose", verbose)`, which writes
     there when it runs) says to take the callable itself in place of the
     parameter: what the caller captures, the caller's object borrows. Test:
     `test/Safe/cxx-any-contents.cpp`.
189. **Owners that become a part of something.** RFC 0052's amendments 17 and
     134 keep a borrow of what a `std::unique_ptr` owns when the pointer goes
     into a local or a container. They now follow it into a member of a struct
     that is made there (`children_.push_back({std::move(child), size})`, a
     `std::pair`, `emplace_back(name, std::move(child))`), of what
     `std::make_unique` makes, and of an object whose constructor, with a body
     that the unit has, moves its parameter to a member and leaves it there; and
     with a struct that is moved whole, if the program wrote no move of it. What
     is assigned is there after the assignment. A part that a path of members
     and owners names (`std::move(top->left)`) is gone from where it was.
     `std::map::emplace` is no such case: it drops what it is given where the
     key is there. Test: `test/Safe/cxx-owners-in-parts.cpp`.
190. **What only reads, wherever it is kept (amendment 118).** An object made
     from a parameter that is a reference to `const` does not write what that
     names; so it is where the parameter says `WEAVEC_LIFETIMEBOUND`, which a
     constructor that hides the borrow in a `std::unique_ptr<Operator>` has to
     say. A lambda whose body only reads a variable that it captured by
     reference does not change it in a `std::function` or an object that keeps
     one either: `router.on("/users", [&db](...) { return db.find(...); });`
     leaves what is borrowed from `db`. Test: `test/Safe/cxx-kept-to-read.cpp`.
191. **A lookup that may find nothing (amendment 93).** `std::string_view
     find(std::string_view key) const` returns a part of its object, or `{}`.
     What its callers hold is of the object alone, for its body returns nothing
     of the key; but a `return {};`, `return "";` or `return std::nullopt;` was
     taken for a result that the body does not explain, and `find("k" +
     std::to_string(i))` for a view of the temporary. An empty view, and one of
     a literal, now say nothing. Test:
     `test/Safe/cxx-lookups-that-find-nothing.cpp`.
192. **Names that stand for something else by then.** Three common forms were
     rejected although nothing in them is used after it is gone.

     A string that was moved from and is given to a function of the library that
     writes it without reading it (`while (std::getline(in, line))
     lines.push_back(std::move(line));`, `in >> word`) is refilled as an
     assignment does: the table's clause `refills`, and each `operator>>` of the
     library. Where a member of an object that was moved as a whole is assigned
     or refilled, the other members that own something are still moved, and with
     the last of them the object is there again, if its class writes no move of
     its own.

     `m.erase(it++)` removes the element that `it` left. For a list, a map or a
     set, whose other iterators stay as they are, the call ends no borrow of
     `it`. Two locals are at different elements after `auto next =
     std::next(it);` (the clause `steps`) and `auto gone = it++;` until either
     is stepped or assigned: `erase(it)` leaves `next`. Both have to be locals
     that the function steps and assigns only by name; one that a lambda or a
     reference may move is not followed. Of a vector, a deque or a string every
     iterator ends, as before.

     The note of `owner-moved` names `std::exchange(line, {})` where the moved
     object is a container, which leaves an empty one for the next turn.

     Tests: `test/Safe/cxx-refilled.cpp`, `test/Safe/cxx-iterators-apart.cpp`.
193. **Pointers as iterators.** `std::vector<std::string> args(argv + 1, argv +
     argc);` was an `escape` of `argv`: each pointer was taken for a place in
     which the constructor stores the other. A pointer that a function template
     of the library takes as an iterator (a parameter whose type is a parameter
     of that template) is now what a `begin()` is: only a function of the
     table's `fills` and `writes` stores anything where it points, and
     `std::uninitialized_copy` and its kind are among them.

     What such a function stores through an iterator was checked less than what
     an assignment stores. `std::copy(names.begin(), names.end(), out)`, `out` a
     parameter `std::string_view *` and `names` a `const
     std::vector<std::string> &`, left borrows of `names` where callers do not
     expect them. It is an `escape` now, as `out[0] = names[0]` is. Tests:
     `test/Safe/cxx-pointers-as-iterators.cpp`,
     `test/Safe/cxx-out-of-const-references.cpp`.
194. **`std::replace` keeps one of two.** (2026-12-29)
     `std::ranges::replace(before, &from, &to)` compares the first value with
     the elements and stores the second, and both were said to be kept in
     `before`. The clause `replaces` on a function of the library table says so
     (`std::replace`, `std::replace_copy` and their `std::ranges` forms): of its
     last two parameters that are references to `const`, the first is only
     compared. The error names the one that is kept, `to`, which wants
     `WEAVEC_ESCAPES`. Test: `test/Safe/cxx-replaced-elements.cpp`.
195. **A lambda that is called where it is.** (2026-12-29) `auto job = [&] {
     std::lock_guard lock(mutex_); return std::exchange(job_, nullptr); }();`
     was `escape` twice: inside the lambda, where a callable that is returned
     hides what it holds, and at the function's own `return`, if it returns the
     result, since a callable's call was taken to give what the callable
     captures, by reference. Neither is asked of a lambda that its function only
     calls, where it is written or by the name of a local that is used for
     nothing else: what such a call returns holds what the body says that it
     does, and what the captured callables hold, and the function answers for it
     as for any other value. So `return [&] { return std::exchange(run_,
     nullptr); }();` is accepted, and `[&] { return Job([&x] { ++x; }); }()` is
     an error where the result outlives `x`, and nowhere else.

     A `std::thread` that `std::exchange` returns is the thread itself, and not
     something that was taken out of it (amendment 188 took it for that). Test:
     `test/Safe/cxx-callables-taken-out.cpp`.
196. **What pointers to `const` lead to.** (2026-12-29) `const Value *v =
     find(scopes, name); for (const Value &each : v->list) render(each,
     scopes);`, where `scopes` is a `std::vector<const Object *>` that `render`
     changes: `v` points into an object that an element of `scopes` points to,
     and not into the vector, and the loop was `stale-borrow`. A call that is
     given a container (or another object) that holds pointers and views and
     writes through none of them changes the container, and not what they lead
     to. A pointer or a reference to a `const` object of a class with a
     `mutable` owner is one that may write (D7), also in a container, where the
     rules missed it. Test: `test/Safe/cxx-through-const-pointers.cpp`.
197. **A borrow into what the callee changes.** (2026-12-29) `drop(it)`, a
     private function that reads the element that `it` is at and erases it, was
     `call-alias`: a function is checked as if what it is given were apart from
     what it changes (RFC 0052 §4), so its caller had to pass a key. The caller
     is now asked less where the unit has the body: the function is checked
     again as if its parameters pointed where the call says, into its object or
     into what another parameter names, and if that finds no error the call has
     none. (What the caller holds ends after the call as before.) So
     `remove(items.begin()->first)` may erase by the key it is given if it does
     not read the key afterwards, and `swapNames(v[i], v[j])` is checked as if
     both were one element. It is asked only where there would be an error, once
     for each function and each way in which the arguments meet. The call stays
     an error if the function may be overridden, makes a thread or a coroutine,
     keeps the argument, is a constructor, or takes a reference to an rvalue;
     and if one of the arguments was reached through a view that holds several
     things (a `std::tuple` of references), whose loans do not say how deep each
     is. Tests: `test/Safe/cxx-borrows-into-the-object.cpp`,
     `test/Safe/cxx-one-object-given-twice.cpp`.
198. **Elements that are references.** (2026-12-29) A pair or a tuple of the
     library may hold references: `std::pair<Rows &, const Row &> t{rows,
     rows[0]}; t.first.push_back(row); t.second`. The rules took what a struct
     refers to for apart, as making the struct is checked (amendments 107 and
     143), but nothing checked it for the library's, and the use of `t.second`
     was accepted. Such a value now holds what each element names (it was taken
     to point into it, so `t.first.push_back(x); t.second.push_back(y)`, of two
     members of an object, was an error); a change through one element ends what
     another leads to, below what changed; and a call that is given the pair is
     checked as one that is given a struct is, for elements that are references
     too. Test: `test/Safe/cxx-elements-that-are-references.cpp`.
199. **What a lambda copied, and pointers by reference.** (2026-12-29) A lambda
     that captures `this` and copies a view that it writes through (`[this, out]
     { out[0] = around(0); }`) was read as one that changes all of its object:
     `out[0]` counted as a use that might give the view another place to point
     to, and what the lambda holds was then taken for what it changes. A use of
     the copy as `const`, as all are unless the lambda is `mutable`, does not.
     And the compiler crashed on a lambda that captured by reference a variable
     that is a reference to a pointer (`for (Node *&node : nodes) { auto mark =
     [&node] { node->seen = true; }; mark(); }`). Tests:
     `test/Safe/cxx-thread-ends-borrows.cpp`,
     `test/Safe/cxx-pointer-captured-by-reference.cpp`.
200. **A lambda that ends what it captured (§1).** (2026-12-30) `int &x = v[0];
     each(names, [&] { v.push_back(x); });` was accepted. The first call of the
     lambda may move the elements of `v`, and the second reads `x`, which was
     one of them. A local lambda that is called twice was an error already; one
     that is passed on, to an algorithm or to a function of the program, was not
     looked at again.

     It is now: where a call may call the lambda more than once, what the lambda
     captured and its own call ends is `stale-borrow`, at the capture: _'x' was
     taken from 'v', which the lambda changes each time that 'for_each' calls
     it_. Not where each call gives the variable another value at its end (`p =
     &v[0];`), which leaves it as good as it was.

     A function of the program calls its parameter once if its body names it in
     one place, which is in no loop and no lambda, and calls it there, or passes
     it to such a function. One of the library calls it more than once if it is
     given a container, a range, an iterator or a pointer too.

     With that, a template may pass one callable parameter twice, `both(f, f)`:
     what the second call finds, the caller of the template was asked. Test
     `test/Safe/cxx-lambda-called-again.cpp`.
201. **Elements that own nothing (§1, §4).** (2026-12-30) `SV y = p[1];`, with
     `p` a `std::vector<std::string_view>`, was ended by a lambda that stores in
     an element of `p`, through a captured span too. Storing a view, a pointer
     or a number over another one releases nothing, and direct code was read so
     already (amendment 169). It ends no borrow in a lambda or behind a
     parameter either. A borrow of the element itself stays good as well: the
     element is there and holds another value.

     What a lambda stores through a captured view (`[s, &t] { s[0] = t; }`, with
     `s` a `std::span<std::string_view>`) was held by `s`, which nobody read any
     more. It is held by what `s` is of, so that `t` may not end before it. Test
     `test/Safe/cxx-elements-that-own-nothing.cpp`.
202. **What a lambda stores for its function (§7).** (2026-12-30) `auto f = [&]
     { out[0] = in[0]; };`, with `const std::vector<std::string> &in`, was
     accepted and its direct form was not: the element that the caller's `out`
     then refers to ends with `in`, and nothing told the caller. The rule for a
     view that is stored asked only whether the parameter's own bytes were kept.
     It asks now what it asks of an assignment: _'out' would keep a borrow of
     the parameter 'in', which is lent for the call only_. Test
     `test/Safe/cxx-lambda-stores-elements.cpp`.
203. **Views that a lambda is given or makes (§1, §7).** (2026-12-30) `auto set
     = [&](std::string_view x) { m_ = x; }; set(text);` was an error in the body
     whatever `text` is, since nobody asked at the call. The call is asked now,
     as for a variable that is captured, so it is an error only where `text`
     does not outlive the object. Where another function calls the lambda, that
     one may give it anything: _the lambda keeps what 'run' gives it in
     'this->m'_. The same is said now where a `std::function` is given the
     lambda, which was accepted.

     A view that the lambda makes for itself, `[&out, x =
     std::string_view(text)] { out = x; }`, was taken for a local of the body,
     and storing it was an error. It refers to what `text` is. Test
     `test/Safe/cxx-lambda-stores-in-members.cpp`.
204. **What a lambda captured, in its own body (§1).** (2026-12-30) `int &x =
     v[0]; auto f = [&x, &v] { v.clear(); return x; };` was accepted. The body
     was checked with nothing known of `x`, and the call only asks what the
     lambda ends for others, which are done with it.

     The body is read a second time with what each captured view, pointer and
     reference borrows: where the lambda is made, and for one that is captured
     by reference also at each call in the function. Only what goes stale in it
     is reported from that reading (`stale-borrow`, `call-alias`), at the use in
     the body. The first reading keeps its errors, which protect callers: what a
     lambda changes through a pointer in memory must not be allowed because the
     body now knows where the pointer leads.

     A generated matrix has twelve kinds of borrows, captured by copy, by name
     and by default from a parameter, a local and a member, in bodies that end
     and use them in both orders, in branches, loops and nested lambdas: 1368
     functions, of which 792 use a borrow that ended. All 792 were accepted, and
     are errors; the others stay accepted. Test
     `test/Safe/cxx-lambda-ends-captured.cpp`.
205. **Views in members of one object (§4).** (2026-12-30) A class that keeps a
     view into what another member refers to, `struct Scanner { std::string
     &text; std::string_view rest; }`, was asked only where one is made. Its own
     functions may change `text` and use `rest`: `text.clear(); return
     rest.size();` was accepted.

     In a member function, and in a function that is given such an object, each
     member that holds a view into what another member refers to (amendment 144
     finds which the class joins) is a borrow that starts good. A change of the
     other member ends it. It is an error to read it then, to call a member
     function that reads it, and to return while it is stale, unless it was
     assigned: "'rest' keeps a borrow of 'text', which 'clear' may have
     changed". The common form, a parser with a reference to its lexer and the
     token that it looks at, assigns the token after each step and stays as it
     is. A function whose body another file has is trusted to leave the object
     good, since it is asked there. Plain pointers in members are references
     (RFC 0058) and are not asked about. Test
     `test/Safe/cxx-members-that-borrow.cpp`.
206. **What the views in an argument point into (§1, §5).** (2026-12-30)
     `std::vector<std::string_view> words = split(text); edit(words, text);` was
     accepted: `words` is not `text`, and nobody looked at what it holds. Now a
     call takes what the views in an object point into to be apart from what
     else it is given and may change, for each kind of object that holds some: a
     container of views, a struct, one that is given by its address, the object
     whose function is called, and a callable of the library (`std::function`,
     what `std::bind_front` returns). It is not asked where the body is in the
     file and is right all the same, as one that uses the views before its
     change, nor for plain pointers.

     An object of the program with a call operator is asked where the library is
     given it: `std::function<int()> grow = Grow{v, v[0]};` is an error, since
     the call that runs it names neither. Test
     `test/Safe/cxx-objects-that-hold-views.cpp`.
207. **What an algorithm is given of the elements that it changes (§5).**
     (2026-12-30) `std::erase(names, names[0]);` compares each element with one
     that it has moved meanwhile, and `std::erase_if(names, [&](const auto &s) {
     return s == first; });` does with a view `first` of an element. A function
     of the library was trusted with what it is given beside a range. Now what a
     value or a callable borrows is asked as if it were held in a local while
     the call runs, for the functions that assign, move or remove elements:
     "'names[0]' points into 'names', which 'erase' changes while it reads
     'names[0]'". So are two iterators that a container is given of itself
     (`v.insert(v.begin(), v.begin(), v.end())`), which the standard excludes; a
     string makes a copy of such a range first. What is given to a member
     function of a container by itself, `v.push_back(v[0])`, stays accepted, as
     the standard requires that to work. Test
     `test/Safe/cxx-algorithms-given-elements.cpp`.
208. **An object that refers to one with callables** (amendment 156).
     (2026-12-30) `Runner r(graph);`, where `Runner` only binds a reference to
     `graph` and `graph` holds callables that use a local, was an error, as if
     the constructor copied them. Copies are recorded apart from the borrows
     that a function stores. A copy that it does make, of an element or of the
     whole, is found as before, and so is a use of the callables through the
     reference after what they use has ended. Test
     `test/Safe/cxx-callables-referred.cpp`.
209. **Callables in an object that a function is given** (amendment 156).
     (2026-12-30) `Options o{[&](int i) { seen = i; }, "x"}; run(o);`. A
     parameter that is an object with callables, by value or by reference, asks
     the body of the function, if the file has it: one that copies none of them
     keeps nothing, and one that puts a copy in its own object leaves a borrow
     in that, which a local may have (`job.set(options)`). The braces may stand
     in the call (`run({[&](int i) { … }, "x"})`), where they were an error
     whatever the function did. Copies were found where the object or a member
     of it was stored directly. One that went through a local (`Options c =
     options; s.kept = c;`), the copy that a lambda captures (`[f = o.on] {
     f(1); }`), the body of a lambda, and what a constructor given its options
     by value stores in another object were missed, and the callers accepted:
     they are errors now. Test `test/Safe/cxx-options-with-callbacks.cpp`.
210. **What the lambdas of a call return** (amendments 126 and 168).
     (2026-12-30) `std::visit(Match{[&](const Num &n) { … }, …}, node.kind)`, a
     tokenizer's `run([&](char c) { … })` and a middleware's `next(context)`
     were taken to return a borrow of all that the lambdas captured and of all
     that the call was given. Now:

     - A struct that is returned borrows only from what its class can borrow
       from: not from a counter that a lambda captured, nor from the characters
       of a number, unless a lambda of the call casts pointers or calls a
       function that says it returns a view (WEAVEC_LIFETIMEBOUND).
     - What a library function returns that runs lambdas of this function is
       what their bodies return, for every type, where amendment 126 read them
       for polymorphic owners only. A lambda that another one captured, and
       calls, counts with what it captured.
     - What `std::invoke`, `std::invoke_r`, `std::visit` and `std::apply` return
       is that alone (the clause `answers` of the library table): the other
       arguments count only if a lambda returns a borrow of what it was given.
     - A `const` reference in a struct, to a struct that holds views (`struct
       Context { const Request &request; … }`), changes nothing of what those
       refer to; and an object that only holds lambdas is not a call of them.
     - A lambda given beside an object that holds views hands out nothing of
       what it captured if it returns a value that owns its data (a response),
       as if it returned a number. The note of an error names the member that
       borrows from this owner (the `name` of a scope that a value shares),
       where it named the first member that borrows from anything.

     Tests `test/Safe/cxx-lambda-answers.cpp`,
     `cxx-lambda-given-to-callables.cpp`.
211. **A lambda that keeps what it is given has to be followed** (amendment
     203). (2026-12-30) `[&](const Function &f) { scope_.push_back(f.name); }`,
     in a `std::visit` of a type checker, stores a view that the object's node
     holds: it is judged where the lambda is called, as one that is given the
     view itself is, and not in its body, which said that `f` is lent for the
     call only. Such a lambda needs a function that sees each call: it is called
     here, given to a function of the library or of the program (which may end
     what it gives, amendment 203), or held in a local of which that is true.
     One that goes elsewhere (returned as itself, put in a pair, a tuple, a
     `std::bind`, an optional or a range adaptor, captured by a lambda that is)
     is an error, `the lambda keeps what it is given in 'this->scope_', and this
     function does not see all that calls it`. Those were accepted where the
     view was given by value. One that stores in a local of the function does
     not outlive that, and its calls through an object are followed (amendment
     203). Test `test/Safe/cxx-lambda-keeps-given.cpp`.
212. **Members of an element, and a lambda that calls itself.** Two borrows that
     amendment 109 and 184 kept apart only in their plainest form.

     A member of an element that an iterator, a lookup or a structured binding
     gives (`cells_.find(u)->second.deps`, `for (auto &[name, cell] : cells_)`)
     is apart from another member of the class of the same elements, whichever
     element either is of: `for (int u : cells_[p].uses)
     cells_.find(u)->second.deps.erase(p);` changes no `uses`. The two places
     were compared only where both were reached by an index.

     What the body of a lambda that calls itself does (by the `std::function`
     that holds it, or by a parameter: `self(self, child)`) is found as a
     function's is (amendment 51): its body is read with what is known so far,
     until nothing grows. Before, a call of itself was taken to change
     everything that it had captured, so that a walk over a map of nodes had to
     copy each list of neighbors.

     Test: `test/Safe/cxx-elements-members-apart.cpp`,
     `test/Safe/cxx-lambda-recursion.cpp`.
213. **A local callable that is given one lambda.** A call of a local
     `std::function` that the function gives one lambda, and that nothing else
     could assign, is a call of that lambda, if the two take the same types:
     what its body says of its parameters (amendments 154 and 197) is known,
     where a call of the library's `operator()` was taken to change whatever it was given
(`visit(child, node.path)`). What a call
     returns is still of the `std::function`, which owns what the lambda
     captured, and ends with it. The body of a lambda is asked, as a function's
     is, whether it is as good where one argument is a part of another
     (amendment 197), except for what it captured. A message says `the lambda`
     where it said `'operator()'`.

     Test: `test/Safe/cxx-lambda-recursion.cpp`,
     `test/Safe/cxx-local-callables-errors.cpp`.
214. **What a function leaves alone, by its parameters.** A call reached
     everything that the pointers in its arguments' objects could lead to, by
     their types: with `struct Node { std::vector<Node> kids; Node *parent; }`,
     the walk `void indent(Node &node) { node.depth += 1; node.label += ' '; for
     (Node &each : node.kids) indent(each); }` was an error in its loop, since
     `each.parent` could be `node`. Where the unit has the body, it says more.
     The facts of a function (amendment 51) now hold

     - whether it changes anything that a pointer, a reference or a view leads
       to that is kept in what it is given, or that it is given by value. If it
       does not, a call of it ends no borrow by that way. A place that the text
       shows to be owned by a parameter's object (a member, an element of a
       container, what a `std::unique_ptr` owns, the variable of a loop over
       such elements) is the object's own, whatever the types in it hold;
     - which of its parameters' objects it changes. An argument that it does not
       change is one that it was given as `const`: `link(*child, &node)` ends no
       loop over the children of `node`, and `take(a, b)` that only reads `b` is
       told so.

     A pointer to an owner that is reached through a pointer kept in memory is
     changed only under §5.2 of RFC 0047 as before, and a call whose body is
     elsewhere is judged by its types.

     The same facts say that a call leaves the characters of a string alone (RFC
     0047 §5.2) that it is not given: `char &first = name[0]; ++count;
     bump(count);`.

     Test: `test/Safe/cxx-walks-with-parents.cpp`,
     `test/Safe/cxx-changed-parameters.cpp`.
215. **Callbacks that lead to an object with a lock.** `bus.each([&bus] {
     bus.name("x"); });` was `call-alias`: `each` may borrow what the bus owns
     while the callback changes it. If the class has one mutex that guards its
     other members (RFC 0046 §6), a borrow of what it guards exists only under
     the lock, and the callback uses the object by calls of its own, which take
     the lock, as another thread's would. So a lambda is accepted beside the
     object whose function is called if nothing it captured can point to what
     the object owns: by the types of the captures, or a reference to an object
     with a lock. The object is a variable, or a member of one or of `*this`:
     what a smart pointer or an optional has could be released by the callback.
     A lock that may be taken twice lets the callback in while the function
     holds it; the function's own body is `stale-borrow` then (RFC 0046). Test
     `test/Safe/cxx-callbacks-through-a-lock.cpp`.
216. **What is stored has no callable in it.** A function that keeps views of a
     parameter's texts, `out.push_back(Line{box.label});`, was taken to copy the
     callables in `box` too, so that a caller whose `box.onClick` captured a
     local was `escape`. The type of what it is stored in says that it has none:
     numbers, texts and structs, containers and variants of such. Anything that
     may hide a callable (`std::any`, a polymorphic object, a pointer to one
     with a callable) is as before. Test
     `test/Safe/cxx-callables-not-copied.cpp`.
217. **Shared pointers to views, captured.** A kept callable may capture a
     `std::shared_ptr`, which owns (RFC 0052 §5.3), and one of an object that
     itself has a reference or a view, `[self = shared_from_this()]` in a class
     with a `Names &`, hid that borrow: a caller could keep the callable longer
     than the names. It is now what a copy of the object is: "captures 'self',
     which holds a borrow". The same of a callable that is given to a
     WEAVEC_SENDS parameter (`thread-send`). The note names the member. If its
     class may be used by any callback (one lock guards its members, or it is
     `const`), the member is to be a pointer that never changes, `Log *const` (a
     reference by RFC 0058); otherwise the callable takes the object as an
     argument, or a `std::shared_ptr` to a `weavec::cell` holds it. Accepting
     the callback where it is kept in the object that it refers to was
     considered: the class would be checked as if its callbacks could not reach
     it, which each of its functions that runs one would have to know, and its
     callers would have to follow what `take()` hands out. Tests
     `test/Safe/cxx-shared-pointers-to-views.cpp`,
     `cxx-shared-pointer-notes.cpp`.
218. **An element with a pointer in it** (amends 197). A function that is given
     a part of what its object owns, and is right for it by its body, was asked
     for too much where the part holds a plain pointer (`Room *current;` in a
     `User` of `users_`): a pointer in memory is a reference (RFC 0058), and
     nothing is said of what it borrows. A class whose only borrows are such
     members is as one that has none here. Test:
     `test/Safe/cxx-rows-with-pointers.cpp`.
219. **Callables that a function which callers do not see copies.** An object
     with callables that use the caller's locals was refused as an argument of
     every virtual function, though few keep them. The function that does is the
     error now: one that is virtual, or that is given to a pointer to a
     function, a `std::function` or a parameter of a template, and copies a
     callable out of an object that it is given by reference to where it
     outlives the call. Its note says to take the object by value, for which
     callers answer, or `WEAVEC_ESCAPES`. A function that another file defines,
     and that is called by its name, is taken to copy them, as before. Test:
     `test/Safe/cxx-callables-copied-unseen.cpp`.
220. **What a `std::function` calls may keep what it is given** (amends 208).
     `f(options)`, where `f` is a `std::function` or a pointer to a function and
     its parameter takes the callable, or the object that holds it, by value,
     was taken for a call of what the file shows. What it calls may be any
     function, one that stores its argument too: the callable then captures
     nothing that ends before what the call may reach. The lambdas that a local
     `std::function` is known to hold are looked at instead (amendment 213).
     Test: `test/Safe/cxx-callables-given-to-hidden.cpp`.
221. **What borrows from this object, in a parameter** (amends 126). A
     polymorphic object shows no borrow (`std::unique_ptr<Command>`), so that a
     member function that puts one made from `*this` into a parameter leaves its
     callers with a borrow they do not know. It is `escape` where callers do not
     see the body: in a virtual function, and in one that a header only
     declares. So a call of such a function gives the parameter no borrow of the
     object it is called on, and `for (auto &tool : tools)
     tool->apply(document);` keeps nothing of `tool`. And a view that is given
     to what a `std::function` or a pointer to a function calls is kept only in
     what has a place for it by its type; a container of callables has none,
     since a kept callable captures no view of a parameter. Tests:
     `test/Safe/cxx-polymorphic-of-this.cpp`, `cxx-views-given-to-hidden.cpp`.
222. **What a callable's result leads to** (§1; amends 210). A call of a
     `std::function` whose lambda this function wrote, or of a function that is
     given that lambda, reaches everything that the lambda captured. A local
     among it that owns nothing the result could name, such as a
     `std::vector<const Message *>`, is only where the lambda found it: the
     result points where the local's own borrows do, and `return some(3);`
     compiles where they outlive the function. A callable that calls itself is
     followed once. A local that is of the type which the result names, or owns
     some, stays: `return f();` of a pointer to an element of a local
     `std::vector<Message>` is `escape`. Test:
     `test/Safe/cxx-results-of-callables.cpp`.
223. **What a call changes through what an object holds** (amends 206). A member
     function that is given a part of what its object refers to is asked by its
     body which of its members it changes through, and whether that member's
     type may lead to the part. `Writer{out}.write(document)` changes `out`
     alone. Test: `test/Safe/cxx-changed-by-held.cpp`.
224. **A callable out of a member** (amends 195). `Entry next =
     std::move(queue_.back()); queue_.pop_back(); return
     std::move(next.event);`: what the member of a local holds, of which this
     function knows nothing, is its caller's, as what a parameter holds is.
     Test: `test/Safe/cxx-callables-out-of-structs.cpp`.
225. **An object that keeps a reference to the whole** (amends 109, 165). `Order
     a(catalog); Order b(catalog);`: a class whose constructor only keeps the
     reference it is given, read in its body and its members' initializers,
     refers to `catalog` and to nothing in it. So `a.pay()`, which changes the
     catalog, leaves `b` good. A constructor whose body changes nothing that it
     is given ends no borrow into it. If the constructor stores a borrow of a
     part (an iterator, an element), or its body is not seen and a member could
     hold one, the object has both borrows.

     Before, an object that has a member which hides what it holds (a
     `std::function`) was not taken to refer to the whole: `Order b(c); int &x =
     c.all.front(); b.add(1); return x;` was accepted, and so were the same with
     `std::make_unique<Order>(c)` and `orders.emplace_back(c)`. Test:
     `test/Safe/cxx-objects-over-one-reference.cpp`.
226. **Default member initializers, and lambdas in initializers, are code**
     (§6). `int size = log.add(1);` in a class runs in each constructor that
     does not write the member, and in the braces of an aggregate. The rules
     were asked only what such an initializer keeps, and the body of a lambda in
     it, or in the initializer of a member that a constructor writes, was not
     checked at all: `int n = [this] { int &r = v[0]; v.clear(); return r; }();`
     was accepted. The flow has them now: of a constructor of the program as its
     first statements, of a class with none as those of a constructor that only
     runs them. Braces that run one end the borrows into what it changes. Test:
     `test/Safe/cxx-default-initializers.cpp`.
227. **`const` member functions behind a pointer** (amends 50, 54). In `struct
     Store { std::unique_ptr<Impl> impl_; … }`, a `const` member function reads
     what `impl_` leads to when it walks a view of it (`impl_->items |
     std::views::values`, `keys`, one that is a local, and the `begin()` and
     `end()` of that), when it takes a pair apart by copy, and when it copies
     what it found into a `std::optional`, a `std::expected`, a pair or a
     `std::function`. A copy of an object of the program is one if no
     constructor takes the object by a reference that is not `const`. Tests:
     `test/Safe/cxx-reads-in-const-members.cpp`,
     `cxx-reads-in-const-members-23.cpp`.
228. **An object's own cursor** (amends 205). A call on an object leaves the
     borrows good that the object itself holds: its body is checked for them, by
     amendment 205. What another object holds of the same thing ends. Test:
     `test/Safe/cxx-objects-over-one-reference.cpp`.
229. **A caller's variable in a callable in a struct** (§5, §7; amends 85, 156).
     `void add(std::vector<Entry> &all, int &n) { Entry e{1, [&n] { ++n; }};
     all.push_back(e); }`: a lambda that captures by reference what a reference
     parameter names does not outlive the call. That was an error for a
     `std::function` by itself, and for a local variable of the function in
     either. In a struct, or in a container of structs, the capture of a
     parameter was dropped, and the store and the `return` were accepted. The
     struct holds it now, wherever it goes: through a copy, a member, a member
     function that gives up an element (`other.add(queue.take())`), and a
     `return` of a type that does not show it, of which the caller learns
     nothing. Used where it was made (a table of options, a queue that is run
     and dropped), it is good, as before. Test:
     `test/Safe/cxx-callables-out-of-structs.cpp`.
230. **A view that a lambda captured by reference, and a function returns**
     (amends 210). `std::string_view v = text; return with([&] { return v; });`:
     what `with` returns may be `v`, which points into `text`. A view cannot
     point into another view, so that the capture gave the result nothing, and
     the borrow was lost. The result points where `v` does. Test:
     `test/Safe/cxx-results-of-callables.cpp`.
231. **An accessor that adds.** (2026-12-30) `int &counter(const std::string
     &name) { return counters_[name]; }` beside `int counter(const std::string
     &) const` was taken to be the non-`const` twin of an accessor, which only
     hands a reference out. It adds an element, so a call ended nothing where it
     moves the elements (`std::vector`, a flat map), and `owner-path` was asked
     of callers who had no way to say more. A member function that is not
     `const`, whose body is in its class and changes a member that lends, is not
     an accessor. One whose body is elsewhere is judged by its declaration, as
     before. Test: `test/Safe/cxx-accessors-that-add.cpp`.
232. **What a function is given may be a part of its object, if it only keeps
     it.** (2026-12-30) `enter(find(name))`, where `find` returns a state of the
     machine's map and `enter(State &WEAVEC_ESCAPES state)` stores its address
     in `current_` and calls `current_->entered(context_)`, was `call-alias`:
     the call may change the machine, and the state is a part of it.

     The other argument may be one that the callee keeps (it was already allowed
     for one that it only reads), and need not be `const`, if the callee's body
     changes nothing of the object that the parameter names. What a callable in
     that object does is no change of the object: whoever passes the two is
     asked about the callable by amendment 233. This is known of a parameter
     through each function of the file that passes it on (`go(find(name))`, of
     which the body calls `enter(state)`). An object that holds a view is not
     taken to be left alone, since what the callee changes through the view may
     be the same. What a call may reach of `*this` itself is a change of
     `*this`, and is compared as one; it no longer counts as a change of
     whatever a parameter refers to.

     Tests: `test/Safe/cxx-states-of-a-machine.cpp`, `cxx-states-passed-on.cpp`,
     `cxx-states-with-callbacks.cpp`.
233. **An object that holds a callable, beside what the callable changes.**
     (2026-12-30) `bus.on([&] { items.clear(); }); bus.emit(items[0]);` was
     accepted by every version before this one, though `emit(const Item &)`
     calls the handler and then reads the item. A callable that is passed beside
     what it changes is `call-alias` (RFC 0052 §6), and so was a function's
     argument that holds one; the object of a member function's call was left
     out. It is asked now as the other arguments are, unless the function is the
     library's.

     - The callable's loans that it only reads (amendment 190) are no change,
       for an object that holds one too: `emit(bus, items[0])` with a handler
       that calls `items.size()` is accepted.
     - A lambda that captures a copy of a `std::function`, or of a struct with
       one, holds what that one holds, also where it is assigned to a member of
       a local.
     - The message names the holder: "a callable in 'bus' may change 'items',
       which is passed with it".

     Tests: `test/Safe/cxx-callables-in-their-object.cpp`,
     `cxx-callables-held-that-read.cpp`, `cxx-buses-of-callables.cpp`,
     `cxx-callables-copied-in-lambdas.cpp`, `cxx-callables-beside-objects.cpp`.
234. **What a function keeps of the object it is called on.** (2026-12-30)
     `rest(bids_, order)`, a template for both sides of an order book, adds the
     order to a list and stores `where_[order.id] = std::prev(level.end())`. It
     says so (`Levels &WEAVEC_ESCAPES levels`), and then each caller was told
     that `this` is kept and that it has to say WEAVEC_ESCAPES too, up to the
     owner of the book.

     - Where the body of the function is here, keeps no address of the parameter
       itself (amendment 130), and is called on `*this`, a call that gives it a
       part of `*this` keeps nothing of the caller's. What it stores is a borrow
       of the object in the object, and is held to what is asked of one that is
       stored in place (amendment 59): in the member that the body stores it in
       (amendment 144), it is an iterator of a list or a tree, or the object is
       one that nothing moves.
     - The lists may be in the object's containers: `std::map<Price,
       std::list<Order>>`, `std::vector<std::list<int>>`. A list keeps its
       elements where they are when it is moved. A copy of such an object is an
       error, as amendment 86 says.
     - A local object that is given what it owns itself
       (`reader.open(reader.text)`) holds the borrow: that was not followed.
     - The error in the function, where the parameter is a reference to
       something that is not `const`, has WEAVEC_ESCAPES as its fix.

     Tests: `test/Safe/cxx-kept-of-own-object.cpp`,
     `cxx-views-of-own-members-kept.cpp`, `cxx-orders-in-levels.cpp`,
     `test/Guards/iterators-of-nested-lists.cpp`.
235. **A lambda that is given by value and only called.** (2026-12-30)
     `match(order, asks_, [&](auto p) { return p <= order.price; })`, where the
     template takes its last parameter by value, was "a borrow of 'order' is
     stored in 'this'" in a class that may hold views. Amendment 94 asks the
     body of a function that takes the lambda by reference; one that takes it by
     value is asked the same: a copy that the body stores is noted as one, by
     whatever way it goes there (amendment 156). Test:
     `test/Safe/cxx-lambdas-by-value.cpp`.
236. **Callables that a definition copies say so** (amends 219). A function that
     another file defines was taken to copy the callables of every object it is
     given by reference, so that `run(options)`, where `options.on` uses a
     local, was refused though few such functions keep it. Now the definition
     answers, as a virtual one does: a function that copies a callable out of
     what it was given by reference (a member, an element, by a swap or
     `std::exchange`, through a local of its own) to where it outlives the call
     is `escape` where a header declares it, unless the parameter is
     WEAVEC_ESCAPES. It takes the object by value to keep it, for which its
     callers answer.

     - An object that is made from callables is a borrow of what they use where
       its class can hold them, one with virtual functions too: `Button b(o);`
       is accepted, and `return b;` and `all.push_back(std::move(b));` are not.
     - An owner of a class with virtual functions (`std::unique_ptr<Any>`) that
       was made here holds what the object was given.

     Tests: `test/Safe/cxx-callables-copied-out.cpp`,
     `cxx-polymorphic-holds-callables.cpp`.
237. **A class that shows a reference to the whole** (amends 107, 119, 225). A
     class whose members, as they are written, refer only to the whole of what
     its constructor was given (`class Shell { std::ostream &out_;
     std::map<std::string, std::function<void()>> commands_; }`) borrows nothing
     below it for its callers, though its callables and its members of classes
     with virtual functions could hide more: `out << 1; shell.run();` is
     accepted.

     - So a class that does hide more is wrong: a borrow of what the reference
       leads to, below the whole, that a member function or a constructor stores
       in a `std::function`, a `std::any` or an object of a class with virtual
       functions is `escape` ("which the type of the object does not show"). Its
       fix, which is certain, writes WEAVEC_LIFETIMEBOUND on the parameter of
       the constructor.
     - It is not inferred where only the file declares the class: whether it is
       so would depend on which function is read first.
     - A binder of a view that was taken through a member that is a reference
       (`std::bind_front(show, std::string_view(rows_[0]))`) lost that borrow.
     - A class of the standard library that others are derived from
       (`std::ostream`) may be of a class of the program, but holds no type of
       the program by its own: a `std::variant` of the program's classes is
       reached through it no more than they are.

     Tests: `test/Safe/cxx-hidden-beside-reference.cpp`,
     `test/Driver/safe-fix-hidden-borrows.cpp`.
238. **A view beside a reference, which is set later** (amends 107). An object
     of `class Lexer { const std::string &text_; std::string_view token_; }` was
     a borrow of the whole of what `text_` refers to if its constructor gave it
     no more: `lexer.next(); text.clear(); lexer.token();` was missed. Where a
     member function of the class may store a view of what the reference leads
     to (its body says so, or another file has it), the object borrows from
     below it from the start. Between two member functions the class keeps its
     members good itself, as amendment 143 has it. Test:
     `test/Safe/cxx-views-set-later.cpp`.
239. **What an object borrows, stored in what a function is given** (amends 64,
     221). A visitor that is given to a polymorphic node (`node.accept(*this)`)
     was taken to leave what it borrows from in the node.

     - Where the body is here, a call leaves in a parameter what the body stores
       in something that the parameter can own, by the classes as they are
       written. A view that the body takes through a pointer member counts, and
       one of a part of what a member refers to (`rows_[0]`) is one of a part
       for the caller too: `filler.fill(bag); rows.clear();` ends what `bag`
       holds.
     - Where it is not, a parameter whose type shows no borrow keeps none,
       unless the function says WEAVEC_ESCAPES after its parameters. The
       definition is held to that, as amendment 221 has it for a borrow of the
       object itself. The fix, which is certain, writes it.
     - What an object names as `const` it changes nothing through, nor does what
       it fills: `Menu menu(rows); filler.fill(batch); menu.show();`.

     Tests: `test/Safe/cxx-visitors-over-nodes.cpp`,
     `cxx-fills-from-its-object.cpp`.
240. **A callable given by value goes where the body says** (amends 107, 219,
     228). A function that takes a callable by value was taken to keep it for
     good, so that a factory (`leaf([&shots] { ++shots; })`), a combinator
     (`many(ch('1'))`) and a class made from a lambda (`Repeat r([&n] { ++n;
     })`) were refused, though what they return ends with the function that
     calls them.

     - Where the body is here, it says where the callable goes: into what the
       function returns, into an argument or its object (which then hold what
       the callable captured), or anywhere else, which is `escape` at the call.
       A template that takes the lambda itself, by value or by `&&`, is read so
       too, and so is a constructor.
     - Where it is not, a callable given by value to a function whose result can
       hold one (a `std::function`, an owner of a class with virtual functions,
       a class of the program with such a member) is in that result only. The
       definition is held to it: "'f' is kept here, and callers of 'leaf' take
       it to be only in what that returns". The parameter says WEAVEC_ESCAPES if
       it is kept elsewhere. A function whose result can hold none keeps the
       callable, as before.
     - A change never ends a borrow of a variable that is only a number.

     Tests: `test/Safe/cxx-callables-by-value.cpp`,
     `cxx-templates-that-keep.cpp`.
241. **Objects that callables make** (amends 126, 156). What a call returns
     holds what the callables it was given put into what they return: `make([&]
     { return std::make_unique<View>(text); })` borrows `text`. A function that
     calls one more than once, or keeps what it returned while it calls it
     again, may end that: "what the lambda returns refers to 'g', which it
     changes each time that 'many' calls it".

     Test: `test/Safe/cxx-objects-from-callables.cpp`.
242. **Kept, and called now** (amends 205). A callable that a function keeps may
     run before the function returns too, and so may one that the object kept
     before. What it changes ends borrows at that call: `bus.on([&v] {
     v.clear(); });` does, if `on` calls its listeners. A body that is here and
     calls none ends nothing.

     Test: `test/Safe/cxx-kept-and-called.cpp`.
243. **A callable given to one that is hidden** (amends 220). Middleware,
     `std::function<Handler(Handler)>`, takes a callable by value and returns
     another: the one is in the other only, and every callable that goes into
     such a type is held to it.

     - What is returned in a callable is of the whole of what a parameter that
       is a reference to what may change (`Response &out WEAVEC_LIFETIMEBOUND`)
       names, and of nothing below it, which callers may change meanwhile. The
       definition is held to it: "callers take it to refer to the whole of what
       they give".

     Test: `test/Safe/cxx-callables-given-to-callables.cpp`.
244. **Views that a callable returns** (amends 98, 222). `in = p(in)`, with `p`
     a `std::function<Input(Input)>`, was an error in the second turn of a loop:
     the call of `p` ended what `p` had returned.

     - Where the type of a callable says that its result may be a view of what a
       call is given (`std::string_view(std::string_view)`, the parser of a
       combinator), the result is taken to be of that, or of what the callable
       only reads, and stays good after the next call.
     - So a lambda, a functor or a bound member function that returns a view of
       something that its next call changes is an error where it is made such a
       callable: "what the lambda returns refers to 'buf', which its next call
       changes, and callers of a 'std::function' take it to refer to what they
       give". It returns a value, or keeps the data in what it is given.
     - Where the type does not say so (`std::function<std::string_view()>`),
       what a call returned ends at the next call of the callable, as before,
       and at one of another that is hidden and returns no view: `next()` ends
       what `row()` returned.

     Test: `test/Safe/cxx-views-from-callables.cpp`.
245. **Callables that share** (amends 109). A function that is given two
     callables, or an object that holds several (a table of hooks, a cursor made
     of `next` and `text`), takes them to be apart where one is given what
     another returned: `log(load(1))`. Whoever gives it one that returns a view
     of what another changes answers for it, `call-alias`: "one lambda that
     'run' calls returns a view of 'buf', which another changes". A template
     that is given the lambdas themselves sees what they are, and has the error
     in its body.

     Test: `test/Safe/cxx-callables-that-share.cpp`.
246. **A lock owns nothing** (amends 215). A class with a `std::mutex` was taken
     to change something that it owns wherever it locks it, on systems where the
     mutex has a destructor that does something (Darwin): a kept callback with a
     `shared_from_this()` in it was an error there beside a bus whose `each`
     copies its list under the lock. The classes that the table says are locks,
     or are shareable, own nothing that a borrow could be into.

     Test: `test/Safe/cxx-callbacks-through-a-lock.cpp`.
247. **A copy of a captured lambda** (amends 185). What a lambda makes from a
     copy of another one that it captured (`[&](Queue &q) {
     q.push_back(Task(keep)); }`) holds what that one captured. With a library
     whose `std::function` takes the callable by value (libc++) the copy was
     taken to hold nothing, and the callable was kept with no error.

     Test: `test/Safe/cxx-lambda-copied-inside.cpp`.
248. **What is only called, erased or pointed to** (amends 239 and 240). Three
     errors that were none. A function that calls its callable inside a lambda
     of its own (`shard->with([&](Keys &keys) { use(keys); });`) was taken to
     keep it. `list.erase(it)` was taken to store the iterator, where the
     elements own a callable by a `std::shared_ptr`. And a member that holds
     others by plain pointers alone was taken to have views when its containers
     were nested deeper than six classes; how deep they are says nothing now.

     Tests: `test/Safe/cxx-callables-called-inside.cpp`,
     `cxx-erase-in-own-list.cpp`, `cxx-only-pointers-held.cpp`.
249. **`thread_local` variables are used in place** (amends §7 and RFC 0047
     §5.2). A change of a `thread_local` was `owner-path`, unless its type can
     be shared, and the same change through a function that returns a reference
     to one was accepted. And a borrow into one could be given to a function
     that changes it. Now both ways are one, and nothing is asked of the change:

     - The body of a function says which globals it changes (`MemberFacts::`
       `globals`), or that it runs what may change any (`anyGlobal`): a function
       whose body the unit has not, a virtual one, a `std::function`. A call
       ends the borrows into those that its callee changes, and no others. What
       a function returns that returns its own `static` local is known to be
       that variable.
     - A call that is given a borrow into a global which its callee changes, or
       all of one that owns something, is `call-alias` (`globalChanged`).
     - Where the callee's body is not known, the types of what it is given wait
       while the call runs (RFC 0068, amendment 5; `waitsFor`): the borrow reads
       its own block, live or zeroed. So do those of an object of the thread's
       that a member function is called on, or that is given by reference.
     - Storage that changes type in place (a `std::variant`'s, a
       `std::function`'s, and a string's own characters for a pointer that may
       write them) cannot wait. A borrow into such storage is not given to a
       call that may change any global, and a callable is not called where a
       `thread_local` keeps it: call a copy. The same holds in the functions of
       a class of which the unit has a `thread_local`, or that is a part of one
       (`CxxKinds::threads`), for `*this` and for what a reference parameter
       names. A `thread_local` that another unit defines is not known there.
     - A parameter that is kept (`std::function<void()> f`, or `WEAVEC_ESCAPES`)
       may be stored in one; callers answer for it.

     Tests: `test/Safe/cxx-thread-local-uses.cpp`,
     `cxx-thread-local-callables.cpp`, `cxx-thread-local-hidden-changes.cpp`,
     `test/Guards/thread-local-borrows.cpp`.
250. **The name of a state is of no state** (amends 129). `std::string_view
     name(const Status &status)`, which returns string literals, or a row of a
     constant table, gave a view of `status` to callers that are not in a
     header's reach: the body was read only where every file that calls the
     function has it. Now a caller in the same file reads it whatever others
     see, for what the result is *not* of; what the declaration has to say of
     the body (`WEAVEC_LIFETIMEBOUND`) is unchanged. In the body of a lambda
     that stores what it is given (amendment 211), neither such a call nor a
     number that was computed carries anything (`leavesOperands`), and a
     container is not given the address of a number that its elements have no
     place for (`numberFor`).
     A generic lambda in an `overloaded{…}` is known by the instances that have a
     body: the others are declarations that a call was not resolved to. In
     another file, copy the name:
     `std::string(name(status))`. Test `test/Safe/cxx-names-of-states.cpp`.
251. **What the body of a lambda stores, by the type of the place.** Two
     corrections to amendment 23 and its successors. A place whose type can keep
     no view (a `std::string`) was known for one only where it was named as a
     member: `note.body.append("\n").append(text)` appends to what a call
     returned, so the lambda with it was taken to leave `text` somewhere in the
     object that made it, and each later call of that object's functions was an
     error. The type is asked wherever the place is: what a call returns, or a
     pointer names. And a place that keeps a view without showing it (a
     `std::any`, a struct or a container with one) was taken to keep none, so
     that `edit(entry, [text](Entry &e) { e.value = text; })` was no error
     though the same assignment outside a lambda is: such a store is now
     followed as one into a view is, through a member function of the program
     that returns a reference to a member, too (`entry.value() = text`). What is
     copied into it from an object that borrows nothing (`e.value =
     std::string(text)`) leaves no borrow;
     `value.emplace<std::string_view>(text)` does. Callables have rules of their
     own. A copy that a function of the program is given by value (`put(node.name,
     …)`, a `std::string`) is kept nowhere, and a thread is no such value. Tests:
     `test/Safe/cxx-lambda-stores-erased.cpp`, `cxx-lambda-appends.cpp`,
     `cxx-lambda-gives-copies.cpp`.
252. **An object that has a borrow and a callable.** The member functions of a
     class take its members to be apart: `for (int c : view_) on_(c);` is right,
     whatever `on_` does, since who made the object answers for it (amendment
     107). For a constructor nobody did: `Walk w(v, [&v](int c) {
     v.push_back(c); }); w.run();` was accepted, because a callable that a
     function keeps was asked about only where it is kept, which allows a
     capture by reference in an object that is a local. Now it is `call-alias`
     where a member of the object, other than a callable, may borrow what the
     callable changes: by its type, as the class is written. A constructor that
     copies what it is given keeps no borrow, and may be given both. The same
     holds for a member function that a local is given either by later
     (`w.on([&v] { … })`, `w.look(v)`), in any order. And a function that keeps
     a callable is asked whether it may call it at once too (amendment 240 said
     when): then it is a call beside what the callable changes. Test:
     `cxx-callables-beside-views.cpp`.
253. **What the callables of an object change.** A member function that calls
     another one of its object, which may call a callable that a member holds,
     was taken to change all that the object refers to: `for (const auto &each :
     registry_.all()) step(each);`, where `step` calls `trace_`, was
     `stale-borrow`, and `trace_(each)` in its place was not. It changes what
     the members that hold callables refer to. From outside, a call of a local
     object changes what the callables that it was given change, and not what
     only its views point into: amendment 252 answers for the rest. Tests:
     `cxx-callables-of-members.cpp`, `cxx-callables-of-an-object.cpp`.
254. **Objects made from a list in braces.** `rules.add({"a", "b"});`, which
     makes a polymorphic object from each element, was taken to keep a view of
     the list, which ends with the statement. Three things said so, and none was
     right. A `std::initializer_list` parameter is a view given by value: the
     body of the function says whether it keeps one (amendment 108), and the
     list was no view there. What a class derived from another adds is hidden,
     as it is for a pointer, and the function that makes one says it by its
     body: the types as they are written answer (`mayBorrowThrough`). And a
     library container keeps nothing of a pointer that it makes an element from
     (`rows.emplace_back(name, nullptr)`), if the element has no place for one,
     as for a view (amendment 126). Test: `cxx-made-from-lists.cpp`.
255. **What is `mutable`, a `const` function changes (§7, D7).** (2026-12-31) A
     `const` member function that changed a `mutable` member was `owner-path`
     ("only gives access"), so that a class could not keep a cache, which is
     what `mutable` is for: `CachingStore::load() const`, a memoized `area()
     const`, a `render() const` that fills a map. The rule rested on callers who
     trust `const`. They do not: D7 already ends their borrows at each `const`
     call of a class with a `mutable` owner. So the function may. What its body
     changes says which borrows end (`facts`), as for any other member function:
     `t.render("b")`, which adds to a map, leaves `t.render("a")`.

     A caller that cannot know keeps its error. (1) The object is reached
     through a `std::shared_ptr` or a pointer kept in memory: others may borrow
     from it, as for a function that is not `const`. (2) The function overrides
     a `const` one of a class that shows no `mutable` owner. Either is an error
     only if somebody can borrow what changes: if the class has a member that is
     not private, or a member function, a template or a friend, that lends it
     (it returns a reference, a pointer, a view or something that holds one,
     which its body does not show to be of a member that never changes; or it is
     given something that is called, or that can hold a borrow). Adding to a map
     ends only iterators, and is fine beside functions that return references.
     The error names the function that lends, and proposes `weavec::cell` or a
     function that is not `const`. A `std::mutex` and a counter lend nothing, as
     before.

     Threads are as they were: a class with a plain `mutable` member is not
     frozen (RFC 0046), so no `const` object of it is shared without a lock.
     Tests: `test/Safe/cxx-mutable-members.cpp`,
     `test/Guards/mutable-members.cpp`.
256. **Lambdas that take themselves (§3, amendments 211 to 213).** (2026-12-31)
     A recursive lambda is given itself: `[&](this const auto &self, const Node
     &n)`, `[&](const auto &self, const Node &n)`, or a `std::function` it
     captures. The first was not read as a call of a lambda at all, since its
     object is an argument: what it stored in `Out &c` was lost where the caller
     changed what that pointed into, which is an error now, and what it captured
     was taken to go into every argument (`a borrow of 'done' is stored in
     'c'`). It is described as each other call is (`runsOnItself`), and one that
     takes itself by value or as `const` changes nothing of itself.

     In its own body, a call of itself stores what the body does: of what it was
     given by a parameter, whoever calls the lambda is asked, as for
     `found.push_back(n.name)`, so that a walk over a tree may collect names. Of
     a local or a temporary of the body it is an error there. Test:
     `test/Safe/cxx-lambda-takes-itself.cpp`.
257. **What the library makes of what it is given.**
     `std::make_unique<Row>(name, count)`, `rows.emplace_back(name, count)`,
     `rows.try_emplace(key, name, count)` and `std::optional<Row>(std::in_place,
     name, count)` run a constructor of the program inside a function of the
     library. The rules took such a call by its types: an argument that a member
     of the class could borrow was borrowed, and nothing was known of what the
     library made on the way. Both were wrong. In
     `std::make_unique<View>("text")`, of a class that keeps a `const
     std::string &`, the library makes the `std::string` from the literal, the
     object refers to it, and it is gone when the call returns: a use after free
     that no rule saw. And `std::make_unique<Node>(std::string("x"), parent)`,
     whose constructor copies the name and keeps the parent, was an error
     because a `Node` holds a reference to some `std::string`. The unit has the
     bodies of the library's templates, and now they are read: if one
     constructor of the program is run there, and it is given what the call was
     given, in order, then (a) an argument whose parameter only members that
     hold no borrow name in the constructor is not borrowed, there and where a
     constructor is called directly; and (b) a parameter that is a reference,
     for which the library makes a temporary, and which a member or a base keeps
     (it, a pointer or a view to it or to a part of it), is `escape` at the
     argument: `the new 'View' would refer to a temporary 'std::string' that
     'make_unique' makes of this, which is gone when the call returns`. In a
     template of the program that passes its arguments on, the error stands in
     the template and says which call made it. Where the constructor's body does
     something else with the parameter than to copy it (it gives it to a
     function of the program that may keep it, or makes a view of it), the types
     decide, as for a direct call: the object may refer to the temporary if a
     member could, and a constructor that keeps nothing says `WEAVEC_BORROWED`.
     The same holds for the members of a struct that the library makes with
     parentheses (`std::make_unique<Pair>("a text", 1)`), for a temporary of a
     default argument, for an element of a `std::tuple` or a `std::pair`, and
     for what a constructor gives a base (`Label() : View("text")`), which was
     accepted too. (c) A template that keeps what it
     is given says so on its pack (`template <class D, class... A> D &attach(A
     &&WEAVEC_ESCAPES ...args)`). A call of it is then no error for an argument
     that the constructor takes by value: a number, a value of the parameter's
     own type, or a lambda that a `std::function` holds a copy of; of a pointer,
     what it points to is kept. What a value borrows, the flow follows as
     before. Tests: `test/Safe/cxx-made-by-the-library.cpp`,
     `cxx-made-from-temporaries.cpp`, `cxx-factories-that-keep.cpp`.
258. **Callables that go through a temporary (§3, amendments 90 and 91).**
     `builder.rule("app").from("a.o").by([&count] { … });`, where `rule` returns
     an object by value that refers to a rule of `builder`: each call returns a
     reference to the temporary, which has no place for a callable, and so the
     last one puts it in what the temporary refers to. The local that owns that
     holds the callable's borrows, as it does for `Registrar on(bus);
     on.add(f);`. Before, it was an error that a callable which captures by
     reference is kept. Test `test/Safe/cxx-callables-through-temporaries.cpp`.
259. **Elements of different turns (§1, amendment 109).** `for (auto &child :
     children_) child->collect(out);`, `for (Node &n : nodes) { grow(n); if
     (n.name.size() > best.size()) best = n.name; }`, `if (previous)
     link(*previous, n); previous = &n;`: a change of the element of this turn
     ends no borrow of the element of one before, and the two may be given to
     one function. A loan that comes from the variable of a loop, a reference to
     an element of what the loop walks (a container of the library or an array,
     or `items[i]` for a counter `i`, as RFC 0046 amendment 61 says for
     threads), keeps which loop, and whether that, or one around it, began
     another turn since. Two loans of which one is of this turn, and the other
     of one before, are apart. That ends where the loop is entered again within
     one turn of the loops around it, where what was borrowed is moved elsewhere
     (it is another object's then), and at the end of the function: the facts of
     a body name no turns, since a call of it, by itself too, walks from the
     start. What the polymorphic elements of a parameter refer to, whoever made
     them keeps apart, as is so of a member. A change by an index, or through a
     pointer that is not of the loop, ends all, as before. Elements that are
     shared pointers have no turns. In the same amendment: the error for an
     object whose member is left moved names both (`'spawn.body' is left
     moved`). Tests `test/Safe/cxx-turns-of-loops.cpp`,
     `test/Guards/turns-of-loops.cpp`.
260. **The language modes** (#91). The rules are the same in every mode, and two
     things that C++23 changed in the syntax tree were not seen. `return p;`
     moves from the local, of any type (P2266), which the tree says with a
     conversion, so that a pointer to a local, returned by its name, was taken
     for a plain reference and passed; and what a function made of a pointer
     that it was given was taken for a part of its object. The temporaries of
     the range of a loop live as long as the loop (P2718): each of them is an
     object of its own, and ends where the loop does, beside the one that the
     range names (`for (std::string_view w : words(text + "."))`, of a
     generator). A member function that returns a plain pointer that it was
     given, in any mode, returns nothing of its object. Test:
     `test/Safe/cxx-language-modes.cpp`, in C++20, C++23 and C++26.
261. **Results by the body** (#91). What a member function returns of its object
     was read off its body: which member, and how deep. A function that is no
     member, and a member's result that is of an argument, were read by their
     types: `std::string &name(Item &item) { return item.name; }` pointed into
     all of `item`, and `item.tags.clear()` ended it. Where the unit has the
     body, and all that it returns is a part of its object or of what it was
     given by a reference or a pointer, a call's result is that part of each
     argument. A declaration that says less than the body is followed as before,
     and is an error at the definition. A function with an explicit object
     parameter (`auto &items(this Self &&self)`) is read as a member function
     is, and one that takes its object by `&&` may return what is in it: its
     caller sees that the result points into a temporary. A pointer or a
     reference to what is gone, when it is returned, is one error and not two.
     Tests: `test/Safe/cxx-results-by-body.cpp`,
     `test/Safe/cxx-expressions-23.cpp`.
262. **An owner that goes on** (#91). `left.next = right.get(); return
     Split{key, std::move(right)};` was an error: a borrow of a local, stored in
     an object that outlives it. The block outlives the local: a pointer in
     memory is a reference (RFC 0058), and the local `std::unique_ptr` gives its
     block to another owner on every way from there. The store is accepted when
     a statement after it, in the same block or in one around it, moves the
     local or returns it, whatever its conditions are. A pointer into what the
     object owns (`&right->items[0]`), one stored after the move, and a move
     under a test are errors as before. An object is kept by what is stored in
     one of its members (`'this' is kept by`) only if a pointer in there can
     name it: a tree's root, stored with a list of its leaves in it, names
     leaves. Test: `test/Safe/cxx-owner-goes-on.cpp`.
263. **Two places that a test tells apart** (#91). RFC 0043's amendment 294, in
     Safe C++. `if (i != j) merge(sets[i], sets[j]);` was a `call-alias` error:
     the elements of one container may be one. So were the two accounts of a
     transfer after `if (from == to) return false;`, each pair of a nested loop
     (`j = i + 1`), and the two sets of a union-find structure. `placesApart`
     (`lib/Frontend/SafeApart.cpp`) reads each of the two arguments as a name
     and the steps that lead from it to the object: a member, an element by its
     index or its key, what an iterator or a pointer points to, and what a
     `std::unique_ptr` owns. A local reference stands for what it was made to,
     while the names in that are as they were. The two are apart where the
     first step that may differ does: by constants (`v[0]` and `v[1]`, `m["a"]`
     and `m["b"]`), by how the indexes are made (`v[i]` and `v[i + 1]`,
     `v[v.size() - 2]` and `v.back()`, `*it` and `*std::next(it)`), or by a
     test, a loop or an assignment on the way to the call, as in C: of numbers,
     of iterators, of keys that are strings, and of addresses (`&a == &b`). A
     name counts while nothing on the way may change it: a local number,
     pointer, iterator or string of which the function only reads the value,
     assigns it or steps it, a string that the function was given by reference
     to `const`, as long as no function of the program is called since, and not
     one that a lambda has by reference. `std::swap(x, y)` of the two names
     that were compared leaves them different. A name may be a member too, an
     element, or a part of a structured binding: `edge.from != edge.to`,
     `it->from`, `edges[i].from`, `const auto &[from, to] = edge;`. Such a name
     begins with a local, and counts while nothing on the way may change what
     is in memory: a call of the program, one of the library's that is given
     more than values and references to `const`, an assignment to a member of
     that name or through a reference or a pointer, and a suspension. A member
     of a local object that has no other name needs only that the function does
     not assign it. Indexes and keys count for the library's containers and for
     arrays: not for an `operator[]` of the program, nor for a container with
     an order or a hash of the program, for which two keys that differ may be
     one. Two elements of a container are apart whatever is in them. Two
     objects of which only the addresses or the iterators differ may be one in
     the other, so those count only where neither type can own the other (a
     node of a tree owns nodes). The clauses `first`, `last`, `extent` and
     `element` of the table say what `front`, `back`, `size` and `at` are, and
     `backward` that `std::prev` goes back. The note of the error proposes the
     test that would do, `if (i != j)`, beside the copy. What a `std::span`
     holds is not its element's own: `spans[i][0]` and `spans[j][0]` may be
     one. Tests: `test/Safe/cxx-told-apart.cpp`,
     `test/Safe/cxx-told-apart-members.cpp`, `test/Guards/told-apart.cpp`.
264. **An iterator after another** (#91). `for (auto next = std::next(it); next
     != l.end();) next = l.erase(next);` ended `it`: amendment 192 knew that
     `next` is another element than `it` only until either went on. It is after
     `it` still when it goes on (`++next`), or is what `erase` returned for it,
     and those keep the pair now, with which of the two is the later one. Once
     one went on, they are two as long as the container keeps its order, so
     nothing in the scope of the later one may change that: a call of the
     program that is given the container, or something that leads to it, a
     member of the container that does more than remove or read, or a callable.
     `auto next = it; ++next;` makes such a pair too, as do `it + 1` and, the
     other way round, `std::prev(it)`. The elements of the two are two objects
     for `call-alias` (amendment 263): `it->absorb(*next);`. A `std::vector`
     leaves what is before the place that it removes, which the clause `cuts` of
     the table says: `j = v.erase(j)` leaves `i` where `j` is after it. Tests:
     `test/Safe/cxx-iterators-in-order.cpp`,
     `test/Guards/iterators-in-order.cpp`.
265. **A change ends what its object can own** (#91). A borrow is known by its
     root and by how many objects deep it is. In `while ((*min)->l) min =
     &(*min)->l; node->value = std::move((*min)->value); *min =
     std::move((*min)->r);`, the deletion in a binary tree, `min` may be at any
     depth below the root, and the assignment of a string at a lesser depth
     ended it. Where the change is of an object below the root whose type is
     known (`node->value`, `row.notes.clear()`), it ends only a borrow that
     names something an object of that type can own, by the question that
     amendment 98 asks of a result: a string owns no link of a tree, a list of
     nodes owns the text of one. Test: `test/Safe/cxx-changes-by-type.cpp`.
266. **A container that is read while something is added to it.**
     `std::copy(v.begin(), v.end(), std::back_inserter(v))`, `std::format_to`
     into an inserter of a string that is an argument, and the algorithms on
     ranges with an inserter read a container that they add to: the first
     element that does not fit leaves every iterator behind. Each of the two
     arguments alone is a good borrow, and none of the rules compared them. An
     argument whose type `inserts` (the table's clause) is now an error,
     `call-alias`, beside another that is read from the same container, or from
     one that may be the same: that of another object of an aliased class, or a
     container that an element of the first one is. Containers that differ, or
     that a test told apart (amendment 263), are fine, and so is a value that
     the algorithm only compares. The note says to collect the new elements in a
     container of their own and to append them then. Test:
     `test/Safe/cxx-inserters.cpp`.
267. **Names of objects, in lambdas and in members.** A trial wrote a library of
     widgets and met errors for five forms that are right.

     - *A lambda that only names objects.* What a lambda captured by reference
       and only uses as a whole, a reference or a struct of references, stays
       good when what those objects own changes: `auto follow = [&] { offset_ =
       event.y; }; if (on_bar(event.y)) follow();`, where `event` has a
       reference to the window. It holds no view of what changed.
     - *What a lambda changes beside what it reads.* A call of a lambda asked
       whether what it changes may be what it captured, and took the local that
       one variable is for what another one refers to. A variable that is
       captured and is not reached through anything is that variable.
     - *A named lambda that is given by value.* `auto add = [number](Ui &) { …
       }; Button *b = ui.find(); b->clicked.connect(add);` gives a copy of the
       lambda. The copy refers to what the lambda captured, and not to the local
       `add`.
     - *An operand that is an object.* `text.set(field.content())` has a struct
       of shared pointers as an operand. It refers to the object itself, which
       the other operand may not end by changing what the object leads to.
     - *A member that is a reference to a callable.* `const
       std::function<float(int)> &measure_;` shows that its object borrows the
       callable that the constructor was given, so that it needs to say nothing
       more: callers see it in the type, as for a reference to a struct. A
       member that is a `std::function` itself hides what it holds, as before.

     And a view that is given to a function of the program which keeps it, as
     far as its declaration says, got the advice to copy it. If that function
     keeps nothing, the fix is there: the note of `escape` proposes
     `std::string_view WEAVEC_BORROWED line` on its parameter. Tests:
     `test/Safe/cxx-handles-in-lambdas.cpp`,
     `cxx-reference-members-to-callables.cpp`.
268. **A function that returns nothing of its object** (§7). A parser whose
     lexer another file defines keeps the current token: `token_ =
     lexer_.next();`. The token's text is of the source, which both only view,
     and no declaration said so: a view that a member function returns is taken
     to be of its object too, if that owns anything, and the parser would point
     into itself. Rust's signature says it with a name, `fn next(&mut self) ->
     Token<'a>`. Here `WEAVEC_BORROWED` after the parameter list says it, with
     the meaning that it has on a parameter (amendments 108 and 145): the object
     is lent for the call. What a function returns by value is then of what the
     object refers to at most, and of its arguments. Amendment 116 excepted
     every result; the exception is now for references and pointers, whose types
     show that they name something. The body is checked: a borrow of a member
     that the object owns is an `escape` there, and so is one in a function that
     overrides it. A function that returns a view of its object and keeps
     nothing else of it says `WEAVEC_LIFETIMEBOUND`, or both. Where the body is
     in another file, the errors that rest on the assumption (`escape` for an
     object that would point into itself, `stale-borrow` for a token that was
     taken before the next one) name the annotation first. Test:
     `test/Safe/cxx-results-not-of-the-object.cpp`.
269. **Structured bindings by their parts.** `auto [name, tags] = split(text);
     use(std::move(name)); tags.clear();` ended what both names are of, for the
     hidden object behind them was moved. A binding's name is its member, or its
     half of a pair, where the class has no `get` of the program's: a move, a
     change and a note are about that.
270. **Callables that hold a share (amendment 215).** A callable that captured a
     `std::shared_ptr` to an object with a lock, by value, reaches it with calls
     of its own, which take the lock: `scheduler->schedule([state] {
     state->step(); });`. So does one that is given to a parameter that says
     `WEAVEC_SENDS`, where the object is of an abstract class that threads may
     share: each derived class is asked for its lock where it is defined.

271. **Objects whose types show no place for a borrow (§8).** `bool
     Get(std::string_view *input, std::uint32_t *value)` was taken to leave a
     borrow of the characters in `*value`'s object, and of `value` in `*input`,
     since a pointer may be converted. An object keeps a borrow of what a plain
     pointer or a reference refers to only if its type, as it is written, has a
     member that can name it. Where a function stores one in an object that
     shows no such place, it says `WEAVEC_ESCAPES` on the parameter, or is an
     `escape` error, and its callers rest on that. What a view that is given
     away refers to, the characters, may still be kept by what can view them,
     but not the view itself.
272. **A string that a pointer names is no view.** `[&](std::string_view key) {
     out->assign(key); }` copies. That an argument is a pointer to a
     `std::string`, and not a reference to one, made the callable keep `key`.
273. **A comparator that the object refers to.** `order_->before(a, b)` in a
     lambda, where `order_` is a `std::shared_ptr<const Order>` and `before` a
     `const` virtual function, changes nothing that the function borrowed: what
     a polymorphic object holds is not shown by its type, and a borrow of
     something that changes may not be stored in one (§6).
274. **Callables that the library gives to a constructor** (§1, §3). Of
     `s.emplace(v, f);`, with `f` a `std::function`, any call of the library
     that is not known to copy `f` was taken to change it, so that an object
     whose constructor keeps a reference to `f` was stale at once. What the call
     makes says it, where one constructor of the program is run (amendment 257):
     one that takes the callable by a reference to `const` does not change it.
     Beside it, two holes: `std::make_unique<Runs>(1, f)`, and `emplace` of an
     optional, of a second or later argument that is a `std::function`, did not
     run `f`, as the parameter of an instance, `F &`, was taken for that of
     `std::swap`; and one that was moved was taken to be kept, and not called.
     What a parameter pack declares is now read as the pack's pattern, for each
     argument; so is what a template of the program may keep of a pointer. And a
     reference to a `std::function` whose calls return no borrow is one to the
     whole of it, whatever its library's members could be: an object that keeps
     one is good after `f = nullptr;`. One that returns a reference may lend what
     it owns, and the object is a view of that too. Test
     `test/Safe/cxx-callables-given-to-makers.cpp`.

## Measured gates

darwin-arm64, Homebrew LLVM 23.1.0, main at `0af7123f` (RFC 0052, PR 79),
2026-11-22. G2's baseline is main's frozen compiler (`build/rfc53/main-tc`);
the agents of G3 and G4 had a frozen copy of this branch's compiler as
amendments 1 to 12 left it (`build/rfc53/tc`). Evidence is in
`build/rfc53/` (not committed). The library grows by 794 lines of code
(29,544 to 30,338; 1,027 lines in all), in `SafeCxxFlow.cpp` and
`SafeCxxKinds.h`.

**G1, RFC 0052's round: passes.** All 90 programs are rejected: the 47
lifetimes holes, the 24 types holes and the 19 programs the checked build
stopped (`s0/holes.sh`), pinned by `test/Safe/cxx-loans-callables.cpp`,
`-kept`, `-containers`, `-results` and `-objects` (written from the round's
files by `s1/gen-tests.py`). `std::as_writable_bytes` stays out, as §1 of
_Bugs deliberately not caught_ has it.

**G2, correct code: passes.** 10 new errors in 10,413 safe functions
against main (0.96 per thousand; D8 allows 2), with `s1/measure.py`:

- libzmq's timers (5): a `void *` argument kept in the timer map; `void *`
  reaches every type (RFC 0052 D2), so the map is a container of views of
  the local passed. No fix is written; the conversion passes the timer's
  own storage.
- kv (1): the address of a local `Server` kept in a global for the signal
  handler, which is the bug the rule is for; G3's agent replaced it with a
  pipe.
- yaml-cpp (3): the iteration over a node's children continues after a
  call given one of them, which the node's iterator values may reach (two);
  a pointer to a local indent marker kept in the scanner's stack of
  pointers. Fixes: collect the children first; keep the marker in the
  stack.
- tinyxml2 (1): a borrow of a new attribute, taken from the element, ends
  at a `const` call of the element, whose base has `mutable` strings (D7,
  read at the caller). Fix: take the attribute after the call.

**G3, the loop: passes.** Fresh agents with the frozen compiler and RFC
0052's brief made the two trial programs, as written, safe with all tests
passing in both builds: interp in about 4 minutes (limit 9, 1.5 times RFC
0051's 6; RFC 0052's took 10.5) and kv in about 12 (limit 19.5; RFC
0052's 13). Both stay free of errors under the final compiler. interp's
agent reported no false rejection of this RFC's; kv's reported one,
`executor.execute_line(line)` making a named `Executor` (which holds a
`Store &`) a view of `line` (RFC 0052 §7's widening, not this RFC's), and
four of other RFCs.

**G4, a fresh round: fails.** Two fresh agents, briefed as RFC 0052's and
told what both RFCs close, wrote 226 probes: 74 holes (48 lifetimes, 26
types), every one rerun (`g4/rerun.sh`). Amendments 13 to 21 reject 62 of
them (`test/Safe/cxx-loans-round-lifetimes.cpp`, `-round-types`). These
12 are still accepted:

- a polymorphic object made from a borrow and held in a library container
  (`std::vector<std::unique_ptr<Base>>`, `std::optional` of one): its
  virtual calls reach nothing (4);
- a `std::reference_wrapper` of a polymorphic object or of a view (`rb.get().run()`,
  `r.get().flip()`) (2);
- `std::tie`'s tuple assigned (1);
- an optional of a class with a destructor that writes through its
  reference, reset: such a class is an owner (RFC 0044), not a view (1);
- a class derived from a library's polymorphic base (`std::exception`)
  (1);
- a view nested 65 or more levels deep (2);
- a span over an array of reference wrappers (1).

The round also found no program the rules accept that the checked build
stops.

**G5, compile time: passes.** With Release compilers of main and this
branch, interleaved, the median of 5 CPU times per file (`g5/g5.py`): 0.999
of main's (interp made safe 0.991, kv 1.000, the json port 0.993, RFC
0044's files 1.000); limit 1.03.

**G6, same code: passes.** Of 512 objects (G2's corpus, `test/cases`,
`test/Guards`), 375 are byte-identical to main's Release compiler's, and
77 differ only where two compiles by main itself differ (RFC 0052's
`__const` table order, and paths under `-g`); 5 compile under main only
(the new errors), 55 under neither (`g6/g6.py`, `g6/recheck.py`).

Status stays **Accepted**: G4 fails.
