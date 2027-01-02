// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046 amendment 62: two lambdas that a function runs at the same time, and
// a lambda beside an object, are asked to be apart where they are passed.
#include <atomic>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>
namespace a {
template <class F, class G> void both(const F &f, const G &g) {
  std::future<void> other = std::async(std::launch::async, [&f] { f(); }); // expected-error {{'f' is a 'std::function<void ()>', which does not say what it captured, and is handed to a thread [weavec-safe:thread-send]}}
  g(); other.get(); }
template <class F, class G> void two(F f, G g) { std::jthread a([&f] { f(); }); std::jthread b([&g] { g(); }); }
template <class F, class G> void later(const F &f, const G &g) { { std::jthread a([&f] { f(); }); } g(); }
template <class F, class G> void pass(const F &f, const G &g) { both(g, f); }
template <class F, class G> void wrap(const F &f, const G &g) { both([&f] { f(); }, [&g] { g(); }); }
template <class F> void twice(const F &f) { both(f, f); }
template <class F, class G, class H> void three(const F &f, const G &g, const H &h) { both(f, [&] { both(g, h); }); }
using V = std::vector<int>;
void a1() { V a, b; both([&a] { a.push_back(1); }, [&b] { b.push_back(1); }); }
void a2() { V a; both([&a] { a.push_back(1); }, [&a] { a.push_back(1); }); } // expected-error {{the lambda uses 'a', which the other that 'both' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
void a3() { V a; both([&a] { a.push_back(1); }, [&a] { (void)a.size(); }); } // expected-error {{the lambda uses 'a', which the other that 'both' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
void a4() { V a; both([&a] { (void)a.size(); }, [&a] { a.push_back(1); }); } // expected-error {{the lambda uses 'a', which the other that 'both' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
void a5() { V a; both([&a] { (void)a.size(); }, [&a] { (void)a.size(); }); }
void a6() { V a, b; two([&a] { a.push_back(1); }, [&b] { b.push_back(1); }); }
void a7() { V a; two([&a] { a.push_back(1); }, [&a] { a.push_back(1); }); } // expected-error {{the lambda uses 'a', which the other that 'two' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
void a8() { V a; later([&a] { a.push_back(1); }, [&a] { a.push_back(1); }); }
void b1() { V a, b; pass([&a] { a.push_back(1); }, [&b] { b.push_back(1); }); }
void b2() { V a; pass([&a] { a.push_back(1); }, [&a] { a.push_back(1); }); } // expected-error {{the lambda uses 'a', which the other that 'pass' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
void b3() { V a, b; wrap([&a] { a.push_back(1); }, [&b] { b.push_back(1); }); }
void b4() { V a; wrap([&a] { a.push_back(1); }, [&a] { a.push_back(1); }); } // expected-error {{the lambda uses 'a', which the other that 'wrap' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
void b5() { V a; twice([&a] { a.push_back(1); }); } // expected-error {{the lambda uses 'a', which the other that 'both' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
void b6() { V a; twice([&a] { (void)a.size(); }); }
void b7() { V a, b, c; three([&a] { a.push_back(1); }, [&b] { b.push_back(1); }, [&c] { c.push_back(1); }); }
void b8() { V a, b; three([&a] { a.push_back(1); }, [&b] { b.push_back(1); }, [&b] { b.push_back(1); }); } // expected-error {{the lambda uses 'b', which the other that 'three' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
void b9() { V a, b; three([&a] { a.push_back(1); }, [&b] { b.push_back(1); }, [&a] { a.push_back(1); }); } // expected-error {{the lambda uses 'a', which the other that 'three' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
void c1(V &a, V &b) { both([&a] { a.push_back(1); }, [&b] { b.push_back(1); }); }
void c1x() { V a; c1(a, a); } // expected-error {{'a' is passed twice to 'c1', which may change it [weavec-safe:call-alias]}}
void c2(V &a, std::string &b) { both([&a] { a.push_back(1); }, [&b] { b += "x"; }); }
void c3(const V &a, V &b) { V c = a; both([&c] { c.push_back(1); }, [&b] { b.push_back(1); }); }
struct S { V a, b; int n = 0;
  void m1() { both([this] { a.push_back(1); }, [this] { b.push_back(1); }); }
  void m2() { both([this] { a.push_back(1); }, [this] { a.push_back(1); }); } // expected-error {{the lambda uses the object, which the other that 'both' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
  void m3() { both([this] { a.push_back(1); }, [this] { b.push_back(a[0]); }); } // expected-error {{the lambda uses the object, which the other that 'both' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
  void m4() { both([this] { (void)a.size(); }, [this] { (void)a.size(); }); }
  void m5() { V c; both([this] { a.push_back(1); }, [&c] { c.push_back(1); }); }
  void m6() { both([this] { a.push_back(1); }, [&x = a] { x.push_back(1); }); } // expected-error {{the lambda uses 'x', which the other that 'both' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
  void m7() { both([this] { a.push_back(1); }, [&x = b] { x.push_back(1); }); }
  void m8() { both([&a = a, &b = b] { a = b; }, [&n = n] { ++n; }); }
};
void d1() { V a; int *p = &a.emplace_back(1); both([p] { *p = 2; }, [&a] { (void)a[0]; }); } // expected-error {{the lambda uses 'a', which the other that 'both' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
void d2() { V a; auto f = [&a] { a.push_back(1); }; both(f, f); } // expected-error {{the lambda uses 'a', which the other that 'both' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
void d3() { V a, b; auto f = [&a] { a.push_back(1); }; auto g = [&b] { b.push_back(1); }; both(f, g); }
void d4() { V a, b; auto f = [&a] { a.push_back(1); }; both(f, [&f] { f(); }); } // expected-error {{the lambda uses 'f', which the other that 'both' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
void d5() { V a; std::atomic<int> n = 0; both([&n] { ++n; }, [&n] { ++n; }); }
struct L { std::mutex m; std::map<int, int> t; };
void d6() { L l; both([&l] { std::lock_guard g(l.m); l.t[1] = 2; }, [&l] { std::lock_guard g(l.m); l.t[2] = 2; }); }
void d8() { V a[2]; both([&x = a[0]] { x.push_back(1); }, [&y = a[1]] { y.push_back(1); }); } // expected-error {{the lambda uses 'y', which the other that 'both' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
struct P { V x, y; };
void d9() { P p; both([&p] { p.x.push_back(1); }, [&p] { p.y.push_back(1); }); } // expected-error {{the lambda uses 'p', which the other that 'both' runs at the same time uses too, and one of them may change it [weavec-safe:thread-lent]}}
void e1() { P p; both([&x = p.x] { x.push_back(1); }, [&y = p.y] { y.push_back(1); }); }
void e2() { V a; std::function<void()> f = [&a] { a.push_back(1); }; both(f, [&a] { a.push_back(1); }); }
}
namespace b {
using V = std::vector<int>;
template <class F> void g1(F f, V &v) { std::jthread t([&f] { f(); }); v.push_back(1); }
template <class F> void g2(F f, V &v) { std::jthread t([&v] { v.push_back(1); }); f(); }
template <class F> void g3(F f, V &v) { std::jthread t(f); v.push_back(1); }
template <class F> void g4(F f, V &v) { std::jthread t([f] { f(); }); v.push_back(1); }
template <class F> void g5(F f, V &v) { std::jthread t(std::move(f)); v.push_back(1); }
void a1() { V v; g1([&v] { v.push_back(1); }, v); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}} // expected-error {{the lambda may change 'v', which a thread of 'g1' may be changing at the same time [weavec-safe:thread-lent]}}
void a2() { V v; g2([&v] { v.push_back(1); }, v); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}} // expected-error {{the lambda may change 'v', which a thread of 'g2' may be changing at the same time [weavec-safe:thread-lent]}}
void a3() { V v; g3([&v] { v.push_back(1); }, v); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}} // expected-error {{the lambda may change 'v', which a thread of 'g3' may be changing at the same time [weavec-safe:thread-lent]}}
void a4() { V v; g4([&v] { v.push_back(1); }, v); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}} // expected-error {{the lambda may change 'v', which a thread of 'g4' may be changing at the same time [weavec-safe:thread-lent]}}
void a5() { V v; g5([&v] { v.push_back(1); }, v); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}} // expected-error {{the lambda may change 'v', which a thread of 'g5' may be changing at the same time [weavec-safe:thread-lent]}}
void b1() { V v; g1([&v] { (void)v.size(); }, v); } // expected-error {{the lambda reads 'v', which a thread of 'g1' may be changing at the same time [weavec-safe:thread-lent]}}
void b2() { V v; g2([&v] { (void)v.size(); }, v); } // expected-error {{the lambda reads 'v', which a thread of 'g2' may be changing at the same time [weavec-safe:thread-lent]}}
void b3() { V v; g3([&v] { (void)v.size(); }, v); } // expected-error {{the lambda reads 'v', which a thread of 'g3' may be changing at the same time [weavec-safe:thread-lent]}}
void b4() { V v; g4([&v] { (void)v.size(); }, v); } // expected-error {{the lambda reads 'v', which a thread of 'g4' may be changing at the same time [weavec-safe:thread-lent]}}
void b5() { V v; g5([&v] { (void)v.size(); }, v); } // expected-error {{the lambda reads 'v', which a thread of 'g5' may be changing at the same time [weavec-safe:thread-lent]}}
void c1() { V v; const V w; g1([&w] { (void)w.size(); }, v); }
void c2() { V v; const V w; g2([&w] { (void)w.size(); }, v); }
void c3() { V v; const V w; g3([&w] { (void)w.size(); }, v); }
void c4() { V v; const V w; g4([&w] { (void)w.size(); }, v); }
void c5() { V v; const V w; g5([&w] { (void)w.size(); }, v); }
void d1() { V v; g1([n = 1] { (void)n; }, v); g2([] {}, v); g3([] {}, v); g4([] {}, v); g5([] {}, v); }
}
namespace c {
using V = std::vector<int>;
template <class F> void each(V &v, const F &f) { std::vector<std::jthread> t; for (int &x : v) t.emplace_back([&x, &f] { f(x); }); }
template <class F> void ro(const V &v, const F &f) { std::jthread t([&v] { (void)v.size(); }); f(); }
template <class F, class G> void seq(const F &f, const G &g) { f(); g(); f(); }
void a1() { V v{1}; each(v, [&x = v[0]](int &i) { i = x; }); } // expected-error {{'[&x = v[0]](int &i) { i = x; }' points into 'v', which 'each' may change [weavec-safe:call-alias]}}
void a2() { V v{1}; int *p = &v[0]; each(v, [p](int &i) { i = *p; }); } // expected-error {{the lambda may change 'p' while other threads of 'each' run [weavec-safe:thread-lent]}} // expected-error {{'[p](int &i) { i = *p; }' points into 'v', which 'each' may change [weavec-safe:call-alias]}}
void a3() { V v{1}; for (int &x : v) each(v, [&x](int &i) { i = x; }); } // expected-error {{the loop over 'v' continues after the call to 'each', which may change what 'v' owns [weavec-safe:stale-borrow]}} // expected-error {{'[&x](int &i) { i = x; }' points into 'v', which 'each' may change [weavec-safe:call-alias]}}
void a4() { V v{1}; int x = v[0]; each(v, [&x](int &i) { i = x; }); }
void a5() { V v; int n = 0; ro(v, [&v, &n] { n = (int)v.size(); }); }
void a6() { V v; ro(v, [&v] { v.push_back(1); }); } // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}} // expected-error {{the lambda may change 'v', which a thread of 'ro' may be reading at the same time [weavec-safe:thread-lent]}}
void a7() { V v; auto f = [&v] { v.push_back(1); }; seq(f, f); }
void a8() { V v; auto f = [&v] { v.push_back(1); }; auto g = [&f] { f(); }; seq(f, g); }
template <class F> void tw(const F &f) { seq(f, f); }
void a9() { V v; tw([&v] { v.push_back(1); }); }
}
