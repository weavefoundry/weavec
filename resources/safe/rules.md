# The rules of Safe C and Safe C++

A safe function is checked against these rules when it compiles. A function is safe when it is marked `WEAVEC_SAFE`, and so is every function in a file compiled with `-fweavec-safe`.

Each error ends with the name of its rule, such as `[weavec-safe:owner-leak]`. `weavec explain owner-leak` prints that rule's section of this page, and `weavec explain all` prints everything.

The rules look at one function at a time, with the declarations it can see. From the bodies of the safe functions of the same file they read two things: what a function leaves in the owners it returns and, in C++, which members a member function changes. They reject a construct and say what to write instead. None of them tries to prove that code it does not accept is correct. Code that cannot be written this way goes in a small `WEAVEC_GUARDED` helper, which `weavec audit` lists.

Where C and C++ share a rule, the C part comes first and _In C++_ follows. Before you write Safe C++, read [`safe-cxx`](#safe-cxx).

The examples include `<weavec.h>` and the standard headers they need. The C++ ones are C++20.

## safe-cxx

This is not a rule. It explains the words that the rules of Safe C++ use.

`weavec-c++ -fweavec-safe` checks every function that your own files define, with their lambdas and each instantiation of their templates. It does not check the standard library, or anything else that comes from a system include directory.

### Four kinds of thing

Every object, reference and pointer in a safe function is one of these. The guides call the last one a _kept pointer_, since C++ has references of its own.

- An **owner** is an object: a local, a member, an element, and whatever a `std::vector`, `std::string`, `std::unique_ptr` or `std::optional` holds. Destructors release things, so safe code writes no `new` and no `delete` ([`raw-owner`](#raw-owner)).
- A **borrow** is a reference, pointer or iterator in a local variable or a parameter. So is a `std::string_view`, a `std::span`, or a lambda that captures by reference. It ends when what it points into is destroyed, moved, assigned or changed. Using it after that is [`stale-borrow`](#stale-borrow).
- A **view** is an object that contains a borrow, such as a struct with a `std::string_view` member or a `std::vector<std::string_view>`. It follows the rules of a borrow. It also may not be returned or stored where it would outlive what it points into ([`escape`](#escape)).
- A **reference** is a raw pointer kept in a member of an object that outlives the function, or in an element of one. The rules do not follow it. In a local struct or vector, the same pointer makes a view, and is followed. You can read through it, but not change what its object owns, unless that object's class is declared `WEAVEC_ALIASED` ([`owner-path`](#owner-path)).

A member function that has a `const` twin with the same parameters, such as `operator[]`, `at`, `begin` or `find`, only gives access. It ends no borrow.

### Bounds

A raw pointer can say how far it reaches, with the same annotations as in Safe C: `WEAVEC_COUNTED_BY(n)`, `WEAVEC_ENDED_BY(end)`, `WEAVEC_NULL_TERMINATED` and the others. They go on parameters, results, members and globals. Arrays, `data()` and `main`'s `argv` have their bounds already. A `std::span` says the same thing with a type.

The rules about them are [`index-single`](#index-single), [`call-args`](#call-args), [`counted-pair`](#counted-pair) and [`field-address`](#field-address).

### Values of several types

Use a `std::variant`, a class hierarchy, or a union with a tag. Going from a base class to a derived one with `static_cast` is checked when it runs, and so is a cast from `void *` ([`pointer-cast`](#pointer-cast)). A tagged union is checked against its tag ([`union-pointer`](#union-pointer)).

### Threads

Three facts about a type decide what threads may do with it. The compiler reads them from the type's structure.

- **Sendable:** a value can be handed to another thread. It owns what it holds, and any pointer in it points to something shareable. A `std::vector<std::string>` is sendable. A `std::string_view` is not, and neither is a `std::function`, whose type does not say what it captured.
- **Shareable:** two threads can use one object at the same time. Atomics and mutexes are shareable. So is a **locked class**, which has one mutex that guards its other members.
- **Frozen:** an object reached only through `const` is never written. A class with a plain `mutable` member is not frozen.

The rules are [`thread-send`](#thread-send), [`thread-share`](#thread-share), [`thread-lent`](#thread-lent) and [`lock-held`](#lock-held). Nothing checks these when the program runs.

### Coroutines

What a coroutine returns (a `weavec::task`, a generator) is a view of everything the coroutine was given: its reference and pointer arguments, what its views point into, its object, and the captures of a lambda. So the rules above say what it may outlive.

- At a `co_await` and a `co_yield`, others run. A borrow into what they may change ends there: what a reference parameter, `this` or a global leads to. Locals, parameters taken by value, and what a `std::string_view` or `std::span<const T>` parameter shows stay as they are ([`stale-borrow`](#stale-borrow)).
- One that goes on after its caller (`weavec::spawn`) owns what it uses ([`escape`](#escape)).
- No lock is held at a `co_await` ([`lock-held`](#lock-held)), nothing of others' is left moved ([`owner-moved`](#owner-moved)), and no coroutine crosses to another thread ([`thread-send`](#thread-send)).
- Handles are for the coroutine types themselves, which are `WEAVEC_GUARDED` ([`raw-owner`](#raw-owner)).

`<weavec/task.h>` has tasks, scopes, timeouts and channels, and `<weavec/generator.h>` a generator. The guide is [Coroutines](/guides/safe-cxx/coroutines/).

### An example

```cpp accepted
struct Item { int id = 0; std::string name; };

class Inventory {
public:
  void add(Item item) { items_.push_back(std::move(item)); }
  const Item *find(int id) const {
    for (const Item &item : items_)
      if (item.id == id)
        return &item;  // a borrow of what the caller lent
    return nullptr;
  }
  std::vector<std::string> names() const {
    std::vector<std::string> out;  // owns its strings
    for (const Item &item : items_)
      out.push_back(item.name);
    return out;
  }
private:
  std::vector<Item> items_;  // an owner
};
```

Design: [RFC 0044](/rfcs/0044-safe-cxx/), [RFC 0046](/rfcs/0046-thread-safety/) for threads, and [RFC 0073](/rfcs/0073-coroutines/) for coroutines.

## fix

This is not a rule. It explains the fixes that errors carry, and how to apply them all.

When the compiler can write what an error asks for, the note under the error shows the text and where it goes. Editors can apply it, and `-fdiagnostics-parseable-fixits` prints it for tools:

```text
slice.h:13:49: error: 'data_' points to one object and cannot be indexed or offset [weavec-safe:index-single]
slice.h:24:15: note: fix (likely): declare it 'const char *WEAVEC_COUNTED_BY(size_) data_'; 'size_' is its count in the call to 'memcmp' at line 19
```

### How sure it is

- **certain:** the fix states what the function already does. For example, it keeps the parameter, so the parameter is `WEAVEC_ESCAPES`.
- **likely:** every use that the compiler read agrees. For example, a library call pairs the pointer with a count. The note names the use.
- **choice:** the uses disagree, or it is a design decision. The compiler prints it and never writes it.

In C, the compiler also writes who owns what: `WEAVEC_OWNED` on what a block that is freed, returned or stored comes from, `WEAVEC_DROPS` on the parameter of a function that frees what a struct holds, and null in a pointer whose block was freed. A bug in the code becomes a bug in the annotation, so read them: a `free` of the wrong pointer makes the wrong pointer an owner.

A fix is only text in your source. The rules check an annotation that the compiler wrote like one that you wrote.

### Apply them all

```text
$ weavec fix
weavec: fix: round 1: 212 edits in 9 files (171 certain, 41 likely), 2 withdrawn; 388 errors after
weavec: fix: round 2: nothing to apply
weavec: fix: marked 14 files WEAVEC_SAFE_FILE
weavec: fix: 214 edits in 11 files; 807 errors before, 388 after: 122 with a choice or a withdrawn fix, 266 with no fix
```

It finds the files and their flags in `compile_commands.json`. For a file without one, give the flags: `weavec fix parser.cpp -- -std=c++20`. It also reads the ledgers of a build with `-fweavec-safe-survey -fweavec-ledger=ledger/`: `weavec fix ledger/`.

Each round writes the certain fixes, and the likely ones that every file agrees on. It then checks the files again, and takes back a likely fix that led to an error without a fix. When nothing is left to apply, it marks the files that have no errors with `WEAVEC_SAFE_FILE`. The number of errors can go up on the way: once the owners are written, the compiler follows them.

| Option | Effect |
| --- | --- |
| `--dry-run` | Prints the first round as a diff and writes nothing |
| `--level=certain` | Writes no likely fix |
| `--only=<dir>,…` | Edits only files in these directories |
| `--no-mark` | Marks no file |

`weavec-fix/weavec-fix.json` logs every fix with its evidence. `weavec audit weavec-fix/ledger` prints what is left. Review the changes as you would a colleague's: a likely bound is what the uses agree on, and nobody proved it.

Design: [RFC 0049](/rfcs/0049-errors-that-carry-their-fix/), [RFC 0061](/rfcs/0061-owners-from-uses/).

## index-single

You can only index or step a pointer whose element type is known and that points to at least one element.

```c rejected
void skip(void *p) { p = p + 1; }
```

```c accepted
void skip(unsigned char *p) { p = p + 1; }
```

### Pointers with no declared bound

You can index them. The function finds the bound when it runs, from the runtime's records of the block, global or local that the pointer points into. An access outside stops with `pointer-out-of-bounds`.

```c accepted
int third(const int *p) { return p[2]; }
```

A declared bound is still better. It costs less to check, and it stops at the end of what you meant and not at the end of the block. The audit lists the declarations without one, and `weavec fix --bounds` writes the bounds that their uses suggest.

### Structs that run on

A struct that ends in a flexible array (`char bytes[]`, or `char bytes[1]` in older code) may be followed by more of the array. If the struct also holds a pointer, you cannot index or step a pointer to it: the array's bytes would be read as a pointer.

```c rejected
struct text { struct text *next; char bytes[]; };
struct text *second(struct text *t) { return &t[1]; }
```

```c accepted
struct text { struct text *next; char bytes[]; };
struct text *second(struct text **t) { return t[1]; }
```

**Fix:** put each struct in a block of its own, and keep an array of pointers to them. If the last member always has one element, declare it without the array.

### With declared bounds only

Under `-fweavec-safe-bounds=declared`, a pointer that declares no bound points to one object. You can use `*p` and `p->f`, but not `p[1]`.

```c rejected declared
int second(const int *p) { return p[1]; }
```

```c accepted
int second(const int *WEAVEC_COUNTED_BY(n) p, size_t n) {
  return n > 1 ? p[1] : 0;
}
```

A pointer field takes the same annotations, and names a field beside it.

**Fix:** the bound that the uses agree on. `WEAVEC_COUNTED_BY(n)` when a loop or a library call counts with `n`, `WEAVEC_ENDED_BY(e)` when it is compared with `e`, `WEAVEC_NULL_TERMINATED` when its bytes are tested against zero.

### In C++

The same. These have a bound without an annotation: arrays, the `data()` of a container, a `std::span` or a `std::string_view`, and `main`'s `argv`. So does a local that is only assigned from those.

```cpp rejected declared
int third(const int *p) { return p[2]; }
```

```cpp accepted
int third(const int *WEAVEC_COUNTED_BY(n) p, std::size_t n) {
  return n > 2 ? p[2] : 0;
}
int spanned(std::span<const int> s) { return s[2]; }
int summed(const std::vector<int> &v) {
  const int *p = v.data();
  int total = 0;
  for (std::size_t i = 0; i < v.size(); ++i)
    total += p[i];
  return total;
}
```

A lambda's copy of a pointer points to one object, so capture a `std::span` instead.

#### Members with a bound

A member's bound names another member of the class. The result of a member function can use one too. Every declaration of a function has to give the same bounds, and every override as well.

```cpp accepted
class Slice {
public:
  Slice(const char *WEAVEC_COUNTED_BY(n) WEAVEC_ESCAPES data, std::size_t n)
      : data_(data), size_(n) {}
  char operator[](std::size_t i) const { return data_[i]; }
  const char *WEAVEC_COUNTED_BY(size_) data() const { return data_; }
private:
  const char *WEAVEC_COUNTED_BY(size_) data_;
  std::size_t size_;
};
```

#### Ends

An end points to no element. You can keep it, compare it and subtract it, but a read through it stops the program. For numbers and characters it needs no annotation. For a struct, declare it `WEAVEC_COUNTED_BY(0)`. Any end so declared is one the compiler knows, so a read is an error when it compiles:

```cpp rejected
struct Range {
  const int *WEAVEC_COUNTED_BY(n) data;
  std::size_t n;
  const int *WEAVEC_COUNTED_BY(0) end() const { return data + n; }
};
int past(const Range &r) { return *r.end(); }
```

A pointer that moves toward an end is `WEAVEC_ENDED_BY`. A `char` needs no annotation for this either, but with one the bound is not looked up:

```cpp accepted
unsigned digits(const char *WEAVEC_ENDED_BY(end) p, const char *end) {
  unsigned value = 0;
  while (p < end)
    value = value * 10 + unsigned(*p++ - '0');
  return value;
}
```

Design: [RFC 0056](/rfcs/0056-bounds-without-declarations/).

## index-bound

An index stays below the bound that the pointer's declaration states. The program compares each index when it runs. Where the code shows that an index is never below, the compiler says so.

```c rejected
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) items;
  size_t len, cap;
};
void push(struct vec *v, int x) {
  if (v->len < v->cap)
    v->items[v->len++] = x;
}
```

A bound says how many elements there is room for, not how many are in use:

```c accepted
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  size_t len, cap;
};
void push(struct vec *v, int x) {
  if (v->len < v->cap)
    v->items[v->len++] = x;
}
```

If a text has a NUL after its last character, the count includes the NUL.

A loop's last turn counts too:

```c rejected
int rises(const int *WEAVEC_COUNTED_BY(n) a, size_t n) {
  int up = 0;
  for (size_t i = 0; i < n; i++)
    if (a[i] < a[i + 1])
      up++;
  return up;
}
```

```c accepted
int rises(const int *WEAVEC_COUNTED_BY(n) a, size_t n) {
  int up = 0;
  for (size_t i = 0; i + 1 < n; i++)
    if (a[i] < a[i + 1])
      up++;
  return up;
}
```

A block that the function allocates has as many elements as it asked for. The text below needs one more, for its NUL:

```c rejected
char *WEAVEC_OWNED copy(const char *WEAVEC_COUNTED_BY(n) s, size_t n) {
  char *p = malloc(n);
  if (p == NULL)
    return NULL;
  memcpy(p, s, n);
  p[n] = 0;
  return p;
}
```

The same goes for calls: `strcpy(p, s)` after `p = malloc(strlen(s))` is an error.

The rule finds only what is wrong each time. An index that is wrong for some inputs stops the program when it runs.

### In C++

The same, for members and parameters with a declared count, and for `std::vector`, `std::array`, `std::span` and `std::string_view`:

```cpp rejected
bool sorted(const std::vector<int> &v) {
  bool yes = true;
  for (std::size_t i = 0; i < v.size(); ++i)
    if (v[i] > v[i + 1])
      yes = false;
  return yes;
}
```

```cpp rejected
long ways(int n) {
  std::vector<long> steps(n);
  steps[0] = steps[1] = 1;
  for (int i = 2; i <= n; ++i)
    steps[i] = steps[i - 1] + steps[i - 2];
  return steps[n];
}
```

```cpp accepted
long ways(int n) {
  std::vector<long> steps(n + 1, 1);
  for (int i = 2; i <= n; ++i)
    steps[i] = steps[i - 1] + steps[i - 2];
  return steps[n];
}
```

A pointer with a count:

```cpp rejected
class Slice {
public:
  char last() const { return data_[size_]; }
private:
  const char *WEAVEC_COUNTED_BY(size_) data_ = nullptr;
  std::size_t size_ = 0;
};
```

```cpp accepted
class Slice {
public:
  char last() const { return data_[size_ - 1]; }
private:
  const char *WEAVEC_COUNTED_BY(size_) data_ = nullptr;
  std::size_t size_ = 0;
};
```

## int-to-pointer

An integer does not become a pointer. The exceptions are a constant null, and an integer that is only compared with a pointer, as in `mmap(…) == MAP_FAILED`. In C, a thread may also be given a number, or return one, where the other side [only reads it as a number](/guides/safe-c/threads/#take-what-a-thread-returns).

```c rejected
int *at(unsigned long address) { return (int *)address; }
```

Keep the pointer itself, and an offset beside it if you need one. Reading a hardware register at a fixed address belongs in a `WEAVEC_GUARDED` helper.

### In C++

The same.

```cpp rejected
int *at(unsigned long address) { return (int *)address; }
```

## pointer-cast

A pointer converts to another pointer type only when that can be checked, or cannot do harm. The rest are rejected, because they could forge a pointer.

### Conversions that are checked

These compile. When they run, the program asks the runtime whether an object of the new type is there, and stops with `bad-cast` if not.

From `void *` to a struct, as a callback does with its context:

```c accepted
struct node { struct node *WEAVEC_OWNED next; int v; };
int peek(void *context) {
  struct node *n = context;  // checked: is a 'struct node' there?
  return n->v;
}
```

The file need not define the struct: `struct db *db = context;` with only `struct db;` in sight is checked by the struct's name.

From a struct to one that begins with it:

```c accepted
struct shape { int kind; };
struct circle { struct shape base; double radius; };
double radius(struct shape *s) {
  // checked: does a 'struct circle' begin here?
  return ((struct circle *)s)->radius;
}
```

From `void *` to a pointer to pointers, as a comparator does with the elements of an array of strings:

```c accepted
static int by_text(const void *a, const void *b) {
  // checked: is a 'char *' there?
  return strcmp(*(const char *const *)a, *(const char *const *)b);
}
void sort(const char **WEAVEC_COUNTED_BY(n) names, size_t n) {
  qsort(names, n, sizeof *names, by_text);
}
```

In C++ the pointers are `const`: `*static_cast<const char *const *>(a)`.

Two more are checked: `container_of`, written `(struct d *)((char *)m - offsetof(struct d, f))`, and `void *` to a plain type such as `int *`, whose object must hold no pointer.

Going the other way, from a struct to its first member, needs no check.

Memory that has no record of its type is believed. That is a block from another allocator, or a local of code that another compiler built. `WEAVEC_RT_STATS=1` counts these.

### A base class without virtual functions

In C++, a base class converts to a derived class that owns more only if functions given the base can tell that there may be more: the base has a virtual function. Otherwise a caller would keep a reference into the rest of the object across a call that changes it.

```cpp rejected
struct Block { int kind = 0; };
struct Paragraph : Block { std::vector<std::string> lines; };
void clear(Block &block) {
  if (block.kind == 1)
    static_cast<Paragraph &>(block).lines.clear();
}
```

A virtual destructor is enough:

```cpp accepted
struct Block { int kind = 0; virtual ~Block() = default; };
struct Paragraph : Block { std::vector<std::string> lines; };
void clear(Block &block) {
  if (block.kind == 1)
    static_cast<Paragraph &>(block).lines.clear();
}
```

A base that names the derived class, as in `struct Table : Resets<Table>`, needs none. Nor does a derived class that adds only numbers.

### What is declared `const`

A cast cannot make a `const` member or local change. The compiler goes by the `const`, and other threads read such a member without a lock.

```c rejected
struct job { const int id; int state; };
void renumber(struct job *j, int id) { *(int *)&j->id = id; }
```

Leave out the `const` if the member is set after the object was made. Under a lock, a member that nothing changes once other threads have the object can be read without the lock anyway.

### Memory that a function divides

An arena gives out parts of one block of bytes. Safe code can write any value in those bytes, so a struct that holds a pointer (or a `bool`) cannot be read from them:

```c rejected
struct arena { size_t used; char data[4096]; };
struct word { struct word *next; int count; };
static void *arena_alloc(struct arena *a, size_t size) {
  void *part = a->data + a->used;
  a->used += (size + 15) & ~(size_t)15;
  return part;
}
struct word *new_word(struct arena *a) {
  return arena_alloc(a, sizeof(struct word));
}
```

Use the arena that comes with WeaveC. Its objects are zeroed, live until the arena is freed, and point to one another freely:

```c accepted
#include <weavec/arena.h>
struct word { const char *text; struct word *next; };
static struct word *new_word(struct weavec_arena *a, struct word *WEAVEC_ESCAPES next) {
  struct word *w = weavec_arena_new(a, struct word);
  w->next = next;
  return w;
}
```

`weavec_arena_array(a, int, n)` makes an array, `weavec_arena_strdup(a, text)` copies a string, and `weavec_arena_free(a)` releases everything. Start with `struct weavec_arena a = {0};`. No result is null: without memory, the program stops.

Or allocate each struct on its own, or keep them in one array and refer to them by index. If you need an arena of your own, declare the function that divides the block `WEAVEC_GUARDED`. It is trusted to give out each part once, and `weavec audit` lists it. The rest of the program stays safe:

```c accepted
struct arena { size_t used; _Alignas(16) char data[4096]; };
struct word { struct word *next; int count; };
WEAVEC_GUARDED static void *arena_alloc(struct arena *a, size_t size) {
  size = (size + 15) & ~(size_t)15;
  if (size > sizeof a->data - a->used)
    return NULL;
  void *part = a->data + a->used;
  a->used += size;
  return part;
}
struct word *new_word(struct arena *a) {
  struct word *w = arena_alloc(a, sizeof *w);
  if (w)
    *w = (struct word){0};
  return w;
}
```

An arena of text only, or of numbers, needs nothing.

### Between unrelated types

A struct does not convert to an unrelated struct, a function pointer does not convert at all, and memory that holds pointers converts only to `void` and to `const` bytes.

```c rejected
struct node { struct node *WEAVEC_OWNED next; int v; };
struct plain { long a; long b; };
long pun(struct node *n) { return ((struct plain *)n)->a; }
```

### Allocations

Size an allocation by the type that it becomes. The block is later reused for that type.

```c rejected
#include <stdlib.h>
struct node { struct node *WEAVEC_OWNED next; int v; };
struct wide { long a, b, c; };
struct node *WEAVEC_OWNED make(void) { return malloc(sizeof(struct wide)); }
```

```c accepted
#include <stdlib.h>
struct node { struct node *WEAVEC_OWNED next; int v; };
struct node *WEAVEC_OWNED make(void) {
  struct node *n = malloc(sizeof *n);
  return n;
}
```

Bytes for a type without pointers may be sized as you like, such as `malloc(sizeof(struct header) + n)`.

### In C++

Safe code has no `reinterpret_cast` and no `const_cast`, nor a C cast that amounts to one.

```cpp rejected
struct Header { std::uint32_t magic; std::uint32_t size; };
Header *peek(char *bytes) { return reinterpret_cast<Header *>(bytes); }
```

#### Socket addresses

A C library function that is told how many bytes it may read or write takes them as bytes, whatever type its parameter has. So a cast to that type compiles where you pass the argument, and the call checks that the object has that many bytes.

```cpp accepted
#include <netinet/in.h>
#include <sys/socket.h>
bool bind_any(int fd) {
  sockaddr_in address{};
  address.sin_family = AF_INET;
  return bind(fd, reinterpret_cast<const sockaddr *>(&address),
              sizeof address) == 0;
}
```

To read what `accept` or `getsockname` wrote into a `sockaddr_storage`, copy it with `std::memcpy` into an object of the type that its family names.

#### Downcasts

A `static_cast` from a base to a derived class is checked when it runs, and so is one from `void *` to a class. So you can test an object's kind and then cast. `dynamic_cast` and `std::variant` work as always.

```cpp accepted
enum class Kind { Circle, Square };
struct Shape {
  Kind kind;
  explicit Shape(Kind k) : kind(k) {}
  virtual ~Shape() = default;
};
struct Circle final : Shape {
  double radius = 1;
  Circle() : Shape(Kind::Circle) {}
};
double radius(const Shape &shape) {
  if (shape.kind == Kind::Circle)
    // checked where it is made
    return static_cast<const Circle &>(shape).radius;
  return 0;
}
```

#### An object's bytes

A pointer to an object may become a pointer to its bytes: `const char`, `const unsigned char` or `const std::byte`. To write the bytes, the object has to be trivially copyable and hold no pointer and no `bool`.

```cpp accepted
struct Header { std::uint32_t magic; std::uint32_t size; };
std::string encode(const Header &h) {
  return std::string(reinterpret_cast<const char *>(&h), sizeof h);
}
```

#### Owners of a base class

A `std::unique_ptr<Base>` is made from an owner of a derived object only if the base has a virtual destructor. Otherwise the object would be destroyed as the wrong type.

```cpp rejected
struct Shape { double area = 0; };
struct Circle : Shape { std::string name = "c"; };
std::unique_ptr<Shape> make() { return std::make_unique<Circle>(); }
```

```cpp accepted
struct Shape { virtual ~Shape() = default; double area = 0; };
struct Circle : Shape { std::string name = "c"; };
std::unique_ptr<Shape> make() { return std::make_unique<Circle>(); }
```

A pointer to a member does not convert to one of a base class, since the base may not have that member.

Design: [RFC 0054](/rfcs/0054-one-of-several-types/) and [RFC 0051](/rfcs/0051-nothing-undefined/).

## pointer-bytes

Do not write bytes over memory that holds pointers, and do not write only part of it. A half-written pointer could point anywhere. Copying or clearing a whole object is fine.

```c rejected
struct item { char *WEAVEC_OWNED name; int v; };
void clear(struct item *it) { memset(it, 0, 4); }
```

```c accepted
struct item { char *WEAVEC_OWNED name; int v; };
void clear(struct item *it) {
  free(it->name);
  memset(it, 0, sizeof *it);
}
```

Copy whole objects with `*d = *s`, clear them with `memset(p, 0, n * sizeof *p)`, and sort them with `qsort(p, n, sizeof *p, compare)`.

### Objects with a `bool`

A `bool` is 0 or 1, and bytes read from a file may be neither. Read the bytes first and assign each member, or give the member the type `uint8_t`.

```c rejected
struct header { unsigned length; bool compressed; };
int load(FILE *file, struct header *h) {
  return fread(h, sizeof *h, 1, file) == 1;
}
```

```c accepted
struct header { unsigned length; bool compressed; };
int load(FILE *file, struct header *h) {
  unsigned char bytes[8];
  if (fread(bytes, sizeof bytes, 1, file) != 1)
    return 0;
  h->length = (unsigned)bytes[0] | (unsigned)bytes[1] << 8;
  h->compressed = bytes[4] != 0;
  return 1;
}
```

### A `void *` that names an object

A plain `void *` may hold any object: a callback's context, a value in a table. What reads it converts it back, and that is checked when it runs. One that states a size, such as `WEAVEC_SIZED_BY(n)`, means the bytes, and so does a `char *`.

```c accepted
struct item { char *WEAVEC_OWNED name; int v; };
int seen(void *context) {
  struct item *it = context;
  return it->v;
}
int visit(struct item *it, int (*callback)(void *context)) {
  void *context = it;
  return callback(context);
}
```

### The address of `memcpy`

A safe function does not take the address of a library function that writes through a pointer, such as `memcpy`, `memset` or `read`. Called through a pointer, it could write over anything. Call it by name.

```c rejected
typedef void *(*copier)(void *, const void *, size_t);
copier pick(void) { return memcpy; }
```

### In C++

`memcpy`, `memset`, `memmove` and `memcmp` do not touch an object that is not trivially copyable. Assign it instead.

```cpp rejected
struct Item { int id = 0; std::string name; };
void copy(Item &to, const Item &from) {
  std::memcpy(&to, &from, sizeof(Item));
}
```

```cpp accepted
struct Item { int id = 0; std::string name; };
void copy(Item &to, const Item &from) { to = from; }
```

#### Making a pointer or a `bool` from bits

`std::bit_cast` does not make either. The other direction is fine.

```cpp rejected
struct Ref { const long *p; };
Ref forge(std::uintptr_t bits) { return std::bit_cast<Ref>(bits); }
```

```cpp accepted
std::uintptr_t address(const long *p) {
  return std::bit_cast<std::uintptr_t>(p);
}
```

```cpp rejected
bool flag(unsigned char byte) { return std::bit_cast<bool>(byte); }
```

```cpp accepted
bool flag(unsigned char byte) { return byte != 0; }
```

A call that fills your array with pointers of its own, such as `backtrace` or `epoll_wait`, goes in a `WEAVEC_GUARDED` function.

Design: [RFC 0051](/rfcs/0051-nothing-undefined/) and [RFC 0054](/rfcs/0054-one-of-several-types/).

## union-pointer

A union that holds a pointer has to say which member is stored. Otherwise a number could be read as a pointer.

```c rejected
union value { long number; char *text; };
char first(union value *v) { return v->text[0]; }
```

Give the union a tag, with `WEAVEC_TAGGED_BY(tag)` after its name and `WEAVEC_WHEN(value)` after each member (after the closing brace of an anonymous one). The tag is an integer or enumeration field of the same struct. The struct's layout does not change.

```c accepted
enum kind { KIND_NUMBER, KIND_TEXT };
struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(KIND_NUMBER);
    const char *WEAVEC_NULL_TERMINATED text WEAVEC_WHEN(KIND_TEXT);
  } as WEAVEC_TAGGED_BY(kind);
};
char first(const struct value *v) {
  return v->kind == KIND_TEXT ? v->as.text[0] : 0;
}
void set(struct value *v,
         const char *WEAVEC_NULL_TERMINATED WEAVEC_ESCAPES s) {
  v->kind = KIND_TEXT;  // clears the union, then
  v->as.text = s;  // the member its value is for
}
```

The compiler compares the tag before each use of a member, and the program stops with `union-member` when it says another one. Storing a different tag clears the union.

The tag has to be in the same struct as the union. If the program reads it from another object (`v->option->kind`), keep a copy in the struct and set it where the struct is made.

If the tag shares its field with other bits, use `WEAVEC_TAGGED_BY(tag, mask)`. The mask is a constant, which a macro may name. Several unions of a struct may have the same tag. A member without `WEAVEC_WHEN` cannot be used.

### Store the tag first

Storing the tag clears the union, so a member stored before it would be lost.

```c rejected
enum kind { KIND_NUMBER, KIND_TEXT };
struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(KIND_NUMBER);
    const char *text WEAVEC_WHEN(KIND_TEXT);
  } as WEAVEC_TAGGED_BY(kind);
};
void set(struct value *v, const char *WEAVEC_ESCAPES s) {
  v->as.text = s;
  v->kind = KIND_TEXT;
}
```

If the union holds a `WEAVEC_OWNED` member, release it or move it out before you change the tag ([`owner-leak`](#owner-leak)).

### No pointer into the union

The address of a member would outlive the check of the tag, so you cannot keep it or return it. You also cannot copy the union apart from its struct. Copy the struct.

```c rejected
enum kind { KIND_NUMBER, KIND_TEXT };
struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(KIND_NUMBER);
    char *text WEAVEC_WHEN(KIND_TEXT);
  } as WEAVEC_TAGGED_BY(kind);
};
char **slot(struct value *v) { return &v->as.text; }
```

In C, a local may name a member, if you only use it in place. Each `l->` below compares the tag, as `v->as.list.` would:

```c accepted
enum kind { KIND_NUMBER, KIND_LIST };
struct list {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) items;
  size_t len;
};
struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(KIND_NUMBER);
    struct list list WEAVEC_WHEN(KIND_LIST);
  } as WEAVEC_TAGGED_BY(kind);
};
long sum(const struct value *v) {
  if (v->kind != KIND_LIST)
    return 0;
  const struct list *l = &v->as.list;
  long total = 0;
  for (size_t i = 0; i < l->len; ++i)
    total += l->items[i];
  return total;
}
```

The local is given its value once, where it is declared. The path has members only, after one pointer that the function does not change.

In C, a call may use the member directly, if the function does not keep the pointer:

```c accepted
enum kind { KIND_NUMBER, KIND_LIST };
struct list {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) items;
  size_t count;
};
struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(KIND_NUMBER);
    struct list list WEAVEC_WHEN(KIND_LIST);
  } as WEAVEC_TAGGED_BY(kind);
};
int list_push(struct list *l, int item);

int value_push(struct value *v, int item) {
  return v->kind == KIND_LIST ? list_push(&v->as.list, item) : -1;
}
```

Until the call returns, the program stops with `union-member` if anything stores another tag in that value. A pointer to `const` of a member without pointers is allowed anywhere.

### A `bool` that shares its bytes

Without a tag, a `bool` member is not read if another type shares its bytes, since they may be neither 0 nor 1.

```c rejected
union flag { bool on; unsigned char byte; };
bool on(union flag *f) { return f->on; }
```

```c accepted
union flag { bool on; unsigned char byte; };
unsigned char byte(union flag *f) { return f->byte; }
```

### A union of the system

The unions of a system header, such as the `data` of an `epoll_event`, have no tag, and you cannot add one. Safe code uses their integers, and never reads a pointer from them. Keep your objects in an array or a table, and store the index of one:

```c accepted
#include <sys/epoll.h>

int watch(int epoll, int fd, uint64_t index) {
  struct epoll_event event = {.events = EPOLLIN, .data.u64 = index};
  return epoll_ctl(epoll, EPOLL_CTL_ADD, fd, &event);
}
int64_t next(int epoll) {
  struct epoll_event event;
  return epoll_wait(epoll, &event, 1, -1) == 1 ? (int64_t)event.data.u64 : -1;
}
```

**Fix:** the tag, when every read of the union in the file is under a comparison of the same field (likely). A tag stored after its member is moved before it (certain).

### In C++

The same for a union of plain members. With no tag, a member that holds a pointer or a view is not read, and the others are. A union with a member that has a destructor is not used at all. `std::variant` keeps track for you.

```cpp rejected
union Either { long number; const char *text; };
char first(Either e) { return e.text[0]; }
```

```cpp accepted
using Either = std::variant<long, std::string>;
long number(const Either &e) {
  return std::holds_alternative<long>(e) ? std::get<long>(e) : 0;
}
```

Design: [RFC 0054](/rfcs/0054-one-of-several-types/).

## escape

A function may use a pointer parameter until it returns. It does not keep the pointer after that, or return it, unless its declaration says so.

```c rejected
struct holder { int *kept; };
void keep(struct holder *h, int *p) { h->kept = p; }
```

```c accepted
struct holder { int *kept; };
void keep(struct holder *h, int *WEAVEC_ESCAPES p) { h->kept = p; }
```

Say what the function does with it:

| The function | Write |
| --- | --- |
| Keeps the pointer | `T *WEAVEC_ESCAPES p` |
| Keeps it in a `WEAVEC_BORROWED` field of another parameter's struct | `T *WEAVEC_KEPT_BY(s) p`, where `s` is that parameter |
| Returns it, or something inside it | `T *p WEAVEC_LIFETIMEBOUND` |
| Takes over the block and frees it later | `T *WEAVEC_OWNED p` |
| Takes over the block and always stores it below another argument, or in what it returns | `T *WEAVEC_OWNED WEAVEC_ESCAPES p` |
| Puts it in a local struct, to pass on or return | A `WEAVEC_BORROWED` field in that struct |
| Keeps it in a block that it makes and returns | `T *p WEAVEC_LIFETIMEBOUND`, and a `WEAVEC_BORROWED` field in the block |
| Copies a `WEAVEC_BORROWED` field into another field of the same struct | `WEAVEC_BORROWED` on both fields |
| Puts it in a local array of pointers | Nothing: `cols[n++] = p` stays in the function |
| Reads or changes the caller's pointer, and keeps none | `T *WEAVEC_BORROWED *p` |

What the C library makes from the pointer is just as borrowed: the result of `strchr`, the end that `strtol` stores, or an array inside the struct it points to.

```c rejected
static const char *last;
void remember(const char *WEAVEC_NULL_TERMINATED path) {
  last = strrchr(path, '.');
}
```

A function that starts a lexer, a cursor or a reader keeps the text in its caller's struct. If a header declares it, it says so there. The caller may give it what it only borrows, for as long as it uses the struct:

```c accepted
struct lexer { const char *WEAVEC_BORROWED at; int line; };
void lexer_init(struct lexer *lx, const char *WEAVEC_KEPT_BY(lx) source);  /* lexer.h */
void lexer_init(struct lexer *lx, const char *source) {
  lx->at = source;
  lx->line = 1;
}
```

A function that takes a line apart keeps it in several places, and names each one: `void split(const char *WEAVEC_KEPT_BY(key) WEAVEC_KEPT_BY(value) line, const char *WEAVEC_BORROWED *key, const char *WEAVEC_BORROWED *value)`.

A function that makes such an object on the heap says that the result refers to the text:

```c accepted
struct lexer { const char *WEAVEC_BORROWED at; int line; };
struct lexer *WEAVEC_OWNED lexer_new(const char *source WEAVEC_LIFETIMEBOUND) {
  struct lexer *lx = malloc(sizeof *lx);
  if (lx == NULL)
    return NULL;
  lx->at = source;
  lx->line = 1;
  return lx;
}
```

Its caller owns the block, and may use it as long as the text is there. The block cannot go where it would outlive the text:

```c rejected
struct lexer { const char *WEAVEC_BORROWED at; int line; };
struct lexer *WEAVEC_OWNED lexer_new(const char *source WEAVEC_LIFETIMEBOUND);
static struct lexer *WEAVEC_OWNED current;
void start(const char *source) {
  free(current);
  current = lexer_new(source);   /* `source` is the caller's */
}
```

Keep the lexer in a local of the function that has the text. Or put it where the caller does: a function may store the block in its caller's struct or pointer, if it says that this one then refers to the text:

```c accepted
int split(char *WEAVEC_KEPT_BY(parts) text, char *WEAVEC_BORROWED *WEAVEC_OWNED *parts);
int count(const char *line) {
  char *text = strdup(line);
  char *WEAVEC_BORROWED *WEAVEC_OWNED words = NULL;
  int n = text ? split(text, &words) : 0;
  free(words);   /* before `text`, which they are parts of */
  free(text);
  return n;
}
```

A struct may move a borrowed pointer among its own fields, as a lexer does with its place and its token:

```c accepted
struct token { const char *WEAVEC_BORROWED start; size_t length; };
struct lexer { const char *WEAVEC_BORROWED at; struct token token; };
void begin(struct lexer *l) { l->token.start = l->at; }
```

A function that no header declares needs no `WEAVEC_LIFETIMEBOUND`. All its callers are in the same file, so the compiler reads from the body what the result points into.

```c accepted
static const char *extension(const char *WEAVEC_NULL_TERMINATED path) {
  return strrchr(path, '.');
}
```

A function in a header says it in its declaration, since other files see only that. That includes a pointer to what the parameter's struct owns:

```c
/* table.h */
struct entry *table_find(struct table *t WEAVEC_LIFETIMEBOUND, int key);
```

Without it, the error is at the `return` in the file that defines `table_find`, and `weavec fix` writes both places. A pointer that the struct only refers to needs nothing.

### Pointers to pointers

A function that is given the address of a pointer, or an array of pointers, can keep what it finds there. If a header declares it, it says that it does not, with `WEAVEC_BORROWED` after the inner `*`:

```c rejected
void skip_blanks(const char **at);                             /* scan.h */
int first(const char *line) {
  skip_blanks(&line);
  return *line;
}
```

```c accepted
void skip_blanks(const char *WEAVEC_BORROWED *at);             /* scan.h */
int first(const char *line) {
  skip_blanks(&line);
  return *line;
}
```

If the function stores another parameter there, that one is `WEAVEC_KEPT_BY`: `bool next_word(const char *WEAVEC_KEPT_BY(word) text, const char *WEAVEC_BORROWED *word)`.

An array of borrowed pointers can also be a member. A work list owns its array and none of the nodes in it:

```c accepted
struct node { struct node *left, *right; int value; };
struct queue {
  struct node *WEAVEC_BORROWED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  size_t cap, count;
};
bool push(struct queue *q, struct node *WEAVEC_KEPT_BY(q) n) {
  if (q->count == q->cap) {
    size_t cap = q->cap ? 2 * q->cap : 16;
    struct node **items = realloc(q->items, cap * sizeof *items);
    if (items == NULL)
      return false;
    q->items = items;
    q->cap = cap;
  }
  q->items[q->count++] = n;
  return true;
}
int sum(struct node *root) {
  struct queue q = {0};
  int total = 0;
  push(&q, root);
  while (q.count > 0) {
    struct node *n = q.items[--q.count];
    total += n->value;
    if (n->left)
      push(&q, n->left);
    if (n->right)
      push(&q, n->right);
  }
  free(q.items);
  return total;
}
```

A struct like that can be returned too, as a parser returns the slices of its text. The text is then `WEAVEC_LIFETIMEBOUND`.

### Functions given to a pointer

A call through a function pointer sees only the pointer's type. So the type has to say what the function does with its parameters: that it keeps one, or that it returns a pointer into one. Otherwise a caller could pass a local, and the pointer that was kept would outlive it.

```c rejected
struct slot { int *at; };
void slot_set(struct slot *s, int *WEAVEC_ESCAPES p) { s->at = p; }
struct ops { void (*set)(struct slot *s, int *p); };
const struct ops ops = {slot_set};
```

```c accepted
struct slot { int *at; };
void slot_set(struct slot *s, int *WEAVEC_ESCAPES p) { s->at = p; }
char *skip(char *p WEAVEC_LIFETIMEBOUND) { return *p == ' ' ? p + 1 : p; }
struct ops {
  void (*set)(struct slot *s, int *WEAVEC_ESCAPES p);
  char *(*skip)(char *p WEAVEC_LIFETIMEBOUND);
};
const struct ops ops = {slot_set, skip};
```

### The address of a local

A local is gone when its function returns, so its address is not returned. Return the value, let the caller pass the place to write it, or allocate it.

```c rejected
struct point { int x, y; };
struct point *make(int x, int y) {
  struct point p = {x, y};
  return &p;
}
```

```c accepted
struct point { int x, y; };
struct point make(int x, int y) {
  struct point p = {x, y};
  return p;
}
```

The compiler follows the address through variables, `?:` and calls. A pointer that may hold it on some path is an error too:

```c rejected
const char *label(int n) {
  char text[16];
  const char *result = "none";
  if (n > 0) {
    snprintf(text, sizeof text, "%d", n);
    result = text;
  }
  return result;
}
```

Where code that is not safe hides the address, the program stops at the `return` with `stack-escape`.

Nor does a function leave the address in its caller's struct, or in a global, when it returns. Put the old value back, on every path:

```c rejected
struct parser { const char *WEAVEC_BORROWED file; int errors; };
int parse_one(struct parser *p, int n) {
  char name[32];
  snprintf(name, sizeof name, "part-%d", n);
  p->file = name;
  return p->errors;
}
```

```c accepted
struct parser { const char *WEAVEC_BORROWED file; int errors; };
int parse_one(struct parser *p, int n) {
  char name[32];
  snprintf(name, sizeof name, "part-%d", n);
  const char *before = p->file;
  p->file = name;
  int errors = p->errors;
  p->file = before;
  return errors;
}
```

The same goes for a block that the function frees before it returns.

### Locals that a library keeps

The address of a local is not given to a library that keeps it, since the local is gone when the library uses it. Use a global, a static local or a heap block.

```c rejected
struct app { int events; };
WEAVEC_FOREIGN void lib_listen(void (*callback)(void *user),
                               void *WEAVEC_ESCAPES user);
void seen(void *user) { (void)user; }
void listen(void) {
  struct app app = {0};
  lib_listen(seen, &app);
}
```

```c accepted
struct app { int events; };
WEAVEC_FOREIGN void lib_listen(void (*callback)(void *user),
                               void *WEAVEC_ESCAPES user);
void seen(void *user) { (void)user; }
void listen(void) {
  static struct app app;
  lib_listen(seen, &app);
}
```

You can give the address to a function of your own that keeps it. The local is then placed in memory that only ever holds its type, and later uses of the pointer are checked.

**Fix:** `WEAVEC_ESCAPES`, or `WEAVEC_KEPT_BY` where that is all the function does, on every declaration (certain). The same in the type of a function pointer (likely). `WEAVEC_LIFETIMEBOUND` when every return gives the parameter (likely). `WEAVEC_BORROWED` on the field of a local struct in C, or on the member of a class of views: one that only holds plain values, or one whose objects are locals, as a guard's are (likely).

### In C++

Nothing that points into a local leaves the function: not a reference, not a view, not a lambda that captures by reference.

#### Returning a view of a local

Return something that owns its data, or take a view that the caller keeps alive.

```cpp rejected
std::string read_line(int n);
std::string_view first_word(int n) {
  std::string line = read_line(n);
  return std::string_view(line).substr(0, line.find(' '));
}
```

```cpp accepted
std::string read_line(int n);
std::string first_word(int n) {  // owns what it returns
  std::string line = read_line(n);
  return line.substr(0, line.find(' '));
}
// the caller keeps the line
std::string_view first_word_of(std::string_view line) {
  return line.substr(0, line.find(' '));
}
```

The same goes for a struct with a pointer in it, and for a `std::initializer_list`:

```cpp rejected
struct Span {
  const long *data;
  long size;
};
Span numbers() {
  long values[3] = {1, 2, 3};
  return Span{values, 3};
}
```

```cpp rejected
std::initializer_list<int> defaults() { return {1, 2, 3}; }
```

```cpp accepted
struct Span {
  const long *data;
  long size;
};
// the caller keeps the values
Span numbers(const std::vector<long> &values) {
  return Span{values.data(), static_cast<long>(values.size())};
}
std::vector<int> defaults() { return {1, 2, 3}; }
```

#### A function that keeps its parameter

A `std::function` has no place to say that what it calls keeps a parameter, so its callers could give it a local that is soon gone. Let the function keep a copy or an index, or take a function pointer whose type says `WEAVEC_ESCAPES`.

```cpp rejected
struct Sink { int written = 0; };
struct Log {
  std::vector<Sink *> sinks;
  void attach(Sink *WEAVEC_ESCAPES sink) { sinks.push_back(sink); }
};
void each(const std::function<void(Sink *)> &f);
void attach_all(Log &log) {
  each([&log](Sink *WEAVEC_ESCAPES sink) { log.attach(sink); });
}
```

```cpp accepted
struct Sink { int written = 0; };
struct Log {
  std::vector<std::shared_ptr<Sink>> sinks;
  void attach(std::shared_ptr<Sink> sink) { sinks.push_back(std::move(sink)); }
};
void each(const std::function<void(const std::shared_ptr<Sink> &)> &f);
void attach_all(Log &log) {
  each([&log](const std::shared_ptr<Sink> &sink) { log.attach(sink); });
}
```

#### A constructor that keeps the address of an argument

A caller may see no more of a class than `struct Impl;`, and a container makes its elements where nobody sees it. So a constructor says what it keeps. With `WEAVEC_LIFETIMEBOUND` after the name, the object is a borrow of what it was given: it does not outlive it. With `WEAVEC_ESCAPES` before the name, a caller's local lives in typed memory, as for any function that keeps a pointer. A constructor that says nothing keeps nothing. A class of references and views, whose members everybody sees, needs no mark.

```cpp rejected
struct Options { bool verbose = false; };
class Game {
public:
  explicit Game(const Options &options);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
struct Game::Impl { const Options *options; };
Game::Game(const Options &options) : impl_(std::make_unique<Impl>(&options)) {}
```

```cpp accepted
struct Options { bool verbose = false; };
class Game {
public:
  explicit Game(const Options &options WEAVEC_LIFETIMEBOUND);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
struct Game::Impl { const Options *options; };
Game::Game(const Options &options WEAVEC_LIFETIMEBOUND)
    : impl_(std::make_unique<Impl>(&options)) {}
```

#### A view beside what it points into

An object does not keep a view of its own part: the view still points into the old object after a move or a copy. Keep where the part is, and make the view when it is asked for. In a vector, keep an index. In a map, let the key own its text.

```cpp rejected
struct Parsed {
  std::string text;
  std::string_view first;
};
Parsed parse(std::string text) {
  Parsed p;
  p.text = std::move(text);
  p.first = std::string_view(p.text).substr(0, p.text.find(' '));
  return p;
}
```

```cpp accepted
struct Parsed {
  std::string text;
  std::size_t at = 0, size = 0;  // where the first word is
  std::string_view first() const {
    return std::string_view(text).substr(at, size);
  }
};
Parsed parse(std::string text) {
  Parsed p;
  p.text = std::move(text);
  p.size = std::min(p.text.find(' '), p.text.size());
  return p;
}
```

If the object is never copied or moved, it may keep views of its own parts: in a class that deletes its copy operations, whose functions change no part while a view points into it. `weavec fix` writes the two deleted operations, if that is all that is missing.

```cpp accepted
#include <deque>
#include <unordered_set>
class Names {
public:
  Names() = default;
  Names(const Names &) = delete;
  Names &operator=(const Names &) = delete;
  int id(std::string_view name) {
    if (const auto it = ids_.find(name); it != ids_.end())
      return it->second;
    names_.emplace_back(name);  // no element of a 'std::deque' moves
    const int id = static_cast<int>(ids_.size());
    ids_.emplace(names_.back(), id);
    return id;
  }
  void clear() {
    ids_.clear();  // first the views, then what they point into
    names_.clear();
  }
private:
  std::deque<std::string> names_;
  std::unordered_map<std::string_view, int> ids_;
};
```

An iterator into a list, a map or a set of the same object needs none of this, since an element stays where it is when the object moves. Only a copy, member by member, is rejected: it would keep iterators into the original.

```cpp rejected
#include <list>

class Recent {
  std::list<std::string> items_;
  std::unordered_map<std::string, std::list<std::string>::iterator> where_;
public:
  void add(const std::string &item) {
    items_.push_front(item);
    where_[item] = items_.begin();
  }
};
Recent copy(const Recent &from) { return from; }
```

```cpp accepted
#include <list>

class Recent {
  std::list<std::string> items_;
  std::unordered_map<std::string, std::list<std::string>::iterator> where_;
public:
  void add(const std::string &item) {
    items_.push_front(item);
    where_[item] = items_.begin();
  }
};
Recent one(const std::string &item) {
  Recent made;
  made.add(item);
  return made;  // moved
}
```

What the compiler looks for in a class that keeps views:

- The two members are private, the class has no friends, and the file has the body of each of its functions.
- The views are of `const` objects: a `std::string_view`, a `std::span<const T>`, a `const T *`, or a container or a struct of them. An iterator is not one, but that of a list, a map or a set may be kept.
- No function ends what a view points into. A `std::deque`, a list, a map and a set may grow, and so may a `std::vector` of `std::unique_ptr`, for a view of what the pointers own. A function that clears or replaces a part empties the views first (`ids_.clear()`, `rest_ = {}`).
- No function lets others change the part, or stores a view of it outside the object. It may return one.

```cpp rejected
#include <deque>
#include <unordered_set>
class Names {
public:
  Names() = default;
  Names(const Names &) = delete;
  Names &operator=(const Names &) = delete;
  void add(std::string_view name) {
    names_.emplace_back(name);  // moves the names that are there
    order_.push_back(names_.back());
  }
private:
  std::vector<std::string> names_;
  std::vector<std::string_view> order_;
};
```

#### Returning a borrow that the type does not show

Callers read what a result may borrow from its type. A `std::unique_ptr<Task>` does not say that the task inside refers to `count`, so mark the parameter.

```cpp rejected
struct Task {
  virtual void run() = 0;
  virtual ~Task() = default;
};
struct Count : Task {
  int &count;
  explicit Count(int &count) : count(count) {}
  void run() override { ++count; }
};
std::unique_ptr<Task> counting(int &count) {
  // 'std::unique_ptr<Task>' does not show it
  return std::make_unique<Count>(count);
}
```

```cpp accepted
struct Task {
  virtual void run() = 0;
  virtual ~Task() = default;
};
struct Count : Task {
  int &count;
  explicit Count(int &count) : count(count) {}
  void run() override { ++count; }
};
// callers see it
std::unique_ptr<Task> counting(int &count WEAVEC_LIFETIMEBOUND) {
  return std::make_unique<Count>(count);
}
```

A member function that makes the object from a part of its own, or from what its members refer to, says so of its object, with `WEAVEC_LIFETIMEBOUND` after its parameters:

```cpp accepted
struct Task {
  virtual void run() = 0;
  virtual ~Task() = default;
};
struct Count : Task {
  int &count;
  explicit Count(int &count) : count(count) {}
  void run() override { ++count; }
};
struct Counter {
  int &count;
  std::unique_ptr<Task> task() const WEAVEC_LIFETIMEBOUND {
    return std::make_unique<Count>(count);
  }
};
```

An object that is made to keep what it refers to for longer than one function is a [kept reference](#escape): mark the parameter `WEAVEC_ESCAPES`. Nothing has to be said of a reference to an object of a `WEAVEC_ALIASED` class that a container or a `std::unique_ptr` holds.

#### A class that hides what its members hold

Callers take an object of a class with a reference member to borrow the object that it was made with as a whole: they may still change what is in it. So a member that shows no borrow (a `std::function`, a `std::any`, an object of a class with virtual functions) may not hold more, unless the constructor says so with `WEAVEC_LIFETIMEBOUND`. `weavec fix` writes it.

```cpp rejected
struct Task {
  virtual void run() = 0;
  virtual ~Task() = default;
};
struct Print : Task {
  std::string_view text;
  explicit Print(std::string_view text) : text(text) {}
  void run() override {}
};
class Plan {
public:
  explicit Plan(const std::vector<std::string> &rows) : rows_(rows) {}
  void first() { task_ = std::make_unique<Print>(rows_[0]); }

private:
  const std::vector<std::string> &rows_;
  std::unique_ptr<Task> task_;
};
```

```cpp accepted
struct Task {
  virtual void run() = 0;
  virtual ~Task() = default;
};
struct Print : Task {
  std::string_view text;
  explicit Print(std::string_view text) : text(text) {}
  void run() override {}
};
class Plan {
public:
  // callers do not change 'rows' while the plan is used
  explicit Plan(const std::vector<std::string> &rows WEAVEC_LIFETIMEBOUND)
      : rows_(rows) {}
  void first() { task_ = std::make_unique<Print>(rows_[0]); }

private:
  const std::vector<std::string> &rows_;
  std::unique_ptr<Task> task_;
};
```

#### A member function that leaves a borrow in an argument

The same holds for what a member function is given: if its body is in another file, or it is virtual, callers read the types. A function that leaves a borrow of what its object refers to where no type shows it says `WEAVEC_ESCAPES` after its parameters. `weavec fix` writes this too.

```cpp accepted
struct Task {
  virtual void run() = 0;
  virtual ~Task() = default;
};
struct Print : Task {
  std::string_view text;
  explicit Print(std::string_view text) : text(text) {}
  void run() override {}
};
struct Batch { std::vector<std::unique_ptr<Task>> tasks; };
class Planner {
public:
  explicit Planner(const std::vector<std::string> &rows) : rows_(rows) {}
  virtual ~Planner() = default;
  // without WEAVEC_ESCAPES an error
  virtual void plan(Batch &batch) const WEAVEC_ESCAPES {
    for (const std::string &row : rows_)
      batch.tasks.push_back(std::make_unique<Print>(row));
  }

private:
  const std::vector<std::string> &rows_;
};
```

#### Keeping a callback out of a struct of options

A caller may give a function a struct with a callback that uses its locals, as long as the function only calls it. One that keeps the callback takes the struct by value: then its callers answer for what the callback uses.

```cpp rejected
struct Options {
  std::string title;
  std::function<void(int)> on_change;
};
class Widget {
public:
  virtual ~Widget() = default;
  virtual void configure(const Options &options) { options_ = options; }

private:
  Options options_;
};
```

```cpp accepted
struct Options {
  std::string title;
  std::function<void(int)> on_change;
};
class Widget {
public:
  virtual ~Widget() = default;
  virtual void configure(Options options) { options_ = std::move(options); }

private:
  Options options_;
};
```

#### Returning a view of a reference parameter

A result that is a view is of the views that the function was given, and of the object of a member function. A caller in another file takes it to be of nothing else, so that `config.get("name")` does not end with the string made from the literal. A function that returns a view of what a reference parameter names, and that has a view among its parameters too or is a member, says so:

```cpp rejected
std::string_view lookup(const std::map<int, std::string> &table, int key,
                        std::string_view otherwise) {
  auto found = table.find(key);
  if (found == table.end())
    return otherwise;
  return found->second;   // a caller takes the result to be of 'otherwise'
}
```

```cpp accepted
std::string_view lookup(const std::map<int, std::string> &table
                            WEAVEC_LIFETIMEBOUND,
                        int key,
                        std::string_view otherwise WEAVEC_LIFETIMEBOUND) {
  auto found = table.find(key);
  if (found == table.end())
    return otherwise;
  return found->second;
}
```

A `static` function, a lambda, a template and a function that is defined in its class or `inline` need nothing: every caller has the body, and reads there what the result is of.

#### Returning a reference into a global

A later call may change the global, so return a copy, unless the global is `const`.

```cpp rejected
thread_local std::vector<long> history;
// a later call may change 'history'
long &latest() { return history.back(); }
```

```cpp accepted
thread_local std::vector<long> history;
long latest() { return history.back(); }
```

#### A borrow of a `thread_local`

A `thread_local` ends with its thread. Another thread may still read what this one stored or returned, so return a copy. A function that takes no reference may return the object itself, as a reference that is not `const`: callers can tell from the type that it is the thread's own.

```cpp rejected
thread_local std::string buffer;
std::string_view text() { return buffer; }
```

```cpp accepted
thread_local std::string buffer;
std::string text() { return buffer; }
std::string &own() { return buffer; }
```

#### Lambdas that are kept or returned

A callable that outlives the function captures values and owners. It captures no reference, no pointer, no view and no `this`. (One in a local variable, or in a local container, may: they end with the function.)

```cpp rejected
std::function<std::size_t()> length_of(const std::string &text) {
  return [&text] { return text.size(); };
}
```

```cpp accepted
std::function<std::size_t()> length_of(const std::string &text) {
  return [text] { return text.size(); };  // owns its copy
}
```

```cpp rejected
struct Button {
  std::function<void()> on_click;
  void count_into(int &count) { on_click = [&count] { ++count; }; }
};
```

```cpp accepted
struct Button {
  std::function<void()> on_click;
  void count_into(std::shared_ptr<int> count) {
    on_click = [count] { ++*count; };
  }
};
```

#### Callables that capture `this`

A callable that captures `this` may be kept in a member of the same object: they end together. A copy of the object would hold a callable that uses the original, so the class must have no copies. `weavec fix` writes the two lines:

```cpp rejected
struct Panel {
  int clicks = 0;
  std::function<void()> on_click = [this] { ++clicks; };
};
```

```cpp accepted
struct Panel {
  Panel() = default;
  Panel(const Panel &) = delete;
  Panel &operator=(const Panel &) = delete;
  int clicks = 0;
  std::function<void()> on_click = [this] { ++clicks; };
};
```

It works for a `std::function`, a container of them, and a container of structs with one, as in a table of commands. Three things follow:

- Such a callable changes no member that keeps callables, since it would replace or destroy itself while it runs. Have it set a member that the object looks at after the call.
- A call of one changes the object, so a borrow into another member ends at the call.
- A copy of one stays in the object, or in a local that ends before it.

```cpp rejected
class Menu {
public:
  Menu() {
    items_.push_back([this] { items_.clear(); });  // destroys itself
  }
  Menu(const Menu &) = delete;
  Menu &operator=(const Menu &) = delete;
private:
  std::vector<std::function<void()>> items_;
};
```

```cpp accepted
class Menu {
public:
  Menu() {
    items_.push_back([this] { closed_ = true; });
  }
  Menu(const Menu &) = delete;
  Menu &operator=(const Menu &) = delete;
  void run() {
    for (const auto &item : items_)
      item();
    if (closed_)
      items_.clear();
  }
private:
  bool closed_ = false;
  std::vector<std::function<void()>> items_;
};
```

If objects of the class are copied or moved, let the callable take the object as an argument:

```cpp accepted
struct Dial {
  int turns = 0;
  std::function<void(Dial &)> on_turn = [](Dial &self) { ++self.turns; };
};
```

If the class derives from `std::enable_shared_from_this`, capture `[weak = weak_from_this()]` and lock it in the body.

#### Functions that keep a callable

Take the callable by value, which tells callers that you keep it. Take `const std::function<…> &` when you only call it.

```cpp rejected
struct Events {
  std::vector<std::function<void()>> handlers;
  void subscribe(const std::function<void()> &handler) {
    handlers.push_back(handler);
  }
};
```

Callers then pass one that captures nothing by reference:

```cpp rejected
struct Events {
  std::vector<std::function<void()>> handlers;
  void subscribe(std::function<void()> handler) {
    handlers.push_back(std::move(handler));
  }
};
void count_events(Events &events) {
  int count = 0;
  events.subscribe([&count] { ++count; });
}
```

```cpp accepted
struct Events {
  std::vector<std::function<void()>> handlers;
  void subscribe(std::function<void()> handler) {
    handlers.push_back(std::move(handler));
  }
};
void count_events(Events &events, std::shared_ptr<int> count) {
  events.subscribe([count] { ++*count; });  // captures by value
}
int count_here() {
  int count = 0;
  Events events;  // ends with 'count', so it may borrow it
  events.subscribe([&count] { ++count; });
  for (const auto &handler : events.handlers)
    handler();
  return count;
}
```

#### Functions that return what holds a callable

A factory, a combinator or a constructor puts the callable into what it returns. Take it by value there too. The caller then has to keep what the lambda captured for as long as it has the result:

```cpp accepted
struct Node {
  virtual ~Node() = default;
  virtual bool run() = 0;
};
std::unique_ptr<Node> leaf(std::function<bool()> action);
bool attack() {
  int shots = 0;
  auto shoot = leaf([&shots] { return ++shots > 2; });  // ends before 'shots'
  return shoot->run();
}
```

```cpp rejected
struct Node {
  virtual ~Node() = default;
  virtual bool run() = 0;
};
std::unique_ptr<Node> leaf(std::function<bool()> action);
std::unique_ptr<Node> attack() {
  int shots = 0;
  return leaf([&shots] { return ++shots > 2; });
}
```

The compiler reads the body of such a function if the file has it. If only a header declares it, callers take the callable to be in the result and nowhere else. A function that keeps it in another place too, such as a list of handlers, says so in the header: `std::function<void()> subscribe(std::function<void()> WEAVEC_ESCAPES handler);`. Without that, its definition is an error.

#### A member that points into its own object

It would still point into the old object after a move. Store an offset and a length.

```cpp rejected
struct Document {
  std::string buffer;
  std::string_view title;
  void index() { title = std::string_view(buffer).substr(0, 8); }
};
```

```cpp accepted
struct Document {
  std::string buffer;
  std::size_t title_length = 0;
  std::string_view title() const {
    return std::string_view(buffer).substr(0, title_length);
  }
};
```

#### Functions that keep an address

As in C, a function that keeps the address of what a parameter refers to says `WEAVEC_ESCAPES`. For `this`, write it after the parameter list. Handing the address to something else that keeps it, such as `push_back`, counts. So does an address inside the object, such as an element of a `std::array` or the characters of a `std::string`, and an address in a struct that you store.

```cpp rejected
struct Counter { long hits = 0; };
struct Registry {
  std::vector<Counter *> counters;
  void add(Counter &c) { counters.push_back(&c); }
};
```

```cpp accepted
struct Counter { long hits = 0; };
struct Registry {
  std::vector<Counter *> counters;
  void add(Counter &WEAVEC_ESCAPES c) { counters.push_back(&c); }
};
long count(Registry &registry) {
  Counter mine;  // kept: placed in memory of its own type
  registry.add(mine);
  return mine.hits;
}
```

```cpp rejected
struct Listener {
  Listener *self = nullptr;
  void enroll() { self = this; }
};
```

```cpp accepted
struct Listener {
  Listener *self = nullptr;
  void enroll() WEAVEC_ESCAPES { self = this; }
};
```

- A constructor that keeps the address of its own object says it too, and so does one that makes a member which is kept.
- A `WEAVEC_ALIASED` class needs no mark. Its pointers are kept by declaration.
- Temporaries, parameters taken by value and `thread_local` objects are never kept.

#### Views given to a virtual function

Who calls a virtual function does not see which class runs, so an override that keeps a view it is given has to say so. The function it overrides says it too, or the override stores a copy.

```cpp rejected
struct Observer {
  virtual ~Observer() = default;
  virtual void message(std::string_view text) = 0;
};
struct Last : Observer {
  void message(std::string_view text) override { last = text; }
  std::string_view last;
};
```

```cpp accepted
struct Observer {
  virtual ~Observer() = default;
  virtual void message(std::string_view text) = 0;
};
struct Last : Observer {
  void message(std::string_view text) override { last = text; }  // a copy
  std::string last;
};
void done(Observer &observer, int id) {
  observer.message("done: " + std::to_string(id));  // only lent
}
```

#### Functions that keep nothing of a view

A class with views in it may keep any view that a member function is given. If the caller does not see the body, say that the function does not:

```cpp rejected
#include <deque>
#include <unordered_set>
class Names {
  std::deque<std::string> text_;
  std::unordered_set<std::string_view> index_;
public:
  std::string_view intern(std::string_view name);
};
void add(Names &names, int id) { names.intern(std::to_string(id)); }
```

```cpp accepted
#include <deque>
#include <unordered_set>
class Names {
  std::deque<std::string> text_;
  std::unordered_set<std::string_view> index_;
public:
  std::string_view intern(std::string_view WEAVEC_BORROWED name);
};
void add(Names &names, int id) { names.intern(std::to_string(id)); }
```

The body of `intern` is checked for it. The annotation also says that the result points nowhere into `name`, so it stands on a reference too. Without it, a caller has to take the document below for one that views the options:

```cpp accepted
struct Options { std::string name; };
struct Document { std::string source; std::vector<std::string_view> lines; };
std::unique_ptr<Document> parse(std::string source, const Options &WEAVEC_BORROWED options);
std::size_t count() {
  const auto document = parse("two\nlines", Options{"plain"});
  return document->lines.size();  // the options are gone, and it needs none
}
```

A constructor may say it too, of what it only reads while it makes the object. A pool that forgets where its setup came from does not have to end before it:

```cpp accepted
struct Setup { std::string_view name; std::vector<int> sizes; };
class Pool {
  std::string name_;
  std::vector<int> sizes_;
public:
  explicit Pool(const Setup &WEAVEC_BORROWED setup)
      : name_(setup.name), sizes_(setup.sizes) {}
};
```

#### Functions that keep nothing of their object

A function that another file defines may leave a view of its object in what a parameter refers to. If it does not, say so after its parameter list:

```cpp rejected
struct Context { std::string_view WEAVEC_BORROWED at; };
struct Element {
  std::string name;
  void read(Context &c);
};
void one(Context &c) {
  Element e;
  e.read(c);
}
```

```cpp accepted
struct Context { std::string_view WEAVEC_BORROWED at; };
struct Element {
  std::string name;
  void read(Context &c) WEAVEC_BORROWED;
};
void one(Context &c) {
  Element e;
  e.read(c);
}
```

In a class that is `WEAVEC_ALIASED`, whose functions may also keep the object's address, it lets a caller use a temporary or a local. On a parameter it says the same of the object that the function is given:

```cpp accepted
class WEAVEC_ALIASED Node {
public:
  virtual ~Node() = default;
  virtual std::unique_ptr<Node> clone() const WEAVEC_BORROWED = 0;
  void insert(const Node &WEAVEC_BORROWED add);
};
class WEAVEC_ALIASED Leaf : public Node {
public:
  std::unique_ptr<Node> clone() const override { return std::make_unique<Leaf>(); }
};
void grow(Node &parent) { parent.insert(Leaf()); }
```

The bodies are checked for it.

A view that such a function returns by value is not of the object either. A parser keeps the current token of a lexer that another file defines, and the token's text is of the source, which both only view:

```cpp rejected
struct Token { std::string_view text; };
class Lexer {
public:
  explicit Lexer(std::string_view source) : source_(source) {}
  Token next(); // lexer.cpp
private:
  std::string_view source_;
  std::vector<std::string> errors_;
};
class Parser {
public:
  explicit Parser(std::string_view source) : lexer_(source) {}
  void bump() { token_ = lexer_.next(); }
private:
  Lexer lexer_;
  Token token_;
};
```

```cpp accepted
struct Token { std::string_view text; };
class Lexer {
public:
  explicit Lexer(std::string_view source) : source_(source) {}
  Token next() WEAVEC_BORROWED; // lexer.cpp
private:
  std::string_view source_;
  std::vector<std::string> errors_;
};
class Parser {
public:
  explicit Parser(std::string_view source) : lexer_(source) {}
  void bump() { token_ = lexer_.next(); }
private:
  Lexer lexer_;
  Token token_;
};
```

#### A class that hides its implementation

A header with `struct Impl;` does not show what `Impl` holds. If a function stores a view there, its parameter says `WEAVEC_ESCAPES`, and callers then see that the object points into what they gave it:

```cpp accepted
class Index {
public:
  Index();
  ~Index();
  void add(std::string_view WEAVEC_ESCAPES name);  // keeps the view
  bool has(std::string_view name) const;
private:
  struct Impl;  // defined in index.cpp
  std::unique_ptr<Impl> impl_;
};
bool known(const std::string &name) {
  Index index;
  index.add(name);
  return index.has(name);
}
```

```cpp rejected stale-borrow
class Index {
public:
  Index();
  ~Index();
  void add(std::string_view WEAVEC_ESCAPES name);
  bool has(std::string_view name) const;
private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
bool known(int id) {
  Index index;
  index.add(std::to_string(id));
  return index.has("1");  // points into a string that is gone
}
```

Without the annotation, the file that defines `add` has the error.

#### Pointers into storage that changes type

The contents of a `std::variant` change type in place, and so do the bytes of a `std::string` when it grows. A member does not keep a raw pointer into either. Keep a way to find it again. An object of a `WEAVEC_ALIASED` class is not held in a `std::variant` or a `std::any` for the same reason: hold a `std::unique_ptr` to it there.

```cpp rejected
#include <string>
#include <variant>
struct Holder {
  std::string *name = nullptr;
  void keep(std::variant<std::string, int> &v) {
    name = &std::get<std::string>(v);
  }
};
```

```cpp accepted
#include <string>
#include <variant>
#include <vector>
struct Holder {
  const std::vector<std::variant<std::string, int>> *values = nullptr;
  std::size_t index = 0;  // the key, looked up when it is used
  const std::string *name() const {
    return std::get_if<std::string>(&(*values)[index]);
  }
};
```

#### Temporaries that the library makes

`std::make_unique`, `emplace_back` and the like make a temporary where the constructor takes a reference to another type than the one they are given. It is gone when the call returns. Let the class keep a copy, or give it an object that stays.

```cpp rejected
class Label {
  const std::string &text_;
public:
  explicit Label(const std::string &text) : text_(text) {}
  std::size_t size() const { return text_.size(); }
};
std::size_t measure() {
  const auto label = std::make_unique<Label>("a text");  // a std::string
  return label->size();
}
```

```cpp accepted
class Label {
  std::string text_;
public:
  explicit Label(std::string text) : text_(std::move(text)) {}
  std::size_t size() const { return text_.size(); }
};
std::size_t measure() {
  const auto label = std::make_unique<Label>("a text");
  return label->size();
}
```

#### Factories that pass their arguments on

A template that stores what it makes keeps what the constructor keeps of the arguments. It says so on its pack, and its callers are then checked.

```cpp rejected
struct Part {
  virtual ~Part() = default;
};
class Bus {
  std::vector<std::unique_ptr<Part>> parts_;
public:
  template <class Kind, class... Given> void attach(Given &&...given) {
    parts_.push_back(std::make_unique<Kind>(std::forward<Given>(given)...));
  }
};
struct Text : Part {
  std::string &out;
  explicit Text(std::string &out) : out(out) {}
};
void connect(Bus &bus, std::string &WEAVEC_ESCAPES out) {
  bus.attach<Text>(out);
}
```

```cpp accepted
struct Part {
  virtual ~Part() = default;
};
class Bus {
  std::vector<std::unique_ptr<Part>> parts_;
public:
  template <class Kind, class... Given>
  void attach(Given &&WEAVEC_ESCAPES ...given) {
    parts_.push_back(std::make_unique<Kind>(std::forward<Given>(given)...));
  }
};
struct Text : Part {
  std::string &out;
  explicit Text(std::string &out) : out(out) {}
};
void connect(Bus &bus, std::string &WEAVEC_ESCAPES out) {
  bus.attach<Text>(out);
}
```

#### Borrows of a locked member

Another thread may change the member as soon as the lock is released, so return a copy.

```cpp rejected
class Rows {
  std::mutex mu_;
  std::vector<std::string> rows_;
public:
  const std::string &first() {
    const std::lock_guard lock(mu_);
    return rows_.front();
  }
};
```

```cpp accepted
class Rows {
  std::mutex mu_;
  std::vector<std::string> rows_;
public:
  std::string first() {
    const std::lock_guard lock(mu_);
    return rows_.front();  // a copy leaves the lock
  }
};
```

#### Detached threads

A detached thread owns everything that it uses.

```cpp rejected
void report(const std::string &message) {
  std::string copy = message;
  std::thread t([&copy] { (void)copy.size(); });
  t.detach();
}
```

```cpp accepted
void report(const std::string &message) {
  std::thread t([copy = message] { (void)copy.size(); });
  t.detach();
}
```

#### A thread that uses its own object

Declare the thread as the last member. Members are destroyed in reverse order, so the thread is then joined before the others go away. The class also has to be shareable ([`thread-share`](#thread-share)), not copyable or movable, and `final` if it has virtual functions.

```cpp rejected
class Worker final {
  std::mutex mu_;
  std::jthread thread_;
  std::vector<std::string> names_;  // destroyed before the thread is joined
public:
  Worker() : thread_([this] { add(); }) {}
  Worker(const Worker &) = delete;
  Worker &operator=(const Worker &) = delete;
  void add() {
    const std::lock_guard lock(mu_);
    names_.push_back("x");
  }
};
```

```cpp accepted
class Worker final {
  std::mutex mu_;
  std::vector<std::string> names_;
  std::jthread thread_;  // last: started last, joined first
public:
  Worker() : thread_([this] { add(); }) {}
  Worker(const Worker &) = delete;
  Worker &operator=(const Worker &) = delete;
  void add() {
    const std::lock_guard lock(mu_);
    names_.push_back("x");
  }
};
```

A coroutine uses what it was given until it ends, and the task that it returns is a view of all of it. A `return` of the task leaves the locals behind:

```cpp rejected
#include <weavec/task.h>
weavec::task<std::string> fetch(std::string_view url);
weavec::task<std::string> front() {
  const std::string url = "/index";
  return fetch(url);
}
```

```cpp accepted
#include <weavec/task.h>
weavec::task<std::string> fetch(std::string_view url);
weavec::task<std::string> front() {
  const std::string url = "/index";
  co_return co_await fetch(url);  // `url` stays until it is done
}
```

One that nothing waits for owns what it uses, and so does one that is kept in an object of another class:

```cpp rejected
#include <weavec/task.h>
weavec::task<void> log(const std::string &line);
void note(const std::string &line) { weavec::spawn(log(line)); }
```

```cpp accepted
#include <weavec/task.h>
weavec::task<void> log(std::string line);
void note(const std::string &line) { weavec::spawn(log(line)); }
```

Design: [RFC 0044](/rfcs/0044-safe-cxx/), [RFC 0048](/rfcs/0048-safe-code-without-the-shadow/), [RFC 0052](/rfcs/0052-what-a-call-may-reach/), [RFC 0053](/rfcs/0053-callables-and-containers-by-their-loans/) and [RFC 0073](/rfcs/0073-coroutines/).

## call-args

An argument reaches at least as far as the parameter says it does.

A pointer with no declared bound has its bound found when the call runs, and compared with what the parameter asks for. So `memcpy(out, in, n)` compiles, and stops if `n` is more than either block holds.

That includes a `void *` whose bytes a library call reads, clears, or writes where a function has just returned it, as in `strcpy(xmalloc(n), s)`. A `void *` parameter or member that the call writes through needs its size declared, because the bytes could land on a pointer:

```c rejected
void put(void *to, const char *from, size_t n) { memcpy(to, from, n); }
```

```c accepted
void put(void *WEAVEC_SIZED_BY(n) to, const char *from, size_t n) {
  memcpy(to, from, n);
}
```

With declared bounds only, under `-fweavec-safe-bounds=declared`, both sides need an annotation:

```c rejected declared
int sum(const int *WEAVEC_COUNTED_BY(n) v, size_t n);
int one(const int *p) { return sum(p, 4); }
```

```c accepted
int sum(const int *WEAVEC_COUNTED_BY(n) v, size_t n);
int four(const int *WEAVEC_COUNTED_BY(4) p) { return sum(p, 4); }
```

```c rejected declared
void copy(char *out, const char *in, size_t n) { memcpy(out, in, n); }
```

```c accepted
void copy(char *WEAVEC_COUNTED_BY(n) out,
          const char *WEAVEC_COUNTED_BY(n) in, size_t n) {
  memcpy(out, in, n);
}
```

### More bytes than the object has

This is an error in every build when the compiler can see the object:

```c rejected
void clear(void) {
  int one = 0;
  memset(&one, 0, 8);
}
```

```c accepted
void clear(void) {
  int one = 0;
  memset(&one, 0, sizeof one);
}
```

### Callbacks for a library

If a library's callback type declares a bound, the function you pass declares the same one. The library calls it with memory that WeaveC knows nothing about, so the declaration is all there is to go by.

```c rejected
typedef void (*on_data)(void *user, const char *WEAVEC_COUNTED_BY(n) data,
                        size_t n);
WEAVEC_FOREIGN void lib_listen(on_data callback, void *user);
void seen(void *user, const char *data, size_t n) {
  (void)user;
  (void)data;
  (void)n;
}
void listen(void) { lib_listen(seen, NULL); }
```

```c accepted
typedef void (*on_data)(void *user, const char *WEAVEC_COUNTED_BY(n) data,
                        size_t n);
WEAVEC_FOREIGN void lib_listen(on_data callback, void *user);
void seen(void *user, const char *WEAVEC_COUNTED_BY(n) data, size_t n) {
  (void)user;
  (void)data;
  (void)n;
}
void listen(void) { lib_listen(seen, NULL); }
```

**Fix:** the argument's bound, on its declaration. For a callback, the bound that the library's type declares (certain).

### In C++

The same, and it also covers the standard library's functions that take a pointer and a count, such as `std::span(p, n)`, `std::string_view(p, n)` and `s.append(p, n)`. A view made from a pointer is checked once, where it is made.

```cpp rejected declared
std::string_view view(const char *p, std::size_t n) {
  return std::string_view(p, n);
}
```

```cpp accepted
std::string_view view(const char *WEAVEC_COUNTED_BY(n) p, std::size_t n) {
  return std::string_view(p, n);
}
```

#### A position in the same container

A member function that takes an iterator takes one into its own container:

```cpp rejected
void drop_first(std::vector<int> &done, std::vector<int> &queue) {
  done.erase(queue.begin());
}
```

```cpp accepted
void drop_first(std::vector<int> &queue) { queue.erase(queue.begin()); }
```

#### Returning a position

A pointer that you compute and return stays with its object, or stops with `bounds-conversion` when it runs. To a number or a character, it may also be the object's end. To a struct it has to point to one, so declare an end `WEAVEC_COUNTED_BY(0)`. With declared bounds only, every end is declared.

```cpp rejected declared
class Buffer {
  const char *WEAVEC_COUNTED_BY(size_) data_ = nullptr;
  std::size_t size_ = 0;
public:
  const char *end() const { return data_ + size_; }
};
```

```cpp accepted
class Buffer {
  const char *WEAVEC_COUNTED_BY(size_) data_ = nullptr;
  std::size_t size_ = 0;
public:
  const char *WEAVEC_COUNTED_BY(0) end() const { return data_ + size_; }
  const char *at(std::size_t i) const { return &data_[i]; }
};
```

Design: [RFC 0056](/rfcs/0056-bounds-without-declarations/), [RFC 0048](/rfcs/0048-safe-code-without-the-shadow/) and [RFC 0050](/rfcs/0050-checked-once/).

## variadic

A safe function does not read variadic arguments. Nothing tells it how many there are, or their types. So Safe C calls a variadic function that the file defines only if a `format` attribute describes its arguments.

```c rejected
int total(int count, ...) { return count; }
int call(void) { return total(2, 1, 2); }
```

```c accepted
int total(const int *WEAVEC_COUNTED_BY(count) values, int count) {
  int sum = 0;
  for (int i = 0; i < count; i++)
    sum += values[i];
  return sum;
}
int call(void) {
  const int values[] = {1, 2};
  return total(values, 2);
}
```

### Passing them on

A function that formats a message may pass its arguments on, if a `format` attribute says that they are read by its own format. Then the compiler checks the arguments of each call, and the program checks the strings among them.

```c accepted
#include <stdarg.h>
__attribute__((format(printf, 1, 2)))
void message(const char *WEAVEC_NULL_TERMINATED format, ...) {
  va_list args;
  va_start(args, format);
  vfprintf(stderr, format, args);
  va_end(args);
}
void done(int files) { message("%d files\n", files); }
```

Without the attribute, nothing compares the format with what a caller gives:

```c rejected
#include <stdarg.h>
void message(const char *WEAVEC_NULL_TERMINATED format, ...) {
  va_list args;
  va_start(args, format);
  vfprintf(stderr, format, args);
  va_end(args);
}
```

`weavec fix` writes it. If your function has a format but no `...`, GCC does not accept the attribute, so choose: pass a string literal to `printf` instead, or keep to Clang and add the attribute.

Pass the list to a `v` function of `<stdio.h>`, or to your own function with `format(printf, 1, 0)`. Such a call uses the list up. To format twice, copy it with `va_copy` before the first use. End each list with `va_end` on every path.

```c rejected
#include <stdarg.h>
__attribute__((format(printf, 1, 2)))
void twice(const char *WEAVEC_NULL_TERMINATED format, ...) {
  va_list args;
  va_start(args, format);
  vfprintf(stderr, format, args);
  vfprintf(stdout, format, args);
  va_end(args);
}
```

### Calling someone else's

You can call a variadic function that is defined elsewhere, such as `printf` or `open`, if one of these holds:

- it has a `format` attribute, so that its arguments can be checked;
- none of the variadic arguments is a pointer, or holds one.

If you get this error for a function of your own, the note writes the attribute out where the call shows it, and `weavec fix` adds it to the declaration.

```c rejected
int report(int level, const char *WEAVEC_NULL_TERMINATED text, ...);
int call(const char *WEAVEC_NULL_TERMINATED name) {
  return report(2, "%s", name);
}
```

```c accepted
int total(int count, ...);
int report(int level, const char *WEAVEC_NULL_TERMINATED text, ...)
    __attribute__((format(printf, 2, 3)));
int call(const char *WEAVEC_NULL_TERMINATED name) {
  return total(2, 1, 2) + report(2, "%s", name);
}
```

If a system header or a contract declares the function, the error is [`foreign-call`](#foreign-call).

### In C++

A safe function may call a variadic function, and pass its own arguments on as above, but it does not read them. Use a parameter pack, a `std::initializer_list` or a `std::span`.

```cpp rejected
int sum(int count, ...) {
  va_list arguments;
  va_start(arguments, count);
  int total = 0;
  for (int i = 0; i < count; ++i)
    total += va_arg(arguments, int);
  va_end(arguments);
  return total;
}
```

```cpp accepted
template <typename... T> int sum(T... values) { return (0 + ... + values); }
int sum_of(std::initializer_list<int> values) {
  int total = 0;
  for (int value : values)
    total += value;
  return total;
}
```

## no-asm

A safe function has no inline assembly, `setjmp`, `longjmp`, `__builtin_frame_address` or computed `goto`. The compiler cannot see what they do to memory or to the stack.

```c rejected
int cycles(void) {
  int r;
  __asm__("mov %0, #1" : "=r"(r));
  return r;
}
```

Move it into a small `WEAVEC_GUARDED` helper. An empty barrier, `asm volatile("" ::: "memory")`, is allowed.

### In C++

The same, but the empty barrier is rejected too. `std::atomic_signal_fence` takes its place.

```cpp rejected
int pause() {
  __asm__("nop");
  return 0;
}
```

## assumed

A safe function makes no promises to the optimizer that nobody checks. If the promise is wrong, the optimizer removes the very checks that would have caught it.

```c rejected
long sum2(long *restrict a, long *restrict b) { return *a + *b; }
```

```c accepted
long sum2(long *a, long *b) { return *a + *b; }
```

These are rejected:

- `[[assume(e)]]`, `__builtin_assume` and its relatives;
- `restrict`, and `static` in an array parameter such as `int a[static 4]`;
- the attributes `pure`, `const`, `malloc`, `returns_nonnull`, `nonnull`, `alloc_size`, `alloc_align` and `assume_aligned`;
- `#pragma clang loop vectorize(assume_safety)`, and the same for `interleave`;
- `#pragma clang diagnostic ignored` for `-Wformat`, `-Wformat-nonliteral` or `-Wunsequenced`, around a call with a format string or an assignment. These warnings are errors of safe code.

An attribute counts on a function that you call too, if your own files declare it. The three about allocations are the exception, since a project's own allocator needs them.

Hints stay: `[[likely]]`, `__builtin_expect`, `[[nodiscard]]` and `noexcept`.

To state something that has to hold, write `if (!(e)) __builtin_unreachable();`. In a safe function, reaching it stops the program ([`defined`](#defined)).

**Fix:** deletes the promise (certain).

### In C++

The same. The checked form is `if (!(e)) std::unreachable();`.

```cpp rejected
long at(const std::array<long, 8> &cells, std::size_t i) {
  [[assume(i < 8)]];
  return cells[i];
}
```

```cpp accepted
long at(const std::array<long, 8> &cells, std::size_t i) {
  return cells[i];
}
```

Design: [RFC 0051](/rfcs/0051-nothing-undefined/).

## signal-handler

A safe function registers a signal handler only if the handler does what a handler may. It can run between any two instructions of the program, when anything may be half changed.

```c rejected
int stops;
void on_stop(int signal) { (void)signal; stops++; }
void watch(void) { signal(SIGINT, on_stop); }
```

Let the handler set a global `volatile sig_atomic_t`, or an atomic integer, and let the program's loop read it. The handler is defined in the same file.

```c accepted
volatile sig_atomic_t stops;
void on_stop(int signal) { (void)signal; stops = 1; }
void watch(void) { signal(SIGINT, on_stop); }
```

With `sigaction`, fill in a local `struct sigaction` and pass its address.

```c accepted
volatile sig_atomic_t stops;
void on_stop(int signal) { stops = signal; }
void watch(void) {
  struct sigaction action = {.sa_handler = on_stop};
  sigemptyset(&action.sa_mask);
  sigaction(SIGTERM, &action, NULL);
}
```

A handler may also use its own local variables, `errno`, what the system gave it (`info->si_pid`), functions of the same file that do no more than this, and the functions that POSIX lets a handler call, such as `write`, `_exit`, `waitpid`, `kill` and `signal`. So these work too: a second Ctrl-C that ends the program, a byte written to a pipe that wakes the loop, and children reaped as they end.

```c accepted
#include <errno.h>
#include <unistd.h>
static volatile sig_atomic_t stops, wake;
static void on_stop(int number) {
  if (++stops > 1)
    _exit(130);
  const int saved = errno;
  const char byte = (char)number;
  (void)!write(wake, &byte, 1);
  errno = saved;
}
int watch(int pipe_end) {
  wake = pipe_end;
  return signal(SIGINT, on_stop) == SIG_ERR ? -1 : 0;
}
```

The error's note names the first thing in the handler that is more than that. Do the rest in the loop that reads the flag. Or block the signal, and wait for it with `sigwait` on a thread. Or register the handler in a `WEAVEC_GUARDED` function. That is also where a handler for the signal of a fault goes, such as `SIGSEGV`: the runtime already reports what the program did wrong.

Ignoring a signal, or restoring its default, registers no code and is allowed:

```c accepted
void quiet(void) { signal(SIGPIPE, SIG_IGN); }
```

### In C++

The same. The handler may set a `std::atomic`.

```cpp accepted
std::atomic<int> stops{0};
void onStop(int) { stops.fetch_add(1); }
void watch() { std::signal(SIGINT, onStop); }
```

```cpp rejected
void onStop(int) { std::puts("stopped"); }
void watch() { std::signal(SIGINT, onStop); }
```

## unsafe-block

A safe function contains no `WEAVEC_UNSAFE` block. Put the exception in a function of its own, where a reader and the audit can see it.

```c rejected
int peek(int *p) {
  WEAVEC_UNSAFE { return p[1]; }
}
```

```c accepted
WEAVEC_UNSAFE static int next(int *p) { return p[1]; }
int peek(int *p) { return next(p); }
```

### In C++

The same.

```cpp rejected
int peek(const std::vector<int> &v) {
  WEAVEC_UNSAFE { return v[1]; }
}
```

## bad-annotation

An annotation has to make sense where it is.

A bound names a parameter, or a field beside it, that holds an integer. It can also be a constant.

```c rejected
int sum(const int *WEAVEC_COUNTED_BY(count) v, size_t n);
```

```c accepted
int sum(const int *WEAVEC_COUNTED_BY(n) v, size_t n);
```

An annotation that `<weavec.h>` does not have is an error too, which says the one that was meant. So is one in a file that does not include the header:

```c rejected
size_t length(const char *WEAVEC_CSTR s);
```

```c accepted
size_t length(const char *WEAVEC_NULL_TERMINATED s);
```

Every declaration of a function gives it the same bounds.

`WEAVEC_OWNED_IF` compares the function's result with zero, and is for a parameter or for what one points to, a block or a struct:

```c rejected
int list_add(struct item *WEAVEC_OWNED_IF(return == 7) it);
```

```c accepted
int list_add(struct item *WEAVEC_OWNED_IF(return == 0) it);
```

It is written after the `*` of what it is about. After the parameter list it would say nothing:

```c rejected
int item_new(struct item **out) WEAVEC_OWNED_IF(return == 0);
```

```c accepted
int item_new(struct item *WEAVEC_OWNED_IF(return == 0) *out);
```

The same goes for every annotation of a pointer. The error has the change, and `weavec fix` makes it:

```c rejected
void item_take(WEAVEC_OWNED struct item *it);
```

```c accepted
void item_take(struct item *WEAVEC_OWNED it);
```

`WEAVEC_LIFETIMEBOUND` is the one that goes after the name of a parameter, the one that the result points into: `const char *name_of(const struct item *it WEAVEC_LIFETIMEBOUND);`.

### Tagged unions

`WEAVEC_TAGGED_BY` names an integer or enumeration field of the same struct. Every member that holds a pointer has a `WEAVEC_WHEN`. Two members may share a value only if they have the same type, or hold no pointer ([`union-pointer`](#union-pointer)).

### Contracts

`WEAVEC_FOREIGN` goes on the declaration of a function or global that WeaveC did not compile ([`foreign-call`](#foreign-call)). It does not go on a definition, on a member function, or on a function of the C library, whose contracts come with WeaveC.

```c rejected
WEAVEC_FOREIGN char *getenv(const char *WEAVEC_NULL_TERMINATED name);
```

A count read through a pointer, `*n`, is for the parameters of a contract:

```c rejected
int fill(char *WEAVEC_COUNTED_BY(*n) out, size_t *n) {
  return out != NULL && n != NULL;
}
```

`WEAVEC_FOREIGN_FIELD` annotates a pointer member that has no annotation of its own. A struct that you give to foreign code bounds its members with a count, and not with `WEAVEC_ENDED_BY`.

**Fix:** what one declaration says, written on the other (certain).

### In C++

`WEAVEC_OWNED` and `WEAVEC_DROPS` are for C. In C++, use a `std::unique_ptr` or a container.

```cpp rejected
void take(int *WEAVEC_OWNED p) { (void)p; }
```

```cpp accepted
std::unique_ptr<int> take(std::unique_ptr<int> p) { return p; }
```

`WEAVEC_SENDS` goes after the type of a parameter such as a `std::function` ([`thread-send`](#thread-send)):

```cpp rejected
void schedule(int WEAVEC_SENDS delay) { (void)delay; }
```

An override gives the same bounds as the function that it overrides:

```cpp rejected
struct Reader {
  virtual ~Reader() = default;
  virtual std::size_t read(char *WEAVEC_COUNTED_BY(n) to,
                           std::size_t n) = 0;
};
struct Zeros : Reader {
  std::size_t read(char *to, std::size_t n) override { (void)to; return n; }
};
```

`WEAVEC_ALIASED` goes after `class` or `struct` ([`owner-path`](#owner-path)).

## counted-pair

A pointer field and its count change together, in two statements next to each other. Otherwise there is a moment when the count is wrong.

```c rejected
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data;
  size_t len, cap;
};
void shrink(struct vec *v, size_t cap) { v->cap = cap; }
```

```c accepted
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data;
  size_t len, cap;
};
int grow(struct vec *v) {
  size_t cap = v->cap ? 2 * v->cap : 8;
  int *d = realloc(v->data, cap * sizeof *d);
  if (d == NULL)
    return -1;
  v->data = d;
  v->cap = cap;
  return 0;
}
```

Allocate into a local first and test it. Then assign the pointer and its count, in either order. Only assignments of numbers to something else may stand in between, such as `v->len = 0;`, if they call nothing and use neither of the two.

A new struct is all zeros, so its count can be set once at any point in the block that makes it. The test can stay where it belongs:

```c accepted
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data;
  size_t len, cap;
};
struct vec *WEAVEC_OWNED vec_new(size_t cap) {
  struct vec *v = malloc(sizeof *v);
  if (v == NULL)
    return NULL;
  v->data = calloc(cap, sizeof *v->data);
  if (v->data == NULL) {
    free(v);
    return NULL;
  }
  v->cap = cap;
  return v;
}
```

The same holds for a struct that the function was given, after `*v = (struct vec){0};`. Set the count before you use the block. Until then it is 0, and nothing may be read or written:

```c rejected
struct text {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) at;
  size_t len;
};
struct text *WEAVEC_OWNED text_new(const char *WEAVEC_COUNTED_BY(n) from, size_t n) {
  struct text *t = malloc(sizeof *t);
  if (t == NULL)
    return NULL;
  t->at = malloc(n);
  if (t->at == NULL) {
    free(t);
    return NULL;
  }
  memcpy(t->at, from, n);
  t->len = n;
  return t;
}
```

Move `t->len = n;` above the `memcpy`.

A count can change alone by a step, as in `n++`, `n -= k` or `n = 0`. That is checked when it runs.

### In C++

The same, in member functions and in the constructor's list.

```cpp rejected
class Slice {
public:
  void resize(std::size_t n) { size_ = n; }
private:
  const char *WEAVEC_COUNTED_BY(size_) data_ = nullptr;
  std::size_t size_ = 0;
};
```

```cpp accepted
class Slice {
public:
  Slice(const char *WEAVEC_COUNTED_BY(n) WEAVEC_ESCAPES data, std::size_t n)
      : data_(data), size_(n) {}
  void remove_prefix(std::size_t n) {
    data_ += n;
    size_ -= n;
  }
private:
  const char *WEAVEC_COUNTED_BY(size_) data_ = nullptr;
  std::size_t size_ = 0;
};
```

## string-index

A string ends at its zero byte. You can index it and move through it as you like: its bound is found when the function runs, and an access past the end of its object stops the program.

```c accepted
char at(const char *WEAVEC_NULL_TERMINATED s, size_t i) { return s[i]; }

const char *WEAVEC_NULL_TERMINATED skip(const char *WEAVEC_NULL_TERMINATED s WEAVEC_LIFETIMEBOUND) {
  s += strspn(s, " ");
  return s;
}
```

After `size_t n = strlen(s);` nothing has to be found: `s` has that length until you change it, and so does a pointer you step from it, such as `const char *end = s + n;`. A step to where a library call stopped in the same string, such as `s += strcspn(s, ",")`, needs nothing either.

It is an error in two places. Under `-fweavec-safe-bounds=declared` no bound is found, so an index needs one of those. And in C++, a pointer that `c_str()` returned points inside the library's object, where no bound is found: index the `std::string` or make a `std::string_view`.

```cpp rejected
#include <string>
char last(const std::string &s) {
  const char *p = s.c_str();
  return p[s.size() - 1];
}
```

```cpp accepted
#include <string>
char last(const std::string &s) { return s.back(); }
```

## string-write

A string is read-only in safe code. If you overwrite its zero byte, everyone who reads it runs past the end. A pointer you write through is a buffer: leave the annotation out, and its bound is found when the function runs, or declare its count.

```c rejected
void trim(char *WEAVEC_NULL_TERMINATED s) { s[0] = 0; }
```

```c accepted
void cut(char *s) { s[0] = 0; }

void trim(char *WEAVEC_COUNTED_BY(cap) s, size_t cap) {
  if (cap > 0)
    s[0] = 0;
}
```

This includes passing a string to a function that may write it, unless the function takes the string over (`free`, or a parameter declared `void *WEAVEC_OWNED`).

### In C++

The same. The `data()` of a `std::string` is counted, so you can write through it.

## field-address

The address of a pointer field is stored in memory, or is an argument, only where a declaration says of the pointer what the field's does. The address of a field with a count does not leave at all. Through it, someone could change the pointer without its count, or without its owner knowing.

```c rejected
struct text { char *WEAVEC_COUNTED_BY(size) bytes; size_t size; };
struct editor { char **current; };
void edit(struct editor *e, struct text *WEAVEC_ESCAPES t) { e->current = &t->bytes; }
```

Pass the struct that holds the field. Or read the field into a local, pass that, and assign the field afterwards.

A queue may keep the address of its last link. `tail` points to an owner, and says so:

```c accepted
struct job { int id; struct job *WEAVEC_OWNED next; };
struct queue { struct job *WEAVEC_OWNED head; struct job *WEAVEC_OWNED *tail; };
void init(struct queue *WEAVEC_ESCAPES q) {
  q->head = NULL;
  q->tail = &q->head;
}
void push(struct queue *q, struct job *WEAVEC_OWNED job) {
  job->next = NULL;
  *q->tail = job;         // the program checks that the last link was null
  q->tail = &job->next;
}
```

A field without a count can be passed for a call to fill in, if the parameter is declared as the field is:

```c accepted
struct entry { const char *error; int size; };
static int parse(const char *WEAVEC_NULL_TERMINATED text, const char **error) {
  *error = *text == '-' ? "negative" : NULL;
  return atoi(text);
}
void fill(struct entry *e, const char *WEAVEC_NULL_TERMINATED text) {
  e->size = parse(text, &e->error);
}
```

So can an owner, for a function that takes what is there and puts another block in its place:

```c accepted
struct node { struct node *WEAVEC_OWNED next; };
struct list { struct node *WEAVEC_OWNED head; };
static void push(struct node *WEAVEC_OWNED *head, struct node *WEAVEC_OWNED n) {
  n->next = *head;
  *head = n;
}
void add(struct list *l, struct node *WEAVEC_OWNED n) { push(&l->head, n); }
```

A function may return the address of an owner, as a lookup in a hash table does with the link that it found. Its caller then releases or replaces what is there. A declaration in a header says `WEAVEC_LIFETIMEBOUND` after the name of the parameter that the result points into:

```c accepted
struct node { int key; struct node *WEAVEC_OWNED next; };
struct list { struct node *WEAVEC_OWNED head; };
struct node *WEAVEC_OWNED *find(struct list *l WEAVEC_LIFETIMEBOUND, int key) {
  struct node *WEAVEC_OWNED *link = &l->head;
  while (*link && (*link)->key != key)
    link = &(*link)->next;
  return link;
}
```

### In C++

This applies to a pointer member with a bound, and to its count. Swap or assign the whole object, or the two members together.

```cpp rejected
class Slice {
public:
  void swap_size(Slice &other) { std::swap(size_, other.size_); }
private:
  const char *WEAVEC_COUNTED_BY(size_) data_ = nullptr;
  std::size_t size_ = 0;
};
```

```cpp accepted
class Slice {
public:
  void swap(Slice &other) { std::swap(*this, other); }
  std::size_t size() const { return size_; }
private:
  const char *WEAVEC_COUNTED_BY(size_) data_ = nullptr;
  std::size_t size_ = 0;
};
```

## owner-moved

Once a block has been released or given away, nothing uses the pointer that owned it.

```c rejected
struct item { char *WEAVEC_OWNED name; int v; };
void item_free(struct item *WEAVEC_OWNED it);
int last(struct item *WEAVEC_OWNED it) {
  item_free(it);
  return it->v;
}
```

```c accepted
struct item { char *WEAVEC_OWNED name; int v; };
void item_free(struct item *WEAVEC_OWNED it);
int last(struct item *WEAVEC_OWNED it) {
  int v = it->v;
  item_free(it);
  return v;
}
```

Passing an owner to a `WEAVEC_OWNED` parameter gives it away. So does returning it. Assign it, as in `p = NULL`, and you can use it again.

Storing it in another owner moves the block there. You can go on using the local, which now points to what that place owns, but not free it or store it again:

```c accepted
struct node { struct node *WEAVEC_OWNED next; int v; };
struct list { struct node *WEAVEC_OWNED head; };
int push(struct list *l, int v) {
  struct node *n = calloc(1, sizeof *n);
  if (n == NULL)
    return -1;
  n->next = l->head;
  l->head = n;
  n->v = v;
  return 0;
}
```

A ring, `last->next = first;`, has no owner left: each node would own the next. Leave the last `next` null, and go on at the first node where a walk finds null. The [ownership guide](/guides/safe-c/ownership/#rings) has the functions of one.

### Fields

After you free or move a field, assign it before the function returns:

```c rejected
struct item { char *WEAVEC_OWNED name; int v; };
void forget(struct item *it) { free(it->name); }
```

```c accepted
struct item { char *WEAVEC_OWNED name; int v; };
void forget(struct item *it) {
  free(it->name);
  it->name = NULL;
}
```

### Functions that may not take it

A call that takes the block only if it succeeds leaves it to you otherwise. Say so where the function is declared, or the release after a failure is a second one:

```c rejected
struct item { char *WEAVEC_OWNED name; int v; };
int list_add(struct item *WEAVEC_OWNED it);
int add(struct item *WEAVEC_OWNED it) {
  if (list_add(it) == 0)
    return 0;
  free(it->name);
  free(it);
  return -1;
}
```

```c accepted
struct item { char *WEAVEC_OWNED name; int v; };
int list_add(struct item *WEAVEC_OWNED_IF(return == 0) it);
int add(struct item *WEAVEC_OWNED it) {
  if (list_add(it) == 0)
    return 0;
  free(it->name);
  free(it);
  return -1;
}
```

The compiler knows this of a `static` function without being told. In the function, a `return` that says that the block was not taken is an error after the block was given away.

### `realloc`

`realloc` takes the block and may fail, so test its result before you use either pointer. [`counted-pair`](#counted-pair) shows the usual form.

### In C++

`std::move` gives an object away. Afterwards you can assign it, `clear()` it or let it be destroyed, and nothing else. Even `size()` is rejected. Moving a number is a copy, and gives nothing away.

```cpp rejected
struct Job { std::string name; };
void run(std::unique_ptr<Job> job);
std::size_t submit(std::unique_ptr<Job> job) {
  run(std::move(job));
  return job->name.size();
}
```

```cpp accepted
struct Job { std::string name; };
void run(std::unique_ptr<Job> job);
std::size_t submit(std::unique_ptr<Job> job) {
  const std::size_t length = job->name.size();  // read before the move
  run(std::move(job));
  return length;
}
```

A string or a container that you move out of a member is assigned again before the function returns. `std::exchange` does both. A smart pointer needs nothing, since it is null after a move:

```cpp accepted
struct Job { std::string name; };
struct Queue {
  std::vector<Job> jobs;
  std::unique_ptr<Job> next;
  std::vector<Job> take() { return std::exchange(jobs, {}); }
  std::unique_ptr<Job> take_next() { return std::move(next); }
};
```

## owner-leak

Free a block, or give it away, before its owner goes away. An owner goes away when its scope ends, when you assign over it, and when the struct that holds it is freed.

```c rejected
struct item { char *WEAVEC_OWNED name; int v; };
struct item *WEAVEC_OWNED item_new(int v);
void item_free(struct item *WEAVEC_OWNED it);
int check(int c) {
  struct item *it = item_new(c);
  if (c > 100)
    return -1;
  item_free(it);
  return 0;
}
```

```c accepted
struct item { char *WEAVEC_OWNED name; int v; };
struct item *WEAVEC_OWNED item_new(int v);
void item_free(struct item *WEAVEC_OWNED it);
int check(int c) {
  struct item *it = item_new(c);
  int r = c > 100 ? -1 : 0;
  item_free(it);
  return r;
}
```

Release the block on every path, give it away, or test that it is null. Paths that end in `exit` or `abort` do not count. `weavec fix` writes the release before a `return` and at the end of a scope, unless something may still need the block.

A function that fills in a struct may leave nothing in it when it fails. A caller in the same file knows this from the result that it tests:

```c accepted
struct doc { char *WEAVEC_OWNED title; char *WEAVEC_OWNED body; };
static int doc_open(struct doc *d, const char *WEAVEC_NULL_TERMINATED title) {
  *d = (struct doc){0};
  d->title = strdup(title);
  d->body = strdup("");
  if (d->title != NULL && d->body != NULL)
    return 0;
  free(d->title);
  free(d->body);
  *d = (struct doc){0};
  return -1;
}
int title_length(const char *WEAVEC_NULL_TERMINATED title) {
  struct doc d;
  if (doc_open(&d, title) != 0)
    return -1;
  int n = (int)strlen(d.title);
  free(d.title);
  free(d.body);
  return n;
}
```

From another file, release the struct on both paths. What it does not own is null, so that does nothing.

A function of another file that takes or makes one block says with which results it does. Its caller frees nothing where there is nothing, and frees what was not taken:

```c accepted
int read_line(FILE *f, char *WEAVEC_OWNED_IF(return == 0) *line);
int queue_add(char *WEAVEC_OWNED_IF(return == 0) line);
int queue_from(FILE *f) {
  char *line = NULL;
  if (read_line(f, &line) != 0)
    return -1;
  if (queue_add(line) != 0) {
    free(line);
    return -1;
  }
  return 0;
}
```

The function itself is checked for it: with a result that says the block was taken, no path may still hold it.

A function that fills in a struct says it before the `*`. Its caller has nothing to release where it failed:

```c accepted
struct doc { char *WEAVEC_OWNED title; char *WEAVEC_OWNED body; };
int doc_open(struct doc WEAVEC_OWNED_IF(return != 0) *d, const char *path);
void doc_close(struct doc *WEAVEC_DROPS d);
int doc_check(const char *path) {
  struct doc d;
  if (!doc_open(&d, path))
    return 1;
  doc_close(&d);
  return 0;
}
```

A function that returns a block declares its result `WEAVEC_OWNED`. A local that receives one, as in `char *p = malloc(n)`, is an owner without saying so.

A struct with a tagged union may own what the union holds. Release it on every path where the tag may say so:

```c rejected
enum kind { NUMBER, TEXT };
struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(NUMBER);
    char *WEAVEC_OWNED text WEAVEC_WHEN(TEXT);
  } as WEAVEC_TAGGED_BY(kind);
};
struct value parse(const char *s);
double number_in(const char *s) {
  struct value v = parse(s);
  return v.kind == NUMBER ? v.as.number : 0;
}
```

```c accepted
enum kind { NUMBER, TEXT };
struct value {
  enum kind kind;
  union {
    double number WEAVEC_WHEN(NUMBER);
    char *WEAVEC_OWNED text WEAVEC_WHEN(TEXT);
  } as WEAVEC_TAGGED_BY(kind);
};
struct value parse(const char *s);
double number_in(const char *s) {
  struct value v = parse(s);
  if (v.kind == NUMBER)
    return v.as.number;
  if (v.kind == TEXT)
    free(v.as.text);
  return 0;
}
```

A block may also live until the program ends. Say so with `weavec_leak`, which gives a plain pointer that any place may hold:

```c accepted
static const char *scheme = "file://";
int set_scheme(const char *WEAVEC_NULL_TERMINATED text) {
  char *copy = strdup(text);
  if (copy == NULL)
    return -1;
  scheme = weavec_leak(copy);
  return 0;
}
```

A global that always owns its block needs none of this: declare it `WEAVEC_OWNED`. Nothing asks you to free it before the program ends.

### Taking a block out of a field

A local that is loaded from a field only borrows. If the field is then overwritten and nothing takes the block, the block leaks:

```c rejected
struct node { struct node *WEAVEC_OWNED next; int v; };
struct list { struct node *WEAVEC_OWNED head; };
int take(struct list *l) {
  struct node *n = l->head;
  int v = n ? n->v : 0;
  l->head = NULL;
  return v;
}
```

Once the field is assigned, the block is the local's. Free it, return it or store it somewhere else:

```c accepted
struct node { struct node *WEAVEC_OWNED next; int v; };
struct list { struct node *WEAVEC_OWNED head; };
struct node *WEAVEC_OWNED pop(struct list *l) {
  struct node *n = l->head;
  if (n) {
    l->head = n->next;
    n->next = NULL;
  }
  return n;
}
```

### Starting a struct

A function may start the struct it is given, by clearing it or by setting every member:

```c accepted
struct stack { int *WEAVEC_OWNED data; size_t len, cap; };
void stack_init(struct stack *s) {
  s->data = NULL;
  s->len = 0;
  s->cap = 0;
}
```

A function that sets only some members is rejected if one of them is an owner, since it might own something already. So is a call that starts a struct again while it still owns a block. Or define the struct with `= {0}`, or return it by value:

```c accepted
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data;
  size_t len, cap;
};
struct vec vec_new(void) { return (struct vec){0}; }
```

In a tagged union, set the tag before the member, in the same function, even if a function that you called has set it already. That clears the union.

A caller knows which owners a safe function of the same file left null in what it returns. So it sets the fields of a new node without releasing anything first:

```c accepted
struct node { struct node *WEAVEC_OWNED next; char *WEAVEC_OWNED text; };
static struct node *WEAVEC_OWNED node_new(void) {
  struct node *n = calloc(1, sizeof *n);
  if (n == NULL)
    exit(1);
  return n;
}
struct node *WEAVEC_OWNED text_node(const char *WEAVEC_NULL_TERMINATED s) {
  struct node *n = node_new();
  n->text = strdup(s);
  return n;
}
```

### Freeing a struct

Free what its fields own first:

```c accepted
struct item { char *WEAVEC_OWNED name; int v; };
void item_free(struct item *WEAVEC_OWNED it) {
  if (it == NULL)
    return;
  free(it->name);
  free(it);
}
```

In an array of structs, free what each element owns in a loop, and then the array. A loop that stops too early is a leak that the compiler does not see.

A queue or a list may be emptied first. A loop that takes its nodes out until there are none leaves it empty, and the program checks that when the loop ends (the report is [`owner-leak`](/reference/reports/#owner-leak)):

```c accepted
struct job { struct job *WEAVEC_OWNED next; int v; };
struct queue { struct job *WEAVEC_OWNED head; size_t n; };
struct job *WEAVEC_OWNED queue_pop(struct queue *q);
void queue_free(struct queue *WEAVEC_OWNED q) {
  struct job *j;
  while ((j = queue_pop(q)) != NULL)
    free(j);
  free(q);
}
```

For a struct that the caller keeps, such as a local, mark the parameter `WEAVEC_DROPS`. The function then has to release every owner inside and leave them null:

```c accepted
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data;
  size_t len, cap;
};
void vec_free(struct vec *WEAVEC_DROPS v) {
  free(v->data);
  v->data = NULL;
  v->cap = 0;
}
```

### Replacing a value

Release the old block before you store the new one. `p = realloc(p, n)` loses the block when `realloc` fails, so assign the result to another local, test it, and then assign `p`. If the next statement ends the program when `p` is null (`if (!p) abort();`), nothing is lost and there is no error.

## owner-source

Only a pointer that owns a block goes into an owner. That is the result of a function that returns one, another owner, or null.

```c rejected
struct item { char *WEAVEC_OWNED name; int v; };
void set_name(struct item *it, char *name) {
  free(it->name);
  it->name = name;
}
```

If the function takes the block over, say so:

```c accepted
struct item { char *WEAVEC_OWNED name; int v; };
void set_name(struct item *it, char *WEAVEC_OWNED name) {
  free(it->name);
  it->name = name;
}
```

If it does not, store a copy, for example from `strdup(name)`.

A borrowed parameter, the address of a local or a global, a string literal and a pointer from arithmetic are not owners. Do not step an owner either: step a borrow, `char *q = p; q++;`, and keep `p` to free.

Assign a struct that holds owners as a struct, `*a = *b`, which moves them.

The elements of an array are owners where the pointer to it goes and where it comes from, or in neither:

```c rejected
struct entry { int id; };
void drop_all(struct entry *WEAVEC_OWNED *WEAVEC_COUNTED_BY(n) list, int n);
struct index { struct entry **WEAVEC_COUNTED_BY(n) found; int n; };
void index_clear(struct index *x) {
  drop_all(x->found, x->n);
}
```

Here `found` holds references to entries that something else releases. If it owned them, its declaration would say `struct entry *WEAVEC_OWNED *`. A function that only reads the elements takes `struct entry *const *`, which accepts both. A local that does not say, `struct entry **p = list;`, is what it is given.

A block goes back to what made it: what `malloc`, `strdup` and the like return to `free`, and a mapping to `munmap`. A mapping is an owner like any other, and holds nothing where it is equal to `MAP_FAILED`:

```c accepted
#include <sys/mman.h>
struct file { unsigned char *WEAVEC_OWNED WEAVEC_COUNTED_BY(size) bytes; size_t size; };
int file_map(struct file *f, int fd, size_t size) {
  unsigned char *p = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
  if (p == MAP_FAILED)
    return -1;
  if (f->bytes)
    munmap(f->bytes, f->size);
  f->bytes = p;
  f->size = size;
  return 0;
}
```

A function pointer's type says what its functions take over:

```c rejected
struct entry { int id; };
void entry_free(struct entry *WEAVEC_OWNED e);
struct ops { void (*done)(struct entry *e); };
void finish(struct entry *WEAVEC_OWNED e) {
  struct ops heap = {entry_free};
  heap.done(e);
}
```

```c accepted
struct entry { int id; };
void entry_free(struct entry *WEAVEC_OWNED e);
struct ops { void (*done)(struct entry *WEAVEC_OWNED e); };
void finish(struct entry *WEAVEC_OWNED e) {
  struct ops heap = {entry_free};
  heap.done(e);
}
```

The type also says what a function asks of its callers, or does for them: `WEAVEC_SHARES`, `WEAVEC_DROPS`, `WEAVEC_LOCKED`, `WEAVEC_UNSHARED`, and `WEAVEC_BORROWED` on a struct given by value. The error has the rule that a caller would break: a function that says `WEAVEC_LOCKED` is [`lock-held`](#lock-held) for a pointer that does not.

## owner-count

A member marked `WEAVEC_REFCOUNT` counts the owners of a struct. Each `WEAVEC_OWNED` pointer to that struct is one of them, a _share_. Count a share for each new owner, and give one up for each that goes away:

```c accepted
struct obj { int WEAVEC_REFCOUNT refs; char *WEAVEC_OWNED name; };

struct obj *WEAVEC_OWNED obj_new(const char *WEAVEC_NULL_TERMINATED name) {
  struct obj *o = calloc(1, sizeof *o);
  if (!o)
    return NULL;
  o->refs = 1;
  o->name = strdup(name);
  return o;
}

struct obj *WEAVEC_OWNED obj_ref(struct obj *o) {
  o->refs++; // one more share, which the result takes
  return o;
}

void obj_unref(struct obj *WEAVEC_OWNED o) {
  if (--o->refs == 0) { // it was the last: 'o' owns the whole block
    free(o->name);
    free(o);
  }
}
```

Callers see an ordinary owner. A share that is never given up is [`owner-leak`](#owner-leak), and one used after `obj_unref` is [`owner-moved`](#owner-moved).

### A share that nobody takes

The next owner that is given the pointer takes the share. If there is none, the block is never released:

```c rejected
struct obj { int WEAVEC_REFCOUNT refs; };
struct cache { struct obj *last; };
void cache_set(struct cache *c, struct obj *o) {
  o->refs++;
  c->last = o;
}
```

`last` is a plain pointer here, a reference. Make it an owner, or do not count:

```c accepted
struct obj { int WEAVEC_REFCOUNT refs; };
struct cache { struct obj *WEAVEC_OWNED last; };
void obj_unref(struct obj *WEAVEC_OWNED o);
void cache_set(struct cache *c, struct obj *o) {
  o->refs++;
  if (c->last)
    obj_unref(c->last);
  c->last = o;
}
```

A function that only counts leaves the share to its caller. If it is not `static`, its declaration says so with `WEAVEC_SHARES`:

```c accepted
struct obj { int WEAVEC_REFCOUNT refs; };
struct cache { struct obj *WEAVEC_OWNED last; };
void obj_incref(struct obj *WEAVEC_SHARES o) { o->refs++; }
void cache_start(struct cache *WEAVEC_ESCAPES c, struct obj *o) {
  obj_incref(o);
  *c = (struct cache){o};
}
```

### The last share

Test the count when you give a share up. Without a test, nothing would release the block:

```c rejected
struct obj { int WEAVEC_REFCOUNT refs; };
void obj_unref(struct obj *WEAVEC_OWNED o) {
  o->refs--;
}
```

`if (--o->refs == 0)`, `if (o->refs-- == 1)`, `if (--o->refs > 0) return;` and `if (atomic_fetch_sub(&o->refs, 1) == 1)` are all fine. With an atomic count, test the result of the operation. Another thread may change the count before you read it again.

`free` takes a whole block, and so it does not take a share that may not be the last:

```c rejected
struct obj { int WEAVEC_REFCOUNT refs; };
struct cache { struct obj *WEAVEC_OWNED last; };
void cache_clear(struct cache *c) {
  free(c->last);
  c->last = NULL;
}
```

A function that frees the object it is given, without a test, is for the last owner to call. The compiler adds the test, and the program stops with [`owner-count`](/reference/reports/#owner-count) if the count is above one.

### Nothing else changes the count

A new block starts with a constant, `o->refs = 1`. After that the count goes up and down in steps, as above. Any other assignment is an error, and so is a pointer to the count, other than for an atomic operation.

## owner-path

A function that takes a pointer to `const` leaves alone what the object owns, and what those blocks own in turn. In C++, the rule is about shared objects too: see below.

```c rejected
struct node { struct node *WEAVEC_OWNED next; int v; };
struct list { struct node *WEAVEC_OWNED head; };
void cut_after(struct node *n);
void shorten(const struct list *l) {
  if (l->head) cut_after(l->head);
}
```

```c accepted
struct node { struct node *WEAVEC_OWNED next; int v; };
struct list { struct node *WEAVEC_OWNED head; };
void cut_after(struct node *n);
void shorten(struct list *l) {
  if (l->head) cut_after(l->head);
}
```

Callers rely on that `const`. They keep what they borrowed from the list while the function runs. A cast does not change it.

**Fix:** no `const` on the parameter, or `const` on the parameter of the function that is called, if that one only reads. For a function in the same file the compiler reads the body instead: one that only marks the nodes it visits changes no owner, and needs no `const`. A call through a function pointer runs any function, so the pointer's type says it: `int (*run)(const struct entry *e)` in a table of commands that only read. `weavec fix` writes that `const`, in the table and in its functions, where it sees all of them.

The same holds for what a function returns. `find` below may be called for a list that changes and for one that does not. For the second, its result is a pointer to `const` too:

```c rejected
struct node { struct node *WEAVEC_OWNED next; int v; };
struct node *find(const struct node *n, int v);
void cut_after(struct node *n);
void shorten(const struct node *n) {
  struct node *at = find(n, 3);
  if (at) cut_after(at);
}
```

```c accepted
struct node { struct node *WEAVEC_OWNED next; int v; };
struct node *find(const struct node *n, int v);
void cut_after(struct node *n);
void shorten(struct node *n) {
  struct node *at = find(n, 3);
  if (at) cut_after(at);
}
int value_after(const struct node *n) {
  const struct node *at = find(n, 3);
  return at && at->next ? at->next->v : 0;
}
```

A function that is `WEAVEC_PRESERVES` releases none of what the object owns, and may be given what is behind a pointer to `const`. One that counts another owner says so:

```c accepted
struct blob { int WEAVEC_REFCOUNT refs; char *WEAVEC_OWNED bytes; };
struct entry { struct blob *WEAVEC_OWNED data; };
struct blob *WEAVEC_OWNED blob_ref(struct blob *WEAVEC_PRESERVES b);
struct blob *WEAVEC_OWNED data_of(const struct entry *e) { return blob_ref(e->data); }
```

Its own body is held to that. It may add to what the object owns, and an array of pointers may move to a larger block:

```c rejected
struct cache { char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) names; size_t n; };
void cache_drop(struct cache *WEAVEC_PRESERVES c, size_t i) {
  if (i < c->n) {
    free(c->names[i]);
    c->names[i] = NULL;
  }
}
```

The `const` is for what the object owns. What it only refers to may change:

```c accepted
struct table { char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED text; };
struct app { struct table *table; };
void reset(const struct app *a) {
  free(a->table->text);
  a->table->text = NULL;
}
```

### Changes through other pointers

A pointer without `const` may change what it leads to, wherever it came from: a context that every function is given, a `parent` or `tail` link, a global.

```c accepted
struct node { struct node *WEAVEC_OWNED next; struct node *prev; int v; };
void drop_next(struct node *n) {
  struct node *next = n->prev->next;
  n->prev->next = next->next;
  next->next = NULL;
  free(next);
}
```

The compiler cannot always tell what such a change ends. If your function still holds a pointer to a block that was freed this way, it reads its own block, cleared, and never another object. The checked build stops there with `heap-use-after-free`. See [What a call may free](/guides/safe-c/ownership/#what-a-call-may-free).

If an owner that you assign over still holds a block, the block is leaked, and the compiler does not always see it.

### Lists linked both ways

One link owns the next node, and the link back only refers to a node. A node leaves the list through its link back. The compiler tests that the place that is assigned owned this node, and the program stops with `owner-leak` if it did not. From then on `n` owns the block:

```c accepted
struct node { struct node *WEAVEC_OWNED next; struct node *prev; int v; };
struct list { struct node *WEAVEC_OWNED head; struct node *tail; };
struct node *WEAVEC_OWNED take(struct list *l, struct node *n) {
  if (n->prev)
    n->prev->next = n->next;
  else
    l->head = n->next;
  if (n->next)
    n->next->prev = n->prev;
  else
    l->tail = n->prev;
  n->next = n->prev = NULL;
  return n;
}
void drop_last(struct list *l) {
  if (l->tail)
    free(take(l, l->tail));
}
```

With a fixed capacity, one array may own all nodes. Every link is then a plain pointer into it:

```c accepted
struct slot { struct slot *prev, *next; int v; };
struct cache {
  struct slot *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) slots;
  int cap;
  struct slot *first, *last;
};
void unlink_slot(struct cache *c, struct slot *s) {
  if (s->prev) s->prev->next = s->next; else c->first = s->next;
  if (s->next) s->next->prev = s->prev; else c->last = s->prev;
  s->prev = s->next = NULL;
}
```

### In C++

What an object owns is changed only through its owner, or through a borrow of it. You can reach it from a local, a parameter or `this`, and on through members and containers. You cannot through a `std::shared_ptr`, or through a raw pointer that is kept in a member. Through those, you can read, call `const` functions, and assign members that own nothing. You can also change a library container of plain values, such as a `std::vector<int>`.

This is what lets a borrow survive a call: a function that was not given the owner cannot change it.

```cpp rejected
struct Doc { std::variant<std::vector<long>, std::string> data; };
void clobber(const std::shared_ptr<Doc> &doc) {
  doc->data = std::string("A");
}
```

```cpp accepted
struct Doc { std::variant<std::vector<long>, std::string> data; };
void replace(std::shared_ptr<Doc> &doc) { doc = std::make_shared<Doc>(); }
```

An object that you just made is yours until you give it to something else, so you can fill it first:

```cpp accepted
struct Doc { std::string title; std::vector<std::string> lines; };
void store(std::shared_ptr<const Doc> doc);
void load(const std::string &title) {
  auto doc = std::make_shared<Doc>();
  doc->title = title;
  doc->lines.push_back("...");
  store(std::move(doc));  // from here on, others hold it
}
```

There are five ways out: own the object, take it as a parameter, put what changes in a `weavec::cell`, give the class a lock that guards its members, or declare the class `WEAVEC_ALIASED`. For an object that you share with `std::shared_ptr`, choose the cell. `WEAVEC_ALIASED` is for objects that others reach through plain pointers.

#### Shared by one thread

`weavec::cell<T>`, from `<weavec/cell.h>`, is a value that any of its owners may change. It is Rust's `RefCell`:

```cpp accepted
#include <weavec/cell.h>
struct Doc { std::variant<std::vector<long>, std::string> data; };
using Shared = std::shared_ptr<weavec::cell<Doc>>;
void clobber(const Shared &doc) { doc->write()->data = std::string("A"); }
std::size_t size(const Shared &doc) {
  const auto now = doc->read();
  const auto *text = std::get_if<std::string>(&now->data);
  return text != nullptr ? text->size() : 0;
}
```

`read()` and `write()` return a view of the value. Many may read at once, or one may write. The cell counts them when the program runs, and a `write()` while another function still reads stops it: `library-assertion … a weavec::cell is written while it is read`. So keep the view in a local for as long as you use what you take from it, and no longer. `get()` copies the value and `set(v)` replaces it.

**Fix:** the cell, for a local `auto log = std::make_shared<T>();` that is only used through `->` and `*`: `write()` where it is changed, `read()` where it is read, and the `#include` (likely). For a parameter or a member, you change its type yourself.

A cell is for one thread. Between threads, use a class that locks its members ([`lock-held`](#lock-held)).

#### Classes that are shared on purpose

`WEAVEC_ALIASED` says that objects of the class are changed through pointers that others keep:

```cpp accepted
class WEAVEC_ALIASED Env {
public:
  void open(const std::string &name) { names_.push_back(name); }
private:
  std::vector<std::string> names_;
};
struct Table {
  Env *env = nullptr;
  std::shared_ptr<Env> shared;
  void load() { env->open("a"); shared->open("b"); }
};
```

A pointer or a reference to such an object is one that others may keep too, so the rules let you hold it across calls, and pass it beside what the callee changes. If the object was released in between, the pointer reads zeros in the fast build, and the checked build stops. A borrow of what the object _owns_ ends at a change of any object that may be the same one ([`stale-borrow`](#stale-borrow)). What a call changes out of sight, through a pointer that some object keeps, is not followed: only the checked build finds a use after that. The audit lists these classes.

An aliased class cannot hold a `std::variant`, a `std::any` or a `std::function`, at any depth, and none of these can hold an object of one ([`escape`](#escape)). Their contents change type in place, and no later check would notice. For the same reason, it cannot hold an object of a class with virtual functions, unless that class is aliased too.

```cpp rejected
struct WEAVEC_ALIASED Doc {
  std::variant<std::vector<long>, std::string> data;
};
```

**Fix:** `WEAVEC_ALIASED` on the class (a choice, so it is never written for you).

#### Children that point to their parent

Read through the parent pointer, and change through the owner:

```cpp accepted
struct Node {
  std::vector<std::unique_ptr<Node>> children;
  Node *parent = nullptr;  // read, never changed through
  int depth() const { return parent != nullptr ? parent->depth() + 1 : 0; }
  void add(std::unique_ptr<Node> child) WEAVEC_ESCAPES {  // keeps 'this'
    child->parent = this;
    children.push_back(std::move(child));  // changed from its owner
  }
};
```

#### Observers that remove themselves

The subject may be going through its list at that moment. Let the observer say that it is done, and let the subject remove it afterwards.

```cpp rejected
struct Subject;
struct Observer {
  Subject *subject = nullptr;
  void done();
};
struct Subject {
  std::vector<Observer *> observers;
  void remove(Observer *observer);
};
// while the subject iterates its observers
void Observer::done() { subject->remove(this); }
```

```cpp accepted
struct Observer {
  bool finished = false;
  void done() { finished = true; }
};
struct Subject {
  std::vector<Observer *> observers;
  void sweep() {
    std::erase_if(observers,
                  [](const Observer *o) { return o->finished; });
  }
};
```

#### `const` functions

A `const` member function does not write what a `std::unique_ptr` member holds. Two threads may read the same object at once, and that would be a race.

```cpp rejected
struct Counter { int hits = 0; };
class Widget {
  std::unique_ptr<Counter> impl_ = std::make_unique<Counter>();
public:
  void touch() const { impl_->hits++; }
};
```

```cpp accepted
struct Counter { int hits = 0; };
class Widget {
  std::unique_ptr<Counter> impl_ = std::make_unique<Counter>();
public:
  void touch() { impl_->hits++; }  // not 'const': it says it writes
  int hits() const { return impl_->hits; }
};
```

Reading is fine, also through a function that is not `const`, such as `find`. If the compiler does not see that a use only reads, take what the pointer holds as `const` with `const auto &` or `std::as_const(*impl_)`:

```cpp accepted
class Table {
  std::unique_ptr<std::map<std::string, int>> rows_ =
      std::make_unique<std::map<std::string, int>>();
public:
  int find(const std::string &key) const {
    const auto row = rows_->find(key);
    return row == rows_->end() ? 0 : row->second;
  }
};
```

#### Caches

A `const` member function may change what is `mutable`. The callers' [borrows](#stale-borrow) into the object end at the call.

```cpp accepted
class Report {
  std::vector<int> rows_;
  mutable std::map<int, std::string> texts_;
public:
  const std::string &text(int row) const {
    const auto [it, fresh] = texts_.try_emplace(row);
    if (fresh) it->second = std::to_string(rows_.at(row));
    return it->second;
  }
  void forget() const { texts_.clear(); }
};
```

If the function overrides one of a base class, a caller may not know that anything changes. So nothing in the class may lend what it changes:

```cpp rejected
struct Source {
  virtual ~Source() = default;
  virtual int size() const = 0;
  virtual const std::string &first() const = 0;
};
class File : public Source {
  mutable std::vector<std::string> lines_;
public:
  int size() const override { lines_.push_back("x"); return lines_.size(); }
  const std::string &first() const override { return lines_.front(); }
};
```

```cpp accepted
struct Source {
  virtual ~Source() = default;
  virtual int size() const = 0;
  virtual std::string first() const = 0;  // a copy
};
class File : public Source {
  mutable std::vector<std::string> lines_;
public:
  int size() const override { lines_.push_back("x"); return lines_.size(); }
  std::string first() const override { return lines_.front(); }
};
```

Adding to a `std::map`, a `std::unordered_map` or a `std::set` moves none of the others, so a `const` function that remembers its results in one may return references to them.

<!-- since 0.26.0 -->

Version %VERSION% does not accept a change of a `mutable` container or string in a `const` function.

<!-- /since -->

Design: [RFC 0043](/rfcs/0043-ownership/), [RFC 0044](/rfcs/0044-safe-cxx/) and [RFC 0047](/rfcs/0047-conversion-in-place/).

## owner-slot

When you free or move an element, assign it in the next statement. The compiler does not track which element it was, so it makes sure that no element is left with a stale pointer.

```c rejected
struct bag {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) items;
  size_t len;
};
void drop(struct bag *b, size_t i) { free(b->items[i]); }
```

```c accepted
struct bag {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) items;
  size_t len;
};
void drop(struct bag *b, size_t i) {
  free(b->items[i]);
  b->items[i] = NULL;
}
```

The same goes for `*pp`, and for a field that you reach through a borrow. Swapping two elements through a local is fine.

Where the function also lowers the array's count, you write nothing. The compiler clears the element that is past the end from then on:

```c accepted
struct bag {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  size_t len, cap;
};
char *WEAVEC_OWNED pop(struct bag *b) {
  return b->len ? b->items[--b->len] : NULL;
}
void drop(struct bag *b, size_t i) {
  free(b->items[i]);
  b->items[i] = b->items[--b->len];   // the last one takes its place
}
void drop_empty(struct bag *b) {
  size_t kept = 0;
  for (size_t i = 0; i < b->len; i++) {
    if (b->items[i][0])
      b->items[kept++] = b->items[i];
    else
      free(b->items[i]);
  }
  b->len = kept;
}
```

If you clear an element of the array yourself, clear every one that you take: the compiler then adds nothing.

You can free several fields of an element first and then set them to null, as long as nothing else happens in between:

```c accepted
struct entry { char *WEAVEC_OWNED key, *WEAVEC_OWNED value; };
void clear(struct entry *WEAVEC_COUNTED_BY(n) e, size_t n, size_t i) {
  free(e[i].key);
  free(e[i].value);
  e[i].key = NULL;
  e[i].value = NULL;
}
```

**Fix:** the assignment, right after the statement (certain). A swap needs your own assignment instead. For `return s->items[i];`, the fix takes the element into a local first, clears the element, and returns the local.

A loop that shifts the elements by one assigns each element that it moved from in its next turn. If the count does not go down, assign the last one in the statement after the loop:

```c accepted
struct bag {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) items;
  size_t len, capacity;
};
void insert(struct bag *b, size_t i, char *WEAVEC_OWNED text) {
  for (size_t j = b->len; j > i; j--)
    b->items[j] = b->items[j - 1];
  b->items[i] = text;
  b->len++;
}
void remove_at(struct bag *b, size_t i) {
  free(b->items[i]);
  for (size_t j = i; j + 1 < b->len; j++)
    b->items[j] = b->items[j + 1];
  b->len--;
}
```

A loop that moves a gap through an array, as a binary heap or an insertion sort does, works the same way. The statement after the move sets the index to the element that was moved from, and the statement after the loop fills that element:

```c accepted
struct job { int due; };
struct heap {
  struct job *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  int len, cap;
};
void push(struct heap *h, struct job *WEAVEC_OWNED job) {
  if (h->len == h->cap) abort();
  int i = h->len++;
  while (i > 0 && h->items[(i - 1) / 2]->due > job->due) {
    h->items[i] = h->items[(i - 1) / 2];
    i = (i - 1) / 2;
  }
  h->items[i] = job;
}
```

The loop may leave with `break`, but not with `return`, and it must not use the element at the gap. It can pass other elements to a function that compares them, if the parameters are pointers to `const`.

A loop that starts with the slot's block assigns the slot first in its body:

```c accepted
struct node { struct node *WEAVEC_OWNED next; int v; };
struct map { struct node *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) slots; size_t n; };
void clear(struct map *m) {
  for (size_t i = 0; i < m->n; i++)
    for (struct node *WEAVEC_OWNED e = m->slots[i], *WEAVEC_OWNED next; e; e = next) {
      m->slots[i] = NULL;
      next = e->next;
      e->next = NULL;
      free(e);
    }
}
```

A loop that frees every element needs no assignment if the next statement frees the array:

```c accepted
struct bag {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) items;
  size_t len;
};
void bag_free(struct bag *WEAVEC_DROPS b) {
  for (size_t i = 0; i < b->len; i++)
    free(b->items[i]);
  free(b->items);
  b->items = NULL;
  b->len = 0;
}
```

### Elements that are structs

Copying a struct moves what it owns, so the element it came from is assigned next, too:

```c rejected
struct item { char *WEAVEC_OWNED name; int count; };
struct item last(struct item *WEAVEC_COUNTED_BY(n) items, size_t n) {
  return items[n - 1];
}
```

```c accepted
struct item { char *WEAVEC_OWNED name; int count; };
struct item last(struct item *WEAVEC_COUNTED_BY(n) items, size_t n) {
  struct item it = items[n - 1];
  items[n - 1] = (struct item){0};
  return it;
}
```

### Remove or insert in the middle

`memmove` within one array moves the elements, and the compiler clears the ones it leaves behind:

```c accepted
struct item { char *WEAVEC_OWNED name; int count; };
struct items {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  size_t len, cap;
};
void items_remove(struct items *v, size_t i) {
  free(v->at[i].name);
  v->at[i].name = NULL;
  memmove(&v->at[i], &v->at[i + 1], (v->len - i - 1) * sizeof v->at[i]);
  v->len--;
}
```

Write the size as a number of elements times `sizeof`. If the order does not matter, put the last element in the place of the removed one and clear the last:

```c accepted
struct item { char *WEAVEC_OWNED name; int count; };
struct items {
  struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at;
  size_t len, cap;
};
void items_swap_remove(struct items *v, size_t i) {
  free(v->at[i].name);
  v->len--;
  v->at[i] = v->at[v->len];
  v->at[v->len] = (struct item){0};
}
```

## stale-borrow

Do not use a pointer into something after that thing was freed, moved or changed. A growing array may move, and a pointer into the old one is left behind.

```c rejected
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data;
  size_t len, cap;
};
int vec_grow(struct vec *v);
int first_after_grow(struct vec *v) {
  int *first = v->data;
  if (vec_grow(v))
    return -1;
  return first[0];
}
```

```c accepted
struct vec {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) data;
  size_t len, cap;
};
int vec_grow(struct vec *v);
int first_after_grow(struct vec *v) {
  if (vec_grow(v))
    return -1;
  int *first = v->data;
  return v->cap > 0 ? first[0] : 0;
}
```

The same goes for one expression: in `printf("%s %d\n", e->text, reset(e))`, `reset` may run first and free the text. Call it in a statement of its own.

There are three ways to fix it:

- take the pointer again after the change;
- keep an index in its place;
- declare the called function's parameter `const`, if it changes nothing, or `WEAVEC_PRESERVES`, if it adds something and releases nothing.

Any call that is given a pointer to memory with owners in it, and not to `const`, counts as a change. That includes a `void *`, such as the context of a callback, and a struct that the file only names (`struct db;`). It ends what a block that the argument owns may hold, by the types of its members: a call that is given a `struct log *` does not end a pointer to a `struct user` if a log owns none.

A function that makes a node, adds an entry or interns a name leaves the others where they are. If it is in the same file, the compiler sees that. If not, its declaration says so:

```c accepted
struct node { int op; struct node *left, *right; };
struct tree { struct node *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(room) nodes; size_t used, room; };
struct node *node_new(struct tree *WEAVEC_PRESERVES t WEAVEC_LIFETIMEBOUND, int op);
struct node *sum(struct tree *t WEAVEC_LIFETIMEBOUND) {
  struct node *left = node_new(t, 1);
  struct node *both = node_new(t, 2);
  both->left = left;
  return both;
}
```

The function is checked: it may not release what the parameter owns, except an array of pointers (`nodes` may move to a larger block). `weavec fix` writes `WEAVEC_PRESERVES` where it sees the function. For nodes that live and die together, `<weavec/arena.h>` has such functions ready: see [`pointer-cast`](#pointer-cast).

Two elements of one array are told apart when their indexes differ by a constant and are made of locals and constants. Taking out `x->kids[i + 1]` leaves what you hold of `x->kids[i]` alone:

```c accepted
struct node { int n; struct node *WEAVEC_OWNED kids[8]; };
void node_free(struct node *WEAVEC_OWNED x);
void merge(struct node *x, int i) {
  struct node *left = x->kids[i];
  struct node *right = x->kids[i + 1];
  x->kids[i + 1] = NULL;
  left->n += right->n;
  node_free(right);
}
```

With an index that may be the same one, such as `x->kids[j]`, `left` ends.

A local struct is followed in the same way, by its `WEAVEC_BORROWED` fields:

```c rejected
struct part { const char *WEAVEC_BORROWED text; };
int first_byte(const char *WEAVEC_NULL_TERMINATED line) {
  char *copy = strdup(line);
  struct part part = {copy};
  free(copy);
  return part.text ? part.text[0] : 0;
}
```

A local ends with the block that it is declared in, which may be one turn of a loop. A pointer to it, or into it, ends there:

```c rejected
struct item { int size; };
int largest(const int *WEAVEC_COUNTED_BY(n) sizes, int n) {
  const struct item *best = NULL;
  for (int i = 0; i < n; i++) {
    struct item it = {sizes[i]};
    if (best == NULL || it.size > best->size)
      best = &it;
  }
  return best ? best->size : 0;
}
```

Declare the object outside the loop, and copy into it: `if (it.size > best.size) best = it;`.

What a call stores in your pointer or struct is a borrow of what you gave the call, and so is what an iterator over it returns:

```c rejected
struct entry { int id; };
struct table { struct entry *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) at; size_t cap, count; };
int table_add(struct table *t, int id);
static bool find(const struct table *t, int id, const struct entry **out) {
  for (size_t i = 0; i < t->count; i++)
    if (t->at[i].id == id) {
      *out = &t->at[i];
      return true;
    }
  return false;
}
int next_id(struct table *t, int id) {
  const struct entry *e;
  if (!find(t, id, &e))
    return -1;
  table_add(t, id + 1);
  return e->id + 1;
}
```

### In C++

The same goes for references, iterators, `std::string_view`, `std::span`, and objects that hold one. A borrow ends when what it points into is destroyed, moved, assigned, or changed.

A change is a call of a member function that is not `const`, such as `push_back` or `erase`, or passing the object to a function by a reference that is not `const`. Functions with a `const` twin, such as `at`, `begin` or a vector's `operator[]`, only give access. A map's `operator[]` may insert, so it is a change. An insertion into a `std::map`, a `std::set` or a `std::list` leaves the other elements where they are and ends no borrow of them; an insertion into a `std::unordered_map` or at the end of a `std::deque` ends iterators, and not references.

```cpp rejected
int first_after_growing(std::vector<int> &v) {
  int &first = v[0];
  v.push_back(1);
  return first;
}
```

```cpp accepted
int first_after_growing(std::vector<int> &v) {
  v.push_back(1);
  int &first = v[0];  // taken after the change
  return first;
}
```

A member function of your own class changes what its body changes, if the compiler sees the body. Without it, or if the function is virtual, it may change every member:

```cpp accepted
class Shapes {
public:
  std::string &add(std::string name) {
    names_.push_back(std::make_unique<std::string>(std::move(name)));
    return *names_.back();
  }
private:
  std::vector<std::unique_ptr<std::string>> names_;
};
std::string both(Shapes &shapes) {
  std::string &first = shapes.add("a");
  std::string &second = shapes.add("b");  // moves pointers, not strings
  return first + second;
}
```

The compiler does not know which element a borrow points to, so changing the container ends them all.

#### A view of a temporary

The temporary is destroyed at the end of its statement. Give it a name.

```cpp rejected
std::string make_name(int n);
std::size_t length(int n) {
  std::string_view name = make_name(n);  // the temporary string ends here
  return name.size();
}
```

```cpp accepted
std::string make_name(int n);
std::size_t length(int n) {
  std::string name = make_name(n);  // a local keeps the string
  std::string_view view = name;
  return view.size();
}
```

#### Changing a container while looping over it

`erase` returns the next iterator. You can change the elements as you go, since that does not change the container.

```cpp rejected
void drop_negative(std::vector<int> &v) {
  for (int x : v)
    if (x < 0)
      v.erase(v.begin());
}
```

```cpp accepted
void drop_negative(std::vector<int> &v) {
  for (auto it = v.begin(); it != v.end();)
    it = *it < 0 ? v.erase(it) : it + 1;
}
void rename_all(std::vector<std::string> &names) {
  for (std::string &name : names)
    name += "!";
}
```

#### A lambda that is called more than once

The first call may end what the lambda captured, and the second uses it:

```cpp rejected
void repeat_first(std::vector<int> &v, const std::vector<int> &times) {
  int &first = v[0];
  std::ranges::for_each(times, [&](int) { v.push_back(first); });
}
```

```cpp accepted
void repeat_first(std::vector<int> &v, const std::vector<int> &times) {
  const int first = v[0];  // a copy
  std::ranges::for_each(times, [&](int) { v.push_back(first); });
}
```

#### A view that a callable returns

A `std::function<std::string_view(std::string_view)>` is given a view and returns one. Its callers take the result to be of what they gave, and use it after the next call. So such a callable returns no view of something of its own that changes:

```cpp rejected
using Filter = std::function<std::string_view(std::string_view)>;
Filter upper() {
  return [text = std::string()](std::string_view in) mutable -> std::string_view {
    text.assign(in);
    return text;  // the next call changes 'text'
  };
}
```

```cpp accepted
using Filter = std::function<std::string_view(std::string_view)>;
Filter trimmed() {
  return [](std::string_view in) { return in.substr(in.find_first_not_of(' ')); };
}
using Transform = std::function<std::string(std::string_view)>;
Transform upper() {
  return [](std::string_view in) { return std::string(in); };  // a value
}
```

If the type of the callable shows no such parameter, what a call returned ends at the next one. Copy it to keep it:

```cpp rejected
std::size_t both(const std::function<std::string_view()> &next_line) {
  std::string_view first = next_line();
  std::string_view second = next_line();
  return first.size() + second.size();
}
```

```cpp accepted
std::size_t both(const std::function<std::string_view()> &next_line) {
  const std::string first(next_line());
  std::string_view second = next_line();
  return first.size() + second.size();
}
```

#### References that a function returns

A result that is a reference, pointer or view may point into any argument whose type can hold it.

```cpp rejected
char &first(std::string &s) { return s[0]; }
void grow(std::string &s) {
  char &c = first(s);
  s.append(100, 'g');
  c = 'X';
}
```

```cpp accepted
char &first(std::string &s) { return s[0]; }
void grow(std::string &s) {
  s.append(100, 'g');
  char &c = first(s);  // taken after the change
  c = 'X';
}
```

If it only points into one of them, mark that parameter `WEAVEC_LIFETIMEBOUND`, and changing the others is fine:

```cpp accepted
const std::string &longer(const std::string &a WEAVEC_LIFETIMEBOUND,
                          const std::string &b);
std::size_t keep(std::string &a, std::string &b) {
  const std::string &l = longer(a, b);
  b += "!";  // 'l' borrows from 'a' only
  return l.size();
}
```

#### Lambdas and other callables

Calling a lambda may change whatever it captured by reference. So does passing it to a function, which may call it.

```cpp rejected
using Value = std::variant<std::string, long>;
void reset(Value &v) {
  auto to_number = [&v] { v = 0L; };
  std::string &text = std::get<std::string>(v);
  to_number();
  text += "!";
}
```

A lambda that only reads what it captured changes nothing. Nor does a `std::bind` that only holds `const` references.

```cpp accepted
using Value = std::variant<std::string, long>;
void print(const Value &v);
std::size_t show(Value &v) {
  auto show_it = [&v] { print(v); };  // only reads 'v'
  auto show_too = std::bind(print, std::cref(v));
  std::string &text = std::get<std::string>(v);
  show_it();
  show_too();
  return text.size();
}
```

For any other callable, the compiler goes by what it holds:

```cpp rejected
using Value = std::variant<std::string, long>;
void to_number(Value &v) { v = 0L; }
void reset(Value &v) {
  auto convert = std::bind(to_number, std::ref(v));
  std::string &text = std::get<std::string>(v);
  convert();  // may change what 'convert' holds, 'v'
  text += "!";
}
```

#### Constructors that change what they took a view of

A constructor may keep a view of a parameter, and the caller then sees that the object borrows it. The parameter does not change after the view was taken, since the object would be stale from the start:

```cpp rejected
struct Line {
  std::string_view text;
  explicit Line(std::string &from) : text(from) { from += '\n'; }
};
```

```cpp accepted
struct Line {
  std::string_view text;
  explicit Line(std::string &from) {
    from += '\n';
    text = from;
  }
};
```

#### Objects that hold a reference

Changing something through an object that refers to it is a change, whichever way it goes. That includes a `const` function of the object, since its `const` does not cover what it refers to:

```cpp rejected
using Value = std::variant<std::string, long>;
struct Setter {
  Value &target;
  void clear() const { target = 0L; }
};
void reset(Value &v) {
  const Setter setter{v};
  std::string &text = std::get<std::string>(v);
  setter.clear();  // reaches what 'setter' refers to
  text += "!";
}
```

It includes a virtual function of an object that holds one:

```cpp rejected
using Value = std::variant<std::string, long>;
struct Task {
  virtual void run() = 0;
  virtual ~Task() = default;
};
struct Reset : Task {
  Value &target;
  explicit Reset(Value &target) : target(target) {}
  void run() override { target = 0L; }
};
void start(Task &task) { task.run(); }
void reset(Value &v) {
  Reset task(v);
  std::string &text = std::get<std::string>(v);
  start(task);  // reaches what 'task' holds
  text += "!";
}
```

And it includes containers of references or pointers:

```cpp rejected
using Value = std::variant<std::string, long>;
void reset(Value &v) {
  std::vector<std::reference_wrapper<Value>> values{v};
  std::string &text = std::get<std::string>(v);
  values[0].get() = 0L;  // a view of 'v'
  text += "!";
}
```

#### A member that points into another member

A class may keep a view into what another of its members refers to. When one of its functions changes that, it assigns the view again before it reads it or returns:

```cpp rejected
struct Scanner {
  std::string &text;
  std::string_view rest;
  explicit Scanner(std::string &text) : text(text), rest(text) {}
  void add(const std::string &more) {
    text += more;  // 'rest' may point into the old characters
  }
};
```

```cpp accepted
struct Scanner {
  std::string &text;
  std::string_view rest;
  explicit Scanner(std::string &text) : text(text), rest(text) {}
  void add(const std::string &more) {
    const std::size_t at = text.size() - rest.size();
    text += more;
    rest = std::string_view(text).substr(at);
  }
};
```

#### Globals

Any function of your program may change a global that is not `const`. A borrow into one ends at every call of your own code. That includes calls you do not see, such as a destructor, or a comparator that the library runs. A `static` local and a `thread_local` count as globals here. Where the file has the body of the function that is called, only the globals that the body changes count.

```cpp rejected
thread_local std::vector<std::string> names;
void add(const std::string &name) { names.push_back(name); }
std::size_t first() {
  const std::string &name = names[0];
  add("x");
  return name.size();
}
```

```cpp accepted
thread_local std::vector<std::string> names;
void add(const std::string &name) { names.push_back(name); }
std::size_t first() {
  const std::string name = names[0];  // a copy
  add("x");
  return name.size();
}
```

#### Classes with `mutable` members

If a class has a `mutable` member that owns something, such as a cache, a `const` call may change it. So a borrow into the object ends at `const` calls too.

#### The characters of a string

Nearly every class has a string in it, and the characters move when it grows. So a pointer that can write the characters of a string ends at every call of your own functions, unless the string is a local.

```cpp rejected
void flush();
void fill(std::string &name) {
  char *p = name.data();
  flush();
  *p = 'x';
}
```

```cpp accepted
void flush();
void fill(std::string &name) {
  flush();
  char *p = name.data();  // taken after the call
  *p = 'x';
}
```

#### Locks

A borrow of a member that a lock guards ends when the lock is released. A condition variable's `wait` releases the lock for a while.

```cpp rejected
class Inbox {
  std::mutex mu_;
  std::condition_variable ready_;
  std::vector<std::string> items_;
public:
  std::size_t first_length() {
    std::unique_lock lock(mu_);
    const std::string &first = items_.front();
    ready_.wait(lock);  // gives the lock away for a while
    return first.size();
  }
};
```

```cpp accepted
class Inbox {
  std::mutex mu_;
  std::condition_variable ready_;
  std::vector<std::string> items_;
public:
  std::size_t first_length() {
    std::unique_lock lock(mu_);
    ready_.wait(lock, [this] { return !items_.empty(); });
    return items_.front().size();  // taken after the wait
  }
};
```

#### Threads that outlive a local

A thread uses what it borrowed until it is joined. Declare the thread after the local, so that it is joined first.

```cpp rejected
void outlives() {
  std::jthread worker;
  {
    std::string message = "hi";
    worker = std::jthread([&message] { (void)message.size(); });
  }  // 'message' ends, the thread runs on
}
```

```cpp accepted
void joined_first() {
  std::string message = "hi";
  std::jthread worker([&message] { (void)message.size(); });
}  // the thread is joined before 'message' ends
```

Design: [RFC 0044](/rfcs/0044-safe-cxx/), [RFC 0052](/rfcs/0052-what-a-call-may-reach/) and [RFC 0053](/rfcs/0053-callables-and-containers-by-their-loans/).

#### What a shared node owns

Two references to objects of a [`WEAVEC_ALIASED`](#owner-path) class may name one object. A change through the one ends a borrow of what the other owns:

```cpp rejected
struct WEAVEC_ALIASED Item { std::string name; };
std::size_t rename(Item &one, Item &other) {
  std::string_view before = one.name;
  other.name = "changed";
  return before.size();
}
```

```cpp accepted
struct WEAVEC_ALIASED Item { std::string name; };
std::size_t rename(Item &one, Item &other) {
  const std::string before = one.name;
  other.name = "changed";
  return before.size();
}
```

While a coroutine waits, others run, and may change what a reference parameter leads to. Copy before the `co_await`, or take the borrow again after it:

```cpp rejected
#include <weavec/task.h>
struct Session { std::vector<std::string> lines; };
weavec::task<std::size_t> first(Session &session) {
  const std::string &line = session.lines.front();
  co_await weavec::yield();
  co_return line.size();
}
```

```cpp accepted
#include <weavec/task.h>
struct Session { std::vector<std::string> lines; };
weavec::task<std::size_t> first(Session &session) {
  co_await weavec::yield();
  const std::string &line = session.lines.front();
  co_return line.size();
}
```

What is awaited uses its arguments all the while, so `co_await send(session.lines[0])` is an error too. A coroutine that only reads takes a `std::string_view` or a `std::span<const T>` by value, and not a `const T &`: who runs it then keeps what it looks at.

Locals end in the reverse of their order. Declare what a task uses before the `weavec::scope` that runs it:

```cpp rejected
#include <weavec/task.h>
weavec::task<void> count(int &hits);
weavec::task<int> both() {
  weavec::scope tasks;
  int hits = 0;
  tasks.spawn(count(hits));
  co_await tasks.join();
  co_return hits;
}
```

```cpp accepted
#include <weavec/task.h>
weavec::task<void> count(int &hits);
weavec::task<int> both() {
  int hits = 0;
  weavec::scope tasks;
  tasks.spawn(count(hits));
  co_await tasks.join();
  co_return hits;
}
```

## call-alias

A call is not given an object that it may change together with a pointer into the same object. The function would change one and be left with a stale pointer in the other.

```c rejected
struct item { char *WEAVEC_OWNED name; };
struct bag {
  struct item *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(len) items;
  size_t len;
};
void bag_put(struct bag *b, struct item *it);
void again(struct bag *b) {
  if (b->len > 0)
    bag_put(b, b->items[0]);
}
```

Pass only the object and an index into it. Or make the parameter for the object `const`, if the function does not change it.

It is the same where the pointer leads into a block that the object owns, such as an element of its array, or its text. If the function lets the array grow, the element is gone before it is read:

```c rejected
struct longs {
  long *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) items;
  size_t cap;
};
void longs_put(struct longs *v, const long *x);
void put_again(struct longs *v) {
  if (v->cap > 0)
    longs_put(v, &v->items[0]);
}
```

Give it a copy: `long x = v->items[0]; longs_put(v, &x);`.

Two elements of one array may be one element. A test that they are two is enough, whether of the indexes or of the pointers. So is a loop whose second counter starts above the first:

```c accepted
struct item { int id; char *WEAVEC_OWNED name; };
struct table { struct item *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) items; size_t count; };
static void replace(struct item *into, struct item *from) {
  free(into->name);
  into->name = from->name;
  from->name = NULL;
}
void replace_at(struct table *t, size_t i, size_t j) {
  if (i != j)
    replace(&t->items[i], &t->items[j]);
}
void replace_equal(struct table *t) {
  for (size_t i = 0; i < t->count; i++)
    for (size_t j = i + 1; j < t->count; j++)
      if (t->items[i].id == t->items[j].id)
        replace(&t->items[i], &t->items[j]);
}
```

A function in the same file is read as if it were given the overlap, and the call is accepted if the body would be: one that keeps nothing of the object across what it releases.

```c accepted
struct item { char *WEAVEC_OWNED text; struct item *WEAVEC_OWNED next; };
struct session { struct item *WEAVEC_OWNED first; };
struct bus { struct session *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) all; size_t n; int dropped; };
static void drop_first(struct bus *b, struct session *s) {
  struct item *item = s->first;
  if (!item)
    return;
  s->first = item->next;
  free(item->text);
  free(item);
  b->dropped++;
}
void trim(struct bus *b, size_t i) {
  if (i < b->n)
    drop_first(b, &b->all[i]);
}
```

If the function is in another file and releases nothing of `*v`, declare the parameter `WEAVEC_PRESERVES`.

Objects that the whole program refers to, such as the objects of an interpreter's heap, are `WEAVEC_ALIASED`. A call may be given one together with the heap that owns it, and does not end the pointer:

```c accepted
struct WEAVEC_ALIASED obj { int kind; struct obj *WEAVEC_OWNED next; };
struct env { struct obj obj; struct env *outer; int value; };
struct heap { struct obj *WEAVEC_OWNED objects; };
void define(struct heap *h, struct env *scope, int value); // may collect
struct env *make_env(struct heap *h);
void two(struct heap *h) {
  struct env *scope = make_env(h);
  define(h, scope, 1);
  define(h, scope, 2);
}
```

An object that was freed anyway reads as zeros, and the checked build stops there.

A function in the same file that only compares the other pointer, or stores it in a member, does not read through it, and is given both:

```c accepted
struct node { struct node *WEAVEC_OWNED next; };
struct list { struct node *WEAVEC_OWNED head; struct node *tail; };
// Goes from the head to the link that owns `n`, and takes the node out.
struct node *WEAVEC_OWNED take(struct list *l, const struct node *n) {
  struct node **link = &l->head;
  while (*link && *link != n)
    link = &(*link)->next;
  struct node *taken = *link;
  if (!taken)
    return NULL;
  *link = taken->next;
  taken->next = NULL;
  return taken;
}
void drop(struct list *l) {
  free(take(l, l->tail));
  l->tail = NULL;
}
```

So is a `WEAVEC_GUARDED` function, whose accesses are checked when it runs.

### In C++

This applies to functions of your program. The standard library copes with such arguments, so `v.push_back(v[0])` is fine. A function that is in the same file is read as if it were given the overlap, and the call is fine if the body would be: one that uses the borrow for the last time before, or while, it changes what the borrow points into.

An object and a member of it that owns something are not passed together either, as in `f(log.lines, log)`, unless the function is in the same file and its body leaves that member of the object alone. An element of the member is the same: `for (Unit &unit : units_) unit.step(*this);` is accepted if `step`, and what it gives the object to, never name `units_`.

```cpp rejected
void append(std::vector<std::string> &to, const std::string &s);
void repeat_first(std::vector<std::string> &v) { append(v, v[0]); }
```

```cpp accepted
void append(std::vector<std::string> &to, const std::string &s);
void repeat_first(std::vector<std::string> &v) {
  const std::string first = v[0];  // a copy the callee cannot reach
  append(v, first);
}
```

#### An algorithm that adds to what it reads

An inserter makes the container grow, and the iterators of the range are left behind:

```cpp rejected
void twice(std::vector<int> &v) {
  std::copy(v.begin(), v.end(), std::back_inserter(v));
}
```

Collect the new elements first, and then append them:

```cpp accepted
void twice(std::vector<int> &v) {
  const std::vector<int> copy = v;
  v.insert(v.end(), copy.begin(), copy.end());
}
```

#### Two elements of one container

Two elements that a call is given may be one. A test that they are two is enough: of their indexes, their keys, two iterators, or the addresses of two references. So is a loop whose second counter starts above the first, and `v[i]` beside `v[i + 1]`:

```cpp accepted
struct Account { std::string owner; long cents = 0; std::vector<std::string> log; };
void move(Account &from, Account &to, long cents) {
  from.cents -= cents;
  to.cents += cents;
  from.log.push_back("to " + to.owner);
  to.log.push_back("from " + from.owner);
}
bool transfer(std::vector<Account> &all, std::size_t from, std::size_t to, long cents) {
  if (from == to || from >= all.size() || to >= all.size())
    return false;
  move(all[from], all[to], cents);
  return true;
}
```

#### Two members of one struct

The members of a struct of references are apart, as two arguments are. A function that is given one relies on that, so it is checked where the struct is made:

```cpp rejected
struct Merge { std::vector<std::string> &into; const std::string &line; };
void merge(Merge m);
void repeat_first(std::vector<std::string> &v) { merge({v, v[0]}); }
```

```cpp accepted
struct Merge { std::vector<std::string> &into; const std::string &line; };
void merge(Merge m) {
  m.into.clear();
  m.into.push_back(m.line);  // 'line' is not in 'into'
}
void repeat_first(std::vector<std::string> &v) {
  const std::string first = v[0];
  merge({v, first});
}
```

A class whose constructor binds two reference members is the same.

#### An object that holds a view of itself

A function that is given an object takes the views in it to point elsewhere: it may change `item.name` and go on with what it read from `item.word`. So an object whose view points into itself is not given to one that may change it:

```cpp rejected
struct Item { std::string name; std::string_view word; };
void rename(Item &item);
void first_word() {
  Item item{"two words", ""};
  item.word = std::string_view(item.name).substr(0, 3);
  rename(item);
}
```

```cpp accepted
struct Item { std::string name; std::size_t word = 0; };  // the word's length
void rename(Item &item);
void first_word() {
  Item item{"two words"};
  item.word = 3;
  rename(item);
}
```

The same goes for a struct with a text and an output, `Context{out, out}`, when the text is in the output. Copy the text first.

#### An object that holds a callback

A callback changes what it captured whenever the object that holds it runs it. So the object is not given a reference to that, nor is its member function:

```cpp rejected
struct Bus {
  std::vector<std::function<void()>> handlers;
  int seen = 0;
  void emit(const std::string &item) {
    for (const auto &handler : handlers)
      handler();
    seen += static_cast<int>(item.size());
  }
};
void announce() {
  std::vector<std::string> items{"a", "b"};
  Bus bus;
  bus.handlers.push_back([&] { items.clear(); });
  bus.emit(items[0]);
}
```

Give it a copy. A callback that only reads is fine beside what it reads.

```cpp accepted
struct Bus {
  std::vector<std::function<void()>> handlers;
  int seen = 0;
  void emit(const std::string &item) {
    for (const auto &handler : handlers)
      handler();
    seen += static_cast<int>(item.size());
  }
};
void announce() {
  std::vector<std::string> items{"a", "b"};
  Bus bus;
  bus.handlers.push_back([&] { items.clear(); });
  const std::string first = items[0];
  bus.emit(first);
}
```

An object that has both a view of something and a callback takes the two to be apart: it may call the callback in a loop over the view. So who makes the object, or gives it one of them later, may not give it a callback that changes what it views:

```cpp rejected
class Walk {
public:
  Walk(const std::vector<int> &rows, std::function<void(int)> on) : rows_(rows), on_(std::move(on)) {}
  void run() {
    for (int row : rows_)
      on_(row);
  }
private:
  const std::vector<int> &rows_;
  std::function<void(int)> on_;
};
void twice(std::vector<int> &rows) {
  Walk walk(rows, [&rows](int row) { rows.push_back(row); });
  walk.run();
}
```

```cpp accepted
class Walk {
public:
  Walk(const std::vector<int> &rows, std::function<void(int)> on) : rows_(rows), on_(std::move(on)) {}
  void run() {
    for (int row : rows_)
      on_(row);
  }
private:
  const std::vector<int> &rows_;
  std::function<void(int)> on_;
};
void twice(std::vector<int> &rows) {
  std::vector<int> more;
  Walk walk(rows, [&more](int row) { more.push_back(row); });
  walk.run();
  rows.insert(rows.end(), more.begin(), more.end());
}
```

#### An object beside what it refers to

An object with a reference in it is a way to change what that names. Do not pass it together with the thing itself:

```cpp rejected
struct Trimmer {
  std::vector<int> &rows;
  void run() { rows.pop_back(); }
};
int total(Trimmer &trimmer, const std::vector<int> &rows);
int trimmed(std::vector<int> &rows) {
  Trimmer trimmer{rows};
  return total(trimmer, rows);
}
```

```cpp accepted
struct Trimmer {
  std::vector<int> &rows;
  void run() { rows.pop_back(); }
};
int total(Trimmer &trimmer);  // finds the rows through 'trimmer'
int trimmed(std::vector<int> &rows) {
  Trimmer trimmer{rows};
  return total(trimmer);
}
```

Two objects that refer to the same thing may be passed together: a parser and a checker, each with an `Errors &`. The function that is given both then takes a change through one to be a change of what the other refers to:

```cpp rejected stale-borrow
struct Errors { std::vector<std::string> items; };
struct Parser { Errors &errors; };
struct Checker { Errors &errors; void check(); };
std::size_t run(Parser &parser, Checker &checker) {
  const std::string &first = parser.errors.items[0];
  checker.check();
  return first.size();
}
```

#### What an argument holds

A container of views, or a struct with one, is given together with what the views point into:

```cpp rejected
void append(const std::vector<std::string_view> &words, std::string &text) {
  for (const std::string_view word : words)
    text += word;
}
void repeat(std::string &text) {
  const std::vector<std::string_view> words{text};
  append(words, text);  // 'text' may move while 'words' is read
}
```

Copy what the function reads, or let it build something new:

```cpp accepted
void append(const std::vector<std::string> &words, std::string &text) {
  for (const std::string &word : words)
    text += word;
}
void repeat(std::string &text) {
  const std::vector<std::string> words{text};
  append(words, text);
}
```

#### An algorithm and an element of its range

An algorithm that removes or assigns elements reads what it is given meanwhile:

```cpp rejected
void drop_first(std::vector<std::string> &names) {
  std::erase(names, names[0]);  // compares with an element that it moves
}
```

```cpp accepted
void drop_first(std::vector<std::string> &names) {
  const std::string first = names[0];
  std::erase(names, first);
}
```

#### Two elements of one container

`v[i]` and `v[j]` are one element if `i` is `j`. A function that may change the first while it reads the second is not given both. Pass a copy of what is only read, or take the element out for the call:

```cpp rejected
void append(std::string &to, const std::string &from);
void join(std::vector<std::string> &v, std::size_t i, std::size_t j) {
  append(v[i], v[j]);
}
```

```cpp accepted
void append(std::string &to, const std::string &from);
void join(std::vector<std::string> &v, std::size_t i, std::size_t j) {
  append(v[i], std::string(v[j]));
  append(v[0], v[1]);       // two elements
  std::swap(v[i], v[j]);    // the standard library copes with one
}
```

An element and its container are the same: `append_all(v[i], v)`. Elements that own nothing, such as an `int` or a struct of numbers, may be passed freely.

#### A node and its parent

A node is a part of the tree that owns it, so a function that may change the tree is not given a node of it:

```cpp rejected
struct Node {
  std::vector<std::unique_ptr<Node>> children;
  void remove(const Node &child);
};
void remove_first(Node &node) { node.remove(*node.children.at(0)); }
```

If the program keeps pointers to its nodes, such as each node's parent, declare the class [`WEAVEC_ALIASED`](#owner-path). Then a pointer to a node may be passed and kept:

```cpp accepted
struct WEAVEC_ALIASED Node {
  Node *parent = nullptr;
  std::vector<std::unique_ptr<Node>> children;
  void remove(const Node &child);
};
void remove_first(Node &node) { node.remove(*node.children.at(0)); }
```

#### Callables that change the object

A lambda that changes an object is not passed together with that object, or with a borrow of it. This applies to every function, the standard library's too. Collect the changes, and make them after the call.

```cpp rejected
void duplicate(std::vector<int> &v) {
  std::for_each(v.begin(), v.end(), [&](int x) { v.push_back(x); });
}
```

```cpp accepted
void duplicate(std::vector<int> &v) {
  const std::vector<int> copy = v;
  v.insert(v.end(), copy.begin(), copy.end());
}
```

```cpp rejected
using Value = std::variant<std::string, long>;
void each_word(Value &v, const std::function<void(std::string &)> &fn);
void count(Value &v) {
  each_word(v, [&v](std::string &) { v = 0L; });
}
```

```cpp accepted
using Value = std::variant<std::string, long>;
void each_word(Value &v, const std::function<void(std::string &)> &fn);
void count(Value &v) {
  long words = 0;
  each_word(v, [&words](std::string &) { ++words; });
  v = words;  // changed after the call
}
```

A lambda may look into the object, or change another member of the struct the object is in. Where the callee's body is in the file, it may also add to a map of the object, if what the callee does after the call still stands: a reference to an element of a `std::map` or `std::unordered_map` does, and an iterator of a `std::unordered_map`, which a range-based `for` holds, does not.

```cpp accepted
struct Pool { std::vector<int> items; int total = 0; };
class Registry {
  std::unordered_map<std::string, Pool> pools_;
public:
  Pool &pool(const std::string &name) { return pools_[name]; }  // may add one
  template <class Fn> void each(const std::string &name, Fn &&fn) {
    Pool &pool = pools_[name];
    for (std::size_t i = 0; i < pool.items.size(); ++i) fn(pool.items[i]);
  }
};
void sum_all(Registry &registry) {
  registry.each("in", [&](int item) { registry.pool("sum").total += item; });
}
```

A callable is not given the object it lies in, since it could replace itself while it runs. Call a copy, or keep it where nothing changes: in a `const` member, or in a `static const` table.

```cpp rejected
class Shell {
  std::map<std::string, std::function<void(Shell &)>> commands_;
public:
  void run(const std::string &name) {
    if (auto it = commands_.find(name); it != commands_.end())
      it->second(*this);
  }
};
```

```cpp accepted
class Shell {
  std::string text_;
public:
  void run(const std::string &name) {
    static const std::map<std::string, std::function<void(Shell &)>> commands = {
        {"clear", [](Shell &self) { self.text_.clear(); }}};
    if (auto it = commands.find(name); it != commands.end())
      it->second(*this);
  }
};
```

The same goes for a callable in a local variable: what it runs does not assign to the variable, or add to the container, that holds it. Let the lambda put new work in a second container.

```cpp rejected
void run_all() {
  std::vector<std::function<void()>> todo;
  todo.push_back([&] { todo.push_back([] {}); });
  for (std::size_t i = 0; i < todo.size(); ++i)
    todo[i]();  // may move the callable that runs
}
```

```cpp accepted
void run_all() {
  std::vector<std::function<void()>> todo;
  std::vector<std::function<void()>> more;
  todo.push_back([&] { more.push_back([] {}); });
  for (const auto &run : todo)
    run();
  for (const auto &run : more)
    run();
}
```

In return, a function that takes a callable can rely on it not to touch its other parameters. So a visitor can loop over its own container and call the function it was given.

An object that keeps callbacks, such as an event loop, gives itself to them. The callback takes a parameter where it would capture:

```cpp rejected
class Loop {
public:
  void post(std::function<void()> f) { ready.push_back(std::move(f)); }
  void stop() { stopped = true; }
private:
  std::vector<std::function<void()>> ready;
  bool stopped = false;
};
void start(Loop &loop) {
  loop.post([&loop] { loop.stop(); });
}
```

```cpp accepted
class Loop {
public:
  void post(std::function<void(Loop &)> f) { ready.push_back(std::move(f)); }
  void stop() { stopped = true; }
  void run() {
    const auto now = std::move(ready);
    ready.clear();
    for (const auto &f : now)
      f(*this);  // each callback is given the loop
  }
private:
  std::vector<std::function<void(Loop &)>> ready;
  bool stopped = false;
};
void start(Loop &loop) {
  loop.post([](Loop &l) { l.stop(); });
}
```

<!-- since 0.26.0 -->
Version %VERSION% does not accept a callback that captures the object which keeps it.
<!-- /since -->

Where the object is a local variable of the function, and the function that keeps the callback is in the same file or in a header, the callback may capture it. It may change what the object does not use while it runs a callback:

```cpp accepted
class Button {
public:
  void on_click(std::function<void()> f) { handlers.push_back(std::move(f)); }
  void set_label(std::string text) { label = std::move(text); }
  void click() {
    for (const auto &f : handlers)
      f();
  }
private:
  std::vector<std::function<void()>> handlers;
  std::string label;
};
void press() {
  Button button;
  button.on_click([&] { button.set_label("pressed"); });
  button.click();
}
```

One that adds a handler changes the list that `click` walks:

```cpp rejected
class Button {
public:
  void on_click(std::function<void()> f) { handlers.push_back(std::move(f)); }
  void click() {
    for (const auto &f : handlers)
      f();
  }
private:
  std::vector<std::function<void()>> handlers;
};
void press() {
  Button button;
  button.on_click([&] { button.on_click([] {}); });
  button.click();  // walks 'handlers', to which the callback adds
}
```

#### Globals that a function changes

A function that changes a global is not given a borrow into it, nor the global itself:

```cpp rejected
thread_local std::vector<std::string> names;
void rename(const std::string &name) {
  names.clear();
  names.push_back(name);
}
void keep_first() { rename(names[0]); }
```

```cpp accepted
thread_local std::vector<std::string> names;
void rename(const std::string &name) {
  names.clear();
  names.push_back(name);
}
void keep_first() { rename(std::string(names[0])); }
```

A callback that a `thread_local` keeps may store another callback in its own place while it runs. Call a copy:

```cpp rejected
thread_local std::vector<std::function<void()>> handlers;
void fire() {
  for (const auto &handler : handlers) handler();
}
```

```cpp accepted
thread_local std::vector<std::function<void()>> handlers;
void fire() {
  const auto now = handlers;
  for (const auto &handler : now) handler();
}
```

The same holds in the member functions of a class that has a `thread_local` object, and for a `std::variant` there: copy or move out what you use before you call a function that may change it.

#### Two callables that share an object

A function that is given two callables may give one what the other returned. It takes them to be apart. So one does not change what the other returns a view of:

```cpp rejected
void copy_all(const std::function<std::string_view()> &read,
              const std::function<void(std::string_view)> &write);
void twice() {
  std::string text = "x";
  copy_all([&]() -> std::string_view { return text; },
           [&](std::string_view part) { text += part; });
}
```

```cpp accepted
void copy_all(const std::function<std::string_view()> &read,
              const std::function<void(std::string_view)> &write);
std::string twice() {
  std::string text = "x";
  std::string out;
  copy_all([&]() -> std::string_view { return text; },
           [&](std::string_view part) { out += part; });
  return out;
}
```

#### An iterator into the object

A member function that changes a container is not given an iterator into it, unless its body is right with one: `void remove(iterator it) { all.erase(it); }` is, as it does not use `it` afterwards. Otherwise give it the key, or the index, and let it look again.

```cpp rejected
class Sessions {
  std::unordered_map<std::string, int> all;
  int removed = 0;
  void remove(std::unordered_map<std::string, int>::iterator it) {
    all.erase(it);
    removed += it->second;
  }
public:
  void end(const std::string &id) {
    if (const auto it = all.find(id); it != all.end())
      remove(it);
  }
};
```

```cpp accepted
class Sessions {
  std::unordered_map<std::string, int> all;
  int removed = 0;
  void remove(const std::string &id) {
    if (const auto it = all.find(id); it != all.end()) {
      removed += it->second;
      all.erase(it);
    }
  }
public:
  void end(const std::string &id) {
    if (all.contains(id))
      remove(id);
  }
};
```

**Fix:** a copy, `std::string(v[0])`, where the function only reads the argument and a copy owns all that it holds (likely).

Design: [RFC 0052](/rfcs/0052-what-a-call-may-reach/) and [RFC 0053](/rfcs/0053-callables-and-containers-by-their-loans/).

## iterator-end

This rule is for C++. An iterator may be the end of its container, where there is no element. What looks for something returns the end when it finds nothing, so ask before you read:

```cpp rejected
int port_of(const std::map<std::string, int> &ports, const std::string &name) {
  auto it = ports.find(name);
  return it->second;
}
```

```cpp accepted
int port_of(const std::map<std::string, int> &ports, const std::string &name) {
  auto it = ports.find(name);
  return it == ports.end() ? 0 : it->second;
}
```

Where the element has to be there, say so with `at`. It looks once, and stops the program if there is none:

```cpp accepted
int port_of(const std::map<std::string, int> &ports, const std::string &name) {
  return ports.at(name);
}
```

The rule knows `find`, `lower_bound`, `upper_bound` and `erase` of a container, and the searches of `<algorithm>`, with those in `std::ranges`. Their result may not be read, or given to `erase` or `extract`, before it was compared with the end. `end()` itself may never be:

```cpp rejected
int last(const std::vector<int> &values) { return *values.end(); }
```

Any comparison will do, also one that an `assert` or a function of yours makes. (An `assert` is gone under `NDEBUG`. Then the error comes back in that build.) After a comparison with the end of another container, the iterator is not followed any more.

To remove an element by its key, you need no iterator:

```cpp rejected
void forget(std::map<std::string, int> &ports, const std::string &name) {
  ports.erase(ports.find(name));
}
```

```cpp accepted
void forget(std::map<std::string, int> &ports, const std::string &name) {
  ports.erase(name);
}
```

The rule is about what one function shows. `*values.begin()` of a container that may be empty, `*std::max_element(...)` and an iterator that a function was given are accepted. Those are [checked when the program runs](/reference/reports/#iterator-end).

There is no written fix, since what to do where there is nothing is your decision.

Design: [RFC 0074](/rfcs/0074-iterators-that-may-be-the-end/).

## raw-owner

This rule is for C++. Each block is owned by an object, never by a raw pointer. Then a leak, a double release or a mismatched `delete` cannot be written.

```cpp rejected
struct Item { int id = 0; };
Item *make_item() { return new Item; }
```

```cpp accepted
struct Item { int id = 0; };
std::unique_ptr<Item> make_item() { return std::make_unique<Item>(); }
```

Safe code has no `new`, `delete`, `malloc`, `free` or `strdup`, no explicit destructor call, no `release()` of a smart pointer, and no smart pointer made from a raw pointer.

A `new` that goes straight into a smart pointer is fine: `std::unique_ptr<T>(new T(...))`, or `p.reset(new T)`.

### A handle of C

So is what a C function returns to its caller, `fopen` or one [declared](#foreign-call) `WEAVEC_OWNED`, in a smart pointer with a deleter of yours. `release()` may hand it to the function that closes it, which says whether everything was written:

```cpp accepted
struct Close {
  void operator()(std::FILE *file) const { std::fclose(file); }
};

bool save(const std::string &path, const std::string &text) {
  std::unique_ptr<std::FILE, Close> out(std::fopen(path.c_str(), "w"));
  if (!out)
    return false;
  const bool all =
      std::fwrite(text.data(), 1, text.size(), out.get()) == text.size();
  return std::fclose(out.release()) == 0 && all;
}
```

`std::fclose(out.get())` would close the file twice, and is an error.

### Classes that manage memory

A container or an arena is `WEAVEC_GUARDED`, and so may be a wrapper of a C handle. Safe code uses it like a class of the standard library.

```cpp accepted
class WEAVEC_GUARDED File {  // owns a C library's handle
public:
  explicit File(const char *path) : handle_(std::fopen(path, "r")) {}
  ~File() { if (handle_ != nullptr) std::fclose(handle_); }
  File(const File &) = delete;
  File &operator=(const File &) = delete;
  bool open() const { return handle_ != nullptr; }
private:
  std::FILE *handle_;
};
```

### A coroutine's handle

`std::coroutine_handle` owns a frame as a raw pointer owns a block: nothing says whether the coroutine is still there, or waits. Safe code may hold one, and does not resume it, destroy it or ask whether it is done.

```cpp rejected
#include <coroutine>
void go(std::coroutine_handle<> waiting) { waiting.resume(); }
```

The classes that do are `WEAVEC_GUARDED`: a task type, its promise, and what it awaits. `<weavec/task.h>` has them.

## not-modeled

The rules do not follow some constructs. They reject them, since a guess could be wrong. Write it another way, or make the function `WEAVEC_GUARDED`.

In C, that is a thread whose function the call does not name: write `pthread_create(&t, NULL, worker, &work)`, and put what it is to do in `work`.

### In C++

- `goto`, GNU statement expressions and `setjmp`.
- A coroutine whose caller gets nothing that owns it (a "fire and forget" type, a `std::coroutine_handle`). Return a `weavec::task<void>` from `<weavec/task.h>`, or a type of your own that keeps the handle and destroys it in its destructor.
- The C functions that start threads. Use `std::jthread`.
- Algorithms with a parallel execution policy, and OpenMP.
- A guard made with `std::adopt_lock` or from another guard.
- `std::make_shared` of an array (`T[]`), whose block also holds the counts. Give a `std::shared_ptr<T[]>` what `std::make_unique<T[]>(n)` makes, or share a `std::vector`.

```cpp rejected
int count_down(int n) {
again:
  if (--n > 0)
    goto again;
  return n;
}
```

```cpp accepted
int count_down(int n) {
  while (--n > 0) {
  }
  return n;
}
```

To take two locks, use a `std::scoped_lock`, which takes them in a safe order:

```cpp rejected
void both(std::mutex &a, std::mutex &b) {
  std::lock(a, b);
  std::unique_lock first(a, std::adopt_lock);
  std::unique_lock second(b, std::adopt_lock);
}
```

```cpp accepted
void both(std::mutex &a, std::mutex &b) {
  const std::scoped_lock locks(a, b);
}
```

## thread-send

What you give a thread by value has to be _sendable_: it owns what it holds, and every pointer in it points to something that two threads can use. This covers the arguments of `std::thread`, `std::jthread` and `std::async`, and what the lambda captures by copy.

```cpp rejected
struct State { std::map<int, std::string> names; };
void start() {
  auto state = std::make_shared<State>();
  std::jthread a([state] { state->names[1] = "a"; });
}
```

Both threads could change `names` at once. Either nobody changes it, or a lock guards it:

```cpp accepted
struct State { std::map<int, std::string> names; };
class Names {
  std::mutex mu_;
  std::map<int, std::string> names_;
public:
  void set(int key, std::string name) {
    const std::lock_guard lock(mu_);
    names_[key] = std::move(name);
  }
};
void start() {
  auto snapshot = std::make_shared<const State>();  // nobody changes it
  std::jthread a([snapshot] { (void)snapshot->names.size(); });
  auto names = std::make_shared<Names>();  // locks its members
  std::jthread b([names] { names->set(1, "a"); });
}
```

### Passing a `std::function` to a thread

Its type does not say what it captured. Mark the parameter `WEAVEC_SENDS`, and callers can only pass one that captured sendable values.

```cpp rejected
void run(std::function<void()> task) {
  std::jthread worker(task);
}
```

```cpp accepted
void run(std::function<void()> WEAVEC_SENDS task) {
  std::jthread worker(std::move(task));
}
```

A function that queues work for another thread, such as a pool's `submit`, takes it the same way. So does one that keeps a callable in a class with a mutex, which any thread may run, whether it is kept as it is or inside a struct or a map:

```cpp rejected
struct Entry { int id; std::function<void()> run; };
class Bus {
  std::mutex mu_;
  std::vector<Entry> entries_;
public:
  void add(int id, std::function<void()> f) {
    const std::lock_guard lock(mu_);
    entries_.push_back(Entry{id, std::move(f)});
  }
};
```

### Coroutines and threads

The type of a task does not say what its coroutine keeps, so none is handed to a thread. Give the thread what the coroutine is made from:

```cpp rejected
#include <weavec/task.h>
weavec::task<void> work(std::string name);
void start() {
  std::jthread worker([task = work("a")]() mutable { weavec::run(std::move(task)); });
}
```

```cpp accepted
#include <weavec/task.h>
weavec::task<void> work(std::string name);
void start() {
  std::jthread worker([] { weavec::run(work("a")); });
}
```

### In C

A thread is given one pointer. It may point to:

- something that two threads may use: a struct with a lock, or one whose members are atomic;
- a block that goes with the thread, where the thread's function takes a `void *WEAVEC_OWNED`;
- a local that the function lends until it has joined the thread ([`thread-lent`](#thread-lent)).

A block that goes with the thread may hold no plain pointer to something that this thread goes on using. A local that is lent may, if this function put it there: what it points to is lent too. This one is the caller's:

```c rejected
struct work { int *WEAVEC_BORROWED counts; int n; };
static void *count(void *given) {
  struct work *work = given;
  work->counts[work->n]++;
  return NULL;
}
int start(struct work *work) {
  pthread_t thread;
  if (pthread_create(&thread, NULL, count, work) != 0)
    return 1;
  return pthread_join(thread, NULL);
}
```

Own what it points to, make it a pointer to `const`, or put the counts in the struct:

```c accepted
struct work { const int *WEAVEC_BORROWED in; int n; long total; };
static void *sum(void *given) {
  struct work *work = given;
  for (int i = 0; i < work->n; i++)
    work->total += work->in[i];
  return NULL;
}
long start(const int *in, int n) {
  struct work work = {in, n, 0};
  pthread_t thread;
  if (pthread_create(&thread, NULL, sum, &work) != 0)
    return -1;
  pthread_join(thread, NULL);
  return work.total;
}
```

A block that a thread returns is taken where the thread is joined, in the function that started it: declare the thread's function `void *WEAVEC_OWNED`, and write `pthread_join(thread, &result)`. See [the guide](/guides/safe-c/threads/#take-what-a-thread-returns).

A connection that its thread closes and frees is given away:

```c accepted
struct connection { int fd; };
static void *serve(void *WEAVEC_OWNED given) {
  struct connection *c = given;
  printf("%d\n", c->fd);
  free(c);
  return NULL;
}
int accept_one(int fd) {
  struct connection *c = malloc(sizeof *c);
  if (c == NULL)
    return -1;
  c->fd = fd;
  pthread_t thread;
  if (pthread_create(&thread, NULL, serve, c) != 0) {
    free(c);
    return -1;
  }
  return pthread_detach(thread);
}
```

#### A job for a pool

A pool takes its jobs as `void *WEAVEC_OWNED`, and a job may have the same members as what you give `pthread_create`. `weavec check` and the link follow it to the thread that takes it, through the pool's own file:

```text
main.c:21:16: error: a thread cannot have 'total' in a 'struct job' that another may take: this thread may go on using what that 'long *' points to [weavec-safe:thread-send]
pool.h:6:22: note: a thread takes it from 'job' in what 'lock' of 'struct pool' guards
main.c:7:9: note: give it a buffer of its own ('WEAVEC_OWNED'), which this thread copies when it has the block back, or make it a pointer to 'const'
```

A job that fills a part of one buffer owns a block of its own, and the thread that waits for the jobs copies each into its place.

#### A graph that threads read

A pointer to `const` may lead to a struct with plain pointers in it, such as a tree with a `parent` or a list with a `last`. Threads read it, and none of them changes it: [`thread-share`](#thread-share).

Design: [RFC 0046](/rfcs/0046-thread-safety/), and [RFC 0067](/rfcs/0067-threads-in-safe-c/) for C.

## thread-share

What several threads can reach has to be _shareable_, or never change. The first part is for C++. The part for C follows it.

Shareable means an atomic, a mutex, or a class whose one mutex guards its other members. Never changing means `const`, with no `mutable` member behind it.

### Globals

Every thread can reach a global, a static member or a `static` local. So make it an atomic, `const`, `thread_local`, or a class that locks. This holds even in a program that starts no threads.

```cpp rejected
static std::vector<std::string> Log;
```

```cpp accepted
thread_local std::vector<std::string> Log;
const std::vector<int> Primes{2, 3, 5};
static std::atomic<int> Requests{0};
```

You use a `thread_local` in place, by its name or through a function that returns it, as in `static Registry &local() { thread_local Registry r; return r; }`.

A `const` global may hold views, such as `std::string_view`, if they come from string literals or from other globals:

```cpp accepted
struct Case { std::string_view source, expected; };
const std::vector<Case> Cases{{"1 + 1", "2"}, {"2 * 3", "6"}};
```

It may hold callables, if they are written where it is initialized: functions, and lambdas that are not `mutable` and capture only values that never change.

```cpp accepted
const std::map<char, std::function<double(double, double)>> Operators{
    {'+', [](double a, double b) { return a + b; }},
    {'*', [](double a, double b) { return a * b; }}};
```

If code outside the rules looks after a global, mark it `WEAVEC_GUARDED`. The audit lists who uses it.

**Fix:** `const` on a global that is never assigned (certain).

### `this` in a thread

A thread that outlives the function shares the object with everyone who has it. The class has to lock its members.

```cpp rejected
class Worker {
  std::vector<std::string> names_;
  std::jthread thread_;
public:
  Worker() : thread_([this] { names_.push_back("x"); }) {}
  Worker(const Worker &) = delete;
  Worker &operator=(const Worker &) = delete;
};
```

```cpp accepted
class Worker {
  std::mutex mu_;
  std::vector<std::string> names_;
public:
  void add(std::string name) {
    const std::lock_guard lock(mu_);
    names_.push_back(std::move(name));
  }
  void start() {
    std::jthread t([this] { add("x"); });
  }
};
```

A thread that ends before the function does needs no lock: it [borrows the members](#thread-lent) that it uses.

### Derived classes

An object behind a pointer to a base class may be of any class derived from it, so each of these has to be shareable too. The compiler checks those of the same file. `weavec check` and the link check those of the other files, and name the class and the member:

```text
handler.cpp:9:20: error: 'Counting' is derived from 'Handler', and is not safe to share [weavec-safe:thread-share]
counting.cpp:8:15: note: 'text_' could be changed by two threads with no lock; give the class a 'std::mutex' member, or make the member a 'std::atomic'
```

### Parameters

A thread may borrow what a parameter refers to if it ends before the function does: a local of the function holds the thread object.

```cpp accepted
void scan(const std::vector<int> &data) {
  std::jthread a([&data] { (void)data.size(); });
  std::jthread b([&data] { (void)data.front(); });
}
```

A thread that goes on after the function has to share the data, since the caller may change it or end it.

```cpp rejected
std::jthread scan(const std::vector<int> &data) {
  return std::jthread([&data] { (void)data.size(); });
}
```

```cpp accepted
std::jthread scan(std::shared_ptr<const std::vector<int>> data) {
  return std::jthread([data] { (void)data->size(); });
}
```

Make a `std::shared_ptr<const T>` with `std::make_shared<const T>`. You can also convert a `std::shared_ptr<T>` that nobody else holds.

### C functions with hidden state

`strtok`, `localtime`, `rand` and `strerror` share state between calls, so safe code does not call them. Use the `_r` forms, `<random>`, `<chrono>` or `std::generic_category().message(errno)`.

`setlocale`, `setenv`, `unsetenv` and `putenv` have no replacement. Call them before the first thread starts: the program checks when it runs, and stops with `use-while-shared` if another thread is running.

### In C

#### Globals

A global that only the first thread uses needs nothing. If a function that a thread may run uses it too, one of these has to be so:

- It is `_Atomic`, `const` or `_Thread_local`.
- It is a struct with a lock ([`lock-held`](#lock-held)).
- It is `static`, and each use of it is under one lock of the file.
- Only the function that `pthread_once` calls sets it, and each use comes after such a call.
- Threads only read it, and nobody keeps its address. The other functions change it before a thread starts or after it was joined: options that `main` parses, for example. The program checks that when it runs ([`use-while-shared`](/reference/reports/#use-while-shared)).

```c rejected
static int requests;
static void *serve(void *unused) {
  requests++;
  return NULL;
}
int start(void) {
  pthread_t thread;
  return pthread_create(&thread, NULL, serve, NULL);
}
```

```c accepted
static _Atomic int requests;
static bool verbose;
static void *serve(void *unused) {
  requests++;
  if (verbose)
    puts("served");
  return NULL;
}
int main(int argc, char **argv) {
  verbose = argc > 1;
  pthread_t thread;
  if (pthread_create(&thread, NULL, serve, NULL) != 0)
    return 1;
  pthread_join(thread, NULL);
  return 0;
}
```

An option of another file is declared in a header that both include. A link and `weavec check` compare the files, and name the one that keeps the address of such a global.

#### What threads read

Threads may be given a pointer to `const` to a struct, and follow the pointers in it. `const` covers the struct and what it owns, but not what a plain pointer in it leads to. So `weavec check` and the link look at every function that a thread runs, in all files, for one that changes an object of such a type:

```c
struct node {
  struct node *next;
  long seen;
};
struct work { const struct node *first; };
static void *visit(void *given) {
  struct work *work = given;
  if (work->first->next)
    work->first->next->seen++;
  return NULL;
}
int main(void) {
  struct node last = {NULL, 0};
  struct node first = {&last, 0};
  struct work work = {&first};
  pthread_t a, b;
  if (pthread_create(&a, NULL, visit, &work) != 0)
    return 1;
  if (pthread_create(&b, NULL, visit, &work) == 0)
    pthread_join(b, NULL);
  pthread_join(a, NULL);
  return 0;
}
```

```text
visit.c:9:24: note: it is changed here, in 'visit', which a thread runs
```

Change it before the threads start or after they were joined, make the member `_Atomic`, or give the struct a lock. The same holds for bytes and numbers: if a struct has a `char *name`, a thread reads it through a `const char *`.

#### A lock that is made or destroyed

`pthread_mutex_init` and `pthread_mutex_destroy` are for an object that no other thread has. A function that calls one for its parameter says `WEAVEC_UNSHARED`, and its callers have to have the object for themselves. `weavec fix` writes it.

```c accepted
struct counter {
  pthread_mutex_t lock;
  long value;
};
int counter_init(struct counter *WEAVEC_UNSHARED c) {
  c->value = 0;
  return pthread_mutex_init(&c->lock, NULL);
}
```

#### C functions with hidden state

`strtok`, `localtime`, `rand` and `strerror` keep a state of their own between calls. In a function that a thread may run, use `strtok_r`, `localtime_r`, `rand_r` and `strerror_r`.

Call `setlocale`, `setenv`, `unsetenv` and `putenv` before the first thread starts: the program checks when it runs, and stops with `use-while-shared` if another thread is running.

Design: [RFC 0046](/rfcs/0046-thread-safety/), and [RFC 0067](/rfcs/0067-threads-in-safe-c/) for C.

## thread-lent

While a thread borrows a local, a parameter or a member, the function leaves it alone.

```cpp rejected
std::size_t used_meanwhile() {
  std::vector<int> v;
  std::jthread t([&v] { v.push_back(1); });
  return v.size();
}
```

The local is yours again when the thread has been joined. The simplest way is a scope:

```cpp accepted
std::size_t scoped_worker() {
  std::vector<std::string> lines{"a", "bb"};
  std::size_t total = 0;
  {
    std::jthread worker([&total, &lines] {
      for (const std::string &line : lines)
        total += line.size();
    });
  }  // the thread ends here
  return total + lines.size();
}
```

It also comes back after `join()`, after `get()` or `wait()` on a `std::async` future, and after a loop that joins every thread of a container.

If the thread only reads the local, the function and other threads can read it too. Nobody can write it.

### Parts of an array

A thread that has a part of an array leaves the rest to the others. The parts have to be cut in a way that shows that they share no element, as `<weavec/parts.h>` does:

```cpp accepted
#include <weavec/parts.h>

void twice(std::vector<int> &values, std::size_t size) {
  std::vector<std::jthread> team;
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([part = weavec::chunk(values, i, size)] {
      for (int &value : part)
        value *= 2;
    });
}
```

A thread for each element needs no parts: `for (Item &item : items) team.emplace_back([&item] { work(item); });` lends each thread its own, over a container, an array or a span. In the same turn, `item` belongs to the thread once it started.

`weavec::chunks(values, size)` gives all the parts to a range-based `for`, and `weavec::split_at(values, n)` cuts the array in two. `first(n)` and `subspan(n)` of a `std::span` are apart too, if `n` is one number that nothing changes in between, and so are `subspan(i * size, size)` in the turns of a loop that counts a 64-bit `i`. A thread that is given the whole array and the numbers `begin` and `end` has all of it:

```cpp rejected
void twice(std::vector<int> &values) {
  const std::size_t half = values.size() / 2;
  std::jthread worker([&values, half] {
    for (std::size_t i = 0; i < half; ++i)
      values[i] *= 2;
  });
  for (std::size_t i = half; i < values.size(); ++i)
    values[i] *= 2;
}
```

### Parameters and members

What a parameter refers to is lent like a local, and so is a member of the object that a member function runs on, to a thread that a local of the function holds:

```cpp accepted
class Table {
  std::vector<double> prices_;
  std::vector<std::string> names_;
public:
  void sort() {
    std::jthread worker([this] { std::ranges::sort(prices_); });
    std::ranges::sort(names_);
  }
};

double sum(const std::vector<double> &values) {
  const std::size_t half = values.size() / 2;
  auto first = std::async(std::launch::async, [&values, half] {
    double sum = 0;
    for (std::size_t i = 0; i < half; ++i)
      sum += values[i];
    return sum;
  });
  double sum = 0;
  for (std::size_t i = half; i < values.size(); ++i)
    sum += values[i];
  return first.get() + sum;
}
```

A caller may pass one object for two parameters. So while a thread writes what one refers to, the function leaves alone what another could share with it, and calls no function it was given:

```cpp rejected
void fill(std::span<int> out, std::span<const int> in) {
  std::jthread worker([out] { out[0] = 1; });
  (void)in[0];
}
```

### A lambda that several threads call

A template may give its callable to several threads. What the lambda's body changes decides, and the error is where it captured that:

```cpp rejected
template <class T, class F> void for_each_parallel(std::vector<T> &items, F f) {
  std::vector<std::jthread> team;
  for (T &item : items)
    team.emplace_back([&f, &item] { f(item); });
}

int count(std::vector<int> &values) {
  int negative = 0;
  for_each_parallel(values, [&negative](int &value) {
    if (value < 0)
      ++negative;
  });
  return negative;
}
```

Make `negative` a `std::atomic<int>`, count with `weavec::parallel_reduce` of [`<weavec/parallel.h>`](/guides/safe-cxx/threads/#run-a-loop-in-several-threads), or let the lambda change only its argument. It may not read what the threads change either: `for_each_parallel(values, [&values](int &value) { value = values[0]; })` is an error, and a copy of `values[0]`, made before the call, is not.

Two lambdas that a function runs at the same time are apart in the same way: `weavec::parallel_invoke([&a] { a.sort(); }, [&b] { b.sort(); })` compiles, and with `a` in both it is an error.

### Elements that refer to one object

Threads may each change an element of their own. If the elements hold spans, references or pointers to what may be changed, two of them may refer to one object:

```cpp rejected
struct Row {
  std::size_t y;
  std::span<int> pixels;
};

void clear(std::vector<Row> &rows) {
  std::vector<std::jthread> team;
  for (Row &row : rows)
    team.emplace_back([&row] { std::ranges::fill(row.pixels, 0); });
}
```

Go over the array that is changed instead, and let the loop cut it:

```cpp accepted
#include <weavec/parts.h>

void clear(std::vector<int> &pixels, std::size_t width) {
  std::vector<std::jthread> team;
  for (std::span<int> row : weavec::chunks(pixels, width))
    team.emplace_back([row] { std::ranges::fill(row, 0); });
}
```

Elements that only read what they refer to (`std::string_view`, `std::span<const int>`) are fine.

### Two threads that write

Give each its own data, and combine the results.

```cpp rejected
void two_writers() {
  std::vector<int> v;
  std::jthread a([&v] { v.push_back(1); });
  std::jthread b([&v] { v.push_back(2); });
}
```

Threads can share one container if each writes only the element at its own index. The index is the counter of the loop that starts them, captured by copy:

```cpp accepted
int slots() {
  std::vector<int> parts(4);
  std::vector<std::jthread> workers;
  for (int i = 0; i < 4; ++i)
    workers.emplace_back([&parts, i] { parts[i] = i * i; });
  for (std::jthread &worker : workers)
    worker.join();
  return parts[3];
}
```

This does not work for `std::vector<bool>`, which packs several elements into a byte.

### In C

A local that `pthread_create` was given is the thread's until it is joined, on every path to a `return`.

```c rejected
struct sum { int from, to; long total; };
static void *add(void *given) {
  struct sum *sum = given;
  for (int i = sum->from; i < sum->to; i++)
    sum->total += i;
  return NULL;
}
long early(void) {
  struct sum sum = {0, 10, 0};
  pthread_t thread;
  if (pthread_create(&thread, NULL, add, &sum) != 0)
    return -1;
  return sum.total;
}
```

In a loop, each thread gets an element of its own, and another loop joins them:

```c accepted
struct sum { int from, to; long total; };
static void *add(void *given) {
  struct sum *sum = given;
  for (int i = sum->from; i < sum->to; i++)
    sum->total += i;
  return NULL;
}
long all(void) {
  struct sum sums[4] = {0};
  pthread_t threads[4];
  int started = 0;
  for (; started < 4; started++) {
    sums[started] = (struct sum){10 * started, 10 * started + 10, 0};
    if (pthread_create(&threads[started], NULL, add, &sums[started]) != 0)
      break;
  }
  long total = 0;
  for (int i = 0; i < started; i++)
    pthread_join(threads[i], NULL);
  for (int i = 0; i < started; i++)
    total += sums[i].total;
  return total;
}
```

If the thread only reads the local, other threads may be given it too, and the function may read it.

What the struct points to is lent with it, by whatever name the function reaches it. To give several threads parts of one array, say in the struct how long each part is:

```c rejected
struct part { int *WEAVEC_BORROWED data; };
static void *mark(void *given) {
  struct part *part = given;
  part->data[0] = 1;
  return NULL;
}
void both(int *WEAVEC_COUNTED_BY(8) data) {
  struct part left = {data}, right = {data + 4};
  pthread_t a, b;
  if (pthread_create(&a, NULL, mark, &left) != 0)
    return;
  if (pthread_create(&b, NULL, mark, &right) == 0)
    pthread_join(b, NULL);
  pthread_join(a, NULL);
}
```

```c accepted
struct part { int *WEAVEC_BORROWED WEAVEC_COUNTED_BY(n) data; size_t n; };
static void *mark(void *given) {
  struct part *part = given;
  for (size_t i = 0; i < part->n; i++)
    part->data[i] = 1;
  return NULL;
}
void both(int *WEAVEC_COUNTED_BY(8) data) {
  struct part left = {data, 4}, right = {data + 4, 4};
  pthread_t a;
  if (pthread_create(&a, NULL, mark, &left) != 0)
    return;
  mark(&right);
  pthread_join(a, NULL);
}
```

The program compares the parts when a thread starts, and when a function is called with one while a thread runs ([`overlap-while-shared`](/reference/reports/#overlap-while-shared)). While the thread runs, use the array only through such a function.

A struct that holds the handles of its threads, such as a pool, may leave the function while they run. What a call keeps in it (`pool_new(&options)`, with `WEAVEC_ESCAPES` on the parameter) is lent until the pool is released. The pool is released after a call that joins its threads. If a thread still runs when an object that it was given is released, the program stops ([`release-while-shared`](/reference/reports/#release-while-shared)).

Design: [RFC 0046](/rfcs/0046-thread-safety/), and [RFC 0067](/rfcs/0067-threads-in-safe-c/) for C.

## lock-held

In a class or a struct with one mutex, the mutex guards every other member. Take the lock before you use them. The first part is for C++. The part for C follows it.

```cpp rejected
class Queue {
  std::mutex mu_;
  std::vector<std::string> items_;
public:
  std::size_t drain() {
    const std::size_t n = items_.size();
    items_.clear();
    return n;
  }
};
```

```cpp accepted
class Queue {
  std::mutex mu_;
  std::vector<std::string> items_;
public:
  std::size_t drain() {
    const std::lock_guard lock(mu_);
    const std::size_t n = items_.size();
    items_.clear();
    return n;
  }
};
```

Members that are themselves shareable, such as atomics, and `const` members need no lock. Neither do the members in a constructor or a destructor, unless a thread is already running. Under a `std::shared_lock`, you can only read.

### Lock with a guard

Use a `std::lock_guard`, `std::scoped_lock`, `std::unique_lock` or `std::shared_lock`, and never `lock()` by hand. A guard unlocks on every path.

```cpp rejected
class Counter {
  std::mutex mu_;
  int value_ = 0;
public:
  void add() {
    mu_.lock();
    ++value_;
    mu_.unlock();
  }
};
```

```cpp accepted
class Counter {
  std::mutex mu_;
  int value_ = 0;
public:
  void add() {
    const std::lock_guard lock(mu_);
    ++value_;
  }
};
```

### Waiting

The predicate that you pass to `wait` runs with the lock held, so it can use the members.

```cpp accepted
class Queue {
  std::mutex mu_;
  std::condition_variable ready_;
  std::vector<std::string> items_;
public:
  void push(std::string item) {
    {
      const std::lock_guard lock(mu_);
      items_.push_back(std::move(item));
    }
    ready_.notify_one();
  }
  std::string pop() {
    std::unique_lock lock(mu_);
    ready_.wait(lock, [this] { return !items_.empty(); });
    std::string item = std::move(items_.back());
    items_.pop_back();
    return item;
  }
};
```

The same goes for a lambda with a name, if the lock is held at each place where it is called or passed.

### A lock behind a pointer

What several threads own together is often a struct with its lock in a `std::shared_ptr`. Lock it where it is, and use its members by the same path.

```cpp accepted
class Queue {
  struct Core {
    std::mutex mutex;
    std::vector<std::string> items;
  };
  std::shared_ptr<Core> core_ = std::make_shared<Core>();
public:
  void rename(const std::string &from, const std::string &to) {
    const std::lock_guard lock(core_->mutex);
    for (std::string &item : core_->items)
      if (item == from)
        item = to;
  }
};
```

A guard locks the object that the pointer had when the guard was made. After the pointer has another one, or none, nothing in it is locked, and the guard would unlock a mutex that may be gone. So the pointer keeps its object until the guard's scope ends.

```cpp rejected
class Settings {
  struct Core {
    std::mutex mutex;
    std::vector<std::string> names;
  };
  std::unique_ptr<Core> core_ = std::make_unique<Core>();
public:
  void reset() {
    const std::lock_guard lock(core_->mutex);
    core_ = std::make_unique<Core>();
    core_->names.push_back("default");
  }
};
```

```cpp accepted
class Settings {
  struct Core {
    std::mutex mutex;
    std::vector<std::string> names;
  };
  std::unique_ptr<Core> core_ = std::make_unique<Core>();
public:
  void reset() {
    const std::lock_guard lock(core_->mutex);
    core_->names.clear();
    core_->names.push_back("default");
  }
};
```

An element that is found by an index needs a name first: `Shard &shard = *shards_[i];`, then `std::lock_guard lock(shard.mutex);`.

### At a `co_await`

The next coroutine to run in the thread may take the same lock, and would wait for it forever. So no guard is alive at a `co_await`. Take what you need out of the lock first.

```cpp rejected
#include <weavec/task.h>
class Queue {
  std::mutex mu_;
  std::vector<std::string> items_;
public:
  weavec::task<void> push(std::string item) {
    const std::lock_guard lock(mu_);
    co_await weavec::yield();
    items_.push_back(std::move(item));
  }
};
```

```cpp accepted
#include <weavec/task.h>
class Queue {
  std::mutex mu_;
  std::vector<std::string> items_;
public:
  weavec::task<void> push(std::string item) {
    co_await weavec::yield();
    const std::lock_guard lock(mu_);
    items_.push_back(std::move(item));
  }
};
```

### Trying to lock

After `std::try_to_lock`, `try_lock()` or a wait with a timeout, the guard may not hold the lock. Test it. The members can be used where the test says that it does.

```cpp accepted
class Queue {
  std::mutex mu_;
  std::vector<std::string> items_;
public:
  bool try_push(std::string item) {
    const std::unique_lock lock(mu_, std::try_to_lock);
    if (!lock)
      return false;
    items_.push_back(std::move(item));
    return true;
  }
};
```

### Helpers that expect the lock

Take the guard by reference. Callers then have to hold it. A lock of its own in the helper would wait forever for the one that its caller holds, and the compiler rejects the call where it can see both.

```cpp accepted
class Queue {
  std::mutex mu_;
  std::vector<std::string> items_;
  void trim(std::unique_lock<std::mutex> &lock) {
    if (items_.size() > 100)
      items_.clear();
  }
public:
  void push(std::string item) {
    std::unique_lock lock(mu_);
    items_.push_back(std::move(item));
    trim(lock);
  }
};
```

A helper may also release the lock while it does something slow. It holds the lock again wherever it returns, and its caller's borrows into what the lock guards end at the call, since other threads may have changed it:

```cpp accepted
class Log {
  std::mutex mu_;
  std::vector<std::string> lines_;
  void flush(std::unique_lock<std::mutex> &lock) {
    const std::vector<std::string> lines = std::move(lines_);
    lines_ = {};
    lock.unlock();
    for (const std::string &line : lines)
      std::printf("%s\n", line.c_str());
    lock.lock();
  }
public:
  void add(std::string line) {
    std::unique_lock lock(mu_);
    lines_.push_back(std::move(line));
    flush(lock);
  }
};
```

Nothing that the lock guards is given to such a helper beside the guard. A helper in another file, which may release the lock for all its callers see, takes the guard by reference to `const` if it does not.

In a class with many helpers, put what the lock guards into a struct of its own, and let the helpers take that struct. No helper can forget the lock, and none can take it twice, which would stop the program for good.

```cpp accepted
class Queue {
  struct State {
    std::vector<std::string> items;
    std::size_t pushed = 0;
  };
  std::mutex mu_;
  State state_;
  static void trim(State &state) {
    if (state.items.size() > 100)
      state.items.clear();
  }
public:
  void push(std::string item) {
    const std::lock_guard lock(mu_);
    state_.items.push_back(std::move(item));
    ++state_.pushed;
    trim(state_);
  }
};
```

### More than one mutex

The compiler cannot tell which mutex guards what. Give each one a class of its own, with the members that it guards. This small template does that for any value:

```cpp accepted
template <class T> class Locked {
  mutable std::mutex mu_;
  T value_;
public:
  explicit Locked(T value) : value_(std::move(value)) {}
  template <class F> auto with(F f) {
    const std::lock_guard lock(mu_);
    return f(value_);
  }
};
```

### In C

A struct with one `pthread_mutex_t`, `pthread_rwlock_t`, `pthread_spinlock_t` or `mtx_t` is guarded by it, member by member.

```c rejected
struct counter {
  pthread_mutex_t lock;
  long value;
};
void counter_add(struct counter *c) { c->value++; }
```

```c accepted
struct counter {
  pthread_mutex_t lock;
  long value;
};
void counter_add(struct counter *c) {
  pthread_mutex_lock(&c->lock);
  c->value++;
  pthread_mutex_unlock(&c->lock);
}
```

No lock is needed for an atomic or a `const` member, for one that nothing changes once other threads have the object, or for an object that no other thread has: a local, a block that the function just made, or one that it owns.

The last kind of member is found by what the file does with it. For one that owns a block, such as a name, that includes the text: read it as `const char *`. If the struct is in a header, the link and `weavec check` compare the files. A member that one of them reads without the lock and another changes is this error too, with both places.

An access reads more than its text shows. `p->items[i]` also reads the count that bounds `items`, and a member of a tagged union reads the tag. If those change under the lock, the access needs it.

C has no guard that unlocks on every path, so these are errors too: taking the lock twice, giving it back twice, and returning while it is held.

#### A lock of the file

A `static` global that one function changes under a `static` lock is guarded by that lock. The other uses are the ones to look at:

```c rejected
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static long total;
static void *add(void *unused) {
  pthread_mutex_lock(&lock);
  total++;
  pthread_mutex_unlock(&lock);
  return NULL;
}
long current(void) { return total; }
int start(void) {
  pthread_t thread;
  return pthread_create(&thread, NULL, add, NULL);
}
```

`main` needs no lock before it starts a thread and after it has joined each. The program checks that when it runs ([`use-while-shared`](/reference/reports/#use-while-shared)).

#### Helpers that expect the lock

Say so with `WEAVEC_LOCKED` on the parameter. The callers then have to hold the lock. `weavec fix` writes it where every call in the file does.

```c accepted
struct job { struct job *WEAVEC_OWNED next; int id; };
struct queue {
  pthread_mutex_t lock;
  struct job *WEAVEC_OWNED head;
};
static struct job *WEAVEC_OWNED take(struct queue *WEAVEC_LOCKED q) {
  struct job *job = q->head;
  if (job != NULL) {
    q->head = job->next;
    job->next = NULL;
  }
  return job;
}
struct job *WEAVEC_OWNED queue_pop(struct queue *q) {
  pthread_mutex_lock(&q->lock);
  struct job *job = take(q);
  pthread_mutex_unlock(&q->lock);
  return job;
}
```

A `static` function that takes the lock and leaves it to its caller, or gives it back, needs nothing: `static void enter(struct queue *q) { pthread_mutex_lock(&q->lock); }`. The address of the lock may go to such a function, and to those of the library. It may not be stored, or go to a function of another file.

A `WEAVEC_LOCKED` helper may wait, or give the lock back while it does something slow, if it holds the lock again when it returns. Other threads may change what the lock guards meanwhile, so read `q->head` again after the call.

If the helper also gets one of the nodes that the lock guards, and links it, mark that parameter `WEAVEC_ESCAPES`. Callers then give it a node that they found while they hold the lock, or one of their own:

```c accepted
struct entry { struct entry *WEAVEC_OWNED next; struct entry *older; int id; };
struct cache {
  pthread_mutex_t lock;
  struct entry *WEAVEC_OWNED all;
  struct entry *newest;
};
static void make_newest(struct cache *WEAVEC_LOCKED c,
                        struct entry *WEAVEC_ESCAPES e) {
  if (e != c->newest)
    e->older = c->newest;
  c->newest = e;
}
void use_first(struct cache *c) {
  pthread_mutex_lock(&c->lock);
  if (c->all != NULL)
    make_newest(c, c->all);
  pthread_mutex_unlock(&c->lock);
}
```

#### What you took out

A pointer into what the lock guards ends when the lock is given back. Copy what you need, or take the block out and own it, as `queue_pop` does.

```c rejected stale-borrow
struct user { int id; char name[32]; };
struct users {
  pthread_mutex_t lock;
  struct user *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) all;
  int count;
};
int first_id(struct users *u) {
  pthread_mutex_lock(&u->lock);
  struct user *first = u->count > 0 ? &u->all[0] : NULL;
  pthread_mutex_unlock(&u->lock);
  return first != NULL ? first->id : -1;
}
```

Design: [RFC 0046](/rfcs/0046-thread-safety/), and [RFC 0067](/rfcs/0067-threads-in-safe-c/) for C.

## defined

This is not a rule. It says what the remaining operations do in a safe function, where C or C++ alone would leave the result undefined.

| Operation | What happens |
| --- | --- |
| Signed overflow | Wraps around |
| A shift by too much | The count is taken modulo the width |
| A floating-point value too large for the integer | The nearest integer. NaN gives 0 |
| A local that was never assigned | Zero |
| An endless loop | Runs forever |
| Assigning an object to one that it overlaps | Copied as it was |
| Division by zero | Stops with `division-by-zero` |
| The lowest integer divided by -1 | Stops with `division-overflow` |
| `std::unreachable()`, `__builtin_unreachable()` | Stops with `unreachable` |
| A function that ends without returning its value | Stops with `missing-return` |
| A stack that is full | Stops with `stack-exhaustion` |

`-fweavec-safe` refuses flags that would change this, such as `-ffast-math`, `-Ofast` and `-fno-wrapv`.

### Warnings that are errors

In a file compiled with `-fweavec-safe`, these warnings of Clang's are errors:

| Warning | It means |
| --- | --- |
| `-Wreturn-type` | A path returns no value |
| `-Winvalid-noreturn` | A `noreturn` function returns |
| `-Wformat`, `-Wformat-security`, `-Wformat-nonliteral` | A format does not match its arguments, or is not a literal, so nothing can compare them. A function that takes a format says `__attribute__((format(printf, 1, 2)))`; without it the error is [`variadic`](#variadic) |
| `-Wuninitialized`, `-Wsometimes-uninitialized` | A local is read that nothing assigned, or that one side of a branch leaves unassigned. It would read as zero, which is seldom what was meant. Give it its value where you declare it |
| `-Wunsequenced` | One expression changes an object twice, in no fixed order |
| `-Wdeprecated-non-prototype` | In C, a call of a function declared without parameters |

They keep Clang's own name:

```text
sign.c:5:1: error: non-void function does not return a value in all control paths [-Werror,-Wreturn-type]
```

`weavec explain undefined` goes through every item in the standards' lists of undefined behavior.

Design: [RFC 0051](/rfcs/0051-nothing-undefined/).

## exempt

`weavec check --deny-exempt` reports each part of the project that the rules do not cover. The compiler has no such error: these parts compile.

```text
src/platform.c:14: error: 'read_registers' is exempt from the rules (WEAVEC_GUARDED) [weavec-safe:exempt]
```

It reports:

- A function marked `WEAVEC_GUARDED` or `WEAVEC_UNSAFE`. Write it as safe code. If only some of it cannot be safe, move that part to a function of its own.
- A function that nothing marks as safe. Compile the file with `-fweavec-safe`, or write `WEAVEC_SAFE_FILE` after its includes.
- A file built with `-fno-weavec`.
- A `WEAVEC_FOREIGN` contract. Nothing compares it with the library it describes, so somebody has to have read both. Put your contracts in one header, or compile the library with WeaveC, which needs none.

Allow what has to stay by its file or directory, so that the check rejects the next one: `weavec check --allow-exempt=src/platform`.

Design: [RFC 0059](/rfcs/0059-check-the-project/).

## definition-mismatch

Two safe files that share a type, a function or a global have to agree on what it is. The link compares them, and fails if they do not.

```text
weavec-cc: error: 'Entry' is defined differently in two safe units [weavec-safe:definition-mismatch]
cache.cpp:7:8: note: here it is 8 bytes: 'long hits' (cache.o)
index.cpp:8:8: note: here it is 56 bytes: 'std::array<long, 6> slots', 'long hits' (index.o)
weavec-cc: note: a program has one definition of each name: put a type only one file uses in an unnamed namespace, or define it in one header both include
```

There are two usual causes:

- **Two types with one name.** Put a type that only one file uses in an unnamed namespace. In C, rename it.
- **One header, compiled two ways.** Compile every file with the same macros.

The comparison covers types and their layout, WeaveC annotations, and the types of functions and globals. It includes the members of archives. A shared library is compared when it is linked itself.

`-fno-weavec-definitions` links without comparing, and says so. Use it only to narrow down a problem.

Design: [RFC 0051](/rfcs/0051-nothing-undefined/).

## foreign-call

Safe code calls a library that WeaveC did not compile only through a _contract_: a declaration that says what the function does with each pointer. Contracts for the C library and POSIX come with WeaveC.

The error comes from the link, since only then is it known who defines the function:

```text
main.o: error: 'lib_fill' is called by safe code and no code WeaveC compiled defines it [weavec-safe:foreign-call]
main.c:10:24: note: called here, in 'main'
main.c:10:24: note: say what it does with what it is given: 'WEAVEC_FOREIGN int lib_fill(char *WEAVEC_COUNTED_BY(n) out, int n);'; or compile its library with weavec-cc; or call it from a function that is not safe
note: 'weavec explain foreign-call' explains this rule
```

A function that neither takes nor returns a pointer needs no contract.

There are three ways out:

1. **Write the contract.** Declare the function again in a header of your own, marked `WEAVEC_FOREIGN`. Include it where you call the function, or everywhere with `-fweavec-contracts=<header>`.
2. **Compile the library with `weavec-cc`.** Its functions are then guarded, and need no contract.
3. **Call it from a `WEAVEC_GUARDED` function.** Nothing checks that call, and the audit lists it.

The note suggests a contract from the names and types. It is a guess, so read the library's documentation and correct it. It cannot know who frees a result, or what a result points into.

### Writing a contract

| The function | Write |
| --- | --- |
| Reads or writes `n` elements | `WEAVEC_COUNTED_BY(n)` |
| Reads or writes `n` bytes | `WEAVEC_SIZED_BY(n)` |
| Reads a string | `WEAVEC_NULL_TERMINATED` |
| Uses one object, or only a handle | Nothing |
| Keeps the pointer | `WEAVEC_ESCAPES` |
| Frees it | `WEAVEC_OWNED` on the parameter |
| Returns something to free | `WEAVEC_OWNED` on the result |
| Returns a pointer into a parameter | `WEAVEC_LIFETIMEBOUND` after that parameter's name |

A parameter that is not a pointer to `const` may be written. The rules then follow the library's objects like your own. A handle that is never closed is [`owner-leak`](#owner-leak), and one used after it was closed is [`owner-moved`](#owner-moved).

```c accepted
struct db;
struct stmt;
WEAVEC_FOREIGN int db_prepare(struct db *db,
                              const char *WEAVEC_NULL_TERMINATED sql,
                              struct stmt *WEAVEC_OWNED *out);
WEAVEC_FOREIGN const char *WEAVEC_NULL_TERMINATED_OR_NULL
db_text(struct stmt *stmt WEAVEC_LIFETIMEBOUND, int column);
WEAVEC_FOREIGN int db_finalize(struct stmt *WEAVEC_OWNED stmt);

int first(struct db *db) {
  struct stmt *WEAVEC_OWNED stmt = NULL;
  int result = -1;
  if (db_prepare(db, "select name from t", &stmt) == 0 && stmt != NULL) {
    const char *text = db_text(stmt, 0);
    result = text != NULL ? text[0] : 0;
  }
  db_finalize(stmt);
  return result;
}
```

### A count behind a pointer

Some functions take a capacity through a pointer, and store the length there. Write `*out_len` as the count. It is read when the call is made.

```c accepted
WEAVEC_FOREIGN int pack(unsigned char *WEAVEC_COUNTED_BY(*out_len) out,
                        unsigned long *out_len,
                        const unsigned char *WEAVEC_COUNTED_BY(in_len) in,
                        unsigned long in_len);

unsigned long packed(const unsigned char *WEAVEC_COUNTED_BY(n) in,
                     unsigned long n) {
  unsigned char out[64];
  unsigned long len = sizeof(out);
  return pack(out, &len, in, n) == 0 ? len : 0;
}
```

### Structs and globals of the library

`WEAVEC_FOREIGN_FIELD` annotates a member of a struct that you cannot edit. The pointer and its count then change together ([`counted-pair`](#counted-pair)). Declare a global again with `WEAVEC_FOREIGN extern`.

```c accepted
struct stream {
  const unsigned char *next_in;
  unsigned avail_in;
  unsigned char *next_out;
  unsigned avail_out;
};
WEAVEC_FOREIGN_FIELD(struct stream, next_in, WEAVEC_COUNTED_BY(avail_in));
WEAVEC_FOREIGN_FIELD(struct stream, next_out, WEAVEC_COUNTED_BY(avail_out));
WEAVEC_FOREIGN int stream_step(struct stream *s);
WEAVEC_FOREIGN extern const char *WEAVEC_NULL_TERMINATED lib_version;

unsigned fill(struct stream *s) {
  unsigned char out[256];
  s->next_out = out;
  s->avail_out = sizeof(out);
  int status = stream_step(s);
  s->next_out = NULL;
  s->avail_out = 0;
  return status == 0 && lib_version[0] == '1' ? out[0] : 0;
}
```

### Callbacks

The callback's type says how much the library passes, and your function declares the same ([`call-args`](#call-args)). If the library keeps the `void *` that goes with it, mark that `WEAVEC_ESCAPES`.

```c accepted
struct loop;
struct app { int events; };
typedef void (*on_data)(void *user, const char *WEAVEC_COUNTED_BY(n) data,
                        size_t n);
WEAVEC_FOREIGN void loop_listen(struct loop *loop, on_data callback,
                                void *WEAVEC_ESCAPES user);

void count(void *user, const char *WEAVEC_COUNTED_BY(n) data, size_t n) {
  struct app *app = (struct app *)user;
  if (n != 0 && data[n - 1] == '\n')
    app->events++;
}
void listen(struct loop *loop, struct app *WEAVEC_ESCAPES app) {
  loop_listen(loop, count, app);
}
```

### Pointers through `...`

No contract can describe these, so this error comes when the file compiles. The call is fine if the function has a `format` attribute, or if no variadic argument holds a pointer. So is a common request of `ioctl` or `fcntl` with the address of an object of its type, such as `ioctl(fd, TIOCGWINSZ, &size)`. Otherwise make it from a `WEAVEC_GUARDED` function.

```c rejected
struct device;
WEAVEC_FOREIGN int device_control(struct device *device, int request, ...);
int name(struct device *device, char *WEAVEC_COUNTED_BY(n) out, size_t n) {
  return device_control(device, 7, out, n);
}
```

```c accepted
struct device;
WEAVEC_FOREIGN int device_control(struct device *device, int request, ...);
int mode(struct device *device, int flags) {
  return device_control(device, 3, flags);
}
WEAVEC_GUARDED int name(struct device *device,
                        char *WEAVEC_COUNTED_BY(n) out, size_t n) {
  return device_control(device, 7, out, n);
}
```

### What is checked when it runs

Before each call, the bytes that the contract mentions are compared with what the caller really has. A call that asks for too much stops with `pointer-out-of-bounds`, and the report names the contract.

A contract is trusted: nothing proves that the library keeps to it. The checked build watches the bytes after each buffer, and stops with `foreign-overflow` if the library wrote past the end. `weavec audit` lists every contract and who relies on it.

### In C++

The same, for `extern "C"` functions and for ordinary functions, in their namespace. References and standard library types need no contract.

```cpp accepted
extern "C" {
WEAVEC_FOREIGN int pack(unsigned char *WEAVEC_COUNTED_BY(*out_len) out,
                        unsigned long *out_len,
                        const unsigned char *WEAVEC_COUNTED_BY(in_len) in,
                        unsigned long in_len);
}
std::vector<unsigned char> packed(const std::vector<unsigned char> &in) {
  std::vector<unsigned char> out(in.size() + 16);
  unsigned long len = out.size();
  if (pack(out.data(), &len, in.data(), in.size()) != 0)
    len = 0;
  out.resize(len);
  return out;
}
```

#### Handles

A `std::unique_ptr` owns the library's handle, and its deleter closes it. The deleter is `WEAVEC_GUARDED`, and so is the function that first takes the handle from the library. Everything else is safe.

```cpp accepted
struct stmt;
extern "C" {
WEAVEC_FOREIGN const char *WEAVEC_NULL_TERMINATED_OR_NULL
db_text(stmt *statement WEAVEC_LIFETIMEBOUND, int column);
WEAVEC_FOREIGN int db_finalize(stmt *statement);
}
struct Finalize {
  WEAVEC_GUARDED void operator()(stmt *statement) const {
    db_finalize(statement);
  }
};
using Statement = std::unique_ptr<stmt, Finalize>;
std::string first(Statement &statement) {
  const char *text = db_text(statement.get(), 0);
  return text != nullptr ? std::string(text) : std::string();
}
```

#### Member functions

You cannot declare a member function again outside its class. If a raw pointer crosses one, call it from a `WEAVEC_GUARDED` function, or compile the library with `weavec-c++`.

#### Pointers through `...`

As in C:

```cpp rejected
struct device;
extern "C" int device_control(device *d, int request, ...);
int name(device *d, std::span<char> out) {
  return device_control(d, 7, out.data(), out.size());
}
```

Design: [RFC 0057](/rfcs/0057-foreign-code-by-contract/).
