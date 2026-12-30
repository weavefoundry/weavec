// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 242: a function that keeps a callable may call it too, and
// what it changes ends borrows then.
#include <any>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>

namespace n1 {
using F = std::function<void()>;
class Task { public: explicit Task(F f) : f_(std::move(f)) {} void run() const { f_(); } private: F f_; };
struct Box { F f; };
struct Queue { std::vector<Task> q; std::vector<F> fs; std::vector<Box> bs; F one; Task t{[] {}}; };
void p1(Queue &q, F f) { q.fs.push_back(f); }
void p2(Queue &q, F f) { q.one = f; }
void p3(Queue &q, F f) { q.bs.push_back({f}); }
void p4(Queue &q, F f) { q.q.emplace_back(f); }
void p5(Queue &q, F f) { q.q.push_back(Task(f)); }
void p6(Queue &q, F f) { q.t = Task(std::move(f)); }
void p7(Queue &q, F f) { q.fs.push_back(std::move(f)); }
void p8(Queue &q, F f) { q.q.push_back(Task(std::move(f))); }
void p9(Queue &q, F f) { q.q.emplace_back(std::move(f)); }
F r1(F f) { return f; }
F r2(F f) { return [f] { f(); }; }
Task r3(F f) { return Task(f); }
Task r4(F f) { return Task(std::move(f)); }
F r5(F f) { return F(std::move(f)); }
Box r6(F f) { return Box{std::move(f)}; }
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
struct M { std::vector<F> fs; void on(F f) { fs.push_back(f); } };
void i1() { M m; int n = 0; m.on([&n] { ++n; }); } 
void i2() { int n = 0; M m; m.on([&n] { ++n; }); } // one
void i3(M &m) { int n = 0; m.on([&n] { ++n; }); } // expected-error {{the lambda is kept by what 'on' keeps and captures 'n' by reference [weavec-safe:escape]}}
struct MT { std::vector<F> fs; template <class Fn> void on(Fn f) { fs.push_back(f); } };
void j1() { MT m; int n = 0; m.on([&n] { ++n; }); } 
void j2() { int n = 0; MT m; m.on([&n] { ++n; }); } // one
void j3(MT &m) { int n = 0; m.on([&n] { ++n; }); } // expected-error {{the lambda is kept by what 'on' keeps and captures 'n' by reference [weavec-safe:escape]}}
struct ME { std::vector<F> fs; template <class Fn> void on(Fn WEAVEC_ESCAPES f) { fs.push_back(f); } };
void k1() { ME m; int n = 0; m.on([&n] { ++n; }); } 
void k2() { int n = 0; ME m; m.on([&n] { ++n; }); } // one
void k3(ME &m) { int n = 0; m.on([&n] { ++n; }); } // expected-error {{a borrow of 'n' is stored in what 'on' keeps, which outlives it [weavec-safe:escape]}}
} // namespace n1
namespace n2 {
using F = std::function<void()>;
void use(std::string_view s);
struct Inc { int &n; void operator()() const { ++n; } };
struct Queue { std::vector<F> fs; std::any a; };
struct Shape { virtual ~Shape() = default; virtual void draw() const = 0; };
struct Text : Shape { std::string_view s; explicit Text(std::string_view t WEAVEC_LIFETIMEBOUND) : s(t) {} void draw() const override { use(s); } };
void p1(Queue &q, Inc f) { q.fs.push_back(f); } // expected-error {{'q.fs' would keep a borrow of the parameter 'f', which its type does not show [weavec-safe:escape]}}
void p2(Queue &q, std::string_view s) { q.fs.push_back([s] { use(s); }); } // expected-error {{the lambda is kept by 'q.fs' and captures 's', which holds a borrow [weavec-safe:escape]}}
void p3(Queue &q, std::string_view s) { q.a = s; } // expected-error {{'q.a' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
void p4(std::vector<std::unique_ptr<Shape>> &q, std::string_view s) { q.push_back(std::make_unique<Text>(s)); } // expected-error {{'q' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
void p5(F &q, std::string_view s) { q = [s] { use(s); }; } // expected-error {{the lambda is kept by 'q' and captures 's', which holds a borrow [weavec-safe:escape]}}
void p6(F &q, const std::string &s) { q = [&s] { use(s); }; } // expected-error {{the lambda is kept by 'q' and captures 's' by reference [weavec-safe:escape]}}
void p7(Queue &q, std::span<int> s);
void u1(Queue &q) { int n = 0; p1(q, Inc{n}); } 
void u2(Queue &q) { std::string t = "x"; p2(q, t); } 
void u3(Queue &q) { std::string t = "x"; p3(q, t); } 
void u4(std::vector<std::unique_ptr<Shape>> &q) { std::string t = "x"; p4(q, t); } 
void u5(F &q) { std::string t = "x"; p5(q, t); } 
void u6(F &q) { std::string t = "x"; p6(q, t); } 
} // namespace n2
namespace n3 {
using F = std::function<void()>;
class Rule { public: explicit Rule(F f) : f_(std::move(f)) {} void run() const { f_(); } private: F f_; };
void now(F f) { f(); }
Rule both(F f) { f(); return Rule(std::move(f)); }
Rule later(F f) { return Rule(std::move(f)); }
Rule unk(F f);
void unk2(const F &f);
template <class Fn> void nowt(Fn f) { f(); }
template <class Fn> Rule botht(Fn f) { f(); return Rule(std::move(f)); }
struct Eager { F f; explicit Eager(F g) : f(std::move(g)) { f(); } };
struct Lazy { F f; explicit Lazy(F g) : f(std::move(g)) {} };
struct Bus { std::vector<F> fs; void on(F f) { fs.push_back(std::move(f)); } void onNow(F f) { f(); fs.push_back(std::move(f)); } };
int a1() { std::vector<int> v{1}; int &x = v[0]; now([&v] { v.push_back(1); }); return x; } // expected-error {{the lambda is kept by what 'now' keeps and captures 'v' by reference [weavec-safe:escape]}} // expected-error {{'x' was taken from 'v' before the call to 'now', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
int a2() { std::vector<int> v{1}; int &x = v[0]; auto r = both([&v] { v.push_back(1); }); return x; } // expected-error {{'x' was taken from 'v' before the call to 'both', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
int a3() { std::vector<int> v{1}; int &x = v[0]; auto r = later([&v] { v.push_back(1); }); return x; }
int a4() { std::vector<int> v{1}; int &x = v[0]; auto r = unk([&v] { v.push_back(1); }); return x; } // expected-error {{'x' was taken from 'v' before the call to 'unk', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
int a5() { std::vector<int> v{1}; int &x = v[0]; nowt([&v] { v.push_back(1); }); return x; } // expected-error {{'x' was taken from 'v' before the call to 'nowt', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
int a6() { std::vector<int> v{1}; int &x = v[0]; auto r = botht([&v] { v.push_back(1); }); return x; } // expected-error {{'x' was taken from 'v' before the call to 'botht', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
int a7() { std::vector<int> v{1}; int &x = v[0]; Eager e([&v] { v.push_back(1); }); return x; } // expected-error {{'x' was taken from 'v' before the call to 'Eager', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
int a8() { std::vector<int> v{1}; int &x = v[0]; Lazy e([&v] { v.push_back(1); }); return x; }
int a9() { std::vector<int> v{1}; int &x = v[0]; Bus b; b.on([&v] { v.push_back(1); }); return x; }
int a10() { std::vector<int> v{1}; int &x = v[0]; Bus b; b.onNow([&v] { v.push_back(1); }); return x; } // expected-error {{'x' was taken from 'v' before the call to 'onNow', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
int a11() { std::vector<int> v{1}; int &x = v[0]; unk2([&v] { v.push_back(1); }); return x; } // expected-error {{'x' was taken from 'v' before the call to 'unk2', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
int a12() { std::vector<int> v{1}; int &x = v[0]; auto r = later([&v] { v.push_back(1); }); r.run(); return x; } // expected-error {{'x' was taken from 'v' before the call to 'run', which may call 'r', which may change what 'r' holds, 'v' [weavec-safe:stale-borrow]}}
} // namespace n3
