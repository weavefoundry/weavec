# RFC 0073: Coroutines

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-28
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Amends [RFC 0044](0044-safe-cxx.md)
  (coroutines were `not-modeled`), [RFC 0046](0046-thread-safety.md) §2 (what is
  sendable) and [RFC 0062](0062-changes-no-rule-follows.md) (what a coroutine
  holds while it calls).

## Summary

A safe C++ function may be a coroutine. One idea carries the rules: the object
that a coroutine returns is a *view of everything the coroutine was given*, for
as long as it runs. And one event is new: at a suspension others run, so a
borrow of what they may change ends there.

```cpp
weavec::task<std::string> fetch(std::string_view url);

weavec::task<std::string> bad() {
  std::string url = make_url();
  return fetch(url);                   // [weavec-safe:escape]: 'url' ends first
}

weavec::task<void> serve(Session &s) {
  std::string &line = s.lines[0];
  co_await reply(s);                   // others run: 's.lines' may change
  line += "\n";                        // [weavec-safe:stale-borrow]
}
```

Two headers come with it, so that a program needs no coroutine library of its
own: `<weavec/generator.h>` and `<weavec/task.h>` (tasks, scopes that end what
they run, timeouts, channels, files that are ready).

## Motivation

Most server and client code that is written in Rust today is `async`, and a
rewrite of such code to C++ needs its counterpart. C++20 has it, and it is the
part of the language where the usual advice fails most quietly: a coroutine's
reference parameters are not copied into its frame, a lambda's captures are not
either, and both compile without a warning and work until the first suspension.
RFC 0044 rejected all coroutines (`not-modeled`), which left a program with
threads or with callbacks.

What makes the errors of `async` Rust useful to who writes it (a program or a
person) is that they are all errors of borrowing. The same holds here: nothing
below is a rule about coroutines. Each is a rule that Safe C++ has, `escape`,
`stale-borrow`, `owner-moved`, `lock-held`, `thread-send`, asked at the places
that a coroutine adds.

## Design

### 1. Objects that run a coroutine

An object *runs a coroutine* if its class has a `promise_type`, or has a member
or a base that is a `std::coroutine_handle` of a promise's class (a generator's
iterator). It is a view (RFC 0044 §3), whatever its members say, and its type
shows its borrows: a function may return one that borrows from its parameters,
as it may return a `std::string_view`.

A function is a coroutine that the rules check if what it returns owns the
frame: the class has a handle, and a destructor. One whose return type does not
(a detached `void`-like coroutine, `std::coroutine_handle` itself) stays
`not-modeled`: nothing would say when its frame ends.

The object that a call of a coroutine makes points into

- each argument that the coroutine takes by reference or by pointer, a
  parameter of `const T &` too, which may be bound to a temporary;
- what each view that it takes by value points into;
- the object of a member function, and the closure of a lambda: what a lambda
  captured is in the closure, not in the frame;

and not what a parameter that is `WEAVEC_BORROWED` was given, since that has
ended with the call.

So a coroutine that outlives an argument is `escape` where the object is
returned or kept, and `stale-borrow` where it is awaited, and there is no rule
that forbids reference parameters, as guidelines for C++ do.

### 2. Coroutines that are kept

