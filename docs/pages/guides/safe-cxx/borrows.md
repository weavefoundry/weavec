---
title: Borrows and lifetimes
description: What ends a borrow in Safe C++, why the compiler rejects a reference after push_back or a returned string_view, and the ways to write around it.
lead: A reference is good for as long as what it points into stays put. These are the rules the compiler uses to decide, and what to write when it says no.
keywords:
  [
    lifetime,
    dangling reference,
    iterator invalidation,
    WEAVEC_LIFETIMEBOUND,
    WEAVEC_ESCAPES,
    string_view,
    span,
  ]
---

## What ends a borrow

A borrow is a reference, a pointer, an iterator, a `std::string_view`, a `std::span` or a lambda that captures by reference. It ends when the object it points into is:

- **destroyed**, at the end of its scope or, for a temporary, of its statement;
- **moved** or **assigned**;
- **changed**, by calling a member function on it that is not `const`, or by passing it to a function that takes it by a reference that is not `const`. If the compiler sees the body of a member function of your class, only the members it changes count.

Using it after that is [`stale-borrow`](/reference/rules/stale-borrow/):

```cpp rejected stale-borrow
void add_total(std::vector<int> &prices) {
  int &first = prices.front();
  prices.push_back(100);
  first = 0;   // may point into the old block
}
```

Three things keep this from being as strict as it sounds.

**Looking is not changing.** `operator[]`, `at`, `front`, `begin`, `find` and `data` end nothing, although they are not `const` when the container is not. The compiler sees that each has a `const` version that does the same. `operator[]` of a `std::map` does not have one, because it can insert, and it counts as a change.

**Adding to a map or a list moves nothing.** A reference or an iterator into a `std::map`, a `std::set` or a `std::list` stays valid when an element is added, so an insertion ends no borrow of the others. The same goes for references into a `std::unordered_map` or a `std::deque`, but not for their iterators, so you cannot insert into an `unordered_map` that you are looping over. `erase`, `clear` and `insert_or_assign` still end borrows.

**Changing an element is not changing the container.** You can edit each item in a loop. You cannot push to the vector that you are looping over.

```cpp accepted
void shout(std::vector<std::string> &names) {
  const std::string &first = names.front();
  for (std::string &name : names)
    name += '!';
  std::puts(first.c_str());
}
```

## Write around it

There are four ways, and one of them usually fits:

```cpp accepted
void examples(std::vector<std::string> &names) {
  // 1. Do the change first, then take the reference.
  names.push_back("Edsger");
  const std::string &first = names.front();
  std::puts(first.c_str());

  // 2. Keep an index.
  const std::size_t last = names.size() - 1;
  names.push_back("Barbara");
  std::puts(names[last].c_str());

  // 3. Copy out what you need.
  const std::string copy = names.front();
  names.clear();
  std::puts(copy.c_str());
}

// 4. Take const in functions that only look.
std::size_t longest(const std::vector<std::string> &names);
```

**If you are sure that the code is right,** put `WEAVEC_GUARDED` before the function. The rules no longer apply to it, and guards check it when it runs. There is no way to silence one error or one line. To turn the rules off for a whole file, compile it without `-fweavec-safe`.

To change a container while you go through it, collect the changes and apply them after the loop, or use `std::erase_if`.

## Return a borrow

A function can return a reference or a view into what its caller passed in. It cannot return one into its own locals:

```cpp accepted
std::string_view trimmed(std::string_view text) {
  while (!text.empty() && text.front() == ' ')
    text.remove_prefix(1);
  return text;
}
```

```cpp rejected escape
std::string_view greeting(const std::string &name) {
  std::string text = "Hello, " + name;
  return text;   // 'text' is gone when this returns
}
```

The caller sees from the type that the result points into the argument. A reference, a view, or a struct, `std::optional` or `std::vector` of them shows it. A `std::variant` or a `std::pair` that can also hold something which owns its data does not, so the parameter has to say it:

