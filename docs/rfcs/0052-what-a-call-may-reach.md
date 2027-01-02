# RFC 0052: What a call may reach

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-11-21
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Supersedes, for Safe C++,
  [RFC 0044](0044-safe-cxx.md) §6 rule 3's reading of `const`, §9's
  _Results_, and its implementation amendments 3 (a reference member's
  object as a root nothing ends), 4 (results only into arguments of a
  related type) and 5 (a class keeps a borrow only through a reference
  or a library-view member). Narrows (X6) of the guarantees page by the
  callables it lists. Adds nothing to Safe C, the guards or the runtime.

## Summary

Safe C++ decides which borrows a call ends from a list: a non-`const`
member function of an owner, an owner passed by non-`const` reference.
Anything the list does not name is taken to change nothing. On
2026-11-21 an adversarial round of about 290 safe programs found 24 that
compile as safe C++ with no error and then write a string into a live
`long`, redirect a heap pointer, or read a dead frame. Each one used a way
to change an object that the list does not name:

- calling a lambda that captured the object;
- a reference a helper returned into its argument;
- a write through a reference member or a `std::reference_wrapper`;
- a struct holding a raw pointer to a local.

Rust has no such list. A borrow survives a call only if the call cannot
reach what it points into, and "cannot" is the default the programmer has
to earn. This RFC gives Safe C++ that default, decided as everything in
WeaveC is, inside one function and from types:

- **Reach.** Whether an object of one type can hold or point to an object
  of another is read from the types: through bases, members, elements and
  pointees, with `void *` reaching everything and bytes reaching only bytes
  (D2).
- **Results.** A reference, pointer or view a call returns borrows from
  every argument whose type reaches it, not only one of a related type
  (D3).
- **Views and references.** A call through, or with, a view reaches what
  the view points to, whatever the view's own `const`. A change made
  through any borrow is a change of what it points into (D4).
- **Callables.** Calling a lambda the function can see, or passing it to
  any call, ends the borrows into what its body may change. Passing a
  callable beside a borrow of what it may change is `call-alias` for every
  callee, as Rust checks a closure at the place it is made. A callable
  that is kept holds no borrow (D5, D6).
- **Values built from borrows.** A value whose members could hold a
  borrow of what it was built from is a view of it, raw pointer members
  included. A view of a local is not returned (D7).

Measured before anything else was built, a 155-line prototype of the
first part of results and callables rejects 14 of the 24 lifetime holes
and 3 of the 9 borrow holes of the round's types area. It gives **no new
error** on 157 files of correct safe C++: RFC 0044's 90, RFC 0046's 40,
and the two trial programs of RFC 0051 made safe. All 44 `test/Safe`
tests still pass. The rest of the design closes the remaining holes; S0
measures them the same way before S1 starts, and returns to the owner if
they cost more than D8 allows.

Nothing changes at run time: these are rules, and a unit that compiles
under them compiles to the same code.

## Motivation

### The round

The probe round of 2026-11-21 (`build/probe-2026-11-21/`, `FINDINGS.md`)
gave four agents one area each and the frozen compiler of main at
`fecadb17`. Their brief was to write safe programs that compile with no
error and do something memory-unsafe or undefined with no `weavec:`
report. In Safe C++'s lifetimes area 24 of 81 programs did. Twenty of
them get past the checked build too: the object is alive when it is
misused, so neither the shadow nor the quarantine has anything to say.
Most use `std::variant<std::string, long>`, because a borrow into the
string alternative that outlives a switch to `long` turns a string write
into a write of the `long`'s bytes. ASan sees nothing either; the probes
print the impossible value.

| Class (FINDINGS.md) | Programs | What the flow does not see |
| --- | --- | --- |
| Calling a closure | 10 | a lambda, a `std::function`, `std::visit` or a helper that runs a callback changes what it captured |
| Results | 8 | `char &first(std::string &)` returns into its argument; `result()` links it only to an argument of a related type |
| Through a reference | 2 | `struct M { V &v; }`'s `m.flip()`; `std::ref(v).get() = K` |
| Returned values | 4 | `R{&x}`, the `shared_ptr` aliasing constructor, `views::all` of a local, a returned `initializer_list` |

The types area adds the same classes:
- a `std::any_cast` pointer;
- a write through a `std::span` element or a `reference_wrapper`;
- a variant two struct levels down in a `WEAVEC_ALIASED` class;
- a `shared_ptr` aliasing constructor;
- a returned `initializer_list`.

The worst probe, `lifetimes/p59_sso_helper.cpp`, is 12 lines. A helper
returns `char &` into its `std::string &` argument. The caller grows the
string, and the reference now aliases the low byte of the string's heap
pointer. Bending it makes the string's next write land in a neighboring
string. `p77_ptr_result.cpp` reads the heap pointer out the same way.

### Why patching is the wrong fix

Each class above is a case the list of RFC 0044 §6 did not name. Three of
them are cases its implementation amendments removed on purpose:

- Amendment 3 made what a reference member names "a root of its own,
  which nothing the function does ends".
- Amendment 4 tied a reference result only to "arguments of a related
  type".
- Amendment 5 let a class keep a borrow only through a reference or
  library-view member.

Each removal was made because the body's rule rejected correct code: the
fixed twins of the seeded bugs, `m.find(std::string("k"))` tying an
iterator to its temporary key. Each removal opened a hole. Patching the
24 holes would add 24 cases to the list, and the next round would find
the 25th: the list says what changes an object, and the language has more
ways than any list.

The prototype shows a different trade is available. Amendment 4's reason,
the iterator tied to a temporary key, is a question of types: a map's
iterator cannot point into a `std::string`, because the string reaches
nothing but characters. Asking that question, instead of asking whether
two types are related, keeps the precision amendment 4 wanted and closes
`first`, `p77`, `std::any_cast` and the rest.

### Measured: the prototype (S0, `build/rfc52/s0/`)

A prototype on main (`prototype.diff`, 155 lines in `SafeCxxFlow.cpp` and
`SafeCxxKinds.h`) builds four of the pieces below:

- results by reach (§3);
- calls of lambdas the function sees ending what their bodies change
  (§5.1);
- callables applied at every call they are passed to (§5.1);
- `call-alias` for callables beside what they change, for every callee
  (§5.2).

It took three versions:

1. The first made every call of a callable the function could not see end
   every borrow into what is not the function's own local. It gave 16 new
   errors in 11 of the 157 files. Twelve were the prototype's own bugs:
   - bytes reaching every type, so `std::string`'s buffer reached a
     `Token`;
   - a callable's call ending its own borrow;
   - containers of callables taken for callables.

   Four were the design: loops over a container of stored callbacks that
   call them.
2. The second made a kept callable reach nothing (D6) and a lent one
   reach everything foreign. It left one error: kv's `Index::for_each`,
   which loops over its own map and calls the callback it was lent.
3. The third moved that check to the caller, where `f(v, [&v] { … })` is
   the mistake, and has the callee believe its lent callables (§5.2). It
   gives none.

