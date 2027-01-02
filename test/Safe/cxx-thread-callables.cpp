// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046 amendment 62: a callable that a function template gives several
// threads is the lambda that the caller wrote: whether they may call it at once
// is read from its body, and what it shares with the other arguments is asked
// where it is passed.
#include <algorithm>
#include <atomic>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>
namespace a {
using V = std::vector<std::string>;
template <class T, class F> auto p1(const std::vector<T> &in, F f) {
  std::vector<std::future<std::size_t>> fs;
  for (const T &item : in) fs.push_back(std::async(std::launch::async, f, std::cref(item)));
  std::size_t n = 0; for (auto &x : fs) n += x.get(); return n;
}
template <class T, class F> auto p2(const std::vector<T> &in, F f) {
  std::vector<std::future<std::size_t>> fs;
  for (const T &item : in) fs.push_back(std::async(std::launch::async, [f, &item] { return f(item); }));
  std::size_t n = 0; for (auto &x : fs) n += x.get(); return n;
}
template <class T, class F> auto p3(const std::vector<T> &in, const F &f) {
  std::vector<std::future<std::size_t>> fs;
  for (const T &item : in) fs.push_back(std::async(std::launch::async, [&f, &item] { return f(item); }));
  std::size_t n = 0; for (auto &x : fs) n += x.get(); return n;
}
template <class T, class F> void p4(std::vector<T> &in, F f) {
  std::vector<std::jthread> fs;
  for (T &item : in) fs.emplace_back([f, &item] { f(item); });
}
template <class T, class F> void p5(std::vector<T> &in, F f) {
  std::vector<std::jthread> fs;
  for (T &item : in) fs.emplace_back(f, std::ref(item));
}
std::size_t a1(const V &v) { return p1(v, [](const std::string &s) { return s.size(); }); }
std::size_t a2(const V &v) { return p2(v, [](const std::string &s) { return s.size(); }); }
std::size_t a3(const V &v) { return p3(v, [](const std::string &s) { return s.size(); }); }
std::size_t a4(const V &v, std::size_t k) { return p1(v, [k](const std::string &s) { return s.size() + k; }); }
std::size_t a5(const V &v, std::size_t k) { return p2(v, [&k](const std::string &s) { return s.size() + k; }); }
std::size_t a6(const V &v, const std::string &pre) { return p1(v, [&pre](const std::string &s) { return s.size() + pre.size(); }); }
void a7(V &v) { p4(v, [](std::string &s) { s += "x"; }); }
void a8(V &v) { p5(v, [](std::string &s) { s += "x"; }); }
void a9(V &v, const std::string &t) { p4(v, [&t](std::string &s) { s += t; }); }
void b1(V &v) { p4(v, [&v](std::string &s) { v.push_back(s); }); } // expected-error {{the lambda may change 'v' while other threads of 'p4' run [weavec-safe:thread-lent]}} // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
void b2(V &v) { std::string t; p4(v, [&t](std::string &s) { t += s; }); } // expected-error {{the lambda may change 't' while other threads of 'p4' run [weavec-safe:thread-lent]}}
void c1(V &v) { p4(v, [&v](std::string &s) { s += std::to_string(v.size()); }); } // expected-error {{the lambda reads 'v', which a thread of 'p4' may be changing at the same time [weavec-safe:thread-lent]}}
void c2(V &v) { const std::string &t = v[0]; p4(v, [&t](std::string &s) { s += t; }); } // expected-error {{'[&t](std::string &s) { s += t; }' points into 'v', which 'p4' may change [weavec-safe:call-alias]}}
void c3(V &v) { std::string t; p5(v, [t](std::string &s) mutable { t += s; s = t; }); }
void c4(V &v) { int n = 0; p4(v, [&n](std::string &s) { n += (int)s.size(); }); } // expected-error {{the lambda may change 'n' while other threads of 'p4' run [weavec-safe:thread-lent]}}
void c5(V &v) { int n = 0; auto add = [&n](int k) { n += k; }; p4(v, [&add](std::string &s) { add(1); }); } // expected-error {{the lambda may change 'n' while other threads of 'p4' run [weavec-safe:thread-lent]}}
void c6(V &v) { int n = 0; auto add = [&n](int k) { return n + k; }; p4(v, [&add](std::string &s) { s += std::to_string(add(1)); }); }
void c7(V &v, const V &w) { p4(v, [&w](std::string &s) { s += w[0]; }); }
void c8(V &v, const V &w) { p4(v, [w](std::string &s) { s += w[0]; }); }
struct C { V v; std::string t; int n = 0;
  void d1() { p4(v, [this](std::string &s) { s += t; }); }
  void d2() { p4(v, [this](std::string &s) { ++n; }); } // expected-error {{the lambda may change the object while other threads of 'p4' run [weavec-safe:thread-lent]}}
  void d3() { p4(v, [this](std::string &s) { s += v[0]; }); } // expected-error {{the lambda reads the object, which a thread of 'p4' may be changing at the same time [weavec-safe:thread-lent]}}
  bool has(const std::string &s) const { return s == t; }
  std::size_t size() const { return v.size(); }
  void d5() { p4(v, [this](std::string &s) { if (has(s)) s += "x"; }); }
  void d6() { p4(v, [this](std::string &s) { if (size() > 3) s += "x"; }); } // expected-error {{the lambda reads the object, which a thread of 'p4' may be changing at the same time [weavec-safe:thread-lent]}}
  void add() { ++n; }
  void d7() { p4(v, [this](std::string &s) { add(); }); } // expected-error {{the lambda may change the object while other threads of 'p4' run [weavec-safe:thread-lent]}}
  void d8() { p5(v, [this](std::string &s) { s += std::to_string(n); }); }
  void d4() { p4(v, [&t = t](std::string &s) { s += t; }); }
};
void e1(V &v) { p4(v, [](auto &s) { s += "x"; }); }
std::size_t e2(const V &v, std::size_t k) { return p3(v, [&k](const std::string &s) { return s.size() + k; }); }
std::size_t e3(const V &v) { std::size_t k = 0; return p3(v, [&k](const std::string &s) { ++k; return s.size() + k; }); } // expected-error {{the lambda may change 'k' while other threads of 'p3' run [weavec-safe:thread-lent]}}
std::size_t e4(const V &v) { std::size_t k = 0; return p2(v, [&k](const std::string &s) { ++k; return s.size() + k; }); } // expected-error {{the lambda may change 'k' while other threads of 'p2' run [weavec-safe:thread-lent]}}
std::size_t e5(const V &v) { std::size_t k = 0; return p1(v, [&k](const std::string &s) { ++k; return s.size() + k; }); } // expected-error {{the lambda may change 'k' while other threads of 'p1' run [weavec-safe:thread-lent]}}
struct Box { V v; int n = 0; };
void f1(Box &b) { p4(b.v, [&b](std::string &s) { s += std::to_string(b.v.size()); }); } // expected-error {{the lambda reads 'b', which a thread of 'p4' may be changing at the same time [weavec-safe:thread-lent]}}
void f2(V &v) { V &w = v; p4(v, [&w](std::string &s) { s += std::to_string(w.size()); }); } // expected-error {{the lambda reads 'w', which a thread of 'p4' may be changing at the same time [weavec-safe:thread-lent]}}
void f3(V &v) { const V *w = &v; p4(v, [w](std::string &s) { s += std::to_string(w->size()); }); } // expected-error {{the lambda reads 'w', which a thread of 'p4' may be changing at the same time [weavec-safe:thread-lent]}}
void f4(V &v) { p4(v, [&n = std::as_const(v)](std::string &s) { s += std::to_string(n.size()); }); } // expected-error {{the lambda reads 'n', which a thread of 'p4' may be changing at the same time [weavec-safe:thread-lent]}}
void f5(V &v, const Box &b) { p4(v, [&b](std::string &s) { s += std::to_string(b.n); }); }
void g1(V &out, const V &in) { p4(out, [&in](std::string &s) { s += in[0]; }); }
void g2(V &out) { V in; p4(out, [&in](std::string &s) { s += in[0]; }); }
void g3() { V out(3); const V in; p4(out, [&](std::string &s) { s += in[0]; }); }
template <class T, class F> void h1(std::vector<T> &a, const F &g) { p4(a, g); }
template <class T, class F> void h2(std::vector<T> &a, const F &g) { p4(a, [&g](T &x) { g(x); }); }
template <class T, class F> void h3(std::vector<T> &a, const F &g) { std::vector<T> b; p4(b, g); }
}
namespace b {
// The helpers people write
template <class T, class F> auto parallel_map(const std::vector<T> &in, F f) {
  using R = std::invoke_result_t<F &, const T &>;
  std::vector<std::future<R>> futures;
  for (const T &item : in) futures.push_back(std::async(std::launch::async, [&f, &item] { return f(item); }));
  std::vector<R> out;
  for (auto &future : futures) out.push_back(future.get());
  return out;
}
template <class F> void parallel_for(std::size_t begin, std::size_t end, F &&body) {
  const std::size_t workers = std::max<std::size_t>(1, std::thread::hardware_concurrency());
  const std::size_t chunk = (end - begin + workers - 1) / workers;
  std::vector<std::jthread> team;
  for (std::size_t from = begin; from < end; from += chunk)
    team.emplace_back([&body, from, to = std::min(end, from + chunk)] {
      for (std::size_t i = from; i < to; ++i) body(i);
    });
}
template <class F> void parallel_dynamic(std::size_t n, unsigned workers, F f) {
  std::atomic<std::size_t> next = 0;
  std::vector<std::jthread> team;
  for (unsigned w = 0; w < workers; ++w)
    team.emplace_back([&next, n, &f] {
      for (std::size_t i = next++; i < n; i = next++) f(i);
    });
}
template <class T, class R, class F, class G> R map_reduce(const std::vector<T> &in, R start, F map, G reduce) {
  std::vector<std::future<R>> parts;
  for (const T &item : in) parts.push_back(std::async(std::launch::async, map, std::cref(item)));
  for (auto &part : parts) start = reduce(std::move(start), part.get());
  return start;
}
struct Doc { std::string text; std::map<char, int> counts; };
struct Index { std::vector<Doc> docs; std::string skip;
  void build() { parallel_for(0, docs.size(), [this](std::size_t i) { for (char c : docs[i].text) ++docs[i].counts[c]; }); } // expected-error {{the lambda may change the object while other threads of 'parallel_for' run [weavec-safe:thread-lent]}}
  long total() const { std::atomic<long> n = 0; parallel_for(0, docs.size(), [&](std::size_t i) { n += (long)docs[i].text.size(); }); return n; }
};
std::vector<std::size_t> sizes(const std::vector<std::string> &v) { return parallel_map(v, [](const std::string &s) { return s.size(); }); }
std::vector<std::string> tagged(const std::vector<std::string> &v, const std::string &tag) { return parallel_map(v, [&tag](const std::string &s) { return tag + s; }); }
long sum(const std::vector<int> &v) { std::atomic<long> t = 0; parallel_for(0, v.size(), [&t, &v](std::size_t i) { t += v[i]; }); return t; }
long sum2(const std::vector<int> &v) { long t = 0; std::mutex m; parallel_for(0, v.size(), [&](std::size_t i) { std::lock_guard l(m); t += v[i]; }); return t; } // expected-error {{the lambda may change 't' while other threads of 'parallel_for' run [weavec-safe:thread-lent]}}
long sum3(const std::vector<int> &v) { struct { std::mutex m; long n = 0; } t; parallel_for(0, v.size(), [&](std::size_t i) { std::lock_guard l(t.m); t.n += v[i]; }); return t.n; }
void scale(std::vector<int> &v) { parallel_for(0, v.size(), [&v](std::size_t i) { v[i] *= 2; }); } // expected-error {{the lambda may change 'v' while other threads of 'parallel_for' run [weavec-safe:thread-lent]}}
void dyn(const std::vector<int> &v) { std::atomic<long> t = 0; parallel_dynamic(v.size(), 4, [&](std::size_t i) { t += v[i]; }); }
long red(const std::vector<std::string> &v) { return map_reduce(v, 0L, [](const std::string &s) { return (long)s.size(); }, [](long a, long b) { return a + b; }); }
std::string red2(const std::vector<std::string> &v) { return map_reduce(v, std::string(), [](const std::string &s) { return s + "!"; }, [](std::string a, const std::string &b) { return a + b; }); }
long race(const std::vector<int> &v) { long t = 0; parallel_for(0, v.size(), [&](std::size_t i) { t += v[i]; }); return t; } // expected-error {{the lambda may change 't' while other threads of 'parallel_for' run [weavec-safe:thread-lent]}}
}
namespace c {
struct Item { std::string s; int n = 0; };
template <class T, class F> void q1(std::vector<T> &in, F f) { std::vector<std::jthread> fs; for (T &item : in) fs.emplace_back(f, std::ref(item)); }
void r1(std::vector<Item> &v, const int &k) { q1(v, [&k](Item &i) { i.n += k; }); }
template <class T, class F> void q3(std::vector<T> &in, F &&f) { std::vector<std::jthread> fs; for (T &item : in) fs.emplace_back([&f, &item] { f(item); }); }
void r3(std::vector<Item> &v, const int &k) { q3(v, [&k](Item &i) { i.n += k; }); }
template <class T, class F> void q4(std::vector<T> &in, F &&f) { std::vector<std::jthread> fs; for (T &item : in) fs.emplace_back([&] { f(item); }); }
void r4(std::vector<Item> &v, const int &k) { q4(v, [&k](Item &i) { i.n += k; }); }
template <class T, class F> void q5(std::vector<T> &in, const F &f) { const std::size_t n = in.size(); std::vector<std::jthread> fs; for (std::size_t i = 0; i < n; ++i) fs.emplace_back([&in, &f, i] { f(in[i]); }); }
void r5(std::vector<Item> &v, const int &k) { q5(v, [&k](Item &i) { i.n += k; }); }
template <class F> void q6(std::size_t n, F f) { std::vector<std::jthread> fs; for (std::size_t i = 0; i < n; ++i) fs.emplace_back(f, i); }
template <class F> void q7(std::size_t n, F &&f) { std::vector<std::jthread> fs; for (std::size_t i = 0; i < n; ++i) fs.emplace_back([&f, i] { f(i); }); }
void r6(const std::vector<Item> &v, const int &k) { q6(v.size(), [&k](std::size_t i) { (void)(i + k); }); q7(v.size(), [&k, &v](std::size_t i) { (void)(v[i].n + k); }); }
}
namespace d {
template <class F> void pf(std::size_t n, F &&body) {
  std::vector<std::jthread> team;
  for (std::size_t i = 0; i < n; ++i) team.emplace_back([&body, i] { body(i); });
}
long a(const std::vector<int> &v) { struct { std::mutex m; long n = 0; } t; pf(v.size(), [&](std::size_t i) { std::lock_guard l(t.m); t.n += v[i]; }); return t.n; }
struct T { std::mutex m; long n = 0; };
long b(const std::vector<int> &v) { T t; pf(v.size(), [&](std::size_t i) { std::lock_guard l(t.m); t.n += v[i]; }); std::lock_guard l(t.m); return t.n; }
long c(const std::vector<int> &v) { T t; { std::jthread x([&] { std::lock_guard l(t.m); t.n += v[0]; }); } return t.n; }
long d(const std::vector<int> &v) { T t; pf(v.size(), [&](std::size_t i) { t.n += v[i]; }); std::lock_guard l(t.m); return t.n; } // expected-error {{'n' is used without a lock on 'm' [weavec-safe:lock-held]}}
}
namespace e {
template <class F> void background(F f) { std::jthread t([&f] { f(); }); }
template <class F> void both(F f) { std::jthread t([&f] { f(); }); f(); }
int one() { int n = 0; background([&n] { ++n; }); return n; }
int two() { int n = 0; both([&n] { ++n; }); return n; } // expected-error {{the lambda may change 'n' while other threads of 'both' run [weavec-safe:thread-lent]}}
int three() { int n = 0; both([n] { (void)n; }); return n; }
}
namespace g {
using V = std::vector<std::string>;
template <class T, class F> auto p1(const std::vector<T> &in, F f) {
  std::vector<std::future<std::size_t>> fs;
  for (const T &item : in) fs.push_back(std::async(std::launch::async, f, std::cref(item)));
  std::size_t n = 0; for (auto &x : fs) n += x.get(); return n;
}
template <class T, class F> auto p2(const std::vector<T> &in, F f) {
  std::vector<std::future<std::size_t>> fs;
  for (const T &item : in) fs.push_back(std::async(std::launch::async, [f, &item] { return f(item); }));
  std::size_t n = 0; for (auto &x : fs) n += x.get(); return n;
}
template <class T, class F> auto p3(const std::vector<T> &in, const F &f) {
  std::vector<std::future<std::size_t>> fs;
  for (const T &item : in) fs.push_back(std::async(std::launch::async, [&f, &item] { return f(item); }));
  std::size_t n = 0; for (auto &x : fs) n += x.get(); return n;
}
template <class T, class F> void p4(std::vector<T> &in, F f) {
  std::vector<std::jthread> fs;
  for (T &item : in) fs.emplace_back([f, &item] { f(item); });
}
template <class T, class F> void p5(std::vector<T> &in, F f) {
  std::vector<std::jthread> fs;
  for (T &item : in) fs.emplace_back(f, std::ref(item));
}
template <class T, class F> void h1(std::vector<T> &a, const F &g) { p4(a, g); }
template <class T, class F> void h2(std::vector<T> &a, const F &g) { p4(a, [&g](T &x) { g(x); }); }
template <class T, class F> void h3(std::vector<T> &a, const F &g) { std::vector<T> b; p4(b, g); }
struct W { V a; V b;
  void m1() { p4(a, [this](std::string &s) { s += b[0]; }); }
  void m2() { p4(a, [this](std::string &s) { s += a[0]; }); } // expected-error {{the lambda reads the object, which a thread of 'p4' may be changing at the same time [weavec-safe:thread-lent]}}
  void m3(V &o) { p4(o, [this](std::string &s) { s += a[0]; }); }
  void m4() { p4(a, [&b = b](std::string &s) { s += b[0]; }); }
  void m5() { p4(a, [&b = a](std::string &s) { s += b[0]; }); } // expected-error {{the lambda reads 'b', which a thread of 'p4' may be changing at the same time [weavec-safe:thread-lent]}}
  const V &get() const { return a; }
  void m6() { p4(a, [&b = get()](std::string &s) { s += b[0]; }); } // expected-error {{the lambda reads 'b', which a thread of 'p4' may be changing at the same time [weavec-safe:thread-lent]}}
  void m7() { p4(a, [this](std::string &s) { s += get()[0]; }); } // expected-error {{the lambda reads the object, which a thread of 'p4' may be changing at the same time [weavec-safe:thread-lent]}}
};
void i1(V &v) { h1(v, [&v](std::string &s) { s += v[0]; }); } // expected-error {{the lambda reads 'v', which a thread of 'h1' may be changing at the same time [weavec-safe:thread-lent]}}
void i2(V &v) { h2(v, [&v](std::string &s) { s += v[0]; }); } // expected-error {{the lambda reads 'v', which a thread of 'h2' may be changing at the same time [weavec-safe:thread-lent]}}
void i9(V &v) { h2(v, [v](std::string &s) { s += v[0]; }); }
void i3(V &v) { h3(v, [&v](std::string &s) { s += v[0]; }); }
void i4(V &v, V &w) { h1(v, [&w](std::string &s) { s += w[0]; }); }
void i5(V &v, V &w) { h2(v, [&w](std::string &s) { s += w[0]; }); }
void i6(V &v, V &w) { auto f = [&w](std::string &s) { s += w[0]; }; h1(v, f); h1(w, f); } // expected-error {{the lambda reads 'w', which a thread of 'h1' may be changing at the same time [weavec-safe:thread-lent]}}
void i7(V &v, V &w) { auto f = [&w](std::string &s) { s += w[0]; }; auto g = [&f](std::string &s) { f(s); }; h1(v, g); h1(w, g); } // expected-error {{the lambda reads 'f', which a thread of 'h1' may be changing at the same time [weavec-safe:thread-lent]}}
void i8(V &v, bool c, V &w) { V &x = c ? v : w; h1(v, [&x](std::string &s) { s += x[0]; }); } // expected-error {{the lambda reads 'x', which a thread of 'h1' may be changing at the same time [weavec-safe:thread-lent]}}
}
