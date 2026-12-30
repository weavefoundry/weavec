// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 240: where a template keeps the lambda it is given is read
// from its body, and what the lambda captured has to outlive that.
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>

namespace n1 {
using F = std::function<void()>;
class Task { public: explicit Task(F f) : f_(std::move(f)) {} void run() const { f_(); } private: F f_; };
struct Queue { std::vector<Task> q; std::vector<F> fs; };
class P { public:
  void i() { std::invoke([](Queue &q, auto f) { q.q.push_back(Task(f)); }, q_, [this] { ++n_; }); } // expected-error {{'q.q' would keep a borrow of the parameter 'f', which is lent for the call only [weavec-safe:escape]}}
  void j() { int n = 0; std::invoke([](Queue &q, auto f) { q.q.push_back(Task(f)); }, q_, [&n] { ++n; }); } // expected-error {{'q.q' would keep a borrow of the parameter 'f', which is lent for the call only [weavec-safe:escape]}}
  void k() { int n = 0; std::invoke([](Queue &q, auto f) { q.fs.push_back(f); }, q_, [&n] { ++n; }); } // expected-error {{'q.fs' would keep a borrow of the parameter 'f', which is lent for the call only [weavec-safe:escape]}}
  void l() { int n = 0; std::invoke([](Queue &q, auto f) { q.q.push_back(Task(f)); }, q_, [n] { (void)n; }); }
  template <class Fn> void add(Fn f) { q_.q.push_back(Task(f)); }
  template <class Fn> void add2(Fn f) { q_.q.push_back(Task(std::move(f))); }
  template <class Fn> void add3(Fn &&f) { q_.q.push_back(Task(std::forward<Fn>(f))); }
  template <class Fn> void add4(Fn f) { q_.q.emplace_back(std::move(f)); }
  void m1() { int n = 0; add([&n] { ++n; }); } // expected-error {{the lambda is kept by what 'add' keeps and captures 'n' by reference [weavec-safe:escape]}}
  void m2() { int n = 0; add2([&n] { ++n; }); } // expected-error {{the lambda is kept by what 'add2' keeps and captures 'n' by reference [weavec-safe:escape]}}
  void m3() { int n = 0; add3([&n] { ++n; }); } // expected-error {{the lambda is kept by what 'add3' keeps and captures 'n' by reference [weavec-safe:escape]}}
  void m4() { int n = 0; add4([&n] { ++n; }); } // expected-error {{the lambda is kept by what 'add4' keeps and captures 'n' by reference [weavec-safe:escape]}}
  void m5() { int n = 0; add([n] { (void)n; }); add2([n] { (void)n; }); add3([n] { (void)n; }); add4([n] { (void)n; }); }
private: Queue q_; int n_ = 0; };
template <class Fn> Task mk(Fn f) { return Task(f); }
template <class Fn> Task mk2(Fn &&f) { return Task(std::forward<Fn>(f)); }
template <class Fn> F mk3(Fn f) { return [f] { f(); }; }
void a1() { int n = 0; mk([&n] { ++n; }).run(); mk2([&n] { ++n; }).run(); mk3([&n] { ++n; })(); }
Task a2() { int n = 0; return mk([&n] { ++n; }); } // expected-error {{'mk([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
Task a3() { int n = 0; return mk2([&n] { ++n; }); } // expected-error {{'mk2([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
F a4() { int n = 0; return mk3([&n] { ++n; }); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
void a5(std::vector<Task> &v) { int n = 0; v.push_back(mk([&n] { ++n; })); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void a6(std::vector<Task> &v) { int n = 0; auto t = mk([&n] { ++n; }); v.push_back(t); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void a7(std::vector<Task> &v) { auto t = mk([] {}); v.push_back(t); int n = 1; v.push_back(mk2([n] { (void)n; })); }
} // namespace n1
namespace n2 {
using F = std::function<void()>;
class Task { public: explicit Task(F f) : f_(std::move(f)) {} void run() const { f_(); } private: F f_; };
struct Box { F f; };
struct Queue { std::vector<Task> q; std::vector<F> fs; std::vector<Box> bs; F one; Task t{[] {}}; };
template <class Fn> void p1(Queue &q, Fn f) { q.fs.push_back(f); }
template <class Fn> void p2(Queue &q, Fn f) { q.one = f; }
template <class Fn> void p3(Queue &q, Fn f) { q.bs.push_back({f}); }
template <class Fn> void p4(Queue &q, Fn f) { q.q.emplace_back(f); }
template <class Fn> void p5(Queue &q, Fn f) { q.q.push_back(Task(f)); }
template <class Fn> void p6(Queue &q, Fn f) { q.t = Task(std::move(f)); }
template <class Fn> void p7(Queue &q, Fn &&f) { q.fs.push_back(std::forward<Fn>(f)); }
template <class Fn> void p8(Queue &q, Fn &&f) { q.q.push_back(Task(std::forward<Fn>(f))); }
template <class Fn> void p9(Queue &q, Fn &&f) { q.q.emplace_back(std::forward<Fn>(f)); }
template <class Fn> F r1(Fn f) { return f; }
template <class Fn> F r2(Fn f) { return [f] { f(); }; }
template <class Fn> Task r3(Fn f) { return Task(f); }
template <class Fn> Task r4(Fn &&f) { return Task(std::forward<Fn>(f)); }
template <class Fn> F r5(Fn &&f) { return F(std::forward<Fn>(f)); }
template <class Fn> Box r6(Fn f) { return Box{std::move(f)}; }
void c1(Queue &q) { int n = 0; p1(q, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'p1' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c2(Queue &q) { int n = 0; p2(q, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'p2' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c3(Queue &q) { int n = 0; p3(q, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'p3' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c4(Queue &q) { int n = 0; p4(q, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'p4' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c5(Queue &q) { int n = 0; p5(q, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'p5' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c6(Queue &q) { int n = 0; p6(q, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'p6' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c7(Queue &q) { int n = 0; p7(q, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'p7' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c8(Queue &q) { int n = 0; p8(q, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'p8' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c9(Queue &q) { int n = 0; p9(q, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'p9' keeps and captures 'n' by reference [weavec-safe:escape]}}
F d1() { int n = 0; return r1([&n] { ++n; }); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
F d2() { int n = 0; return r2([&n] { ++n; }); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
Task d3() { int n = 0; return r3([&n] { ++n; }); } // expected-error {{'r3([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
Task d4() { int n = 0; return r4([&n] { ++n; }); } // expected-error {{'r4([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
F d5() { int n = 0; return r5([&n] { ++n; }); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
Box d6() { int n = 0; return r6([&n] { ++n; }); } // expected-error {{'r6([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
void e1() { int n = 0; r1([&n] { ++n; })(); } // one
void e2() { int n = 0; r2([&n] { ++n; })(); } // one
void e3() { int n = 0; r3([&n] { ++n; }).run(); } // one
void e4() { int n = 0; r4([&n] { ++n; }).run(); } // one
void e5() { int n = 0; r5([&n] { ++n; })(); } // one
void e6() { int n = 0; r6([&n] { ++n; }).f(); } // one
void g1(Queue &q) { int n = 0; p1(q, [n] { (void)n; }); p2(q, [n] { (void)n; }); p3(q, [n] { (void)n; }); } // one
void g2(Queue &q) { int n = 0; p4(q, [n] { (void)n; }); p5(q, [n] { (void)n; }); p6(q, [n] { (void)n; }); } // one
void g3(Queue &q) { int n = 0; p7(q, [n] { (void)n; }); p8(q, [n] { (void)n; }); p9(q, [n] { (void)n; }); } // one
void h1() { int n = 0; Queue q; p1(q, [&n] { ++n; }); q.fs[0](); } // one
void h2() { int n = 0; Queue q; p5(q, [&n] { ++n; }); q.q[0].run(); } // one
void h3() { Queue q; int n = 0; p5(q, [&n] { ++n; }); q.q[0].run(); } 
} // namespace n2
namespace n3 {
using F = std::function<void()>;
struct Queue { std::vector<F> fs; };
template <class Fn> void p1(Queue &q, Fn f) { q.fs.push_back(f); }
template <class Fn> void p7(Queue &q, Fn &&f) { q.fs.push_back(std::forward<Fn>(f)); }
struct M { std::vector<F> fs; template <class Fn> void on(Fn f) { fs.push_back(f); } template <class Fn> void on2(Fn f) { fs.emplace_back(std::move(f)); }  void on3(auto f) { fs.emplace_back(std::move(f)); }};
void c1(Queue &q) { int n = 0; p1(q, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'p1' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c2(Queue &q) { int n = 0; p7(q, [&n] { ++n; }); } // expected-error {{the lambda is kept by what 'p7' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c3(M &m) { int n = 0; m.on([&n] { ++n; }); } // expected-error {{the lambda is kept by what 'on' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c4(M &m) { int n = 0; m.on2([&n] { ++n; }); } // expected-error {{the lambda is kept by what 'on2' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c5(M &m) { int n = 0; m.on3([&n] { ++n; }); } // expected-error {{the lambda is kept by what 'on3' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c6(M &m) { int n = 0; auto l = [&n] { ++n; }; m.on3(l); } // expected-error {{'l' is kept by what 'on3' keeps and captures 'n' by reference [weavec-safe:escape]}}
void c7() { M m; int n = 0; m.on([&n] { ++n; }); } 
void c8() { M m; { int n = 0; m.on([&n] { ++n; }); } m.fs[0](); } // expected-error {{'m' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
} // namespace n3
namespace n4 {
using F = std::function<void()>;
struct E { F f; template <class G> explicit E(G g) : f(g) {} E() = default; };
struct E2 { F f; template <class G> explicit E2(G &&g) : f(std::forward<G>(g)) {} E2() = default; };
struct E3 { std::vector<F> f; template <class G> explicit E3(G g) { f.push_back(g); } E3() = default; };
static std::vector<F> *all();
struct E4 { template <class G> E4(G g, std::vector<F> &r) { r.push_back(g); } };
void a1() { E e; { int n = 0; e = E([&n] { ++n; }); } e.f(); } // expected-error {{'e' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a2() { E2 e; { int n = 0; e = E2([&n] { ++n; }); } e.f(); } // expected-error {{'e' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a3() { E3 e; { int n = 0; e = E3([&n] { ++n; }); } e.f[0](); } // expected-error {{'e' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a4(std::vector<F> &r) { int n = 0; E4 e([&n] { ++n; }, r); } // expected-error {{a borrow of 'n' is stored in 'r', which outlives it [weavec-safe:escape]}}
void a5() { std::vector<E> v; { int n = 0; v.push_back(E([&n] { ++n; })); } v[0].f(); } // expected-error {{'v' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a6() { std::vector<E> v; { int n = 0; v.emplace_back([&n] { ++n; }); } v[0].f(); } // expected-error {{'v' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a7(std::vector<E> &v) { int n = 0; v.emplace_back([&n] { ++n; }); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void a8(std::vector<E> &v) { int n = 0; v.push_back(E([&n] { ++n; })); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
E a9() { int n = 0; return E([&n] { ++n; }); } // expected-error {{'E([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
E b1() { int n = 0; E e([&n] { ++n; }); return e; } // expected-error {{'e' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
std::unique_ptr<E> b2() { int n = 0; return std::make_unique<E>([&n] { ++n; }); } // expected-error {{'std::make_unique<E>([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
std::unique_ptr<E3> b3() { int n = 0; return std::make_unique<E3>([&n] { ++n; }); } // expected-error {{'std::make_unique<E3>([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
void b4() { int n = 0; E e([&n] { ++n; }); e.f(); E2 e2([&n] { ++n; }); e2.f(); E3 e3([&n] { ++n; }); e3.f[0](); }
void b5() { int n = 0; auto e = std::make_unique<E>([&n] { ++n; }); e->f(); }
struct W { E e; int n = 0; W() : e([this] { ++n; }) {} }; // expected-error {{a callable that captures 'this' is stored in 'e' [weavec-safe:escape]}}
struct W2 { E e; int n = 0; void go() { e = E([this] { ++n; }); } }; // expected-error {{a callable that captures 'this' is stored in 'this->e' [weavec-safe:escape]}}
struct W3 { E e; int n = 0; void go() { int k = 0; e = E([&k] { ++k; }); } }; // expected-error {{a borrow of 'k' is stored in 'this->e', which outlives it [weavec-safe:escape]}}
struct W4 { E e; int n = 0; void go() { int k = 0; e = E([k] { (void)k; }); } };
E b6(int &n WEAVEC_LIFETIMEBOUND) { return E([&n] { ++n; }); }
E b7(int &n) { return E([&n] { ++n; }); } // expected-error {{what is returned may hold a borrow of 'n', and its type 'n4::E' does not show it [weavec-safe:escape]}}
void b8() { E e; { int n = 0; e = b6(n); } e.f(); } // expected-error {{'e' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void b9() { int n = 0; E e = b6(n); e.f(); }
E c1(const std::string &s) { return E([&s] { (void)s.size(); }); } // expected-error {{what is returned may hold a borrow of 's', and its type 'n4::E' does not show it [weavec-safe:escape]}}
E c2(std::string s) { return E([s] { (void)s.size(); }); }
E c3() { return E([] {}); }
E3 c4() { int n = 0; return E3([&n] { ++n; }); } // expected-error {{'E3([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
void c5(E &out) { int n = 0; out = E([&n] { ++n; }); } // expected-error {{a borrow of 'n' is stored in 'out', which outlives it [weavec-safe:escape]}}
void c6(E &out) { int n = 0; E e([&n] { ++n; }); out = e; } // expected-error {{a borrow of 'n' is stored in 'out', which outlives it [weavec-safe:escape]}}
void c7(E3 &out) { int n = 0; E3 e([&n] { ++n; }); out = std::move(e); } // expected-error {{a borrow of 'n' is stored in 'out', which outlives it [weavec-safe:escape]}}
} // namespace n4