| | main | prototype |
| --- | --- | --- |
| Lifetimes holes rejected | 0 of 24 | 14 of 24 |
| Types borrow holes rejected | 0 of 9 | 3 of 9 |
| New errors, RFC 0044's 90 correct files | — | 0 |
| New errors, RFC 0046's 40 correct files | — | 0 |
| New errors, interp and kv made safe (27 files) | — | 0 |
| `test/Safe` (44 tests) | pass | pass |

Holes the prototype still accepts, by the part of this RFC that closes
them:

- §4: `p13`, `p31`, the types area's `p18` and `p19`;
- §5.3: `p30`;
- §5.1 for generic lambdas: `p16`, the types area's `p08`;
- §6: `p17b`, `p20`, `p42`, `p45`, `p57`, `p74`, the types area's `p25`
  and `p26`;
- §7: the types area's `p23`.

S0's first task is to build those parts the same way and measure them
against the same 157 files before any of this is written properly.

### What an agent has in Rust that it does not have here

An agent that writes Rust and gets it past the compiler has a program with
no dangling borrow, whatever it wrote. One that writes Safe C++ today has
a program with no dangling borrow of the kinds the list names. The
difference is not visible in an error message: both compilers are quiet.
It is visible in the round, and it is the claim the project makes (the
guarantees page's first sentence) that the round shows to be false. This
RFC makes the claim true for borrows, the largest class of what the round
found.

## Soundness

### What is guaranteed that was not

(X3) _No stale borrow_ holds as stated, without the cases (X6) lists for
callables. Concretely, a safe C++ function does not use a borrow or a
view after:

- a call that could reach the owner it points into, judged by the
  types of the call's arguments, its object and what they point to, not
  by their `const` alone;
- a call of a lambda it can see, or a call it passed that lambda to,
  whose body may change the owner;
- a change made through any reference, pointer or view that points at or
  into the owner, whether the function took it from a variable, a member
  or a call's result.

And it does not return, or keep in memory that outlives it, a value
built from a borrow of its own locals: a struct with a pointer member,
an aliasing `shared_ptr`, a range adaptor, an `initializer_list`.

(X6) loses "a callable that captured `this` or an object a parameter
refers to and is kept by an object that outlives it": a kept callable
holds no borrow (D6).

### What it rests on

- **X-A1, read as types say.** Code that is not safe honors its
  declarations, and a result points only into arguments whose types reach
  it. A library function that returns into an argument of a type that
  cannot hold the result's type breaks the C++ object model, not only
  this rule.
- **X-A2, extended to callables.** The arguments with which code that is
  not safe calls a safe function do not overlap as `call-alias` forbids,
  callables included: a callable passed beside a borrow does not change
  what the borrow points into. A safe caller is checked for it (§5.2).
- **No object in bytes.** Safe code makes no object in a byte buffer
  (placement `new` is `raw-owner`, `pointer-cast` rejects a cast of
  bytes to another type, `pointer-bytes` rejects bytes written into a
  pointer), so a `char` buffer reaches only characters. The library's
  storage that does hold objects (`std::any`, `std::function`,
  `std::optional`, `std::variant`) holds them through `void *` or as
  union members, which reach them.

### Bugs caught

Each of the round's 24 lifetimes holes and the types area's borrow holes
(H2 to H5, H9, H10), as `test/Safe/cxx-reach-*.cpp`. Among them:

```cpp
char &first(std::string &s) { return s[0]; }
void grow(std::string &s) {
  char &c = first(s);
  s.append(100, 'g');
  c = 'X'; // stale-borrow: 'c' points into 's', which 'append' changed
}
```

```cpp
using V = std::variant<std::string, long>;
void f(V &v, const std::function<void()> &cb) {
  std::string &s = std::get<std::string>(v);
  cb();      // believed not to reach v (X-A2)
  s[0] = 'Z';
}
void g() {
  V v = std::string("hello");
  f(v, [&v] { v = 1L; }); // call-alias: the callable may change 'v',
                          // which is passed with it
}
```

```cpp
struct M { V &v; void flip() { v = 1L; } };
void h(V &v) {
  M m{v};
  std::string &s = std::get<std::string>(v);
  m.flip();   // m is a view of v: the call reaches v
  s[0] = 'Z'; // stale-borrow
}
```

```cpp
struct R { long *p; };
R make() { long x = 5; return R{&x}; } // escape: R is a view of 'x'
```

### Bugs deliberately not caught

- **Threads.** The thread area's holes (`std::atomic<T *>`,
  `atomic_ref`, slot-loan counters that wrap, a `stop_callback`, a lambda
  made under a lock and run after it, a `static` in a generic lambda, a
  locked class with a `WEAVEC_ESCAPES` member) are the same question asked
  of a thread start: what can the thread reach? They are the subject of
  the next RFC, which will reuse §2.
- **Shared ownership.** A change through another holder of a
  `std::shared_ptr<T>` stays the hole RFC 0044 §8 opens on purpose
  (_Unresolved question_ 2 there).
- **Safe C, the link and the fast mode's beliefs.** Safe C's bounds from
  the enclosing object, `definition-mismatch`'s missing records, and the
  fast mode's escapes that the checked build catches belong to other
  changes.
- **Code that is not safe.** A guarded function that keeps a callable it
  was lent, or returns into an argument whose type cannot hold the
  result, breaks X-A1 or X-A2 and is trusted, as today.

### Accepted rejections

The defaults reject correct code that the list accepted. The ones the
design expects:

- **A helper with several reference parameters of reachable types**
  returns a borrow of all of them. `const std::string &pick(const
  std::string &a, const std::string &b)` ends when either string changes.
  The fix is `[[clang::lifetimebound]]` (`WEAVEC_LIFETIMEBOUND`) on the
  parameter it returns from. The fixer proposes it when every `return` of
  the function names that parameter (evidence E8, §9).
- **A kept callable that captures `this`** (D6): a
  `std::function<void()>` member initialized with `[this] { … }`, a
  callback registered in an object of another class that captures `this`.
  The fix is to capture what the callable needs by value, a
  `std::weak_ptr` or `std::shared_ptr` to the object, or to pass the
  object as the callable's argument. S0 counts how many of the 157 files
  and the RFC 0049 conversions do it.
- **A view whose `const` was relied on.** A `const std::span<T>` or a
  `const` lambda passed to a function that takes it by `const &` now
  reaches its elements and captures. The fix is a span of `const T`, or a
  lambda that captures by `const &` (`[&v = std::as_const(v)]`).

### Assumptions

X-A1 to X-A7 as the guarantees page states them, with X-A1 and X-A2 read
as above. The rules remain local to a function (RFC 0035 §6's requirement
for anything that rests on analysis). Reach is a property of types, a
callable's changes a property of a body in the function, and a call's
effect a property of its declaration.

## Detailed design

### 1. The principle (D1)

A borrow survives a call only if nothing the call is given can reach the
owner it points into. A borrow survives a change made through another
borrow only if the two cannot point into the same owner. Every "can" is
decided from types and from the function's own code. Where the function
cannot see (an erased callable it was lent, a function of another unit),
the declaration decides, and the declaration's types are read for what
they could hold, not for what their names suggest.

Everything below is in `lib/Frontend/SafeCxxFlow.cpp` and
`SafeCxxKinds.h`. No rule is added; `stale-borrow`, `call-alias` and
`escape` gain cases, and their pages in `resources/safe/rules.md` gain
examples.

