// RFC 0053 amendment 126: a copy of an element of a span, a range or a pointer
// of polymorphic objects holds what the objects were made from, and no borrow of
// the span.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
struct Function {
  virtual ~Function() = default;
  virtual int call() const = 0;
};
using P = std::shared_ptr<const Function>;
struct Num : Function {
  int x;
  explicit Num(int x) : x(x) {}
  int call() const override { return x; }
};
struct Ref : Function {
  const int &x;
  explicit Ref(const int &x WEAVEC_LIFETIMEBOUND) : x(x) {}
  int call() const override { return x; }
};

// Given, or read, through a view.
P a1(std::span<const P> a) {
  return a[0];
}
P a2(std::span<const P> a) {
  const P &x = a[0];
  return x;
}
P a3(std::span<const P> a) {
  P x = a[0];
  return x;
}
P a4(std::span<const P> a) {
  for (const P &x : a)
    return x;
  return {};
}
P a5(std::span<const P> a) {
  return a.front();
}
P a6(const P *WEAVEC_COUNTED_BY(n) a, int n) {
  return a[0];
}
P a7(const std::vector<P> *a) {
  return (*a)[0];
}
struct H {
  const std::vector<P> &v;
  P get() const { return v[0]; }
};
struct K {
  std::span<const P> v;
  P get() const { return v[0]; }
};

class Value {
public:
  Value() = default;
  Value(double v) : data_(v) {}
  Value(std::string v) : data_(std::move(v)) {}
  Value(std::string_view v) : data_(std::string(v)) {}
  Value(P f) : data_(std::move(f)) {}
  const P *function() const { return std::get_if<P>(&data_); }

private:
  std::variant<double, std::string, P> data_;
};
using Args = std::span<const Value>;
Value first(Args args) {
  return args[0];
}
Value same(const Value &v) {
  return v;
}
Value best(const std::vector<Value> &v) {
  Value b;
  for (const Value &x : v)
    if (x.function())
      b = x;
  return b;
}
class Machine {
public:
  void push(Value v) { stack_.push_back(std::move(v)); }
  Value pop() {
    Value v = std::move(stack_.back());
    stack_.pop_back();
    return v;
  }
  void top(Args args) { stack_.back() = args[0]; }
  Value peek() const { return stack_.back(); }
  Value call(Args args) {
    top(args);
    return pop();
  }

private:
  std::vector<Value> stack_;
};
std::vector<Value> tail(Args a) {
  std::vector<Value> r;
  for (const Value &v : a.subspan(1))
    r.push_back(v);
  return r;
}
struct Named : Function {
  std::string n;
  explicit Named(std::string n) : n(std::move(n)) {}
  int call() const override { return static_cast<int>(n.size()); }
  std::string_view name() const { return n; }
};
Value direct(std::string_view s) {
  return Value(s);
}
Value implicit(std::string_view s) {
  return s;
}
Value trimmed(std::string_view s) {
  Value v(s.substr(1));
  return v;
}
std::vector<Value> pushed(std::string_view s) {
  std::vector<Value> v;
  v.push_back(s.substr(1));
  return v;
}
std::vector<Value> emplaced(std::string_view s) {
  std::vector<Value> v;
  v.emplace_back(s.substr(1));
  return v;
}
std::vector<Value> braces(std::string_view s) {
  return {Value(s), Value(1.0)};
}
std::vector<Value> range(std::vector<Value> &from) {
  std::vector<Value> v(std::move_iterator(from.begin()),
                       std::move_iterator(from.end()));
  from.clear();
  return v;
}
std::vector<Value> range2(const std::vector<Value> &from) {
  std::vector<Value> v(from.begin(), from.end());
  return v;
}
std::vector<Value> range3(std::span<const Value> from) {
  return std::vector<Value>(from.begin(), from.end());
}
std::vector<Value> range4(std::span<const Value> from) {
  return {from.begin() + 1, from.end()};
}
std::vector<Value> range5(std::vector<Value> &from) {
  std::vector<Value> v(std::make_move_iterator(from.begin()),
                       std::make_move_iterator(from.end()));
  from.clear();
  return v;
}
std::vector<Value> assigned(std::span<const Value> from) {
  std::vector<Value> v;
  v.assign(from.begin(), from.end());
  v.insert(v.end(), from.begin(), from.end());
  return v;
}
std::map<std::string, Value, std::less<>> globals() {
  const std::vector<std::shared_ptr<const Named>> all{
      std::make_shared<Named>("a"), std::make_shared<Named>("b")};
  std::map<std::string, Value, std::less<>> g;
  for (const auto &b : all)
    g.emplace(b->name(), P(b));
  return g;
}
std::map<std::string, Value> globals2() {
  const std::vector<std::shared_ptr<const Named>> all{
      std::make_shared<Named>("a"), std::make_shared<Named>("b")};
  std::map<std::string, Value> g;
  for (const auto &b : all)
    g[std::string(b->name())] = P(b);
  return g;
}

