// RUN: %weavec_cxx %cxx_threads -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046, amendment 56: what a parameter refers to, and members of the
// object, are lent to threads that end before the function does; a use of
// something else of the caller's that may be the same object is an error.
#include <algorithm>
#include <atomic>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <weavec.h>
namespace lends {
// Right.
double sum(const std::vector<double> &values, std::size_t parts) {
  std::vector<std::future<double>> results;
  const std::size_t step = values.size() / parts + 1;
  for (std::size_t at = 0; at < values.size(); at += step) {
    const std::size_t end = std::min(at + step, values.size());
    results.push_back(std::async(std::launch::async, [&values, at, end] {
      double sum = 0;
      for (std::size_t i = at; i < end; ++i)
        sum += values[i];
      return sum;
    }));
  }
  double sum = 0;
  for (auto &result : results)
    sum += result.get();
  return sum;
}
std::size_t two(const std::string &a, const std::string &b) {
  std::size_t left = 0;
  {
    std::jthread one([&a, &left] { left = a.size(); });
  }
  return left + b.size();
}
std::size_t words(std::string_view text) {
  std::size_t left = 0;
  std::thread one([text, &left] { left = text.find(' '); });
  const std::size_t right = text.rfind(' ');
  one.join();
  return left + right;
}
long total(std::span<const int> v) {
  const auto half = v.size() / 2;
  auto left = std::async(std::launch::async, [v, half] {
    const auto part = v.first(half);
    return std::accumulate(part.begin(), part.end(), 0L);
  });
  const auto part = v.subspan(half);
  const long right = std::accumulate(part.begin(), part.end(), 0L);
  return right + left.get();
}
void fill(std::vector<int> &out) {
  std::vector<std::jthread> team;
  for (std::size_t i = 0; i < out.size(); ++i)
    team.emplace_back([&out, i] { out[i] = static_cast<int>(i); });
  team.clear();
  out.push_back(1);
}
void sortTwo(std::vector<int> &a, std::vector<std::string> &b) {
  std::jthread one([&a] { std::ranges::sort(a); });
  std::ranges::sort(b);
}
class Index {
public:
  std::size_t count(std::string_view word) const {
    std::size_t half = 0;
    std::jthread one([this, word, &half] {
      for (const auto &line : lines_)
        half += line == word ? 1U : 0U;
    });
    const std::size_t other = lines_.size();
    one.join();
    return half + other;
  }
  void build() {
    std::jthread one([this] { std::ranges::sort(lines_); });
    for (int &n : sizes_)
      ++n;
  }
private:
  std::vector<std::string> lines_;
  std::vector<int> sizes_;
};
// Wrong.
std::jthread leave(const std::vector<int> &v) {
  return std::jthread([&v] { (void)v.size(); }); // expected-error {{'v' is shared with a thread, and 'std::vector<int>' is not safe to share [weavec-safe:thread-share]}} // expected-error {{what is returned may hold a borrow of 'v', and its type 'std::jthread' does not show it [weavec-safe:escape]}}
}
void sink(std::jthread t);
void given(const std::vector<int> &v) {
  sink(std::jthread([&v] { (void)v.size(); })); // expected-error {{'v' is shared with a thread, and 'std::vector<int>' is not safe to share [weavec-safe:thread-share]}} // expected-error {{what 'sink' keeps would keep a borrow of the parameter 'v', which is lent for the call only [weavec-safe:escape]}}
}
void apart(const std::vector<int> &v) {
  std::jthread t([&v] { (void)v.size(); });
  t.detach(); // expected-error {{the thread 't' is detached while it holds a reference to 'v' [weavec-safe:escape]}}
}
void change(std::vector<int> &v) {
  std::jthread t([&v] { (void)v.size(); });
  v.push_back(1); // expected-error {{'v' is changed while the thread 't' reads it [weavec-safe:thread-lent]}}
}
int both(const std::vector<int> &v, int &n) {
  std::jthread t([&v] { (void)v[0]; });
  n = 3; // expected-error {{'n' is changed while the thread 't' reads 'v', which may be the same object [weavec-safe:thread-lent]}}
  return n;
}
int both2(std::vector<int> &v, const int &n) {
  std::jthread t([&v] { v[0] = 1; });
  return n;
}
void call(const std::vector<int> &v, const std::function<void()> &f) {
  std::jthread t([&v] { (void)v[0]; });
  f(); // expected-error {{'f' is called while the thread 't' reads 'v', which it may change [weavec-safe:thread-lent]}}
}
template <class F> void call2(const std::vector<int> &v, F &&f) {
  std::jthread t([&v] { (void)v[0]; });
  f();
}
void use2(std::vector<int> v) { call2(v, [&v] { v[0] = 3; }); } // expected-error {{the lambda may change 'v', which a thread of 'call2' may be reading at the same time [weavec-safe:thread-lent]}}
void views(std::span<int> v, std::span<const int> w) {
  std::jthread t([v] { v[0] = 1; });
  (void)w[0]; // expected-error {{'w' is read while the thread 't' may be changing 'v', which may be the same object [weavec-safe:thread-lent]}}
}
struct Memo {
  std::vector<int> v;
  mutable int n = 0;
  int size() const { return ++n; }
};
void memo(const Memo &m) {
  std::jthread t([&m] { (void)m.size(); });
  (void)m.size(); // expected-error {{'m' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
class Bad {
public:
  void m() {
    std::jthread one([this] { std::ranges::sort(lines_); });
    lines_.clear(); // expected-error {{'lines_' is changed while the thread 'one' may be changing it [weavec-safe:thread-lent]}}
  }
  void n() {
    std::jthread one([this] { std::ranges::sort(lines_); });
    m(); // expected-error {{'*this' is changed while the thread 'one' may be changing it [weavec-safe:thread-lent]}}
  }
  void o() const {
    auto &v = lines_;
    std::jthread one([this] { (void)lines_.size(); });
    (void)v.size();
  }
  void p() {
    auto &v = lines_;
    std::jthread one([this] { (void)lines_.size(); });
    v.clear(); // expected-error {{'v' is changed while the thread 'one' reads the object that it is a part of [weavec-safe:thread-lent]}}
  }
  void q(std::vector<int> &x) {
    std::jthread one([this] { (void)lines_.size(); });
    x.clear();
  }
  void r(int &x) {
    std::jthread one([this] { (void)lines_[0]; });
    x = 1; // expected-error {{'x' is changed while the thread 'one' reads 'lines_', which may be the same object [weavec-safe:thread-lent]}}
  }
  void s() {
    one_ = std::jthread([this] { (void)lines_.size(); }); // expected-error {{the thread in 'one_' uses 'this', and 'lends::Bad' can be copied or moved away from it [weavec-safe:escape]}} // expected-error {{'one_' is a thread member, used outside the constructor and the destructor of a class with no lock [weavec-safe:lock-held]}}
    lines_.clear();
  }
private:
  std::vector<int> lines_;
  std::jthread one_;
};
void shared(std::vector<int> &v) {
  auto a = std::async(std::launch::async, [&v] { return v[0]; });
  auto s = a.share();
  a = {};
  v.clear(); // expected-error {{'v' is changed while the thread 'a' reads it [weavec-safe:thread-lent]}}
}
}
namespace apart {
struct Shares { std::shared_ptr<int> p; std::vector<int> v; };
void s1(const Shares &a, const Shares &b) {
  std::jthread t([&a] { (void)*a.p; }); // expected-error {{'a' is shared with a thread, and a 'std::shared_ptr' that it may hold points to what others can change [weavec-safe:thread-share]}}
  *b.p = 1;
}
struct Counter { int n = 0; std::vector<int> v; };
struct Refers { Counter &c; std::vector<int> w; };
void s2(Refers &a, Refers &b) {
  std::jthread t([&a] { a.c.n = 1; });
  b.c.n = 2; // expected-error {{'b' is changed while the thread 't' may be changing 'a', which may be the same object [weavec-safe:thread-lent]}}
}
void s3(Refers &a, Counter &b) {
  std::jthread t([&a] { a.c.n = 1; });
  b.n = 2; // expected-error {{'b' is changed while the thread 't' may be changing 'a', which may be the same object [weavec-safe:thread-lent]}}
}
struct Points { Counter *c = nullptr; std::vector<int> w; };
void s4(Points &a, Points &b) {
  std::jthread t([&a] { a.c->n = 1; });
  b.c->n = 2; // expected-error {{'b' is changed while the thread 't' may be changing 'a', which may be the same object [weavec-safe:thread-lent]}}
}
void s5(const Points &a, Counter &b) {
  std::jthread t([&a] { (void)a.c->n; });
  b.n = 2; // expected-error {{'b' is changed while the thread 't' may be changing 'a', which may be the same object [weavec-safe:thread-lent]}}
}
void s6(Counter *a, Counter *b) {
  std::jthread t([a] { a->n = 1; });
  b->n = 2;
}
void s7(std::shared_ptr<Counter> a, std::shared_ptr<Counter> b) {
  std::jthread t([&a] { a->n = 1; }); // expected-error {{'a' is shared with a thread, and what it points to is not safe to share [weavec-safe:thread-share]}}
  b->n = 2;
}
void s8(std::unique_ptr<Counter> a) {
  std::jthread t([&a] { a->n = 1; });
  a->n = 2; // expected-error {{'a' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
void s9(Counter &a) {
  auto &x = a.v[0];
  std::jthread t([&x] { x = 1; });
  a.v[1] = 2; // expected-error {{'a' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
void s10(Counter &a) {
  auto &x = a.v;
  std::jthread t([&a] { a.v.clear(); });
  x.clear(); // expected-error {{'a' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
void s11(Counter &a) {
  std::jthread t([&a] { a.v.clear(); });
  std::jthread u([&a] { a.v.clear(); }); // expected-error {{'a' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
void s12(Counter &a) {
  std::vector<std::jthread> ts;
  for (int i = 0; i < 3; ++i)
    ts.emplace_back([&a] { a.v.clear(); }); // expected-error {{'a' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
}
class Tree {
public:
  void each(const std::function<void(int)> &f) const {
    std::jthread t([this] { (void)n_.size(); });
    f(1); // expected-error {{'f' is called while the thread 't' reads 'n_', which it may change [weavec-safe:thread-lent]}}
  }
  void grow() {
    std::jthread t([this] { n_.push_back(1); });
    help(n_); // expected-error {{'n_' is changed while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  }
  int peek() const {
    std::jthread t([this] { (void)n_.size(); });
    return size();
  }
  void two() {
    std::jthread t([this] { n_.push_back(1); });
    std::jthread u([this] { m_.push_back(1); });
  }
  void three() {
    std::jthread t([this] { n_.push_back(1); });
    std::jthread u([this] { n_.push_back(1); }); // expected-error {{'n_' is changed while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  }
  void four() {
    std::jthread t([this] { n_.push_back(1); });
    [this] { n_.clear(); }(); // expected-error {{'n_' is changed while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  }
  void five() {
    std::jthread t([this] { n_.push_back(1); });
    const auto f = [&] { n_.clear(); }; // expected-error {{'n_' is changed while the thread 't' may be changing it [weavec-safe:thread-lent]}}
    f();
  }
  void six() {
    std::jthread t([self = this] { self->n_.push_back(1); }); 
    n_.clear(); // expected-error {{'n_' is changed while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  }
  void seven() {
    std::jthread t([&n = n_] { n.push_back(1); });
    n_.clear(); // expected-error {{'n_' is changed while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  }
  void eight() {
    std::jthread t([this] { n_.push_back(1); });
    auto *me = this; // expected-error {{'*this' is changed while the thread 't' may be changing it [weavec-safe:thread-lent]}}
    me->n_.clear();
  }
  void nine(Tree &o) {
    std::jthread t([this] { k_ = 1; });
    o.k_ = 2; // expected-error {{'o' is changed while the thread 't' may be changing 'k_', which may be the same object [weavec-safe:thread-lent]}}
  }
  int size() const { return static_cast<int>(n_.size()); }
private:
  static void help(std::vector<int> &n) { n.clear(); }
  std::vector<int> n_;
  std::vector<int> m_;
  int k_ = 0;
};
struct Base { virtual ~Base() = default; virtual int get() const { return 0; } virtual void set() {} };
void v1(const Base &b) {
  std::jthread t([&b] { (void)b.get(); });
  (void)b.get();
}
void v2(Base &b) {
  std::jthread t([&b] { b.set(); });
  b.set();
}
void v3(const Base &b, Counter &c) {
  std::jthread t([&b] { (void)b.get(); });
  c.n = 1;
}
struct Fn { std::function<int()> f; };
void f1(const Fn &x) {
  std::jthread t([&x] { (void)x.f(); }); // expected-error {{'x' is shared with a thread, and a 'std::shared_ptr' that it may hold points to what others can change [weavec-safe:thread-share]}}
  (void)x.f();
}
struct Mem { std::jthread t; };
void h1(Mem &m, const std::vector<int> &v) {
  m.t = std::jthread([&v] { (void)v[0]; }); // expected-error {{'v' is shared with a thread, and 'std::vector<int>' is not safe to share [weavec-safe:thread-share]}} // expected-error {{'t' is a thread member, used outside the constructor and the destructor of a class with no lock [weavec-safe:lock-held]}} // expected-error {{what 'operator=' keeps would keep a borrow of the parameter 'v', which is lent for the call only [weavec-safe:escape]}}
}
void h2(std::vector<std::jthread> &m, const std::vector<int> &v) {
  m.emplace_back([&v] { (void)v[0]; }); // expected-error {{'v' is shared with a thread, and 'std::vector<int>' is not safe to share [weavec-safe:thread-share]}} // expected-error {{'m' would keep a borrow of the parameter 'v', which is lent for the call only [weavec-safe:escape]}}
}
void h3(const std::vector<int> &v) {
  std::vector<std::jthread> own;
  own.emplace_back([&v] { (void)v[0]; });
  std::vector<std::jthread> other;
  other = std::move(own);
}
std::vector<std::jthread> h4(const std::vector<int> &v) {
  std::vector<std::jthread> own;
  own.emplace_back([&v] { (void)v[0]; });
  return own; // expected-error {{what is returned may hold a borrow of 'v', and its type 'std::vector<std::jthread>' does not show it [weavec-safe:escape]}}
}
void h5(const std::vector<int> &v, std::optional<std::jthread> &out) {
  std::jthread t([&v] { (void)v[0]; });
  out = std::move(t); // expected-error {{'out' is called while the thread 't' reads 'v', which it may change [weavec-safe:thread-lent]}} // expected-error {{'out' would keep a borrow of the parameter 'v', which is lent for the call only [weavec-safe:escape]}}
}
void h6(const std::vector<int> &v) {
  const auto start = [&v] { std::jthread t([&v] { (void)v[0]; }); }; // expected-error {{'v' is shared with a thread, and 'std::vector<int>' is not safe to share [weavec-safe:thread-share]}}
  start();
}
}
namespace views {
void a() { std::string s = "abc"; std::string_view v = s; std::jthread t([&v] { (void)v[0]; });
  s.clear(); // expected-error {{'s' is changed while the thread 't' reads it [weavec-safe:thread-lent]}}
}
void b() { std::string s = "abc"; std::string_view v = s; std::jthread t([v] { (void)v[0]; });
  s.clear(); // expected-error {{'s' is changed while the thread 't' reads it [weavec-safe:thread-lent]}}
}
void c() { std::string s = "abc"; std::string_view v = s; std::jthread t([&v] { (void)v[0]; });
  (void)v.size();
}
void d() { std::string s = "abc"; std::string_view v = s; std::jthread t([v] { (void)v[0]; });
  (void)v.size(); (void)s.size();
}
void e() { std::vector<int> s(3); std::span<int> v = s; std::jthread t([&v] { v[0] = 1; });
  s[0] = 1; // expected-error {{'s' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
void f() { std::vector<int> s(3); std::jthread t([&s] { s[0] = 1; });
  std::jthread u;
  { std::jthread &x = t; (void)x.get_id(); }
  s[0] = 1; // expected-error {{'s' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
void g() { std::vector<int> s(3); std::vector<std::jthread> ts; ts.emplace_back([&s] { s[0] = 1; });
  for (auto &x : ts) { (void)x.get_id(); }
  s[0] = 1; // expected-error {{'s' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
}
void h() { std::vector<int> s(3); std::vector<std::jthread> ts; 
  for (std::size_t i = 0; i < s.size(); ++i) ts.emplace_back([&s, i] { s[i] = 1; });
}
}
namespace shares {
struct Shares { std::shared_ptr<int> p; std::vector<int> v; };
void a() { Shares s; s.p = std::make_shared<int>(1); auto q = s.p;
  std::jthread t([&s] { *s.p = 2; }); // expected-error {{'s' is shared with a thread, and a 'std::shared_ptr' that it may hold points to what others can change [weavec-safe:thread-share]}}
  *q = 1;
}
void b(const Shares &s) { auto q = s.p;
  std::jthread t([&s] { *s.p = 2; }); // expected-error {{'s' is shared with a thread, and a 'std::shared_ptr' that it may hold points to what others can change [weavec-safe:thread-share]}}
  *q = 1;
}
void c() { auto s = std::make_shared<int>(1); auto q = s;
  std::jthread t([&s] { *s = 2; }); // expected-error {{'s' is shared with a thread, and what it points to is not safe to share [weavec-safe:thread-share]}}
  *q = 1;
}
void d() { std::vector<std::shared_ptr<int>> s; s.push_back(std::make_shared<int>(1)); auto q = s[0];
  std::jthread t([&s] { *s[0] = 2; }); // expected-error {{'s' is shared with a thread, and a 'std::shared_ptr' that it may hold points to what others can change [weavec-safe:thread-share]}}
  *q = 1;
}
void e() { int n = 0; std::function<void()> s = [&n] { ++n; };
  std::jthread t([&s] { s(); }); // expected-error {{'s' is a 'std::function<void ()>', which does not say what it captured, and is handed to a thread [weavec-safe:thread-send]}}
  ++n; // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
void f() { int n = 0; const auto s = [&n] { ++n; };
  std::jthread t([&s] { s(); });
  ++n; // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
class K { std::shared_ptr<int> p_; std::vector<int> v_; public:
  void m() { std::jthread t([this] { *p_ = 1; }); // expected-error {{'this' is shared with a thread, and 'shares::K' is not safe to share [weavec-safe:thread-share]}}
    auto q = p_; *q = 1; }
};
void g() { int n = 0; int *p = &n; std::jthread t([&p] { *p = 1; });
  n = 2; // expected-error {{'n' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
}
namespace pointers {
struct Counter { int n = 0; std::vector<int> v; };
struct Points { Counter *c = nullptr; std::vector<int> w; };
void s4(Points &a, Points &b) {
  std::jthread t([&a] { a.c->n = 1; });
  b.c->n = 2; // expected-error {{'b' is changed while the thread 't' may be changing 'a', which may be the same object [weavec-safe:thread-lent]}}
}
void s5(Points &a, Points &b) {
  std::jthread t([&a] { a.c->n = 1; });
  b.w.clear(); // expected-error {{'b' is changed while the thread 't' may be changing 'a', which may be the same object [weavec-safe:thread-lent]}}
}
void s6(Points &a) {
  std::jthread t([&a] { a.c->n = 1; });
  a.c->n = 2; // expected-error {{'a' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
void s7(Points &a) {
  auto *c = a.c;
  std::jthread t([&a] { a.c->n = 1; });
  c->n = 2; // expected-error {{'c' is changed while the thread 't' may be changing 'a', which may be the same object [weavec-safe:thread-lent]}}
}
void s8() {
  Counter k; Points a{&k, {}};
  std::jthread t([&a] { a.c->n = 1; });
  k.n = 2; // expected-error {{'k' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
}
namespace idioms {
template <class Body> void parallel_for(std::size_t count, unsigned workers, const Body &body) {
  std::vector<std::jthread> team;
  const std::size_t step = (count + workers - 1) / workers;
  for (unsigned w = 0; w < workers; ++w)
    team.emplace_back([&body, w, step, count] {
      for (std::size_t i = w * step; i < std::min(count, (w + 1) * step); ++i)
        body(i);
    });
}

void count_into(const std::vector<std::string> &words, std::size_t from, std::size_t to,
                std::atomic<int> &total) {
  for (std::size_t i = from; i < to; ++i)
    if (words[i].size() > 3)
      ++total;
}
int long_words(const std::vector<std::string> &words) {
  std::atomic<int> total{0};
  std::thread first(count_into, std::cref(words), 0, words.size() / 2, std::ref(total));
  std::thread second(count_into, std::cref(words), words.size() / 2, words.size(), std::ref(total));
  first.join();
  second.join();
  return total;
}

std::map<std::string, int> word_counts(const std::vector<std::string> &lines) {
  std::vector<std::future<std::map<std::string, int>>> parts;
  for (const std::string &line : lines)
    parts.push_back(std::async(std::launch::async, [&line] {
      std::map<std::string, int> counts;
      std::size_t at = 0;
      while (at < line.size()) {
        const std::size_t end = std::min(line.find(' ', at), line.size());
        if (end > at)
          ++counts[line.substr(at, end - at)];
        at = end + 1;
      }
      return counts;
    }));
  std::map<std::string, int> all;
  for (auto &part : parts)
    for (const auto &[word, count] : part.get())
      all[word] += count;
  return all;
}

}