A coroutine that is stored where the function does not see it end (in a member,
a parameter's container, by a function that says `WEAVEC_ESCAPES`) was given
nothing that a caller lent for the call. What it uses is its own (values, a
`std::shared_ptr`) or is declared `WEAVEC_ESCAPES`. It does not use the object
of the member function either, unless it is kept in a member of that object: a
class with such a member must not be copied or moved (RFC 0053, amendment 83),
and whoever is given the member, or what is in it, may run it, which changes
the object.

A function of the program that is not safe, takes a coroutine by value and
returns none says what becomes of it: `WEAVEC_ESCAPES` if it may go on after the
call (`spawn`), `WEAVEC_BORROWED` if it has ended by then (`run`). For this,
`WEAVEC_BORROWED` is accepted on a parameter that is a coroutine by value.

Where a scope ends, its locals end in the reverse of their order, and a frame's
destructors run with the object: a local that a coroutine uses, declared after
the object that keeps the coroutine, is destroyed first. That is `stale-borrow`
at the end of the scope, for every object whose destructor runs code of the
program, coroutines or not. What a `std::function`, a `std::any` or a
`std::shared_ptr<void>` was made from is followed for this too: a copy of an
object whose destructor may use a borrow uses it at the end of what hides it,
and a reference that a lambda captured is used by no end. (Clang's graph of the function lists the ends in
another order than they happen in, and the rules had followed it.)

### 3. What a suspension ends

At a `co_await` and a `co_yield`, others run. Which values may have changed
after it is read from where they are:

| A borrow into | Ends |
| --- | --- |
| a local or a by-value parameter of the coroutine | no: it is in the frame |
| the same, that something still running was given to change | yes |
| what a reference or pointer parameter, `this` or a capture by reference leads to | yes |
| what a view that was taken by value and only reads leads to | no |
| what a reference or view member leads to | yes |
| what a `std::shared_ptr` owns that the frame holds | only its contents |
| a global, what an aliased object owns | yes |

What a view parameter leads to stays because whoever runs the coroutine keeps
it: the caller's object is lent, for reading, to a view of it for as long as it
runs. For `std::span<const std::string>` that is so of the text of each string
too, which RFC 0052's depth says at the call. A `const T &` gives no such
promise, since it is the usual way to name an object that others change through
other references; the note of the error says that a value or a view does.

What the awaited coroutine was given must stay for as long as it runs, so each
part of the awaited expression is asked for by itself: `co_await send(s.name)`
with a reference parameter `s` is an error, whose note offers a copy.

Two more things are asked at a suspension:

- a lock's guard that is alive is `lock-held`: the coroutine may go on when
  another holds the lock, or wait for what the lock keeps from running;
- a member, or what a reference parameter names, that is left moved is
  `owner-moved`, as at a `return`: others see it.

And what stands beside a `co_await` in one expression, evaluated before it and
used after it (`s.name + co_await next()`), is asked as a borrow in a local is.

### 4. What a coroutine gives

The value of `co_await` points where what was awaited does, if it is a view or
a reference. What `co_return` and `co_yield` give is asked in the coroutine:
nothing in the frame, for `co_return`, whose frame's locals have ended; nothing
that may change before the caller has it, for both. A caller of a generator sees
the value it was given end at the generator's next step, and a copy of a view
that the generator gave point where what the generator was given does.

### 5. Generators

A coroutine that only yields is run by its caller, a step at a time, and
changes what it was given at each step: `begin`, `++` and a range-based `for`
end the borrows of that. One that was given only references to `const` and
views changes nothing.

### 6. Handles

`std::coroutine_handle` is a raw owner. A safe function may hold one, and it may
not resume, destroy or ask it (`raw-owner`): nothing says whether its frame is
there, or suspended. The classes that do are `WEAVEC_GUARDED`: promises,
awaitables and task types. An awaitable is trusted to resume the coroutine on
the thread that awaited, at most once, after `await_suspend` was called.

### 7. Threads

No object that runs a coroutine is sendable or shareable: its type does not say
what its frame holds. A coroutine that is handed to a thread is `thread-send`,
whose note says to give the thread what the coroutine is made from, and to make
and run it there. A program with several threads has a loop in each.

### 8. The headers

`<weavec/generator.h>` has `weavec::generator<T>`, an input range of `const T &`
in C++20; the standard's own is C++23, and is checked the same way.

`<weavec/task.h>` has `weavec::task<T>`, which starts when it is awaited, and
goes on with who awaits it. `run(task)` runs one, and all that was started,
until it is done. Under that there is one loop for each thread, which waits in
`poll`, and has no worker threads.

- `scope` runs tasks beside the coroutine that made it, and ends them with it:
  `spawn`, `join`, `end`. What a task in a scope uses must outlive the scope, and
  §2 checks that it does. `spawn(task)`, which nothing ends, takes only tasks
  that own what they use.
- `all`, `with_timeout`, `sleep_for`, `yield`, `readable`, `writable`.
- `channel<T>`, bounded, from any task to any other of the thread.

A task that is destroyed while it waits is ended where it is: its locals are
destroyed, and what it awaited with it. That is how `scope`, `with_timeout` and
an exception end what they started, and there is no other cancellation.
Misuse that no rule sees (a task that is awaited twice, a scope that is
destroyed on another thread) stops the program.

### 9. Code

A coroutine is compiled as any safe function is, in both modes. What a function
holds while it calls (RFC 0062) is held around each call of a coroutine, and
not from its entry to its return, which other functions run between: the words
of a thread name what runs now.

## Alternatives

- **No reference parameters in coroutines**, as the C++ Core Guidelines advise
  (CP.53). Simple, and it makes every helper copy its arguments, which is the
  cost that programs come to C++ to avoid. With the borrow known to the caller
  the advice has no reason left.
- **A `const T &` parameter's object does not change while the coroutine
  runs**, as in Rust. In C++ that would have to be asked of every caller of
  every such function, and `const Config &` beside a task that reloads the
  configuration is common and right. A view by value says the same, and is
  asked for.
- **Sendable coroutines**, from what their bodies hold at each suspension. The
  callers of a function in another file do not see it, so a coroutine's type or
  declaration would have to say so. Left until a program needs it.
- **Only the standard's types**, with no headers. C++ has no task type and no
  loop, so that each program would bring guarded code of its own for the part
  that is hardest to write.

## Test plan

- `test/Safe/cxx-coroutine-*.cpp`: what a task borrows, kept tasks, suspensions,
  generators, awaited values, locks, handles, threads, with the correct
  counterparts, against the shipped headers and against a program's own types;
  `cxx-destroyed-before.cpp` and `cxx-destroyed-hidden.cpp` for the order of
  ends.
- `test/Guards/coroutine-*.cpp`: programs over both headers at `-O0` and `-O2`,
  as fast, checked and guarded code, and a reference to an aliased object that
  is held across a suspension.

## Implementation amendments

What a server written with the headers found (a port of an asynchronous Redis
from Rust). They override the body.

1. **A function that starts a coroutine in its caller's scope.** `void
   go(weavec::scope &in, std::string &to) { in.spawn(put(to)); }` was accepted
   where `to` was `WEAVEC_ESCAPES`, and its caller saw nothing: `go(tasks,
   lines[0]); lines.clear();` left a coroutine writing to a released string. A
   call that says it keeps an argument now makes each object that it is given,
   and that may hold a coroutine or a view of the kind, a borrow of what it
   keeps; a member function, its own object. Tests
   `test/Safe/cxx-coroutine-scopes.cpp`, `test/Safe/cxx-kept-by-member.cpp`.
2. **What a function leaves behind is good when it returns.** `out = from; from
   = std::string(50, 'x');` gave the caller a view that had ended before it was
   seen. What a function stores in what a parameter refers to is followed to its
   return, as what `*this` keeps is, and a change of what it is of, in between,
   is `stale-borrow` there. Test `test/Safe/cxx-kept-out.cpp`.
3. **A scope that was joined runs nothing.** After `co_await tasks.join()` and
   `tasks.end()`, what the coroutines used may change and end: the class says so
   in the library table (`finishes(end, join)`). A coroutine may be destroyed
   while it waits for them, though, and then its locals end in the reverse of
   their order (§2); so a local that the scope's coroutines use is still
   declared before the scope. Test `test/Safe/cxx-coroutine-joined.cpp`.
4. **Two coroutines of one call.** `start(tasks, line)`, whose body starts two
   coroutines that use `line` by turns, was an error at each suspension of the
   caller: one might change what the other borrows. That is the callee's
   question, which its body answered. What a call keeps in an object is apart
   among itself, and is still compared with everything else.
5. **A coroutine that a function was given.** `task<void> outer(task<void>
   inner)` that hands `inner` on was asked whether what `inner` refers to stays;
   whoever holds `outer` answers for it. What a coroutine gives that points
   there is asked as before.
6. **A callable's frame.** What a `std::function` returned is run with the
   lambda that is in the function's block, so that `co_await shared->handler()`
   is an error while others may assign the handler, and `const auto handler =
   shared->handler; co_await handler();` is not: a kept callable captures no
   borrow (RFC 0052, §5.3), so its copy depends on nothing. Test
   `test/Safe/cxx-coroutine-copied-callables.cpp`.
7. **Names of a structured binding.** `auto &[key, value] = entry;` made `value`
   moved when `key` was. Each name is a part of its own; the object is moved
   from when one of them is. Test `test/Safe/cxx-moved-bindings.cpp`.
8. **More in `<weavec/task.h>`.** `race` waits for the first of several tasks,
   of one type or of several, and ends the others; `event` is a flag that tasks
   wait for (`wait`, `set`, `notify`); `semaphore` bounds how many run a part at
   once, by permits that are given back when they end; a channel has `try_send`
   and `try_receive`. A receiver that is destroyed after it was woken, before it
   ran, hands the value to another one, or leaves it in the channel: a timeout
   loses nothing. Test `test/Guards/coroutine-races.cpp`.
   `race`, `all` and `with_timeout` take a task or anything else that waits: a
   receive, an event's `wait`, a timer, a permit, a scope's `join`. What such a
   call returns (`channel::receiver` and the like) is a class with
   `[[gsl::Pointer]]`: a view of the channel, the event or the scope, not of
   what is in it. Before, it was taken to refer to nothing, so that
   `return stop.wait();` was accepted with a local `stop`. A function of
   WeaveC's own headers that returns a coroutine is one that keeps what it is
   given (§1), as the program's are. What a scope's tasks use is asked where
   each is started, and not again at `join`. Tests
   `test/Safe/cxx-coroutine-awaitables.cpp`,
   `test/Guards/coroutine-selects.cpp`.
9. **A call that gives as much again.** Amendment 2 made an error of `for (const
   auto &pass : passes_) pass->run(document);` in a function that is given the
   document: by its types, `run` may leave a view of its object there, and the
   next `run` may change that object. The same was said of a local document. A
   call that changes what an out parameter borrows, and by its types gives it as
   much again, is now taken to have put that in its place; not in a container,
   which keeps what it had. The object that the call is made on is still
   compared with what it is given, so that `while (lexer.next(token))` stays
   `call-alias`, and the note says what to write if `next` keeps nothing of its
   object there: `WEAVEC_BORROWED`, after its parameter list (RFC 0053,
   amendment 116). What an object of an aliased class refers to is no borrow
   here either (RFC 0068). Test `test/Safe/cxx-refilled-parameters.cpp`.

## Measured gates

Measured on an x86-64 Linux machine with four cores, `-O2`, the best of seven
runs, against Clang 23.1.0 with the same headers.

| Program | Clang | `-fweavec-safe` | Checked | Guarded |
| --- | --- | --- | --- | --- |
| 1,000,000 `co_await` of a task that gives a number at once | 15 ms | 67 ms | 124 ms | 118 ms |
| 100 tasks that `yield` 5,000 times each | 4.0 ms | 5.7 ms | 8.1 ms | 7.4 ms |
| 300,000 values through a channel of 16 | 2.6 ms | 6.3 ms | 9.2 ms | 9.2 ms |
| A generator of 500,000 words | removed | 3.8 ms | 3.7 ms | 3.7 ms |

The first row is the allocation of a frame, which no type speaks for: it is
released through the quarantine, as any block with no type is. A pool for each
coroutine's frames would take most of it away, and is left for later. (Clang
sees that nobody reads what the generator gives, and drops the loop.)

The programs of earlier trials (14 in C++, none with coroutines) compile with no
new error but one, for a callback in a test that captures a local declared after
the object that keeps it; the object owns others by a pointer to a base class,
which could keep the callback too. Its note says which declaration to move.
