// RFC 0053, amendment 70: a table of callables. One that is 'const' and holds
// functions and lambdas that change nothing of their own is a global every
// thread may read, and what its callables are given may change around it. A
// table an object keeps for itself is 'const', or a copy of the callable is
// called.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
int add(int a, int b);
struct Counter {
  int n = 0;
  int operator()(int a, int b) { return a + b + n++; }
};
using Op = std::function<int(int, int)>;
struct Command {
  std::string name;
  std::function<int(int)> run;
};
int lambdas(char c) {
  static const std::map<char, Op> t = {{'+', [](int a, int b) { return a + b; }}, {'a', add}, {'b', &add}, {'c', nullptr}};
  return t.at(c)(1, 2);
}
int pointers(char c) {
  static const std::map<char, int (*)(int, int)> t = {{'+', [](int a, int b) { return a + b; }}, {'a', add}};
  return t.at(c)(1, 2);
}
int commands(int i) {
  static const std::vector<Command> t = {{"a", [](int a) { return a; }}, {"b", [n = 3](int a) { return a + n; }}};
  return t[i].run(1);
}
const std::unordered_map<std::string_view, std::function<double(double)>> named = {{"x", [](double d) { return d; }}};
double byName() { return named.at("x")(1); }
static const Op plus = std::plus<int>();
// Each of these may change what every thread shares.
int mutableLambda(char c) {
  static const std::map<char, Op> t = {{'+', [n = 0](int a, int b) mutable { return a + b + n++; }}}; // expected-error {{every thread can reach the global 't', and 'std::map<char, Op>' is not safe to share [weavec-safe:thread-share]}}
  return t.at(c)(1, 2);
}
int functor(char c) {
  static const std::map<char, Op> t = {{'+', Counter{}}}; // expected-error {{every thread can reach the global 't', and 'std::map<char, Op>' is not safe to share [weavec-safe:thread-share]}}
  return t.at(c)(1, 2);
}
int throughPointer(char c) {
  static const std::map<char, Op> t = {{'+', [p = std::make_shared<int>(0)](int a, int b) { return a + b + (*p)++; }}}; // expected-error {{every thread can reach the global 't', and 'std::map<char, Op>' is not safe to share [weavec-safe:thread-share]}}
  return t.at(c)(1, 2);
}
std::map<char, Op> make() { return {{'+', Counter{}}}; }
int returned(char c) {
  static const auto t = make(); // expected-error {{every thread can reach the global 't', and 'std::map<char, Op>' is not safe to share [weavec-safe:thread-share]}}
  return t.at(c)(1, 2);
}
int given(std::function<int(int)> f) {
  static const std::vector<Command> t = {{"a", f}}; // expected-error {{every thread can reach the global 't', and 'std::vector<Command>' is not safe to share [weavec-safe:thread-share]}}
  return t[0].run(1);
}
int notConst() {
  static std::vector<Command> t = {{"a", [](int a) { return a; }}}; // expected-error {{every thread can reach the global 't', and 'std::vector<Command>' is not safe to share [weavec-safe:thread-share]}}
  return t[0].run(1);
}
struct Made {
  std::map<char, Op> m;
  Made() { m['a'] = Counter{}; }
};
int constructed() {
  static const Made d; // expected-error {{every thread can reach the global 'd', and 'Made' is not safe to share [weavec-safe:thread-share]}}
  return d.m.at('a')(1, 2);
}
int copied() {
  Counter f;
  static const Op t = f; // expected-error {{every thread can reach the global 't', and 'Op' is not safe to share [weavec-safe:thread-share]}}
  return t(1, 2);
}
int bound() {
  static const Op t = std::bind_front(Counter{}); // expected-error {{every thread can reach the global 't', and 'Op' is not safe to share [weavec-safe:thread-share]}}
  return t(1, 2);
}

// What the callables of an object's table are given.
class Shell {
public:
  void run(const std::string &name) {
    static const std::map<std::string, std::function<void(Shell &)>> table = {{"x", [](Shell &self) { self.text_ += "x"; }}};
    if (auto it = table.find(name); it != table.end())
      it->second(*this);
  }

private:
  std::string text_;
};
class Constant {
public:
  Constant() : table_{{"x", [](Constant &self) { self.text_ += "x"; }}} {}
  void run(const std::string &name) {
    if (auto it = table_.find(name); it != table_.end())
      it->second(*this);
  }
  void all() {
    for (const auto &[name, f] : table_)
      f(*this);
  }
  void change() { text_ += "x"; }
  const std::map<std::string, std::function<void(Constant &)>> table_;
  std::string text_;
};
void between(Constant &c) {
  auto &f = c.table_.begin()->second;
  c.change();
  f(c);
}
void replaced() {
  std::optional<Constant> o;
  o.emplace();
  auto &f = o->table_.begin()->second;
  o.reset();
  Constant other;
  f(other); // expected-error {{'f' points into 'o', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
class Kept {
public:
  Kept() { table_["x"] = [](Kept &self) { self.table_.clear(); }; }
  void copy(const std::string &name) {
    auto it = table_.find(name);
    if (it == table_.end())
      return;
    auto f = it->second;
    f(*this);
  }
  void run(const std::string &name) {
    auto it = table_.find(name);
    if (it != table_.end())
      it->second(*this); // expected-error {{'it->second' points into 'this object', which 'operator()' may change through '*this' [weavec-safe:call-alias]}}
  }
  void all() {
    for (auto &[name, f] : table_) // expected-error {{the loop over 'this->table_' continues after the call to 'operator()', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
      f(*this); // expected-error {{'f' points into 'this object', which 'operator()' may change through '*this' [weavec-safe:call-alias]}}
  }
  std::map<std::string, std::function<void(Kept &)>> table_;
};
class Captures {
public:
  Captures() { table_["x"] = [this] { ++n_; }; } // expected-error {{the lambda is kept by 'this->table_["x"]' and captures 'this' [weavec-safe:escape]}}

private:
  int n_ = 0;
  std::map<std::string, std::function<void()>> table_;
};
// A 'const' member lasts as long as its object.
void use(std::string_view);
struct Members {
  const std::string s;
  std::string t;
  void set() { t = "x"; }
  void good() {
    std::string_view v = s;
    set();
    use(v);
  }
  void characters() {
    std::string_view v = t;
    set();
    use(v); // expected-error {{'v' points into 't', which 'set' may have changed [weavec-safe:stale-borrow]}}
  }
};
void containerCleared(std::vector<Members> v) {
  auto &p = v[0].s;
  v.clear();
  use(p); // expected-error {{'p' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void ownerReset(std::unique_ptr<Members> h) {
  std::string_view w = h->s;
  h.reset();
  use(w); // expected-error {{'w' points into 'h', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