```cpp accepted
struct Get { std::string_view key; };
struct ParseError { std::string message; };

std::variant<Get, ParseError>
parse(std::string_view line WEAVEC_LIFETIMEBOUND) {
  if (!line.starts_with("get "))
    return ParseError{"unknown command: " + std::string(line)};
  return Get{line.substr(4)};
}
```

A `std::unique_ptr` to a base class does not show what a derived class borrows. If you make the derived object from a parameter, mark the parameter. If a member function makes it from something the object holds or refers to, write `WEAVEC_LIFETIMEBOUND` after the parameter list. An object you were given by value you may return as it is, or in another object. Your caller made it, and knows what it holds:

```cpp accepted
struct Node { virtual ~Node() = default; };
struct Negate : Node {
  explicit Negate(std::unique_ptr<Node> n) : inner(std::move(n)) {}
  std::unique_ptr<Node> inner;
};

std::unique_ptr<Node> negate(std::unique_ptr<Node> n) {
  return std::make_unique<Negate>(std::move(n));
}
```

When there is more than one argument the result could point into, the compiler assumes any of them. `WEAVEC_BORROWED` on a parameter (`const Options &WEAVEC_BORROWED options`) says that the result points nowhere into that one, and `WEAVEC_LIFETIMEBOUND` narrows it to one:

```cpp accepted
const std::string &
pick(const std::vector<std::string> &names WEAVEC_LIFETIMEBOUND,
     const std::string &wanted) {
  for (const std::string &name : names)
    if (name == wanted)
      return name;
  return names.front();
}
```

A view, or a struct of views, is of the views that the function was given, and of the object of a member function. If it is of something that a reference parameter names instead, a function that other files call says so:

```cpp accepted
std::string_view
lookup(const std::map<std::string, std::string> &table WEAVEC_LIFETIMEBOUND,
       std::string_view key) {
  auto found = table.find(std::string(key));
  return found == table.end() ? std::string_view() : found->second;
}
```

Without it, a caller in another file could keep the result after the table changed. A `static` function, a lambda and one that is defined in a header need nothing: every caller has the body.

## Keep a pointer

If a function stores the address of what it was given, it says so with `WEAVEC_ESCAPES`. Otherwise the caller could not know that the pointer outlives the call:

```cpp accepted
struct Counter { long hits = 0; };

struct Registry {
  std::vector<Counter *> counters;
  void add(Counter &WEAVEC_ESCAPES counter) {
    counters.push_back(&counter);
  }
};
```

