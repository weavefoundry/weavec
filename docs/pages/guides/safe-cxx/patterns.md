---
title: Patterns
description: Complete Safe C++ examples to start from, each one compiled by WeaveC. A value class, a tree, a lexer, a class hierarchy, a variant, a cache, callbacks and shared state.
lead: Code to start from. Every example on this page is compiled as safe C++ when the documentation is checked.
---

## A class that owns its data

Take what you keep by value, and move it in. Return a pointer or a reference to what you hold: it is a borrow from the object, and callers are held to that.

```cpp accepted
struct Item {
  int id = 0;
  std::string name;
  std::vector<std::string> tags;
};

class Inventory {
public:
  void add(Item item) { items_.push_back(std::move(item)); }
  const Item *find(int id) const {
    for (const Item &item : items_)
      if (item.id == id)
        return &item;
    return nullptr;
  }
  bool rename(int id, std::string name) {
    for (Item &item : items_)
      if (item.id == id) {
        item.name = std::move(name);   // changes an element, not the vector
        return true;
      }
    return false;
  }
  bool remove(int id) {
    return std::erase_if(items_, [id](const Item &item) {
             return item.id == id;
           }) != 0;
  }
private:
  std::vector<Item> items_;
};
```

## A tree with parent pointers

Children are owned by `std::unique_ptr`. The parent is a plain pointer, for looking and not for changing. Take pointers from the owner after the child is in place, since moving a `unique_ptr` ends the borrows from it.

```cpp accepted
struct Node {
  std::string label;
  std::vector<std::unique_ptr<Node>> children;
  const Node *parent = nullptr;

  Node *add(std::string text) WEAVEC_ESCAPES { // keeps `this` in the child
    auto child = std::make_unique<Node>();
    child->label = std::move(text);
    child->parent = this;
    children.push_back(std::move(child));
    return children.back().get();        // taken from the owner
  }
  int depth() const { return parent != nullptr ? parent->depth() + 1 : 0; }
  std::size_t count() const {
    std::size_t total = 1;
    for (const auto &child : children)
      total += child->count();
    return total;
  }
};
```

## A lexer that returns views

A token with a `std::string_view` points into the source. A function can return such tokens for a source that its caller passed in. When tokens have to outlive the text, give them strings.

```cpp accepted
struct Token { std::string_view text; int line = 0; };

std::vector<Token> lex(std::string_view source) {
  std::vector<Token> tokens;
  std::size_t start = 0;
  int line = 1;
  for (std::size_t i = 0; i <= source.size(); ++i) {
    if (i < source.size() && source[i] != ' ' && source[i] != '\n')
      continue;
    if (i > start)
      tokens.push_back(Token{source.substr(start, i - start), line});
    if (i < source.size() && source[i] == '\n')
      ++line;
    start = i + 1;
  }
  return tokens;                         // views of what the caller keeps
}

struct OwnedToken { std::string text; int line = 0; };

std::vector<OwnedToken> lex_file(const std::string &contents) {
  std::vector<OwnedToken> owned;
  for (const Token &token : lex(contents))
    owned.push_back(OwnedToken{std::string(token.text), token.line});
  return owned;
}
```

## A class hierarchy