// What the callers' objects were made from outlives the copies.
P bySpan(std::span<const P> a);
P byRef(const std::vector<P> &a);
P byPtr(const std::vector<P> *a);
P one(const P &a);
void into(std::vector<P> &out, std::span<const P> a);
void into1(std::vector<P> &out, const P &a);
struct M {
  std::vector<P> s;
  void push(P p);
  void add(const P &p);
  void all(std::span<const P> p);
  void vec(const std::vector<P> *p);
  int look(std::span<const P> p) const;
};
int o1() {
  P p;
  {
    std::vector<P> v;
    v.push_back(std::make_shared<Num>(1));
    p = bySpan(v);
  }
  return p->call();
}
int o2() {
  P p;
  {
    std::vector<P> v;
    v.push_back(std::make_shared<Num>(1));
    p = byRef(v);
  }
  return p->call();
}
int o3() {
  P p;
  {
    std::vector<P> v;
    v.push_back(std::make_shared<Num>(1));
    p = byPtr(&v);
  }
  return p->call();
}
int o4() {
  std::vector<P> p;
  {
    std::vector<P> v;
    v.push_back(std::make_shared<Num>(1));
    into(p, v);
  }
  return p[0]->call();
}
int o5() {
  M m;
  {
    std::vector<P> v;
    v.push_back(std::make_shared<Num>(1));
    m.all(v);
    m.add(v[0]);
    m.vec(&v);
  }
  return m.s[0]->call();
}
int o6(std::span<const P> a) {
  M m;
  {
    std::vector<P> v(a.begin(), a.end());
    m.all(v);
    m.add(v[0]);
    m.vec(&v);
  }
  return m.s[0]->call();
}
int o7(std::span<const P> a) {
  P p;
  {
    std::vector<P> v;
    for (const P &x : a)
      v.push_back(x);
    p = bySpan(v);
  }
  return p->call();
}
int o9() {
  P p;
  {
    P v[2] = {std::make_shared<Num>(1), nullptr};
    p = bySpan(v);
  }
  return p->call();
}
int o10() {
  P p;
  {
    const P v = std::make_shared<Num>(1);
    p = one(v);
  }
  return p->call();
}

// Or not.
int t1() {
  P p;
  {
    int x = 1;
    std::vector<P> v;
    v.push_back(std::make_shared<Ref>(x));
    p = bySpan(v);
  }
  return p->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int t2() {
  P p;
  {
    int x = 1;
    std::vector<P> v;
    v.push_back(std::make_shared<Ref>(x));
    p = byRef(v);
  }
  return p->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int t3() {
  P p;
  {
    int x = 1;
    std::vector<P> v;
    v.push_back(std::make_shared<Ref>(x));
    p = byPtr(&v);
  }
  return p->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int t4() {
  P p;
  {
    int x = 1;
    P v = std::make_shared<Ref>(x);
    p = one(v);
  }
  return p->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int t5() {
  std::vector<P> p;
  {
    int x = 1;
    std::vector<P> v;
    v.push_back(std::make_shared<Ref>(x));
    into(p, v);
  }
  return p[0]->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int t6() {
  std::vector<P> p;
  {
    int x = 1;
    P v = std::make_shared<Ref>(x);
    into1(p, v);
  }
  return p[0]->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int t7() {
  M m;
  {
    int x = 1;
    P v = std::make_shared<Ref>(x);
    m.add(v);
  }
  return m.s[0]->call(); // expected-error {{'m' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int t8() {
  M m;
  {
    int x = 1;
    P v = std::make_shared<Ref>(x);
    m.push(v);
  }
  return m.s[0]->call(); // expected-error {{'m' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int t9() {
  M m;
  {
    int x = 1;
    std::vector<P> v;
    v.push_back(std::make_shared<Ref>(x));
    m.all(v);
  }
  return m.s[0]->call(); // expected-error {{'m' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int t10() {
  P p;
  {
    int x = 1;
    std::vector<P> v;
    v.push_back(std::make_shared<Ref>(x));
    std::span<const P> s = v;
    p = s[0];
  }
  return p->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int t11() {
  P p;
  {
    int x = 1;
    std::vector<P> v;
    v.push_back(std::make_shared<Ref>(x));
    std::span<const P> s = v;
    p = bySpan(s.first(1));
  }
  return p->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int n1() {
  std::vector<P> p;
  {
    int x = 1;
    std::vector<P> v;
    v.push_back(std::make_shared<Ref>(x));
    p.assign(v.begin(), v.end());
  }
  return p[0]->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int n2() {
  std::vector<P> p;
  {
    int x = 1;
    std::vector<P> v;
    v.push_back(std::make_shared<Ref>(x));
    p = std::vector<P>(v.begin(), v.end());
  }
  return p[0]->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int n3() {
  std::vector<P> p;
  {
    int x = 1;
    std::vector<P> v;
    v.push_back(std::make_shared<Ref>(x));
    p.insert(p.end(), std::make_move_iterator(v.begin()),
             std::make_move_iterator(v.end()));
  }
  return p[0]->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int n4() {
  std::vector<P> p;
  {
    int x = 1;
    const P a[] = {std::make_shared<Ref>(x)};
    p.assign(a, a + 1);
  }
  return p[0]->call(); // expected-error {{'p' points into 'a', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int n5() {
  std::vector<P> p;
  {
    int x = 1;
    const P a[] = {std::make_shared<Ref>(x)};
    p = {std::begin(a), std::end(a)};
  }
  return p[0]->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int n7(P (*f)(std::span<const P>)) {
  P p;
  {
    int x = 1;
    std::vector<P> v;
    v.push_back(std::make_shared<Ref>(x));
    p = f(v);
  }
  return p->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int n8() {
  P p;
  {
    int x = 1;
    std::vector<P> v;
    v.push_back(std::make_shared<Ref>(x));
    p = [](std::span<const P> a) { return a[0]; }(v);
  }
  return p->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int n9() {
  P p;
  {
    int x = 1;
    p = [&] {
      P q = std::make_shared<Ref>(x);
      return q;
    }();
  }
  return p->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int n10() {
  std::vector<P> p;
  {
    int x = 1;
    std::vector<P> v;
    v.push_back(std::make_shared<Ref>(x));
    for (const P &q : v)
      p.push_back(q);
  }
  return p[0]->call(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