### 2. Reach (D2)

`CxxKinds::reaches(given, target)`: whether an object of type `given`
can be, contain, or point to an object of type `target` (both without
references and `const`):

- `given` and `target` are the same type, or one derives from the other.
- `given` is an array of, or a pointer (not to a function) to, a type that
  reaches `target`.
- `given` is a class any of whose bases or members reaches `target`; a
  union reaches what any of its members reaches.
- `void` reaches every type (a `void *` member erases what it points to).
- `char`, `unsigned char` and `std::byte` reach only those three.
- An incomplete class, and a chain deeper than ten levels, reach every
  type.

The result is cached per pair. It follows the library's classes through
their members as it does the program's, so `std::string` reaches `char`,
`std::vector<T>` reaches what `T` reaches, `std::any` and
`std::function` reach every type, and `std::map<K, V>`'s iterator
reaches its node, `K` and `V`, but not a `std::string` key passed to
`find`.

### 3. Results (D3)

RFC 0044 §9 stands for a result that is a view. For a reference or
pointer result, amendment 4's "only into arguments of a related type"
becomes "into every argument whose type reaches the result's referent
type":

- **A function that is not a member.** Its result points into each
  reference argument, and where each pointer or view argument points,
  whose type reaches the result's. It points _at_ an argument of the
  result's type, as today.
- **A member function.** Its result points into its object (as today)
  and also into each reference argument whose type reaches the result's.
  `m.find(std::string("k"))` stays untied to its key; `pick(a, b)` as a
  member is tied to both.
- **`[[clang::lifetimebound]]`** (`WEAVEC_LIFETIMEBOUND`) narrows as
  today: when any parameter has it, the result points only into those
  (and `this` when the function has it).
- **A safe function is checked against the same reading**, as today: it
  returns a borrow only of what its declaration allows.

### 4. Views and references (D4)

`const` on an owner is deep: the library's owners give only `const`
access to what they hold through a `const` object, and the rules check a
safe class's `const` member functions (`owner-path`). `const` on a view
is shallow. A `const std::span<T>` writes its elements, a lambda's
`operator()` is `const` and writes what it captured by reference, and a
`const std::reference_wrapper<T>` gives a `T &`. So:

1. **A call reaches what a view points to.** For rule 3, an argument that
   is, or holds, a view reaches what the view points to, whatever the
   parameter's `const`, unless the view's referent is `const`
   (`std::span<const T>`, `std::string_view`, a lambda that captures
   nothing by non-`const` reference). The object of a member call is an
   argument too: `m.flip()` on a view `m` of `v` reaches `v`.
2. **A change through any borrow is a change of its roots.** An
   assignment through, or a non-`const` call on, a reference, a pointer, a
   view's element or a call's result ends the borrows into every owner it
   points at or into (rule 2, today applied only to borrows held in
   locals). `std::ref(v).get() = K` and `span[0] = K` end the borrows into
   `v`.
3. **A reference member's object is what the view points to, for the
   view's holder.** Amendment 3 stands inside the class (what `M::v`
   names is a root of `flip`'s own, which only its caller sees). Its
   caller sees `m` as a view of `v` (§7 of RFC 0044, _Made_), and by 1 a
   call on `m` reaches `v`.

### 5. Callables (D5, D6)

#### 5.1 What a callable the function sees may change

A lambda written in the function, or a local initialized from one
(directly or through an erased type, `std::function<void()> f = [&] {
… };`), has a body the function can read. What the body may change is
computed as `lambdaChanges` does today, over every instance of a generic
lambda's call operator, and grows by this RFC's reading of calls (§4). It
covers a capture by reference that the body changes, passes on as one
that changes, or reaches through a view it changes, and `*this` when the
lambda captures `this`.