From there on it is a [kept pointer](/guides/safe-cxx/#four-words), which the rules do not follow. To keep `this`, put the annotation after the parameter list: `void attach(Panel &panel) WEAVEC_ESCAPES;`.

A class chooses which it wants when it declares the member. `Lexer &lexer_` is a borrow: it is checked when the program compiles, and ties the object to a scope. `Lexer *lexer_` can live anywhere. If its lexer is gone, the checked build stops at the use, and the fast build reads zeros.

## Two arguments that overlap

One call must not get both a thing it may change and a pointer into that thing. This is [`call-alias`](/reference/rules/call-alias/), and in Rust it would be "cannot borrow as mutable":

```cpp rejected call-alias
struct Log {
  std::vector<std::string> lines;
  std::string last;
  void add(const std::string &line) {
    lines.push_back(line);
    last = line;
  }
};

void repeat_first(Log &log) {
  log.add(log.lines.front());
}
```

`add` changes `lines` and then reads `line`, which may point into it. Take the parameter by value instead, and move it in. For a function in the same file the compiler reads the body as if it were given the overlap: with `last = line;` first, the call is accepted. For a function of another file it is always an error.

An object and one of its own members overlap too, if the member owns something: `f(log.lines, log)`. The exception is a function in the same file whose body leaves that member of the object alone, such as a `sort(items_)` that works only on what it is given. The same goes for an element: in a loop over `units_`, `unit.step(*this)` is accepted if `step`, and what it calls with the object, never name `units_`.

Two reference members of one struct are like two arguments. `Merge{rows, rows[0]}` is an error where the struct is made, if one of them can change `rows`. A function that is given a `Merge` relies on it: a change through one member leaves what the others refer to alone.

Views in an object are apart from the object too. A function that is given an `Item &item` may change `item.name` and go on with what it read from `item.word`, so an item whose `word` views its own `name` is an error where you give it to such a function. See [`call-alias`](/reference/rules/call-alias/#an-object-that-holds-a-view-of-itself).

Two elements overlap if they may be the same one. `append(v[i], v[j])` is an error if the elements own something, and so is `append_all(v[i], v)`. `append(v[0], v[1])`, `append(v[i], v[i + 1])` and `std::swap(v[i], v[j])` are fine. An object overlaps with what it holds a reference to: do not pass a `Trimmer` together with the rows it trims. See [`call-alias`](/reference/rules/call-alias/#two-elements-of-one-container).

A lambda counts too. Passing a vector together with a lambda that changes that vector is rejected. So is calling a callable that lies in the object it is given: `task_(*this)` may replace `task_` while it runs. [Command tables](/guides/safe-cxx/patterns/#a-table-of-commands) shows what to write.

## What a call may reach

The compiler looks at one function at a time, so it reads what a call could do from types:

- A **`const` parameter** cannot change what it is given. That is the most useful annotation you can add, and it is not WeaveC's.
- A **`std::span<T>`**, or a struct with a `T &` in it, still lets a function change the elements, whatever is `const` around it. `std::span<const T>` does not.
- A **virtual function** keeps no view that it is given, unless the parameter says `WEAVEC_ESCAPES`. An override that stores one is an error.
- A **class that hides its implementation** (`struct Impl;`) keeps a view only if a parameter says `WEAVEC_ESCAPES`. See [`escape`](/reference/rules/escape/#a-class-that-hides-its-implementation).
- A **callable** can change whatever it captured by reference. The compiler looks inside a lambda it can see: one that only reads, only changes numbers, or adds a node to a `std::vector<std::unique_ptr<Node>>` ends no borrow of a node, and one that stores a view in a variable it captured makes that variable a borrow of what it stored. What the lambda's body makes ends with its call, so a view of it can't be stored there.
- A **global** that is not `const` may be changed by any function of yours. A borrow from one does not survive a call.

An **object with a reference or a view in it** could keep any other view that you pass to it. If the member function's body is in the same file, the compiler looks whether it does. If it can't see the body, and the function is not `const`, it assumes that the view is kept, which shows up in a loop as an error at the second call. Then make the function `const`, take a `const std::string &`, or say that the function keeps nothing of the view, with `std::string_view WEAVEC_BORROWED line`:

```cpp accepted
class Store {
public:
  void put(std::string_view line) { lines_.emplace_back(line); }
private:
  std::vector<std::string> lines_;
};

class Session {
public:
  explicit Session(Store &store) : store_(store) {}
  void handle(std::string_view line) const { store_.put(line); }
private:
  Store &store_;
};

void serve(Store &store, int requests) {
  const Session session(store);
  for (int i = 0; i < requests; ++i) {
    const std::string line = "put " + std::to_string(i);
    session.handle(line);   // rejected if 'handle' is only declared and not const
  }
}
```

[RFC 0052](/rfcs/0052-what-a-call-may-reach/) and [RFC 0053](/rfcs/0053-callables-and-containers-by-their-loans/) give the full rules.

## Pointers with a length

New code uses `std::span` and `std::string_view`. The compiler checks one once, where it is made, and the library checks each index.

Existing code has pointers and counts. Those can stay: [Safe C's bounds](/guides/safe-c/bounds/) mean the same in C++, on parameters, results and members. A pointer that is only an end, never read, is `WEAVEC_COUNTED_BY(0)`.