A `switch` on a kind and a `static_cast` is fine as it is. The cast is checked when it runs, and a wrong one stops with [`bad-cast`](/reference/reports/#bad-cast). `dynamic_cast` works too, and costs more.

```cpp accepted
enum class Kind { Literal, Binary };
struct Expr {
  Kind kind;
  explicit Expr(Kind k) : kind(k) {}
  virtual ~Expr() = default;
};
struct Literal final : Expr {
  double value = 0;
  Literal() : Expr(Kind::Literal) {}
};
struct Binary final : Expr {
  char op = '+';
  std::unique_ptr<Expr> left, right;
  Binary() : Expr(Kind::Binary) {}
};

double evaluate(const Expr &expr) {
  switch (expr.kind) {
  case Kind::Literal:
    return static_cast<const Literal &>(expr).value;
  case Kind::Binary: {
    const auto &binary = static_cast<const Binary &>(expr);
    const double a = evaluate(*binary.left), b = evaluate(*binary.right);
    return binary.op == '+' ? a + b : a * b;
  }
  }
  return 0;
}
```

## A variant

Use `std::variant` instead of a union. A reference to what it holds ends when you assign the variant.

```cpp accepted
struct Number { double value = 0; };
struct Text { std::string value; };
struct List;
using Value = std::variant<Number, Text, std::unique_ptr<List>>;
struct List { std::vector<Value> items; };

std::size_t size_of(const Value &value) {
  struct Visitor {
    std::size_t operator()(const Number &) const { return 1; }
    std::size_t operator()(const Text &text) const {
      return text.value.size();
    }
    std::size_t operator()(const std::unique_ptr<List> &list) const {
      std::size_t total = 0;
      for (const Value &item : list->items)
        total += size_of(item);
      return total;
    }
  };
  return std::visit(Visitor{}, value);
}
```

## An index instead of a pointer

When objects refer to each other and come and go, keep indices or keys, and look the object up when you need it. A number cannot dangle.

```cpp accepted
struct Employee { std::string name; std::optional<std::size_t> manager; };

class Directory {
public:
  std::size_t add(std::string name, std::optional<std::size_t> manager) {
    people_.push_back(Employee{std::move(name), manager});
    return people_.size() - 1;
  }
  std::string chain(std::size_t who) const {
    std::string out = people_.at(who).name;
    for (auto next = people_.at(who).manager; next;
         next = people_.at(*next).manager)
      out += " < " + people_.at(*next).name;
    return out;
  }
private:
  std::vector<Employee> people_;
};
```

## An LRU cache

The list owns the entries, in the order they were used, and the map finds an entry's place in it. An iterator of a `std::list`, a `std::map` or a `std::set` can be kept in the same object as the container: each element has its own block, which stays where it is while others come and go, and when the cache moves.

```cpp accepted
#include <list>

class Cache {
public:
  explicit Cache(std::size_t capacity) : capacity_(capacity) {}
  const std::string *get(int key) {
    const auto found = places_.find(key);
    if (found == places_.end())
      return nullptr;
    entries_.splice(entries_.begin(), entries_, found->second);
    return &found->second->second;
  }
  void put(int key, std::string value) {
    if (const auto found = places_.find(key); found != places_.end()) {
      found->second->second = std::move(value);
      entries_.splice(entries_.begin(), entries_, found->second);
      return;
    }
    if (entries_.size() == capacity_) {
      places_.erase(entries_.back().first);
      entries_.pop_back();
    }
    entries_.emplace_front(key, std::move(value));
    places_[key] = entries_.begin();
  }
private:
  using Entries = std::list<std::pair<int, std::string>>; // newest first
  std::size_t capacity_;
  Entries entries_;
  std::unordered_map<int, Entries::iterator> places_;
};
```

A `std::vector` moves its elements when it grows, and a `std::string` can hold its characters in itself, so an iterator or a view of one is not kept beside it in an object that may be copied or moved. Keep an index, or an offset and a length:

```cpp rejected escape
struct Line {
  std::string text;
  std::string_view word;
  void first() { word = std::string_view(text).substr(0, text.find(' ')); }
};
```

### A lexer that owns its text

A class that is never copied or moved can keep views of its own parts, if none of its functions changes a part that a view points into ([the exact rules](/reference/rules/escape/#a-view-beside-what-it-points-into)). To load another text, empty the view first:

```cpp accepted
class Words {
public:
  explicit Words(std::string text) : text_(std::move(text)), rest_(text_) {}
  Words(const Words &) = delete;
  Words &operator=(const Words &) = delete;

  std::string_view next() {
    const std::string_view word = rest_.substr(0, rest_.find(' '));
    rest_.remove_prefix(std::min(word.size() + 1, rest_.size()));
    return word;
  }
  void load(std::string text) {
    rest_ = {};
    text_ = std::move(text);
    rest_ = text_;
  }

private:
  std::string text_;
  std::string_view rest_;
};
```

A table of interned names works in the same way: a `std::deque<std::string>` that only grows, and a map with `std::string_view` keys into it.

## Callbacks

Whether a callable is _used_ or _kept_ decides how it captures.

- **Used during the call:** take it as a template parameter, or as a `const std::function<…> &`. It can capture by reference.
- **Held by a local:** a `std::function` variable, or a local container of them, can also capture by reference, since both end with the function. That covers a recursive lambda and a local table of commands.
- **Kept for later:** take a `std::function` by value. It captures by value: copies, moved objects, or a `std::shared_ptr`. It cannot capture a reference or a pointer, and it can capture `this` only if it is kept in a member of the same object, whose class has no copies.

```cpp accepted
template <typename F>
void each_even(const std::vector<int> &values, F visit) {
  for (int value : values)
    if (value % 2 == 0)
      visit(value);
}

int sum_changed(const std::vector<int> &values,
                const std::function<int(int)> &change) {
  int total = 0;
  for (int value : values)
    total += change(value);
  return total;
}

int use(const std::vector<int> &values) {
  int evens = 0;
  each_even(values, [&](int) { ++evens; });  // used during the call
  const int scale = 3;
  return evens +
         sum_changed(values, [&](int value) { return value * scale; });
}

class Button {
public:
  void on_click(std::function<void()> handler) {
    handlers_.push_back(std::move(handler));
  }
  void click() const {
    for (const auto &handler : handlers_)
      handler();
  }
private:
  std::vector<std::function<void()>> handlers_;
};

void wire(Button &button, std::shared_ptr<int> clicks) {
  button.on_click([clicks] { ++*clicks; });  // kept: captures by value
}
```

A recursive lambda is a `std::function` that captures itself:

```cpp accepted
struct Item {
  int weight = 0;
  std::vector<Item> parts;
};

int total_weight(const Item &root) {
  int total = 0;
  std::function<void(const Item &)> visit = [&](const Item &item) {
    total += item.weight;
    for (const Item &part : item.parts)
      visit(part);
  };
  visit(root);
  return total;
}
```

A lambda that is given itself needs no `std::function`: `[&](this const auto &self, const Item &item) { … self(part); … }` in C++23, or a parameter `const auto &self` that you pass as `visit(visit, root)`.

If a kept callback needs the object it belongs to, capture `this` and delete the copy operations of the class (see [A table of commands](#a-table-of-commands)), or pass the object as an argument, as in `std::function<void(Panel &)>`. For a class that lives in a `std::shared_ptr`, capture `[weak = weak_from_this()]` and lock it.

A callback that captures a `std::shared_ptr` holds whatever the object refers to. If the class has a reference member, that borrow is kept too, which is [`escape`](/reference/rules/escape/):

```cpp rejected escape
struct Queue {
  std::vector<std::function<void()>> work;
  void post(std::function<void()> each) { work.push_back(std::move(each)); }
};

struct Poller : std::enable_shared_from_this<Poller> {
  explicit Poller(Queue &queue WEAVEC_LIFETIMEBOUND) : queue(queue) {}
  void poll() {
    queue.post([self = shared_from_this()] { self->poll(); });
  }
  Queue &queue;
};
```

What runs the callback has the queue, and can pass it on:

```cpp accepted
struct Queue {
  using Work = std::function<void(Queue &)>;
  std::vector<Work> work;
  void post(Work each) { work.push_back(std::move(each)); }
  void run() {
    std::vector<Work> now = std::exchange(work, {});
    for (Work &each : now)
      each(*this);
  }
};

struct Poller : std::enable_shared_from_this<Poller> {
  void poll(Queue &queue) {
    queue.post([self = shared_from_this()](Queue &on) { self->poll(on); });
  }
};
```

If the class of the queue has a lock that guards its members (see [Threads](/guides/safe-cxx/threads/)), any callback may use it, and `Queue *const queue;` is the member to have.

### An event loop

The callbacks of an event loop post more work, or stop the loop. The loop gives itself to each callback, so none captures it. What else a callback changes is a `weavec::cell` that it shares:

```cpp accepted
#include <iostream>
#include <weavec/cell.h>

class EventLoop {
public:
  using Callback = std::function<void(EventLoop &)>;
  void post(Callback callback) { ready_.push_back(std::move(callback)); }
  void stop() { stopped_ = true; }
  void run() {
    while (!ready_.empty() && !stopped_) {
      Callback next = std::move(ready_.front());
      ready_.pop_front();
      next(*this);
    }
  }

private:
  std::deque<Callback> ready_;
  bool stopped_ = false;
};

int main() {
  EventLoop loop;
  const auto log = std::make_shared<weavec::cell<std::vector<std::string>>>();
  loop.post([log](EventLoop &l) {
    log->write()->push_back("first");
    l.post([log](EventLoop &again) {
      log->write()->push_back("second");
      again.stop();
    });
  });
  loop.run();
  std::cout << log->read()->size() << '\n';
}
```

## A table of commands

The commands of an object can capture `this` when the table is a member of the object. A copy of the object would call back into the original, so the class deletes its copy operations; if they are missing, `weavec fix` writes them:

```cpp accepted
class Shell {
public:
  Shell() {
    commands_["add"] = [this] { ++count_; };
    commands_["reset"] = [this] { count_ = 0; };
    commands_["quit"] = [this] { running_ = false; };
  }
  Shell(const Shell &) = delete;
  Shell &operator=(const Shell &) = delete;

  bool run(const std::string &command) {
    const auto it = commands_.find(command);
    if (it == commands_.end())
      return false;
    it->second();
    return running_;
  }

private:
  int count_ = 0;
  bool running_ = true;
  std::map<std::string, std::function<void()>> commands_;
};
```

No command changes the table itself: the callable that runs would be destroyed. And a command may change every other member, so a reference into one is taken again after the call.

If objects of the class are copied or moved, the commands take the object as an argument. The table is then `static const`, one for all objects:

```cpp accepted
class Editor {
public:
  bool run(const std::string &command) {
    static const std::map<std::string, std::function<void(Editor &)>> commands =
        {{"clear", [](Editor &self) { self.text_.clear(); }},
         {"save", &Editor::save}};
    const auto it = commands.find(command);
    if (it == commands.end())
      return false;
    it->second(*this);
    return true;
  }
  void save() { saved_ = text_; }

private:
  std::string text_, saved_;
};
```

If the table changes while the program runs, make it a member, and call a copy of the command: `const auto command = it->second; command(*this);`.

## A pool that returns results

The task is a local that its future comes from, and is then moved into the queue. `submit` is a template, so the compiler reads what each callable captured from its type; for a pool that takes a `std::function`, see [A pool](/guides/safe-cxx/threads/#a-pool).

```cpp accepted
class Pool {
public:
  explicit Pool(int threads) {
    for (int i = 0; i < threads; ++i)
      workers_.emplace_back([this] { run(); });
  }
  Pool(const Pool &) = delete;
  Pool &operator=(const Pool &) = delete;
  ~Pool() {
    {
      const std::lock_guard lock(mu_);
      stop_ = true;
    }
    ready_.notify_all();
  }
  template <typename F>
  auto submit(F f) -> std::future<decltype(f())> {
    std::packaged_task<decltype(f())()> task(std::move(f));
    auto result = task.get_future();
    {
      const std::lock_guard lock(mu_);
      jobs_.emplace_back(std::move(task));
    }
    ready_.notify_one();
    return result;
  }
private:
  void run() {
    for (;;) {
      std::packaged_task<void()> job;
      {
        std::unique_lock lock(mu_);
        ready_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
        if (jobs_.empty())
          return;
        job = std::move(jobs_.front());
        jobs_.pop_front();
      }
      job();
    }
  }
  std::mutex mu_;
  std::condition_variable ready_;
  std::deque<std::packaged_task<void()>> jobs_;
  bool stop_ = false;
  std::vector<std::jthread> workers_;
};

int length(Pool &pool, std::string text) {
  auto result = pool.submit(
      [text = std::move(text)] { return static_cast<int>(text.size()); });
  return result.get();
}
```

The queue holds `std::packaged_task<void()>` or C++23's `std::move_only_function<void()>`, which take a callable that can only be moved. A `std::function` copies what it holds, and so needs a `std::make_shared<std::packaged_task<…>>`, whose two owners could run the task at once: that is `owner-path` and `thread-send`.

## Shared objects

`std::shared_ptr<const T>` shares an object that nobody changes, and the rules cover it completely.

```cpp accepted
struct Config { std::string name; std::vector<std::string> paths; };

class Service {
public:
  explicit Service(std::shared_ptr<const Config> config)
      : config_(std::move(config)) {}
  const std::string &name() const { return config_->name; }
private:
  std::shared_ptr<const Config> config_;
};

std::vector<Service> start(std::size_t count, Config config) {
  const auto shared = std::make_shared<const Config>(std::move(config));
  std::vector<Service> services;
  for (std::size_t i = 0; i < count; ++i)
    services.emplace_back(shared);
  return services;
}
```

A value that changes while one thread shares it goes in a `weavec::cell`, which is Rust's `RefCell`:

```cpp accepted
#include <weavec/cell.h>

struct Scope {
  std::map<std::string, double> names;
  std::shared_ptr<weavec::cell<Scope>> outer;
};
using ScopePtr = std::shared_ptr<weavec::cell<Scope>>;

void assign(const ScopePtr &scope, std::string name, double value) {
  scope->write()->names.insert_or_assign(std::move(name), value);
}

std::optional<double> find(ScopePtr scope, const std::string &name) {
  while (scope != nullptr) {
    const auto here = scope->read();
    if (const auto at = here->names.find(name); at != here->names.end())
      return at->second;
    ScopePtr outer = here->outer;
    scope = std::move(outer);
  }
  return std::nullopt;
}
```

`read()` and `write()` return a view of the value. Many views may read, or one may write, and the program stops at one more that the others exclude. A cycle of `std::shared_ptr`s is never freed: make one side a `std::weak_ptr`.

An object that others change through a plain pointer they keep needs more care, because they are out of sight. Say so on the class:

```cpp accepted
class WEAVEC_ALIASED Environment {
public:
  void log(const std::string &line) { lines_.push_back(line); }

private:
  std::vector<std::string> lines_;
};

class Database {
public:
  explicit Database(Environment *WEAVEC_ESCAPES environment)
      : environment_(environment) {}
  void open() { environment_->log("open"); }

private:
  Environment *environment_;
};
```

This is also how to keep a tree whose nodes point back to their parents. A `Node *` or a `Node &` is then a reference wherever you hold it. No call ends it, and you may pass a node to a function that removes it:

```cpp accepted
class WEAVEC_ALIASED Node {
public:
  explicit Node(std::string text) : name(std::move(text)) {}

  Node *add(std::unique_ptr<Node> child) {
    child->parent = this;
    Node *raw = child.get();
    children.push_back(std::move(child));
    return raw;
  }
  void remove(const Node &child) {
    std::erase_if(children, [&](const std::unique_ptr<Node> &each) {
      return each.get() == &child;
    });
  }

  std::string name;
  Node *parent = nullptr;
  std::vector<std::unique_ptr<Node>> children;
};

void detach(Node &node) {
  if (node.parent != nullptr)
    node.parent->remove(node);
}
```

After the removal, `node` still names its own block, which nothing else reuses. It reads as zeros in the fast build, and stops [the checked build](/guides/builds/) with a `heap-use-after-free` report.

### Widgets and their handlers

A user interface is such a tree, and its handlers refer to the widgets they change. A handler may capture an object of a `WEAVEC_ALIASED` class by reference, or as a pointer: `[this]`, `[&label]`, `[field = &input]`. It may not capture what such an object owns, such as a reference to its text.

```cpp accepted
class WEAVEC_ALIASED Widget {
public:
  using Handler = std::function<void()>;
  virtual ~Widget() = default;
  void on_click(Handler handler) {
    handlers_.push_back(std::make_shared<const Handler>(std::move(handler)));
  }
  void click() {
    const auto running = handlers_; // a handler may add others
    for (const auto &each : running)
      (*each)();
  }
  void add(std::unique_ptr<Widget> child) { children_.push_back(std::move(child)); }

private:
  std::vector<std::shared_ptr<const Handler>> handlers_;
  std::vector<std::unique_ptr<Widget>> children_;
};

class WEAVEC_ALIASED Label : public Widget {
public:
  std::string text;
};

void build(Widget &window) {
  auto label = std::make_unique<Label>();
  auto button = std::make_unique<Widget>();
  button->on_click([&label = *label] { label.text = "clicked"; });
  window.add(std::move(label));
  window.add(std::move(button));
}
```

The handlers are behind shared pointers, as an object of such a class has to keep everything that [changes its type in place](/reference/rules/owner-path/). If the label is removed and the button stays, the handler writes to the label's own block, or the checked build stops.

Two such references may name one object, so a borrow of what a node _owns_ ends when another node changes. Copy what you still need:

```cpp rejected stale-borrow
struct WEAVEC_ALIASED Item {
  std::string name;
};

std::size_t rename(Item &one, Item &other) {
  std::string_view before = one.name;
  other.name = "changed";
  return before.size();
}
```

An aliased class cannot hold a `std::variant`, a `std::any` or a `std::function`, nor be held in one: use a `std::unique_ptr` there. If threads share the object, see [Threads](/guides/safe-cxx/threads/).

## A class around a C handle

A class that manages a handle or raw memory _is_ an owner, so the rules have nothing to say about its inside. Keep it small, and mark it `WEAVEC_GUARDED`. Everything else uses it as it would a `std::vector`.

```cpp accepted
class WEAVEC_GUARDED File {
public:
  explicit File(const std::string &path)
      : handle_(std::fopen(path.c_str(), "r")) {}
  ~File() { if (handle_ != nullptr) std::fclose(handle_); }
  File(const File &) = delete;
  File &operator=(const File &) = delete;
  std::optional<std::string> line() {
    char buffer[256];
    if (handle_ == nullptr ||
        std::fgets(buffer, sizeof buffer, handle_) == nullptr)
      return std::nullopt;
    return std::string(buffer);
  }
private:
  std::FILE *handle_;
};

std::size_t count_lines(const std::string &path) {
  File file(path);
  std::size_t lines = 0;
  while (file.line())
    ++lines;
  return lines;
}
```

## A signal handler

A handler can run between any two instructions, so it sets an atomic, which the program's loop reads. It may also call what POSIX allows there, such as `write` and `_exit`. One that does more is [`signal-handler`](/reference/rules/signal-handler/).

```cpp accepted
std::atomic<bool> stopping{false};

void onStop(int) { stopping.store(true); }

void installStop() {
  struct sigaction action {};
  action.sa_handler = onStop;
  sigaction(SIGINT, &action, nullptr);
  sigaction(SIGTERM, &action, nullptr);
}

int serve() {
  installStop();
  std::signal(SIGPIPE, SIG_IGN);
  int handled = 0;
  while (!stopping.load() && handled < 3)
    ++handled;
  return handled;
}
```

## Coming from Rust

Most of what Rust says in types, Safe C++ says with the standard library:

| Rust                                      | Safe C++                                                                                                                                           |
| ----------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------- |
| `Box<T>`, `Vec<T>`, `String`, `Option<T>` | `std::unique_ptr<T>`, `std::vector<T>`, `std::string`, `std::optional<T>`                                                                          |
| `mem::take(&mut x)`                       | `std::exchange(x, {})`                                                                                                                             |
| `&T`, `&mut T`                            | `const T &`, `T &`                                                                                                                                 |
| `&str`, `&[T]`                            | `std::string_view`, `std::span<const T>`                                                                                                           |
| `Cow<'a, str>`                            | `std::variant<std::string_view, std::string>`, or a struct of the two                                                                              |
| A struct with a lifetime                  | A class with a view or a reference member                                                                                                          |
| Use of a moved value                      | [`owner-moved`](/reference/rules/owner-moved/)                                                                                                     |
| Cannot borrow as mutable                  | [`stale-borrow`](/reference/rules/stale-borrow/), at the later use, or [`call-alias`](/reference/rules/call-alias/)                                |
| Does not live long enough                 | [`escape`](/reference/rules/escape/)                                                                                                               |
| `Rc<T>`, `Arc<T>`                         | `std::shared_ptr<const T>`                                                                                                                         |
| `Rc<RefCell<T>>`                          | `std::shared_ptr<weavec::cell<T>>`, from `<weavec/cell.h>`                                                                                         |
| `Weak<T>` to a parent                     | `std::weak_ptr<T>`, a plain pointer member, or an index                                                                                            |
| `enum` and `match`                        | `std::variant` and `std::visit`, or a class hierarchy                                                                                              |
| A panic on a bad index or `unwrap`        | A report, and the program stops                                                                                                                    |
| `unsafe`                                  | `WEAVEC_GUARDED`, which is still checked when it runs, or `WEAVEC_UNSAFE`, which is not                                                            |
| Overflow panics in debug builds           | Overflow wraps in every build                                                                                                                      |
| `Send`, `Sync`                            | [Sendable and shareable types](/guides/safe-cxx/threads/#what-can-cross)                                                                           |
| `Mutex<T>`                                | A class with a `std::mutex` that guards its other members                                                                                          |
| `RwLock<T>`                               | The same, with `std::shared_mutex`                                                                                                                 |
| `thread::scope`                           | A `std::jthread` that is a local                                                                                                                   |
| `split_at_mut`, `chunks_mut`              | `weavec::split_at`, `weavec::chunks` in [`<weavec/parts.h>`](/guides/safe-cxx/threads/#give-each-task-its-own-data)                                |
| `rayon`: `par_iter`, `join`               | `weavec::parallel_for_each`, `parallel_map`, `parallel_invoke` in [`<weavec/parallel.h>`](/guides/safe-cxx/threads/#run-a-loop-in-several-threads) |
| `async fn`, `.await`                      | A coroutine that returns a `weavec::task<T>`, `co_await` ([Coroutines](/guides/safe-cxx/coroutines/))                                              |
| `join!`, `JoinSet`, `timeout`             | `weavec::all`, `weavec::scope`, `weavec::with_timeout`                                                                                             |
| `tokio::spawn`, `spawn_local`             | `weavec::spawn`, for a task that owns what it uses                                                                                                 |
| `mpsc::channel`                           | `weavec::channel<T>` between tasks, a locked class between threads                                                                                 |
| `Box<dyn FnOnce() + Send>`                | A `std::function<void()> WEAVEC_SENDS` parameter                                                                                                   |
