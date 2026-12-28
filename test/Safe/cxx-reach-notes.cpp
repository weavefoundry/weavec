// RFC 0052's messages under existing rules, with their notes: a call that
// reaches through a view, a call that may run a lambda, a callable beside
// what it changes, a kept callable, a value that holds a borrow, and E8's
// `lifetimebound`.
// RUN: not %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -fno-caret-diagnostics %s 2>&1 | FileCheck %s
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using V = std::variant<std::string, long>;
struct M {
  V &v;
  void flip() const { v = 1L; }
};
void reached(V &v) {
  const M m{v};
  std::string &s = std::get<std::string>(v);
  m.flip();
  // CHECK: cxx-reach-notes.cpp:[[@LINE+2]]:{{[0-9]+}}: error: 's' points into 'v', which the call to 'flip' may reach through its object [weavec-safe:stale-borrow]
  // CHECK-NEXT: cxx-reach-notes.cpp:[[@LINE-2]]:{{[0-9]+}}: note: called here; take 's' again after the call, or give the call a view of what is 'const' ('std::span<const T>', 'const T *')
  s[0] = 'Z';
}
void run(const std::function<void()> &cb) { cb(); }
void runs(V &v) {
  std::string &s = std::get<std::string>(v);
  run([&v] { v = 1L; });
  // CHECK: cxx-reach-notes.cpp:[[@LINE+2]]:{{[0-9]+}}: error: 's' was taken from 'v' before the call to 'run', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]
  // CHECK-NEXT: cxx-reach-notes.cpp:[[@LINE-2]]:{{[0-9]+}}: note: called here; take 's' again after the call, or let the lambda return what to change and change 'v' after the call
  s[0] = 'Z';
}
void both(V &v, const std::function<void()> &cb);
void alias(V &v) {
  // CHECK: cxx-reach-notes.cpp:[[@LINE+2]]:{{[0-9]+}}: error: the lambda may change 'v', which is passed with it [weavec-safe:call-alias]
  // CHECK-NEXT: cxx-reach-notes.cpp:[[@LINE+1]]:{{[0-9]+}}: note: collect the changes in a local and apply them after the call
  both(v, [&v] { v = 1L; });
}
struct Button {
  std::function<void()> onClick;
};
struct Panel {
  Panel() = default;
  Panel(Panel &&) = default;
  Button button;
  int clicks = 0;
  void wire() {
    // CHECK: cxx-reach-notes.cpp:[[@LINE+2]]:{{[0-9]+}}: error: the lambda is kept by 'this->button.onClick' and captures 'this' [weavec-safe:escape]
    // CHECK-NEXT: cxx-reach-notes.cpp:[[@LINE+1]]:{{[0-9]+}}: note: a kept callable owns what it uses: capture by value what the body needs, a 'std::shared_ptr' or 'std::weak_ptr' to the object, or take the object as the callable's argument
    button.onClick = [this] { ++clicks; };
  }
};
struct R {
  long *p;
};
R made() {
  long x = 5;
  // CHECK: cxx-reach-notes.cpp:[[@LINE+2]]:{{[0-9]+}}: error: 'R{&x}' holds a borrow of 'x' and is returned [weavec-safe:escape]
  // CHECK-NEXT: cxx-reach-notes.cpp:[[@LINE+1]]:{{[0-9]+}}: note: return what owns its data, or take 'x' as a parameter so that the caller keeps it
  return R{&x};
}
const char &firstOf(const std::string &a, const std::string &b) { return a[0]; }
void e8(std::string &x, std::string &y) {
  const char &r = firstOf(x, y);
  y.append("z");
  // CHECK: cxx-reach-notes.cpp:[[@LINE+2]]:{{[0-9]+}}: error: 'r' points into 'y', which 'append' may have changed [weavec-safe:stale-borrow]
  // CHECK-NEXT: cxx-reach-notes.cpp:{{[0-9]+}}:{{[0-9]+}}: note: fix (likely): declare it 'const std::string &a WEAVEC_LIFETIMEBOUND'; every return of 'firstOf' gives 'a'
  (void)r;
}
class Commands {
public:
  Commands() {
    // CHECK: cxx-reach-notes.cpp:[[@LINE+2]]:{{[0-9]+}}: error: the lambda is kept by 'this->table_["x"]' and captures 'this' [weavec-safe:escape]
    // CHECK-NEXT: cxx-reach-notes.cpp:[[@LINE+5]]:{{[0-9]+}}: note: fix (likely): write 'Commands(const Commands &) = delete; Commands &operator=(const Commands &) = delete;', so that no copy of a 'Commands' keeps a callable that uses another one
    table_["x"] = [this] { ++count_; };
    // CHECK: cxx-reach-notes.cpp:[[@LINE+2]]:{{[0-9]+}}: error: 'this->given_["x"]' points into 'this object', which 'operator()' may change through '*this' [weavec-safe:call-alias]
    // CHECK-NEXT: cxx-reach-notes.cpp:[[@LINE+1]]:{{[0-9]+}}: note: call a copy of the callable, or keep it in a 'const' member or a 'static const' table, which nothing changes while it runs
    given_["x"](*this);
  }

private:
  int count_ = 0;
  std::map<std::string, std::function<void()>> table_;
  std::map<std::string, std::function<void(Commands &)>> given_;
};
class Copied {
public:
  Copied() {
    // CHECK: cxx-reach-notes.cpp:[[@LINE+2]]:{{[0-9]+}}: error: the lambda is kept by 'this->table_["x"]' and captures 'this' [weavec-safe:escape]
    // CHECK-NEXT: cxx-reach-notes.cpp:[[@LINE+1]]:{{[0-9]+}}: note: let the callable take the object as an argument ('[](Copied &self, ...) { ... }') and keep it in a 'static const' table; or, if no 'Copied' is copied or moved, delete its copy operations ('Copied(const Copied &) = delete;')
    table_["x"] = [this] { ++count_; };
  }

private:
  int count_ = 0;
  std::map<std::string, std::function<void()>> table_;
};
Copied again(const Copied &from) { return from; }

// RFC 0053, amendment 155: the member through which the next call ends a
// token.
struct Diagnostics { std::vector<std::string> messages; };
struct Token { int kind = 0; std::string_view text; };
class Lexer {
public:
  Lexer(std::string_view text, Diagnostics &d) : text_(text), d_(d) {}
  Token next();

private:
  std::string_view text_;
  Diagnostics &d_;
};
class Parser {
public:
  Parser(std::string_view text, Diagnostics &d)
      : lexer_(text, d), current_(lexer_.next()) {}
  Token take() { return std::exchange(current_, lexer_.next()); }
  std::size_t two() {
    const Token name = take();
    // CHECK: cxx-reach-notes.cpp:[[@LINE+3]]:{{[0-9]+}}: error: 'name' points into 'lexer_', which the call to 'take' may reach through its object [weavec-safe:stale-borrow]
    // CHECK-NEXT: cxx-reach-notes.cpp:[[@LINE+1]]:{{[0-9]+}}: note: called here; take 'name' again after the call, or give the call a view of what is 'const' ('std::span<const T>', 'const T *'); a 'Lexer' refers to a 'Diagnostics' by its member 'd_', which may own that: without the member, and with 'd_' as an argument of the calls that need it, nothing ends; what 'Token' borrows is in the member 'text' of 'Token', a 'std::string_view'
    const Token value = take();
    return name.text.size() + value.text.size();
  }

private:
  Lexer lexer_;
  Token current_;
};
