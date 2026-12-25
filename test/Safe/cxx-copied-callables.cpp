// A callable kept in a member owns what it uses (RFC 0052 §5.3), so a copy of
// it does: a member function may return one, and a lambda that captured one
// by value may store it. What a local was given with a borrow, a function
// that copies it out hands back (`escape`; RFC 0053, amendment 30).
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <any>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

// What a member, an element or a parameter holds is copied out or stored.
using Task = std::function<void()>;
struct Entry { int id = 0; Task run; };
void add(std::vector<Entry> &e, Task t) { e.push_back({1, t}); }
void take(std::vector<Entry> &e, const Task &t) { e.push_back({1, t}); } // expected-error {{'e' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
void a(std::vector<Entry> &e, Task f) { auto g = [f](std::vector<Entry> &e) { e.push_back({1, f}); }; g(e); }
void b(std::vector<Entry> &e, Task f) { auto g = [f](std::vector<Entry> &e) { Entry x{1, f}; e.push_back(x); }; g(e); }
void c(std::vector<Task> &e, Task f) { auto g = [f](std::vector<Task> &e) { e.push_back(f); }; g(e); }
void d(std::vector<Task> &e, Task f) { auto g = [&f](std::vector<Task> &e) { e.push_back(f); }; g(e); }
class Holder { std::vector<Entry> es; std::map<std::string, Task> m; Task t; Entry one;
public:
 Task f1() { return es.back().run; }
 Task f2() { return es.empty() ? Task{} : es.back().run; }
 Task f3() { return es.empty() ? nullptr : es.back().run; }
 Task f4() { return t; }
 Task f5() { if (auto it = m.find("x"); it != m.end()) return it->second; return {}; }
 Task f6() { return t ? t : one.run; }
 Task f7(bool x) { Task r = x ? t : Task{}; return r; }
 Entry f8(bool x) { return x ? one : Entry{}; }
};
Task okp(const Entry &e) { return e.run; }
Entry oke(const std::vector<Entry> &e) { return e[0]; }
Task okm(std::map<int, Task> &m) { return std::move(m[0]); }
Task okl() { std::vector<Task> v; v.push_back([] {}); return v[0]; }