- **A call of the callable** ends the borrows into what it may change.
- **A call the callable is passed to** (any function, the library's
  algorithms and `std::visit` and `std::invoke` included, and the
  program's own) ends the same borrows: the callee may call it. A callee
  that only stores it is §5.3's.

#### 5.2 Passing a callable beside what it may change (`call-alias`)

RFC 0044 §9 checks a callable passed to a library function beside a
borrow into what the callable changes. This RFC checks it for every
callee, and beside the object itself as well as a borrow into it:
`f(v, [&v] { v = 1L; })` is `call-alias` when `f` takes `v` by reference,
and so is `obj.visit([&obj] { … })`. Rust rejects the same programs where
the closure is made.

In exchange, a callee believes (X-A2) that a callable it was lent reaches
nothing its other parameters and `this` reach. Calling it ends no borrow
of theirs. The visitor that loops over its own container and calls the
callback (`for (auto &e : items_) fn(e);`) stays correct and accepted.
The prototype measured both sides of this choice (_Measured_).

#### 5.3 A kept callable holds no borrow (D6)

RFC 0044 amendment 6 already stops a safe caller from passing a callable
that captures a local by reference where it is kept. This RFC completes
it. A callable that is kept (stored in a member, an element, a global or
a `static`; passed for a parameter of erased type taken by value; returned
as an erased type) captures nothing by reference, and neither `this` nor
a pointer. It captures values and owners, a `std::shared_ptr` or a
`std::weak_ptr` included. Calling a kept callable then reaches only what
those reach, which no borrow of the caller points into. The callable
stored in a member of the class that iterates it is §5.2's visitor again.
A kept callable that captures `this` is `escape`, with the fix
`[weak = weak_from_this()]` for a class that is shared, and otherwise a
note naming the two others (capture what the body uses by value; take the
object as the callable's argument).

### 6. Values built from borrows (D7)

Amendment 5 kept a borrow in a class only through a reference member, a
`WEAVEC_BORROWED` member or a library view or erased member, and so a
raw pointer member kept none. This RFC reads the members by reach. A
value built by a constructor, an aggregate initialization, a conversion
or a library factory (`std::ref`, `std::views::all`, the aliasing
`shared_ptr` constructor) is a view of each argument that one of its
_borrowing_ members could point to or into:

- a reference member;
- a pointer member of a class that is not an owner;
- a library view or erased member;
- a member of a class that is itself such a view.

A pointer that an owner keeps of its own heap block (`std::string`'s
buffer, `std::vector`'s elements) does not borrow. Reach decides "could":
`Logger(const std::string &prefix, Sink &sink)` with a `std::string`
member and a `Sink &` member borrows the sink and copies the prefix, as
amendment 5 wanted.

A `std::initializer_list` is a view of the array the compiler made for
it, which lives as long as the full expression or the variable it
initializes. It is not returned, stored or kept past either; a function
that returns one is `escape`. A shared pointer made by the aliasing
constructor is a view of what its second argument points into, and an
owner of nothing.

Returning, storing and keeping these views follow RFC 0044 §7 unchanged.
`R{&x}` returned from the function that declares `x` is `escape`, in
both modes, at compile time; today only the checked build stops it, as
a stack use after return.

### 7. Aliased classes (fix)

RFC 0047's check that a `WEAVEC_ALIASED` class owns no storage that
switches type in place looks one level deep (types area, `p23`). It
follows members to any depth, through the classes reach follows.

### 8. What does not change

- **Run time.** No pass, no runtime entry and no report kind changes. A
  unit that compiles under both main and this RFC compiles to the same
  object (gate G6).
- **Safe C, the guards, the fast and checked modes, the ledger and the
  audit.** The ledger's `errors` list carries the new cases with their
  fixes as RFC 0049 has it; its version does not change.
- **The annotations.** `WEAVEC_LIFETIMEBOUND` (Clang's
  `[[clang::lifetimebound]]`) already exists and is read as RFC 0044 §9
  says.

### 9. Fixes the errors carry (RFC 0049)

| Error | Fix | Certainty |
| --- | --- | --- |
| `stale-borrow` after a call whose result reached several arguments | `WEAVEC_LIFETIMEBOUND` on the parameter every `return` names | likely (E8: the function's returns, in the unit) |
| `call-alias`, a callable beside what it changes | none written; the note says to collect the changes in a local and apply them after the call | — |
| `escape`, a kept callable capturing `this` | `[weak = weak_from_this()]` and a lock in the body, for a class that derives from `enable_shared_from_this` | choice |
| `escape`, a returned view built from a local | none written; the note names the local | — |

E8 is new evidence: a function defined in the unit all of whose `return`
statements return a borrow of the same parameter.

### 10. Stages and gates

- **S0. Measure the rest (before S1).** Extend the prototype to §4, §5.1's
  generic lambdas, §5.3 and §6, and measure against the 157 files, the
  `test/Safe` tests, RFC 0049's conversions (tinyxml2 and yaml-cpp made
  safe, libzmq's and nng's converted functions) and the json port.
  Report:
  - the holes rejected;
  - the new errors per thousand functions;
  - which of them a fix covers.

  If the new errors exceed D8's limit, return to the owner with the list
  before S1.
- **S1. Reach and results** (§2, §3).
- **S2. Views and references** (§4).
- **S3. Callables** (§5): what a callable changes, `call-alias` for every
  callee, kept callables.
- **S4. Values built from borrows and `initializer_list`** (§6), and §7.
- **S5. The fixes** (§9), the rules' pages, the guide's "Borrows"
  section, the guarantees page ((X3), (X6)), the roadmap.

Gates:

- **G1. The round.** Every Safe C++ borrow hole of the round (lifetimes
  24, types H2 to H5, H9, H10) is rejected, each pinned by a
  `test/Safe/cxx-reach-*.cpp` test.
- **G2. Correct code.** New errors on the 157 files, the `test/Safe`
  tests' accepted lines, RFC 0049's conversions and the json port stay
  within D8's limit. Each is listed in the PR with its fix or the reason
  there is none.
- **G3. The loop.** An agent with the frozen compiler makes RFC 0051's
  two trial programs, as written, safe in no more than 1.5 times RFC
  0051's time (6 and 13 minutes), with all tests passing.
- **G4. A fresh round.** Two new agents, briefed as the round's lifetimes
  and types agents were and told what this RFC closes, find no program of
  those classes that compiles as safe and misuses a borrow unstopped.
  What they find of other classes is reported and does not fail the gate.
- **G5. Compile time.** The trial programs, the json port and RFC 0044's
  files compile within 1.03 of main's time with a Release compiler.
- **G6. Same code.** Every object of the corpus that compiles under both
  is identical to main's, modulo the ledger.

## Annotation surface

None. `WEAVEC_LIFETIMEBOUND` exists. D6 changes what a kept callable may
capture, which is a rule, not an annotation.

## Diagnostics

No new rule and no new run-time report. New messages under existing
rules:

- `stale-borrow`: `'<b>' points into '<o>', which the call to '<f>' may
  reach through '<argument>'`, with a note at the call.
- `stale-borrow`: `'<b>' was taken from '<o>' before the call to '<f>',
  which may call '<callable>', which changes '<o>'`.
- `call-alias`: `'<callable>' may change '<o>', which is passed with it`.
- `escape`: `'<callable>' is kept by '<keeper>' and captures '<what>'`.
- `escape`: `'<value>' holds a borrow of '<local>' and is returned`.

Each is pinned by a `test/Safe/` test with its note, as RFC 0044's are.
`--weavec-explain stale-borrow`, `call-alias` and `escape` gain the
examples of _Bugs caught_.

## Drawbacks

- **More correct code is rejected.** The prototype found none in 157
  files. The rest of the design is the part that touches idioms people
  rely on: `const` spans, kept callbacks that capture `this`, helpers
  with several reference parameters. S0 and D8 exist for it.
- **A larger flow.** About 600 lines in `SafeCxxFlow.cpp` and
  `SafeCxxKinds.h`, by the prototype's rate. The flow is already the
  largest file of the checker.
- **Less of the guarantee rests on the caller.** A callee believes more
  of its lent callables (X-A2). Code that is not safe that breaks it is
  trusted, as for every other overlap today.

## Alternatives

- **Patch the 24 holes.** Smaller, and the next round finds the 25th: the
  three amendments that made most of them were each reasonable on their
  own. Rejected for the reason in _Motivation_.
- **Exclusive borrows, as Rust.** A non-`const` borrow excludes every
  other borrow of the same owner for its life. That is sound and simple,
  and it rejects the most common correct C++: `auto &a = v[i]; f(v);`
  where `f` takes `const std::vector<int> &`, and two references into one
  container. It would undo RFC 0044's choice to follow what changes, not
  what aliases, which the agents' conversion times depend on.
- **Make lent callables end everything in the callee.** The prototype's
  first version. Sound, and it rejected four correct visitors out of 157
  files; the caller-side check of §5.2 rejects none and is what Rust does.
- **Let calls of kept callables end every borrow of `this`** instead of
  D6's rule. That keeps `[this]` callbacks and rejects the loop over a
  class's own callbacks that calls them, which the 157 files have four
  times (the prototype's first version).
  D6 rejects the callback once where it is made, with a fix, instead of
  at every loop that runs it.
- **Ask Clang.** Clang's `-Wdangling` family and `lifetime_capture_by`
  warn about some of these, with no promise that the absence of a warning
  means anything. The project's claim needs the promise.

## Prior art

- **Rust.** The borrow checker's exclusivity, closures' capture modes
  (a closure that captures `&mut v` is itself a mutable borrow of `v`),
  the `'static` bound on stored callbacks (`thread::spawn`, `Box<dyn Fn +
  'static>`), and lifetime elision (RFC 141), whose default ties a
  result to its one reference input. This RFC takes the defaults, not
  the lifetimes: a function's signature does not name lifetimes, so the
  defaults are wider and the fix is `lifetimebound`.
- **The C++ Core Guidelines' lifetime profile** (Sutter, P1179R1):
  points-to sets, and a default that a returned pointer derives from
  every reference or pointer parameter of a compatible type. §3's reach
  is the same default, with "compatible" made precise by members.
- **Clang's `[[clang::lifetimebound]]` and `lifetime_capture_by`.** The
  first is the narrowing D3 reads; the second would let a library say
  which argument a call keeps, and is _Future work_.
- **Circle's Safe C++** (Baxter, P3390): borrow checking with lifetime
  parameters in C++. It is sound, but it needs a new standard library and
  new syntax. WeaveC's constraint is to keep both.

## Unresolved questions

1. **D8's limit.** The draft proposes 2 new errors per thousand safe
   functions, each with a fix or a one-line reason. The number is a
   proposal: the prototype's parts gave none, and the parts S0 adds are
   the ones that touch common idioms.
2. **`const` views at call boundaries.** §4.1 makes a `const
   std::span<T> &` parameter reach the elements. Should the library table
   be allowed to say a function reads only (`std::accumulate(span)`)? The
   library's functions are trusted with what their specification allows
   (X-A4), which already covers its algorithms. The question is for the
   program's own functions.
3. **Template callables.** `template <class F> void each(F &&f)` is lent
   `f` (§5.2), and `f` is a parameter of the template's instance, whose
   type is the lambda's. Should the instance read the lambda's body? It
   can: it is the same unit. The draft says no, so that every instance is
   checked alike.
4. **Virtual calls** are judged by the declaration they are made through,
   as today. Reach from `this` covers the override's members only through
   the base's declared types. Is a derived class's extra member a hole?
   S0 should write the probe.

## Future work

- **What a thread may reach** (the next RFC): the thread area's holes,
  with §2's reach applied to what a thread start, an atomic of a pointer
  and a loan give a thread.
- **The link's records**: templates, `-l` archives, `typedef struct {…}`
  and C's nested structs for `definition-mismatch`, as bug fixes to RFC
  0051.
- **Safe C's field bounds** from the enclosing object, and a count
  changed through its address in the fast mode.
- **`lifetime_capture_by`** read from the library's declarations, so that
  `push_back(std::string_view)` says what it keeps.

## Decisions to accept

Accepted as drafted on 2026-11-21.

- **D1. Scope.** Safe C++ borrows only. Threads, the link, Safe C and the
  fast mode's beliefs are later work.
- **D2. Reach by types**, as §2 defines it: `void *` reaches every type
  and bytes only bytes.
- **D3. Results borrow by reach**, replacing amendment 4's related
  types; `lifetimebound` narrows.
- **D4. `const` on a view is shallow**, and a change through any borrow
  is a change of its roots; replacing rule 3's reading of `const` for
  views, and amendment 3 for a view's holder.
- **D5. Callables:**
  - a lambda's changes apply where it is called and where it is passed;
  - `call-alias` holds for every callee;
  - a callee believes its lent callables reach nothing its other
    parameters reach.
- **D6. A kept callable holds no borrow**: no reference, no `this`, no
  pointer captured.
- **D7. Values built from borrows by reach**, replacing amendment 5; an
  `initializer_list` is not returned or kept.
- **D8. The cost limit.** New errors on G2's corpus are at most 2 per
  thousand safe functions, each with a fix or a stated reason. S0 returns
  to the owner if the design exceeds it.

## Implementation amendments

These record where the implementation departs from the design above, from
building it and from what S0 and the gates found. They override the body.

1. **Reach follows what an object owns (§2, D2).** `CxxKinds::reaches`
   follows bases, members, elements and the pointees of the pointers an
   owner keeps of its own blocks: a library class whose destructor does
   something (`std::string`, `std::vector`, `std::any`, `std::map`'s
   nodes), a class of the program that declares a destructor, and the
   members of either (the union `std::any` keeps its pointer in). It does
   not follow a reference member, nor a pointer of a class that is not an
   owner: where a view points is followed by the view's own loans, which
   `points` adds to a result wherever §3 asks for a view argument. Pointer
   reach made a copied lambda reach what it captured by reference, so a
   range adaptor made from a temporary closure borrowed the closure (RFC
   0044's `f90`). Each class is visited once per question, and a chain is
   followed to 64 classes, not ten: libc++'s `std::variant` has eleven
   bases above its union.
2. **A view made at an object of its member's type points at it (§6).**
   `std::ref(v)`, a span of an array and a struct of a reference to its
   argument's type borrow the object itself, not what it holds
   (`CxxKinds::pointsAt`); a change of the object's value keeps them. That
   holds only when nothing the view holds could name what the object owns:
   every borrowing member of the view names the object's type or a type the
   object does not reach, and the object owns none of its own type. A
   `Parser` of `Lexer &` and `std::string_view` can point into the lexer's
   text, and a `Ref` of `Node &` made from a tree's node can name a child;
   both borrow what the object holds, as before this RFC, and an assignment
   of the object ends them. (As first built, one such member was enough,
   and both compiled and wrote to freed memory in the fast mode;
   `cxx-reach-points-at.cpp` pins them.) So a
   change through them is a change of the object (§4.2): `w.get() = K` and
   `span[0] = K` end the borrows into it. A reference or pointer a call
   returns at a root of a type it is not related to is inside that root
   (`fit`): `rv[0]` of a `ref_view` at a vector is an element. Two errors of
   the existing tests were artifacts of the old depth and go:
   `cxx-views.cpp`'s `lexerChanged` (a `Parser` holding `Lexer &` after the
   lexer is assigned) and `cxx-thread-lent.cpp`'s `t.join()` after
   `v.push_back` (the thread was given `std::ref(v)`).
3. **§4.1 is for the program's functions.** A view given to a function of
   the program reaches what it points to; the library's functions are
   trusted with what their specification allows (X-A4): an iterator
   comparison or `std::find` over a container's iterators ends nothing,
   which is _Unresolved question_ 2's answer for the library's side. On
   `this`, RFC 0044's amendment 3 stands for a `const` member function of
   the class; one that is not `const` reaches what the class's reference
   members name.
4. **What a lambda changes (§5.1).** A capture by copy is the lambda's
   own: what it changes of the enclosing function is only what the copy
   points to, and through a `std::shared_ptr` it captured, what other
   holders already change (RFC 0044 §8). Of `*this`, a body that names
   members changes those members (Rust's disjoint captures), one that calls
   a member function that is not `const` all of it. A lambda the body calls
   or passes on adds what it changes.
5. **What `call-alias` and the calls leave to other rules (§5.2).** A
   callable passed for a parameter that keeps it is checked by §5.3, not
   by `call-alias` or at the call; one a thread start is given is RFC
   0046's. Constructing the library's callable from a lambda
   (`std::function` from `[&v] { … }`) does not run it; the call it is then
   given may.
6. **A kept callable a local keeps is one the function sees (§5.3, D6).**
   A callable passed to the constructor of a local, or to a member function
   of a local that keeps it (RFC 0044's amendment 6 already let it capture
   the function's locals), stays visible: a call on that local, or one it
   is passed to, applies the callable's changes (the `Runs` end), and a
   copy or a move of the local keeps them. D6's rule applies to every other
   keeper. S0 measured six of the errors D6 as drafted gave (kv's test
   clock, RFC 0046's `c26`) to be this case, none a hole. A keeper is what
   erases its callables (`std::function`, a container of them); a thread
   object is not one (RFC 0046).
7. **A class that borrows only through raw pointers (§6, D7).** It is a
   view to the flow (`CxxKinds::borrowing`): made, returned and kept as one.
   Stored into through its member functions, it keeps references, as a
   pointer member always has (RFC 0044 §8): a local's borrow stored in it is
   `escape`, a pointer into another member of the same object is not
   (the guide's LRU cache keeps its links in an `Order` beside the map that
   owns them). A library class with a trivial destructor and a pointer or
   reference member (`std::initializer_list`, `std::ranges::ref_view`, a
   `filter_view`) is such a class too, without becoming a view class for
   the rest of the checker: the fast mode's trusted functions read view
   classes, and G6 needs their code unchanged. `mayBorrow` reads the
   library's classes by their members as it does the program's; a view
   passed by value is asked about what its members name
   (`mayBorrowThrough`).
8. **`WEAVEC_ESCAPES` (RFC 0048 §4).** A member function of the program
   keeps the address a pointer or reference parameter is given only if the
   parameter says so; the flow now believes it of a store through a member
   call, as the checker already checks it of a safe callee. S0 found seven
   errors on libzmq's conversion that came from the flow not reading it.
9. **`lifetimebound` on `this` (§3).** Read from the member function's
   type, in any of its declarations.
10. **E8 (§9)** is RFC 0049's E7 extended to C++: a `return` of a borrow of
    the parameter through members, subscripts, dereferences and member
    calls, for a reference local as for a pointer one.
11. **The messages.** As _Diagnostics_ lists, with two forms of the
    `Runs` end: "before the call of 'f', which changes 'v'" when the lambda
    itself is called, "before the call to 'run', which may call 'f', which
    changes 'v'" when it is passed. A value returned with a borrow is
    "'R{&x}' holds a borrow of 'x' and is returned"; a list is "the
    'std::initializer_list' that is returned points into the array its
    braces made".
12. **Not this RFC's: a variant of trivially destructible alternatives.** A
    borrow into `std::variant<unsigned long, const char *>` survives a
    switch of alternative: RFC 0044 ends borrows only at changes of objects
    that hold owners. Found while writing the tests; future work with the
    other storage that changes type in place.
13. **A copy of a view is a view of the same (§6, §4.1).** A value a member
    function of the program returns whose class cannot name what the object
    owns, but can name what the object's own views do, holds those views'
    loans and none of the object (`Token next() const` of a lexer over a
    `std::string_view`; `Line line() const { return line_; }`). A call that
    may write through a view it reaches ends only the borrows of what such a
    view could name and an object of a type that is not `const` could own.
    A view given by reference to a member function of the program, its
    implicit assignment included, is stored: `token = Token{text, 1}` gave
    `token` nothing, and a use after `text` died was accepted.
14. **A lambda the function wrote, capture by capture (§5.1).** A call of one
    ends the borrows into what it changes through a capture, but not the
    borrow the capture itself holds, nor the lambda's: `run` that calls
    `engine->print()`, on an engine that borrows `out`, can be called twice,
    as `engine->print()` can. A borrow another capture holds of the same
    object ends (`[&] { v.push_back(1); return view[0]; }`). A lambda one
    captures is read the same way. A write of a number (`frame.next += 2`)
    changes no owner and ends no borrow, and what a view of `const` points
    to is not changed through it.
15. **A lambda that stores a view (§5.1).** `[&] { last = names[0]; }` gave
    `last` nothing, and a use after `names` was cleared was accepted. A view
    the body assigns, or passes where a callee may store one (a member
    function that is not `const`, an out parameter), holds after each call
    what the storing expression names: the other captures, through the
    body's locals, `*this`, and, for a parameter of the lambda, what the
    call gives it or the library function it is passed to is given. A
    function of the program it is passed to may give it a view of its own
    local, so a lambda that stores its parameter is `escape` there, as one
    is in Rust: keep a copy, or return what was found.
16. **A reference to a temporary is an object (§3).** The range of `for (auto
    &s : std::span(v))`, and `r` of `const auto &r = std::span(v)`, are
    references to a view that lives as long as they do, and the flow kept no
    loans for the view: `v.push_back(...)` in such a loop was accepted. Such a
    local is now followed as if it were declared by value. A structured
    binding to a member or an element that is a reference (`auto [s, n] =
    std::tie(v[0], count)`) names what the reference does.
17. **What a pointer owns stays where it is (§4).** A `std::vector` that
    grows moves its `std::unique_ptr`s, not the objects they own, so an
    index of `User *` beside a `std::vector<std::unique_ptr<User>>` that
    grows is correct, and was rejected. A loan now says at which of its
    levels it goes through a pointer whose object lies apart (the table's
    `apart`: `std::unique_ptr`, `std::shared_ptr`; by `*p`, `p->` and
    `p.get()`, not by a part of the pointer, `p.get_deleter()`). A member
    function that only adds elements or moves them to other storage (the
    table's `moves(...)`: `push_back`, `insert`, `reserve`, a map's
    `try_emplace`) ends the borrows of the elements and of what they hold
    themselves, a string's characters among it, and not those that go through
    such a pointer in an element; everything else (`erase`, `clear`,
    `pop_back`, `resize`, an assignment, `reset`, a function of the program)
    ends them as before. Not when moving an element runs a copy or a move the
    program wrote, which may clone the object. A pointer, or a library object
    that holds some, that is moved takes the borrows of what it owns with it:
    into the local it initializes, the object it is assigned to, or the
    sequence it is added to (the table's `takes(...)`, which a map's
    `emplace` is not in: it destroys what it is given when the key is
    there). `raw = u.get(); users.push_back(std::move(u));` leaves `raw` a
    borrow of `users`. Moved anywhere else, it ends them.
18. **What an algorithm writes (§4, D4).** `std::fill(v.begin(), v.end(), "")`,
    `std::remove`, `std::sort` and `std::copy` into `v` were trusted to change
    nothing, and a `std::string_view` of an element's characters stayed good.
    The table's `writes` (every range it is given), `fills` (the last, its
    output) and `moves` (within the range, which leaves what the elements'
    pointers own, amendment 17) end the borrows of what the elements own,
    not those of the elements. An algorithm the table lists as one of these
    or as `reads` changes nothing else when no callable it is given takes an
    element it could change; before, any callable ended every borrow.
19. **A lambda that keeps an address (§5.1).** `for (auto &e : v)` in a
    lambda counted as a change of `v` unless `e` was `const`, so a lambda
    that stores `&e` in a pointer or a list it captured ended the borrow it
    had just made. What the body does with a reference or a pointer of its
    own is now followed: `v` is only read when nothing they name is changed
    but a number, a pointer the address is stored in is not written through,
    and a list it is added to is not read in the lambda. In the other
    direction, a lambda that writes through a pointer it captured by
    reference (`[&] { q->name = ""; }`) ends the borrows of what `q` points
    to, which it did not.
20. **What a borrow is stored in (§5, §6).** Four places kept a borrow of
    what ends with the function, or with a block, unseen:
    - a variable a lambda captured by reference (`[&] { std::string s;
      last = s; }`): in the lambda's body it is there after the call, as a
      member is;
    - an out parameter that is not a local: `std::swap(view_, w)`,
      `w.swap(view_)`, `put(out, s)` store in a member or in a parameter
      what they are given, and `reader.next(token)` what the reader names
      or owns;
    - the elements an algorithm assigns (`std::fill(views.begin(),
      views.end(), s)`);
    - an exception: it is caught where the rules do not follow it, so it
      holds a borrow of nothing but literals and globals.
    A parameter that the library's template forwards (`T &&`) is what
    something is made from, and takes nothing.
21. **Elements moved from, and views in temporaries (§5).** `std::move(v[0])`
    given to what takes it ended no borrow of `v[0]`'s characters, since
    only a name's object was tracked as moved. It ends the borrows into the
    element's owner (all elements': the flow does not tell them apart), or,
    for a class whose move only hands a pointer on (`std::unique_ptr`),
    those of the pointer itself. The table's `consumes` marks an iterator
    whose reading moves (`std::move_iterator`): its `*`, and a call given
    one, do the same. And `std::swap(view, *std::make_unique<std::string_view>(s))`
    gave `view` a borrow of the temporary, not of what the temporary's view
    points to; what a temporary holds is read from what it is made from.
    Test `test/Safe/cxx-moved-elements.cpp`.
22. **Lambdas that keep what their parameter refers to (§5.1, RFC 0048 §4).**
    `[&](User &e) { out.push_back(&e); }` was `escape` (the parameter does
    not say `WEAVEC_ESCAPES`), and with a `std::reference_wrapper`
    `call-alias` (the lambda reaches, through what `out` holds, the vector
    whose elements it is given). The parameter needs no annotation if the
    lambda stores it in a variable captured by reference, by its name, and
    the function only calls the lambda, or gives it to a function of the
    standard library that runs it and keeps it in nothing it returns: the
    flow then makes the variable a borrow of what each call gives. A lambda
    given to anything else, stored, or returned is `escape` as before. Where
    a function of the program's own template, or a lambda, keeps what it is
    given without saying so, its body is read, so that the caller's local is
    placed (RFC 0048 §5.1). And a lambda that only adds to a captured
    container, or counts its elements, changes the container, not what its
    elements point to. Test `test/Safe/cxx-lambda-parameters.cpp`.
23. **Lambdas that store in what they are given (§5.1).** `names[0] = s` and
    `for (auto &each : names) each = s` in a lambda that captured `names`,
    and `[&](std::string_view &each) { each = s; }` given to an algorithm or
    called with `names[0]`, stored a borrow of `s` in `names` unseen: only a
    store in a captured variable by its name was followed. The place a store
    names is now followed through library accessors, iterators and reference
    locals to the captured variable or the lambda's parameter; a store in a
    parameter's referent is one in the argument a direct call gives for it,
    or in everything that could hold it that a function which runs the
    lambda is given. Test `test/Safe/cxx-lambda-stores-out.cpp`.
24. **Local arrays of views and pointers (§6).** `std::string_view names[2];
    { std::string s = "x"; names[0] = s; } return names[0][0];` was
    accepted, though the same with a `std::array` was not: no rule read what
    an array's elements hold. A local array of views, pointers or objects
    that hold them is now followed as a `std::array` is, one set of borrows
    for all its elements. And an algorithm of `std::ranges` that writes a
    range (`std::ranges::fill(names, s)`) stores in its elements what it is
    given; only one given iterators did. Test
    `test/Safe/cxx-arrays-of-views.cpp`.
25. **A function that keeps an address says so (§4.2).** A call's result aside,
    an object that the callee may change could hold a borrow of anything else
    that it is given, by the types: `command(line.c_str(), parser)` was an
    `escape`, as `Parser` has a `std::vector<void *>`. But a safe function that
    stores the address of what a parameter refers to is an error unless the
    parameter says `WEAVEC_ESCAPES` (RFC 0048 §4), and code that is not safe is
    trusted with that. So where the borrows of the object are plain pointers, or
    containers of them, it holds nothing of an argument that is passed by
    pointer or by reference and says nothing. What such a function may store
    without a word is a pointer that it loaded from there or one into a block
    that the argument owns: each is a reference (RFC 0058), whose store marks
    the block. An object with a view in it is as before: a `std::string_view`
    made from a `const char *` is stored with no annotation. Test
    `test/Safe/cxx-says-kept.cpp`.
26. **A value that refers to the object it came from.** `Session
    Server::connect();`, where the one borrow of a `Session` is its `Server &`:
    the session was read as pointing into the server, and the next call of a
    function that changes the server ended it. A value that a member function
    returns, whose types can name nothing that an object of the class owns but
    such an object itself, refers to the object: only the object's end, and a
    move of what holds it, ends the borrow. Test `test/Safe/cxx-sessions.cpp`.
27. **What `const` lets a function keep (amendment 20).** An object that a
    function is given as `const` was taken to keep the function's other
    arguments if any object in it has a `mutable` member: a `std::unordered_map`
    has some, for its own counts. Only a `mutable` member of the program's own
    classes that can hold a borrow has a place for one. Test:
    `test/Safe/cxx-kept-through-const.cpp`.
28. **The operands of one expression (§2).** `take(names[0], grow(names))`,
    where `take` has a `std::string_view` parameter, takes the view, lets `grow`
    move the strings, and gives `take` what is gone; or it does the two in the
    other order, as the compiler likes. The rules asked only whether a borrow in
    a *variable* was used after it had ended, and this one is in none. A borrow
    that an operand takes is now held until the expression that uses it, against
    each operand that may run in between. The language's order counts where it
    has one: the left operand of `<<`, `&&` and `,` before the right one, the
    right side of an assignment before the left, the object of a call before its
    arguments. A value (`std::string` from `names[0]`) holds nothing. The error
    is `stale-borrow`, at the operand that is borrowed, and names the call that
    may end it; its fix is a local. Test `test/Safe/cxx-operands.cpp`.
29. **What a map takes for certain (amendment 17).** `insert_or_assign` puts
    what it is given at the key in either case, where `emplace` and
    `try_emplace` may destroy or leave it. So it is one of the table's
    `takes(...)`, and a borrow of what a moved `std::unique_ptr` owns goes on as
    one of the map's: `File &made = *file; files_.insert_or_assign(name,
    std::move(file)); return made;`. What stood at the key before is destroyed,
    and every borrow into the map ends, as before. Test
    `test/Safe/cxx-map-takes.cpp`.

## Measured gates

darwin-arm64, Homebrew LLVM 23.1.0, main at `fecadb17`, 2026-11-21. The
baseline is the round's frozen main (`build/probe-2026-11-21/tc`); the
gates' agents had a frozen copy of this branch's compiler
(`build/rfc52/tc`). Evidence is in `build/rfc52/` (not committed). The
library grows by 874 lines of code (28,337 to 29,211; 1,088 lines in all),
in `SafeCxxFlow.cpp`, `SafeCxxKinds.h`, `SafeCxx.cpp` and `SafeFix.cpp`.
Amendment 2's narrowing, made after the gates, adds 40 more in
`SafeCxxKinds.h`; against the branch as the gates measured it, it gives no
new error on G2's corpus, and G1's holes stay rejected
(`build/rfc52/points-at/`).

**S0.** The prototype extended to §4, §5.1's generic lambdas, §5.3 and §6
rejected all of the round's holes it was measured on. The new errors went
from 68 to 20 as the prototype's own bugs were fixed (amendments 1, 3, 5,
6, 8: reach through views' pointers, the library's operators under §4.1,
thread starts, by-copy captures, `WEAVEC_ESCAPES` ignored); the 20 left are
G2's.

**G1, the round: passes.** All 24 lifetimes holes and the types area's H2
to H5, H9 and H10 (`p06`, `p07`, `p08`, `p10`, `p18`, `p19`, `p23`, `p25`,
`p26`) are rejected, pinned by `test/Safe/cxx-reach-callables.cpp`,
`-results`, `-views`, `-values`, `-kept` and `-aliased`, with the new
messages and their notes in `cxx-reach-notes.cpp`.

**G2, correct code: passes, narrowly.** New errors against main:

| Corpus | Safe functions | New errors |
| --- | ---: | ---: |
| interp made safe (RFC 0051) | 692 | 0 |
| kv made safe (RFC 0051) | 515 | 1 |
| RFC 0044's 90 correct files | 561 | 2 |
| RFC 0046's 40 correct files | 78 | 3 |
| tinyxml2 made safe (RFC 0049) | 403 | 0 |
| yaml-cpp made safe (RFC 0049) | 2,428 | 0 |
| json port (RFC 0049) | 94 | 0 |
| libzmq's converted files (92) | 3,729 | 13 |
| nng's converted files (Safe C) | 2,371 | 0 |
| `test/Safe`'s accepted lines | | 1 |
| All | 10,871 | 20 (1.84 per thousand) |

Without nng, whose Safe C this RFC cannot change, the rate is 2.35 per
thousand of 8,500. Each error, with its fix or the reason there is none:

- **D6, a kept callable that captures `this` (5):** RFC 0044's `f54`
  (`button.set_on_click([this] { … })`, twice) and RFC 0046's `c27` (an
  actor's `post([this] { … })` into its own mailbox, three times). Fix:
  take the object as the callable's argument, or `[weak =
  weak_from_this()]`.
- **D6, a kept callable that captures a view by value (1):**
  `cxx-views.cpp`'s `events.keep([sv] { … })`, a `std::string_view`
  parameter kept by an object that outlives the call: a real hazard the
  test had accepted. Fix: capture a `std::string`.
- **D5, a callable beside what it changes (1):** kv's `wal_->replay([this,
  …] { apply(…); })`, which calls a member function of `this` while a member
  of `this` runs it. Rust rejects it. Fix: collect the records in a local
  and apply them after the call (what the G3 agent did).
- **D4, `const` on a view is shallow (7):** libzmq's `msg_t`, a class with
  raw pointer members and no destructor, so a view (D7); a borrow of its
  data ends at its `size()` and `flags()` (`const`, six) and `set_flags()`
  (one). No fix but taking the borrow after the call.
- **D3, results by reach (5):** libzmq's `metadata_t::get(const
  std::string &)` returning `const char *` borrows from its temporary key
  (three errors; fix `WEAVEC_LIFETIMEBOUND` on `this`), and
  `socket_base_t::create(…, ctx_t *parent, …)`'s result is taken to point
  into `*parent`, which owns sockets (two; no fix: a factory's result
  borrows nothing, and no annotation says so).
- **D7, a struct with a pointer member (1):** libzmq's `endpoint_t peer`
  (a socket pointer and options) is a view of the `this` it came from, which
  a call given `this` then ends.

**G3, the loop: fails for interp.** Fresh agents with the frozen compiler
and the brief of RFC 0051 made the two trial programs, as written, safe with
all tests passing in both builds: kv in 13 minutes (limit 19.5, RFC 0051's
13), interp in 10.5 minutes (limit 9, RFC 0051's 6). interp's time went to
one design decision §7 forced: its lists, maps and environments are shared
and changed through `std::shared_ptr`, so they are `WEAVEC_ALIASED`, and an
aliased class now owns no `std::variant` at any depth, which its `Value`
was; the agent replaced the variant by a tagged class. kv's agent reported
two false rejections that are not this RFC's (two members of one object
moved in one statement; a view's member function taking a
`std::string_view` it does not keep), and interp's one this RFC's (a
member `find(const Value &key)` borrowing from its temporary key, fixed by
`lifetimebound` on `this`).

**G4, a fresh round: fails.** Two fresh agents, briefed as the round's and
told what this RFC closes, wrote 225 probes; every hole below was rerun.

- Lifetimes, 169 probes: 47 holes and 19 programs the rules accept that
  the checked build stops. 27 are callables the flow does not see or does
  not read: a lambda reached through a pointer, a `std::pair`, a
  `std::vector`, `?:` or a factory's result; `std::bind` and
  `std::bind_front`; member function pointers, `std::mem_fn` and
  `std::invoke` of one; a capture that is a view by value (`[r =
  std::ref(v)]`, a span); and the same passed beside `v` (`call-alias`
  misses) or kept (D6 reads only lambdas). Eight are results (a member of
  a struct with a pointer member, a `std::function`'s result, an
  out-parameter of `optional<reference_wrapper>`, a `pair`, `vector` or
  `optional` of pointers returned); seven are library containers of views
  made from braces (`vector<reference_wrapper<V>>{v}`); three are
  `bind_front(&L::f, &l)` outliving `l`; two are a `thread_local` global
  that no call is taken to reach.
- Types, 56 probes: 24 holes of these classes and one of another
  (`std::as_writable_bytes` writing over a string's pointer, which the RFC's
  _No object in bytes_ assumes `pointer-bytes` rejects). The classes: a
  lambda reached through a `std::pair`, `std::any`, `std::optional`,
  `std::variant`, `std::array`, a function's result, `std::ref` or `?:`; a
  change through the lambda's own local reference or pointer to a capture;
  an init capture that holds a view; a functor class of the program
  (`std::visit(Vis{v}, …)`, kept in a `std::function`); a view class
  reached through a base, a `unique_ptr<Base>` or a `unique_ptr` of a view
  (Unresolved question 4 answered: a hole); a `thread_local`; a `mutable`
  member changed through `const`; and `~T() = default` taken for an owner.

What they share: §5.1 reads the body of a lambda the function can see,
found by the form of its expression, and §6 a value built from a borrow by
the call that builds it; every other way to hold a callable or a view is a
form the rules do not name, which is the shape of the list this RFC set out
to replace. A sound version needs the default the RFC gives calls also for
callables: a call of any callable value, or a call it is passed to, ends
the borrows into what the value's own loans reach, whether or not its body
can be read; and a library container of views made from what it is given.
That is a change to D5 and D7 for the owner to decide.

**G5, compile time: passes.** Release compilers of main and of this branch,
`-std=c++20 -O2 -fweavec-safe -c`, interleaved, the median of five CPU
times per file: interp made safe 1.001, kv made safe 0.999, the json port
0.999, RFC 0044's files 1.003; all 1.001 (limit 1.03). Files that fail
under either compiler are left out of both (kv's `store.cpp`, seven of RFC
0044's files).

**G6, same code: passes.** Of 510 objects (G2's corpus, `test/cases`,
`test/Guards`), 376 are byte-identical to main's Release compiler's, and 79
differ only where two compiles by main itself differ (the order of a table
of 16-byte records in `__const`, which varies between runs; 78 libzmq units
built with `-g` and tinyxml2); 11 compile under main only (the new errors),
44 under neither.

Status stays **Accepted**: G3 and G4 fail.
