// RFC 0053, amendment 71: a call given an object and a part of it, one of which
// it may change, and a call of a callable that lies in what it is given to
// change.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>
void use(std::string_view);
struct Part;
struct Whole {
  std::string s;
  std::vector<std::string> v;
};
void readsPart(const std::string &s, Whole &w) {
  std::string_view view = s;
  w.s = std::string(100, 'x');
  use(view);
}
void readsWhole(std::string &s, const Whole &w) {
  std::string_view view = w.s;
  s = std::string(100, 'x');
  use(view);
}
void adds(const std::vector<std::string> &v, Whole &w) {
  for (auto &s : v)
    w.v.push_back(s);
}
void calls(Whole &w, Whole &other) {
  readsPart(w.s, other);
  readsPart(w.s, w); // expected-error {{'w.s' is a part of 'w', which 'readsPart' may change through 'w' [weavec-safe:call-alias]}}
  readsWhole(w.s, w); // expected-error {{'w' holds 'w.s', which 'readsWhole' may change through 'w.s' [weavec-safe:call-alias]}}
  adds(w.v, w); // expected-error {{'w.v' is a part of 'w', which 'adds' may change through 'w' [weavec-safe:call-alias]}}
}
void onlyNumber(int &n, const Whole &w);

// The body of the callee does not name the part.
class Sorter {
  std::vector<int> items_;
  std::string log_;
  void quick(std::vector<int> &d, int lo, int hi) {
    if (lo >= hi)
      return;
    int i = lo;
    for (int j = lo; j < hi; ++j)
      if (d[j] < d[hi])
        std::swap(d[i++], d[j]);
    std::swap(d[i], d[hi]);
    note("x");
    quick(d, lo, i - 1);
    quick(d, i + 1, hi);
  }
  void note(const std::string &s) { log_ += s; }
  void copies(std::vector<int> &d) {
    for (int x : items_)
      d.push_back(x);
  }
  void grow() { items_.push_back(2); }
  void calls(std::vector<int> &d) {
    grow();
    d.push_back(1);
  }
  void lambda(std::vector<int> &d) {
    auto f = [this] { items_.clear(); };
    for (int x : d)
      f();
  }
  void itself(std::vector<int> &d) {
    Sorter &s = *this;
    s.items_.clear();
    d.push_back(1);
  }

public:
  void sort() { quick(items_, 0, static_cast<int>(items_.size()) - 1); }
  void bad() {
    copies(items_); // expected-error {{'this' holds 'items_', which 'copies' may change through 'this->items_' [weavec-safe:call-alias]}}
    calls(items_); // expected-error {{'this->items_' is a part of 'this object', which 'calls' may change through 'this' [weavec-safe:call-alias]}}
    lambda(items_); // expected-error {{'this->items_' is a part of 'this object', which 'lambda' may change through 'this' [weavec-safe:call-alias]}}
    itself(items_); // expected-error {{'this->items_' is a part of 'this object', which 'itself' may change through 'this' [weavec-safe:call-alias]}}
  }
};

struct World;
struct Element {
  std::string name;
  void run(World &w);
  void operator()(World &w) const;
  void look(const World &w) const;
};
struct World {
  std::vector<Element> elements;
  std::vector<std::function<void(World &)>> tasks;
  std::map<std::string, std::function<void(World &)>> byName;
  std::function<void(World &)> one;
  void good() {
    elements[0].look(*this);
    auto task = tasks[0];
    task(*this);
  }
  void bad() {
    elements[0].run(*this); // expected-error {{'this->elements[0]' points into 'this object', which 'run' may change through '*this' [weavec-safe:call-alias]}}
    elements[0](*this); // expected-error {{'this->elements[0]' points into 'this object', which 'operator()' may change through '*this' [weavec-safe:call-alias]}}
    tasks[0](*this); // expected-error {{'this->tasks[0]' points into 'this object', which 'operator()' may change through '*this' [weavec-safe:call-alias]}}
    one(*this); // expected-error {{'this->one' is a part of 'this object', which 'operator()' may change through '*this' [weavec-safe:call-alias]}}
    auto it = byName.find("x");
    it->second(*this); // expected-error {{'it->second' points into 'this object', which 'operator()' may change through '*this' [weavec-safe:call-alias]}}
  }
  void loop() {
    for (auto &task : tasks) // expected-error {{the loop over 'this->tasks' continues after the call to 'operator()', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
      task(*this); // expected-error {{'task' points into 'this object', which 'operator()' may change through '*this' [weavec-safe:call-alias]}}
  }
};
void outside(World &w, World &other) {
  other.one(w);
  w.one(w); // expected-error {{'w.one' is a part of 'w', which 'operator()' may change through 'w' [weavec-safe:call-alias]}}
}

// A callable a function template of the program takes by value is kept, as one
// any function takes is: only a parameter that is the callable's own type is
// called.
struct Bus {
  std::vector<std::function<void(int)>> handlers;
  template <class T> int subscribe(std::function<void(const T &)> f) {
    handlers.push_back([f = std::move(f)](int) { f(T{}); });
    return 1;
  }
  template <class F> void each(F f) {
    for (auto &h : handlers)
      f(h);
  }
};
struct Listener {
  std::vector<std::string> seen;
  explicit Listener(Bus &bus) {
    bus.subscribe<int>([this](const int &) { seen.push_back("x"); }); // expected-error {{the lambda is kept by what 'subscribe' keeps and captures 'this' [weavec-safe:escape]}}
  }
};
void local(Bus &bus) {
  int n = 0;
  bus.each([&n](auto &) { ++n; });
  bus.subscribe<int>([&n](const int &) { ++n; }); // expected-error {{the lambda is kept by what 'subscribe' keeps and captures 'n' by reference [weavec-safe:escape]}}
  bus.subscribe<int>([](const int &) {});
}