// But not what a local was given.
struct Handler { Task t; explicit Handler(Task f) : t(std::move(f)) {} Task get() const; const Task &ref() const { return t; } };
struct P { Task t; int n; };
Task g(const Handler &h);
void sink(Task t);
Task no1() { int x = 0; Handler h([&x] { ++x; }); return h.get(); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
Task no2() { int x = 0; Handler h([&x] { ++x; }); return h.t; } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
Task no3() { int x = 0; Handler h([&x] { ++x; }); return g(h); } // expected-error {{'h' holds a callable that uses 'x', and 'g' may keep a copy of it [weavec-safe:escape]}} expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
Task no4() { int x = 0; Handler h([&x] { ++x; }); return h.ref(); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
Task no5() { int x = 0; P h{[&x] { ++x; }, 1}; return h.t; } // expected-error {{the lambda is kept by 't' and captures 'x' by reference [weavec-safe:escape]}}
Task no6() { int x = 0; P h; h.t = [&x] { ++x; }; return h.t; } // expected-error {{the lambda is kept by 'h.t' and captures 'x' by reference [weavec-safe:escape]}} expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
Task no7() { int x = 0; std::vector<Task> h; h.push_back([&x] { ++x; }); return h[0]; } // expected-error {{the lambda is kept by 'h' and captures 'x' by reference [weavec-safe:escape]}} expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
Task no8() { int x = 0; std::vector<Task> h; h.push_back([&x] { ++x; }); Task t = h[0]; return t; } // expected-error {{the lambda is kept by 'h' and captures 'x' by reference [weavec-safe:escape]}} expected-error {{the callable that is returned captures 'x' by reference, and its type does not show it [weavec-safe:escape]}}
Task no9() { int x = 0; std::map<int, Task> h; h[0] = [&x] { ++x; }; Task t = h[0]; return t; } // expected-error {{the lambda is kept by 'h[0]' and captures 'x' by reference [weavec-safe:escape]}} expected-error {{the callable that is returned captures 'x' by reference, and its type does not show it [weavec-safe:escape]}}
void no10(P &p) { int x = 0; p.t = [&x] { ++x; }; } // expected-error {{the lambda is kept by 'p.t' and captures 'x' by reference [weavec-safe:escape]}}
P no11() { int x = 0; P h{[&x] { ++x; }, 1}; return h; } // expected-error {{the lambda is kept by 't' and captures 'x' by reference [weavec-safe:escape]}}
Handler no12() { int x = 0; Handler h([&x] { ++x; }); return h; } // expected-error {{'h' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
std::any no13() { int x = 0; std::any a = &x; return a; } // expected-error {{a borrow of 'x' is stored in what 'any' keeps, which outlives it [weavec-safe:escape]}} expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
class M { std::vector<int> v; Task t; std::any a;
 void no14() { t = [this] { v.clear(); }; } // expected-error {{the lambda is kept by 'this->t' and captures 'this' [weavec-safe:escape]}}
 void no15() { a = &v; } // expected-error {{'this->a' would point into 'v', a part of the same object [weavec-safe:escape]}}
 void no16() { a = &v[0]; } // expected-error {{'this->a' would point into 'v', a part of the same object [weavec-safe:escape]}}
 Task no17() { return [this] { v.clear(); }; } // expected-error {{the callable that is returned captures 'this object' by reference, and its type does not show it [weavec-safe:escape]}}
 Task no18() { Task r = [this] { v.clear(); }; return r; } // expected-error {{the callable that is returned captures 'this object' by reference, and its type does not show it [weavec-safe:escape]}}
 Task no19() { return [&w = v] { w.clear(); }; } // expected-error {{the callable that is returned captures 'v' by reference, and its type does not show it [weavec-safe:escape]}}
 Task no20() { return [w = &v[0]] { *w = 3; }; } // expected-error {{the callable that is returned captures 'v' by reference, and its type does not show it [weavec-safe:escape]}}
 std::any no21() { return &v[0]; } // expected-error {{what is returned may hold a borrow of 'v', and its type 'std::any' does not show it [weavec-safe:escape]}}
};
class Q { Entry e; std::vector<Entry> es; public: explicit Q(Task f) : e{1, std::move(f)} {} Entry entry() const { return e; } };
Entry g2(const Q &q);
Entry no22() { int x = 0; Q q([&x] { ++x; }); return q.entry(); } // expected-error {{'q.entry()' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
Entry no23() { int x = 0; Q q([&x] { ++x; }); auto e = q.entry(); return e; } // expected-error {{'e' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
Entry no24() { int x = 0; Q q([&x] { ++x; }); auto e = g2(q); return e; } // expected-error {{'q' holds a callable that uses 'x', and 'g2' may keep a copy of it [weavec-safe:escape]}} expected-error {{'e' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
Task no25() { int x = 0; Q q([&x] { ++x; }); auto e = g2(q); return e.run; } // expected-error {{'q' holds a callable that uses 'x', and 'g2' may keep a copy of it [weavec-safe:escape]}} expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
Task no26() { int x = 0; Q q([&x] { ++x; }); return q.entry().run; } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
class V { std::string_view n; std::string s; std::vector<std::pair<std::string_view, Task>> ps;
 Task no27() { return [n = n] { (void)n.size(); }; } // expected-error {{the callable that is returned captures 'n' by reference, and its type does not show it [weavec-safe:escape]}}
 Task no28() { return [n = std::string_view(s)] { (void)n.size(); }; } // expected-error {{the callable that is returned captures 's' by reference, and its type does not show it [weavec-safe:escape]}}
 Task no29() { return [n = ps[0].first] { (void)n.size(); }; } // expected-error {{the callable that is returned captures 'ps' by reference, and its type does not show it [weavec-safe:escape]}}
};
void stored1(std::vector<Task> &e) { int x = 0; Task f = [&x] { ++x; }; auto g = [f](std::vector<Task> &e) { e.push_back(f); }; g(e); } // expected-error {{'f' is kept by 'e' and captures 'x' by reference [weavec-safe:escape]}}
void stored2(std::vector<Task> &e) { int x = 0; auto g = [f = Task([&x] { ++x; })](std::vector<Task> &e) { e.push_back(f); }; g(e); } // expected-error {{'f' is kept by 'e' and captures 'x' by reference [weavec-safe:escape]}}
void stored3(std::vector<Entry> &e) { int x = 0; Task f = [&x] { ++x; }; auto g = [f](std::vector<Entry> &e) { e.push_back({1, f}); }; g(e); } // expected-error {{'f' is kept by 'run' and captures 'x' by reference [weavec-safe:escape]}}
void stored4(std::vector<Task> &e) { int x = 0; Task f = [&x] { ++x; }; auto g = [&e, f] { e.push_back(f); }; g(); } // expected-error {{'f' is kept by 'e' and captures 'x' by reference [weavec-safe:escape]}}
void stores5(std::vector<Task> &e, Task f) { auto g = [&e, f] { e.push_back(f); }; g(); }
void stores6(std::vector<Entry> &e, Task f) { auto g = [&e, f] { e.push_back({1, f}); }; g(); }
void stores7(std::vector<Entry> &e, Task f) { auto g = [&e, f = std::move(f)]() mutable { e.push_back({1, std::move(f)}); }; g(); }
void stores8(std::vector<Entry> &e, Task f) { auto g = [&e, &f] { e.push_back({1, std::move(f)}); }; g(); }
void stored9(std::vector<Task> &e) { int x = 0; Task f = [&x] { ++x; }; auto g = [&] { e.push_back(f); }; g(); } // expected-error {{'f' is kept by 'e' and captures 'x' by reference [weavec-safe:escape]}}

// Nor what a reference parameter names, which may borrow its caller's locals,
// inside a class of the program.
struct H { Task t; explicit H(Task f) : t(std::move(f)) {} };
struct Outer { Entry e; int n = 0; };
void lent_no1(std::vector<Entry> &e, const Task &t) { e.push_back({1, t}); } // expected-error {{'e' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
void lent_no2(std::vector<Entry> &e, const Task &t) { Entry x{1, t}; e.push_back(x); } // expected-error {{'e' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
void lent_no3(std::vector<H> &e, const Task &t) { e.push_back(H(t)); } // expected-error {{what 'H' keeps would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}} expected-error {{'e' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
void lent_no4(std::vector<H> &e, const Task &t) { e.emplace_back(t); } // expected-error {{'e' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
void lent_no5(std::vector<Outer> &e, const Task &t) { e.push_back({{1, t}, 2}); } // expected-error {{'e' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
void lent_no6(std::map<int, Entry> &e, const Task &t) { e[1] = Entry{1, t}; } // expected-error {{'e[1]' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
void lent_no7(Entry &e, const Task &t) { e = Entry{1, t}; } // expected-error {{'e' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
void lent_no8(std::map<int, Entry> &e, const Task &t) { e.emplace(1, Entry{1, t}); } // expected-error {{'e' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
void lent_no9(std::vector<Entry> &e, const Task &t) { Task c = t; e.push_back({1, c}); } // expected-error {{'e' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
void lent_no10(std::vector<Entry> &e, const Task &t) { H h(t); e.push_back({1, h.t}); } // expected-error {{'e' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
class C { std::vector<Entry> es; Entry one; std::map<std::string, H> hs; public:
 void lent_no11(const Task &t) { es.push_back({1, t}); } // expected-error {{'this->es' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
 void lent_no12(const Task &t) { one.run = t; } // expected-error {{'this->one.run' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
 void lent_no13(const Task &t) { hs.emplace("x", H(t)); } // expected-error {{what 'H' keeps would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}} expected-error {{'this->hs' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
 void lent_no14(const Task &t) { one = {1, t}; } // expected-error {{'this->one' would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
 void lent_ok1(Task t) { es.push_back({1, t}); one = {1, t}; hs.emplace("x", H(t)); hs.insert_or_assign("x", H(std::move(t))); }
 void lent_ok2(const Entry &t) { es.push_back(t); es.push_back({2, t.run}); one = t; }
};
int lent_ok3(const Task &t) { Entry x{1, t}; std::vector<Entry> v; v.push_back(x); v.push_back({1, t}); H h(t); std::vector<H> w; w.push_back(h); return int(v.size()); }
struct D { Entry e; std::vector<Entry> v; explicit D(const Task &t); };
struct No15 { Entry lent_no15; explicit No15(const Task &lent_no15) : lent_no15{1, lent_no15} {} }; // expected-error {{'lent_no15' would keep 'lent_no15', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct Ok4 { Entry e; explicit Ok4(Task t) : e{1, t} {} };
void lent_ok5(std::vector<Entry> &e, Task t) { Entry x{1, t}; e.push_back(x); Task c = t; e.push_back({1, c}); }
void takes(Entry e);
void lent_no16(const Task &t) { takes({1, t}); } // expected-error {{what 'takes' keeps would keep 't', which may hold borrows of its caller's locals [weavec-safe:escape]}}
void lent_ok6(Task t) { takes({1, t}); }
