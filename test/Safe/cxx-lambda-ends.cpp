// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 184: a call of a lambda ends the borrows that its body
// ends, no more: one that adds a node to a list ends no reference to another.
#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>
#include <weavec.h>

namespace n {
struct N { int v = 0; N *next = nullptr; std::vector<N *> kids; };
int a1() { std::vector<std::unique_ptr<N>> all; auto make = [&](int v) { all.push_back(std::make_unique<N>()); all.back()->v = v; return all.back().get(); }; N *a = make(1); N *b = make(2); a->next = b; return a->next->v; }
int a2() { std::vector<std::unique_ptr<N>> all; auto make = [&](int v) -> N & { all.push_back(std::make_unique<N>()); all.back()->v = v; return *all.back(); }; N &a = make(1); N &b = make(2); a.next = &b; return a.next->v; }
int a3() { std::deque<N> all; auto make = [&](int v) { all.push_back(N{v}); return &all.back(); }; N *a = make(1); N *b = make(2); a->next = b; return a->next->v; }
int a4() { std::map<int, N> all; auto get = [&](int v) -> N & { return all[v]; }; N &a = get(1); N &b = get(2); a.next = &b; return a.v; }
int a5() { std::deque<N> all; auto make = [&](int v) -> N & { return all.emplace_back(N{v}); }; N &root = make(1); for (int i = 0; i < 3; ++i) root.kids.push_back(&make(i)); return int(root.kids.size()); }
int a6() { std::map<std::string, int> ids; auto id = [&](const std::string &s) { return ids.try_emplace(s, int(ids.size())).first->second; }; int &first = ids["x"]; id("y"); return first; }
int a7() { std::map<std::string, int> ids; auto id = [&](const std::string &s) -> int & { return ids.try_emplace(s, int(ids.size())).first->second; }; int &a = id("x"); int &b = id("y"); return a + b; }
int b1() { std::vector<N> all; auto make = [&](int v) { all.push_back(N{v}); return &all.back(); }; N *a = make(1); N *b = make(2); a->next = b; return a->next->v; } // expected-error {{'a' was taken from 'all' before the call of 'make', which changes 'all' [weavec-safe:stale-borrow]}}
int b2() { std::vector<std::unique_ptr<N>> all; auto drop = [&] { all.pop_back(); }; all.push_back(std::make_unique<N>()); N *a = all.back().get(); drop(); return a->v; } // expected-error {{'a' was taken from 'all' before the call of 'drop', which changes 'all' [weavec-safe:stale-borrow]}}
int b3() { std::map<int, N> all; auto drop = [&] { all.erase(1); }; N &a = all[1]; drop(); return a.v; } // expected-error {{'a' was taken from 'all' before the call of 'drop', which changes 'all' [weavec-safe:stale-borrow]}}
int b4() { std::deque<N> all; auto it = all.begin(); auto add = [&] { all.push_back(N{}); }; add(); return it->v; } // expected-error {{'it' was taken from 'all' before the call of 'add', which changes 'all' [weavec-safe:stale-borrow]}}
int b5() { std::map<int, std::string> all; const char *a = all[1].c_str(); auto add = [&] { all[1] += "x"; }; add(); return *a; } // expected-error {{'a' was taken from 'all' before the call of 'add', which changes 'all' [weavec-safe:stale-borrow]}}
int b6() { std::vector<std::unique_ptr<N>> all; std::unique_ptr<N> &a = all.emplace_back(); auto add = [&] { all.push_back(nullptr); }; add(); return a ? 1 : 0; } // expected-error {{'a' was taken from 'all' before the call of 'add', which changes 'all' [weavec-safe:stale-borrow]}}
struct G { std::vector<std::unique_ptr<N>> all; N *make(int v) { all.push_back(std::make_unique<N>()); all.back()->v = v; return all.back().get(); } };
int c1() { G g; N *a = g.make(1); N *b = g.make(2); a->next = b; return a->next->v; }
}

namespace n2 {
struct N { int v = 0; N *next = nullptr; std::vector<N *> kids; std::string s; };
void ch(std::vector<int> &v); void chd(std::deque<N> &v);
int a1() { std::deque<N> all; auto f = [&] { auto &r = all; r.clear(); }; N &a = all.emplace_back(); f(); return a.v; } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
int a2() { std::deque<N> all; auto f = [&] { auto *r = &all; r->clear(); }; N &a = all.emplace_back(); f(); return a.v; } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
int a3() { std::deque<N> all; auto f = [&] { chd(all); }; N &a = all.emplace_back(); f(); return a.v; } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
int a4() { std::deque<N> all; auto f = [&] { auto g = [&] { all.pop_back(); }; g(); }; N &a = all.emplace_back(); f(); return a.v; } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
int a5() { std::deque<N> all; auto g = [&] { all.pop_back(); }; auto f = [&] { g(); }; N &a = all.emplace_back(); f(); return a.v; } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
int a6() { std::deque<N> all; auto f = [&](bool b) { if (b) all.push_back({}); else all.clear(); }; N &a = all.emplace_back(); f(true); return a.v; } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
int a7() { std::deque<N> all; std::function<void()> f = [&] { all.clear(); }; N &a = all.emplace_back(); f(); return a.v; } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
int a8() { std::deque<N> all; auto f = [&] { std::deque<N> t = std::move(all); }; N &a = all.emplace_back(); f(); return a.v; } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
int a9() { std::deque<N> all; auto f = [&] { std::erase_if(all, [](const N &n) { return n.v == 0; }); }; N &a = all.emplace_back(); f(); return a.v; } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
int b1() { std::deque<N> all, two; auto f = [&] { std::swap(all, two); two.clear(); }; N &a = all.emplace_back(); f(); return a.v; } // expected-error {{'two' holds a borrow of what 'all' owns, and 'all' leads to it, and the lambda that is called may change it [weavec-safe:call-alias]}}
int b2() { std::deque<N> all; auto f = [&](auto x) { if (x) all.resize(0); }; N &a = all.emplace_back(); f(1); return a.v; } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
int b3() { std::map<int, std::vector<int>> all; auto f = [&](int k) { all[k].push_back(k); }; int &a = all[1].emplace_back(); f(1); return a; } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
int b4() { std::map<int, std::vector<int>> all; auto f = [&](int k) { all[k]; }; int &a = all[1].emplace_back(); f(2); return a; }
int b5() { std::vector<std::unique_ptr<N>> all; auto f = [&] { all[0] = std::make_unique<N>(); }; N *a = all.emplace_back(std::make_unique<N>()).get(); f(); return a->v; } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
int b6() { std::vector<std::unique_ptr<N>> all; auto f = [&] { std::ranges::sort(all); }; N *a = all.emplace_back(std::make_unique<N>()).get(); f(); return a->v; }
std::size_t b7() { std::deque<N> all; auto f = [&] { all.front().s += "x"; }; std::string_view a = all.emplace_back().s; f(); return a.size(); } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
std::size_t b8() { std::deque<N> all; auto f = [&] { for (N &n : all) n.s.clear(); }; std::string_view a = all.emplace_back().s; f(); return a.size(); } // expected-error {{'a' was taken from 'all' before the call of 'f', which changes 'all' [weavec-safe:stale-borrow]}}
std::size_t b9() { std::deque<N> all; auto f = [&] { all.push_back({}); }; std::string_view a = all.emplace_back().s; f(); return a.size(); }
struct P { std::vector<int> v; std::deque<int> d; };
int c1() { P p; auto f = [&] { p.v.push_back(1); }; int &a = p.v.emplace_back(1); f(); return a; } // expected-error {{'a' was taken from 'p.v' before the call of 'f', which changes 'p.v' [weavec-safe:stale-borrow]}}
int c2() { P p; auto f = [&] { p.d.push_back(1); }; int &a = p.d.emplace_back(1); f(); return a; }
int c3() { P p; auto f = [&] { p = P{}; }; int &a = p.d.emplace_back(1); f(); return a; } // expected-error {{'a' was taken from 'p' before the call of 'f', which changes 'p' [weavec-safe:stale-borrow]}}
int c4(P &p) { auto f = [&] { p.v.clear(); }; int &a = p.v.emplace_back(1); f(); return a; } // expected-error {{'a' was taken from 'p.v' before the call of 'f', which changes 'p.v' [weavec-safe:stale-borrow]}}
int c5(P &p) { auto f = [&] { p.d.push_back(1); }; int &a = p.d.emplace_back(1); f(); return a; }
int c6() { std::vector<int> v{1}; auto &r = v; auto f = [&] { r.push_back(1); }; int &a = v[0]; f(); return a; } // expected-error {{'a' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int c7() { std::vector<int> v{1}; auto f = [&r = v] { r.push_back(1); }; int &a = v[0]; f(); return a; } // expected-error {{'a' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int c8() { std::vector<int> v{1}; auto f = [p = &v] { p->push_back(1); }; int &a = v[0]; f(); return a; } // expected-error {{'a' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
struct M {
  std::deque<N> all; std::vector<int> v; std::vector<std::unique_ptr<N>> own; std::string s; std::map<int, int> m;
  int d1() { auto make = [this](int k) -> N & { all.push_back(N{k}); return all.back(); }; N &a = make(1); N &b = make(2); a.next = &b; return a.v; }
  int d2() { auto make = [this](int k) { own.push_back(std::make_unique<N>()); own.back()->v = k; return own.back().get(); }; N *a = make(1); N *b = make(2); a->next = b; return a->v; }
  int d3() { auto id = [&](int k) -> int & { return m[k]; }; int &a = id(1); int &b = id(2); return a + b; }
  int d4() { auto drop = [this] { all.pop_back(); }; N &a = all.emplace_back(); drop(); return a.v; } // expected-error {{'a' was taken from 'all' before the call of 'drop', which changes 'all' [weavec-safe:stale-borrow]}}
  int d5() { auto add = [this] { v.push_back(1); }; int &a = v.emplace_back(1); add(); return a; } // expected-error {{'a' was taken from 'v' before the call of 'add', which changes 'v' [weavec-safe:stale-borrow]}}
  int d6() { auto add = [&] { add1(); }; int &a = v.emplace_back(1); add(); return a; } // expected-error {{'a' was taken from 'v' before the call of 'add', which changes 'v' [weavec-safe:stale-borrow]}}
  void add1() { v.push_back(3); }
  int d7() { auto add = [&] { clr(); }; N &a = all.emplace_back(); add(); return a.v; } // expected-error {{'a' was taken from 'this object' before the call of 'add', which changes 'this object' [weavec-safe:stale-borrow]}}
  void clr();
  int d8() { auto add = [&] { v.push_back(1); }; N &a = all.emplace_back(); add(); return a.v; }
  std::size_t d9() { auto add = [&] { s += "x"; all.push_back({}); }; std::string_view a = s; add(); return a.size(); } // expected-error {{'a' was taken from 's' before the call of 'add', which changes 's' [weavec-safe:stale-borrow]}}
};
int e1() { std::vector<int> v{1, 2}; auto at = [&](std::size_t i) -> int & { return v[i]; }; int &a = at(0); v.push_back(1); return a; } // expected-error {{'a' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int e2() { std::vector<int> v{1, 2}, w{3}; auto at = [&](bool b) -> int & { return b ? v[0] : w[0]; }; int &a = at(false); v.push_back(1); return a; } // expected-error {{'a' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int e3() { std::vector<int> v{1, 2}, w{3}; auto at = [&](std::vector<int> &x) -> int & { return x[v.size()]; }; int &a = at(w); w.push_back(1); return a; } // expected-error {{'a' points into 'w', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int e4() { std::vector<int> v{1, 2}, w{3}; auto at = [&] { return v.data(); }; int *a = at(); w.push_back(1); return *a; }
std::size_t e5() { std::string s = "a", t = "b"; auto pick = [&](bool b) -> std::string_view { return b ? s : t; }; auto a = pick(true); t += "x"; return a.size(); } // expected-error {{'a' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
std::size_t e6() { std::string s = "a", t = "b"; auto pick = [&] { return std::string_view(s); }; auto a = pick(); t += "x"; return a.size(); }
std::size_t e7() { std::string s = "a"; auto pick = [&] { return std::string_view(s); }; auto a = pick(); s += "x"; return a.size(); } // expected-error {{'a' points into 's', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
N *e8(std::vector<std::unique_ptr<N>> &o) { std::vector<std::unique_ptr<N>> all; auto make = [&] { all.push_back(std::make_unique<N>()); return all.back().get(); }; N *a = make(); std::swap(all, o); return a; } // expected-error {{'a' was taken from 'all' before the call to 'swap', which may change what 'all' owns [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 'all', which does not outlive the function [weavec-safe:escape]}}
}

namespace n3 {
struct N { int v = 0; N *next = nullptr; std::string s; };
struct G { std::vector<std::unique_ptr<N>> all; std::deque<N> dq; std::vector<N> flat; N *make(int v) { all.push_back(std::make_unique<N>()); return all.back().get(); } N *fl() { return &flat.emplace_back(); } void clr() { all.clear(); } };
int a2(G &g) { auto add = [&](N &p, int v) { p.next = g.make(v); }; N *t = g.make(1); add(*t, 2); return t->v; }
int a3(G &g) { auto add = [&](N &p) { p.next = &g.dq.emplace_back(); }; N &t = g.dq.emplace_back(); add(t); return t.v; }
int a4() { std::map<int, N> m; auto add = [&](N &p, int k) { p.next = &m[k]; }; N &t = m[1]; add(t, 2); return t.v; }
int b1(G &g) { auto add = [&](N *p) { p->next = g.fl(); }; N *t = g.fl(); add(t); return 1; } // expected-error {{'add' may change 'g.flat', which is passed with it [weavec-safe:call-alias]}}
int b2(G &g) { auto add = [&](N *p) { g.clr(); p->v = 1; }; N *t = g.make(1); add(t); return 1; } // expected-error {{'add' may change 'g.all', which is passed with it [weavec-safe:call-alias]}}
int b3() { std::vector<int> v{1}; auto f = [&](std::vector<int> &x) { int &a = x[0]; v.push_back(1); a = 1; }; f(v); return v[0]; } // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}}
int b4() { std::deque<int> v{1}; auto f = [&](std::deque<int> &x) { auto a = x.begin(); v.push_back(1); return *a; }; return f(v); } // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}}
int b5() { std::deque<int> v{1}; auto f = [&](std::deque<int>::iterator a) { v.push_back(1); return *a; }; return f(v.begin()); } // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}}
int b6() { std::vector<std::unique_ptr<N>> v; v.push_back(std::make_unique<N>()); auto f = [&](std::unique_ptr<N> &p) { v.push_back(nullptr); return p->v; }; return f(v[0]); } // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}}
int b7() { std::vector<std::unique_ptr<N>> v; v.push_back(std::make_unique<N>()); auto f = [&](N *p) { v.push_back(nullptr); v[0].reset(); return p->v; }; return f(v[0].get()); } // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}}
std::size_t b8() { std::deque<N> v(1); auto f = [&](std::string_view p) { v[0].s += "x"; return p.size(); }; return f(v[0].s); } // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}}
int b9() { std::deque<N> v(1); auto f = [&](N &p) { std::string_view s = p.s; v[0].s += "x"; return int(s.size()); }; return f(v[0]); } // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}}
int c1() { std::deque<std::vector<int>> v(1); auto f = [&](std::vector<int> &p) { int &a = p.emplace_back(1); v[0].push_back(2); return a; }; return f(v[0]); } // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}}
int c2() { std::vector<std::unique_ptr<N>> v; v.push_back(std::make_unique<N>()); auto f = [&](auto &p) { v.push_back(nullptr); return p.v; }; return f(*v[0]); }
struct V { std::span<std::string> s; };
struct W { std::string &r; };
struct X { std::string *p; };
char d1() { std::vector<std::string> t{"a"}; V v{t}; char &c = t[0][0]; auto f = [&] { v.s[0].clear(); }; f(); return c; } // expected-error {{'c' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
char d2() { std::vector<std::string> t{"a"}; std::deque<V> v{{t}}; char &c = t[0][0]; auto f = [&] { v[0].s[0].clear(); }; f(); return c; } // expected-error {{'c' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
char d3() { std::string t{"a"}; std::deque<W> v{{t}}; char &c = t[0]; auto f = [&] { v[0].r.clear(); }; f(); return c; } // expected-error {{'c' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
char d4() { std::string t{"a"}; W v{t}; char &c = t[0]; auto f = [&] { v.r.clear(); }; f(); return c; } // expected-error {{'c' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
char d5() { std::string t{"a"}; std::deque<std::reference_wrapper<std::string>> v{t}; char &c = t[0]; auto f = [&] { v[0].get().clear(); }; f(); return c; } // expected-error {{'c' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
char d6() { std::string t{"a"}; std::deque<X> v{{&t}}; char &c = t[0]; auto f = [&] { v[0].p->clear(); }; f(); return c; } // expected-error {{'v[0].p' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
char d7() { std::string t{"a"}; X v{&t}; char &c = t[0]; auto f = [&] { *v.p += "y"; }; f(); return c; } // expected-error {{'*v.p' is reached through a pointer kept in memory, and 'operator+=' may change what it owns [weavec-safe:owner-path]}}
int e1() { std::vector<int> v{1}, w{2}; auto f = [&](std::vector<int> &x) -> int & { return x[w.size()]; }; int &a = f(v); v.clear(); return a; } // expected-error {{'a' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int e2() { std::vector<int> v{1}, w{2}; auto f = [&](std::vector<int> &x) -> int & { return x[w.size()]; }; int &a = f(v); w.clear(); return a; }
int e3() { std::vector<int> v{1}, w{2}; auto f = [&](int &x, bool b) -> int & { return b ? x : w[0]; }; int &a = f(v[0], true); w.clear(); return a; } // expected-error {{'a' points into 'w', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int e4() { std::vector<int> v{1}, w{2}; auto f = [&](int *x, bool b) { return b ? x : &w[0]; }; int *a = f(&v[0], true); v.clear(); return *a; } // expected-error {{'a' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
std::size_t e5() { std::string s = "a"; auto f = [&](std::string_view x) { return x.substr(1); }; auto a = f(s); s.clear(); return a.size(); } // expected-error {{'a' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
std::size_t e6() { auto f = [&](const std::string &x) { return std::string_view(x); }; auto a = f(std::string("a")); return a.size(); } // expected-error {{'a' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
int e7() { std::vector<int> v{1}; auto f = [&](auto &x) -> auto & { return x[0]; }; int &a = f(v); v.clear(); return a; } // expected-error {{'a' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
N *e8(std::vector<std::unique_ptr<N>> &o) { auto f = [&](std::unique_ptr<N> &x) { return x.get(); }; N *a = f(o[0]); o.clear(); a->v = 1; return nullptr; } // expected-error {{'a' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int e9() { std::vector<int> v{1}; int k = 0; auto f = [&](std::vector<int> x) -> int & { k += x[0]; return k; }; int &a = f(v); v.clear(); return a; }
int f1() { std::vector<int> v{1}; auto f = [&](std::vector<int> x) -> int & { return x[0]; }; int &a = f(v); return a; } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
int f2() { std::vector<std::vector<int>> v(1); auto f = [&](std::vector<std::vector<int>> &x) -> std::vector<int> & { return x[0]; }; int &a = f(v).emplace_back(1); v[0].clear(); return a; } // expected-error {{'a' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}

namespace n4 {
struct N { int v = 0; std::string s; std::vector<int> d; };
using Var = std::variant<std::string, std::vector<int>>;
struct H { Var v; std::optional<N> o; std::unique_ptr<N> u; };
char a1() { H h; h.v = std::string("a"); char &c = std::get<0>(h.v)[0]; auto f = [&] { h.v = std::vector<int>{1}; }; f(); return c; } // expected-error {{'c' was taken from 'h.v' before the call of 'f', which changes 'h.v' [weavec-safe:stale-borrow]}}
int a2() { H h; h.o.emplace(); int &c = h.o->v; auto f = [&] { h.o.reset(); }; f(); return c; } // expected-error {{'c' was taken from 'h.o' before the call of 'f', which changes 'h.o' [weavec-safe:stale-borrow]}}
int a3() { H h; h.u = std::make_unique<N>(); int &c = h.u->v; auto f = [&] { h.u = nullptr; }; f(); return c; } // expected-error {{'c' was taken from 'h.u' before the call of 'f', which changes 'h.u' [weavec-safe:stale-borrow]}}
int a4() { H h; h.u = std::make_unique<N>(); h.u->d = {1}; int &c = h.u->d[0]; auto f = [&] { h.u->d.push_back(1); }; f(); return c; } // expected-error {{'c' was taken from 'h.u' before the call of 'f', which changes 'h.u' [weavec-safe:stale-borrow]}}
int a5() { H h; h.u = std::make_unique<N>(); int &c = h.u->v; auto f = [&] { h.u->d.push_back(1); }; f(); return c; }
int a6() { H h; h.u = std::make_unique<N>(); int &c = h.u->v; auto f = [&] { auto t = std::move(h.u); }; f(); return c; } // expected-error {{'c' was taken from 'h.u' before the call of 'f', which changes 'h.u' [weavec-safe:stale-borrow]}}
int a7() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&] { std::sort(v.begin(), v.end()); }; f(); return c; }
int a8() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&] { v.erase(std::remove(v.begin(), v.end(), 3), v.end()); }; f(); return c; } // expected-error {{'c' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int a9() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&] { auto &w = v; auto g = [&w] { w.clear(); }; g(); }; f(); return c; } // expected-error {{'c' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int b1() { std::vector<int> v{3, 1}; int &c = v[0]; std::function<void(int)> f = [&](int n) { if (n) f(n - 1); else v.clear(); }; f(3); return c; } // expected-error {{'c' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int b2() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&](auto &self, int n) -> void { if (n) self(self, n - 1); else v.clear(); }; f(f, 3); return c; } // expected-error {{'c' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int b3() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&](auto &self, int n) -> void { if (n) self(self, n - 1); else v[0] = 1; }; f(f, 3); return c; }
void ext(const std::function<void()> &f);
int b4() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&] { v.clear(); }; ext(f); return c; } // expected-error {{'c' was taken from 'v' before the call to 'ext', which may call 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int b5() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&] { v.clear(); }; auto g = f; g(); return c; } // expected-error {{'c' was taken from 'v' before the call of 'g', which changes 'v' [weavec-safe:stale-borrow]}}
int b6() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&] { v.clear(); }; auto g = [&] { f(); }; std::invoke(g); return c; } // expected-error {{'c' was taken from 'v' before the call to 'invoke', which may call 'g', which changes 'v' [weavec-safe:stale-borrow]}}
int b7() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&v = v] { v.clear(); }; f(); return c; } // expected-error {{'c' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int b8() { std::vector<std::vector<int>> v(2); int &c = v[0].emplace_back(1); auto f = [&](std::vector<int> &r) { r.clear(); }; f(v[0]); return c; } // expected-error {{'c' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
int b9() { std::vector<std::vector<int>> v(2); auto f = [&](std::vector<int> &r) { for (auto &x : v) x.clear(); return r.size(); }; int &c = v[0].emplace_back(1); f(v[0]); return c; } // expected-error {{'f' may change 'v', which is passed with it [weavec-safe:call-alias]}} // expected-error {{'c' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int c1() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&] { throw 1; v.clear(); }; try { f(); } catch (int) { } return c; }
int c2() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&] { v.clear(); throw 1; }; try { f(); } catch (int) { } return c; } // expected-error {{'c' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int c3() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&] { try { v.clear(); throw 1; } catch (int) { } }; f(); return c; } // expected-error {{'c' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int c4(std::vector<int> &v) { int &c = v[0]; auto f = [&] { std::vector<int> w; v.swap(w); }; f(); return c; } // expected-error {{'c' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int c5(std::vector<int> &v) { int &c = v[0]; auto f = [&] { std::span<int> s(v); s[0] = 1; }; f(); return c; }
int c6(std::set<int> &v) { const int &c = *v.begin(); auto f = [&] { for (auto it = v.begin(); it != v.end();) it = v.erase(it); }; f(); return c; } // expected-error {{'c' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
struct T { std::vector<int> d; T &operator+=(int x) { d.push_back(x); return *this; } void operator()(int x) { d.push_back(x); } };
int c7() { T t; t += 1; int &c = t.d[0]; auto f = [&] { t += 1; }; f(); return c; } // expected-error {{'c' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
int c8() { T t; t += 1; int &c = t.d[0]; auto f = [&] { t(1); }; f(); return c; } // expected-error {{'c' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
int c9() { T t; t += 1; int &c = t.d[0]; t(1); return c; } // expected-error {{'c' points into 't.d', which 'operator()' may have changed [weavec-safe:stale-borrow]}}
int d1() { std::vector<int> v{3, 1}; int &c = v[0]; if (auto f = [&] { v.clear(); return true; }; f()) return c; return 0; } // expected-error {{'c' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int d2() { static std::vector<int> v{3, 1}; int &c = v[0]; auto f = [] { v.clear(); }; f(); return c; } // expected-error {{'c' points into the global 'v', which the call to 'operator()' may change [weavec-safe:stale-borrow]}} // expected-error {{every thread can reach the global 'v', and 'std::vector<int>' is not safe to share [weavec-safe:thread-share]}}
int d3() { std::vector<int> v{3, 1}; int &c = v[0]; [&] { v.clear(); }(); return c; } // expected-error {{'c' was taken from 'v' before the call of the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
int d4() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&]<class... A>(A... a) { (v.push_back(a), ...); }; f(1, 2); return c; } // expected-error {{'c' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
int d5() { std::vector<int> v{3, 1}; int &c = v[0]; auto f = [&]<class... A>(A... a) { (v.push_back(a), ...); }; f(); return c; }
}

namespace rf {
char a1() { std::string s = "ab"; const char *p = s.c_str(); auto refill = [&] { s.append("x"); p = s.c_str(); }; refill(); char c = *p; refill(); return char(c + *p); }
char a2() { std::string s = "ab"; std::string_view p = s; auto refill = [&] { s.append("x"); p = s; }; refill(); char c = p[0]; refill(); return char(c + p[0]); }
char a3() { std::string s = "ab"; const char *p = s.c_str(); auto refill = [&] { s.append("x"); p = s.c_str(); }; char c = *p; refill(); return char(c + *p); }
char b1() { std::string s = "ab"; const char *p = s.c_str(); auto refill = [&] { p = s.c_str(); s.append("x"); }; refill(); return *p; } // expected-error {{'p' was taken from 's' before the call of 'refill', which changes 's' [weavec-safe:stale-borrow]}}
char b2(bool b) { std::string s = "ab"; const char *p = s.c_str(); auto refill = [&] { s.append("x"); if (b) p = s.c_str(); }; refill(); return *p; } // expected-error {{'p' was taken from 's' before the call of 'refill', which changes 's' [weavec-safe:stale-borrow]}}
char b3(bool b) { std::string s = "ab"; const char *p = s.c_str(); auto refill = [&] { s.append("x"); if (b) return; p = s.c_str(); }; refill(); return *p; } // expected-error {{'p' was taken from 's' before the call of 'refill', which changes 's' [weavec-safe:stale-borrow]}}
char b4() { std::string s = "ab", t = "c"; const char *p = s.c_str(), *q = t.c_str(); auto refill = [&] { s.append("x"); t.append("x"); p = s.c_str(); }; refill(); return char(*p + *q); } // expected-error {{'q' was taken from 't' before the call of 'refill', which changes 't' [weavec-safe:stale-borrow]}}
char b5() { std::string s = "ab"; const char *p = s.c_str(); auto refill = [&] { s.append("x"); p = s.c_str(); }; refill(); s += "y"; return *p; } // expected-error {{'p' points into 's', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
char b6() { std::string s = "ab"; const char *p = s.c_str(); auto refill = [&] { s.append("x"); p = s.c_str(); }; auto two = [&] { refill(); s += "y"; }; two(); return *p; } // expected-error {{'p' was taken from 's' before the call of 'two', which changes 's' [weavec-safe:stale-borrow]}}
char b7() { std::string s = "ab"; const char *p = s.c_str(); auto refill = [&](auto &t) { s.append("x"); p = s.c_str(); t += "x"; }; refill(s); return *p; } // expected-error {{'refill' may change 's', which is passed with it [weavec-safe:call-alias]}} // expected-error {{'p' was taken from 's' before the call to 'operator()', which may change what 's' owns [weavec-safe:stale-borrow]}}
char b8() { std::string s = "ab"; const char *p = s.c_str(); auto refill = [&](std::string &t) { s.append("x"); p = t.c_str(); }; std::string u; refill(u); u += "x"; return *p; } // expected-error {{'p' points into 'u', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
}

namespace w {
struct D { std::vector<std::string> targets, inputs; };
D p1(std::string_view text) {
  D result; std::vector<std::string> *list = &result.targets; std::string word;
  const auto fin = [&] { if (!word.empty()) list->push_back(std::move(word)); word.clear(); };
  for (char c : text) { if (c == ' ') { fin(); } else if (c == ':') { fin(); list = &result.inputs; } else word += c; }
  fin();
  return result;
}
D p2(std::string_view text) {
  D result; std::vector<std::string> *list = &result.targets; std::string word;
  const auto fin = [&] { list->push_back(std::move(word)); word.clear(); };
  fin(); list = &result.inputs; fin();
  return result;
}
D p3(std::string_view text) {
  D result; std::vector<std::string> *list = &result.targets; std::string word;
  const auto fin = [&] { list->push_back(word); word.clear(); };
  fin(); list = &result.inputs; fin();
  return result;
}
D p4(std::string_view text) {
  D result; std::string word;
  const auto fin = [&] { result.inputs.push_back(std::move(word)); word.clear(); };
  fin(); fin();
  return result;
}
D p5(std::string_view text) {
  D result; std::string word;  std::vector<std::string> *list = &result.targets;
  const auto fin = [&] { list->push_back("a"); word.clear(); };
  fin(); fin();
  return result;
}
D p6(std::string_view text) {
  D result; std::string word;  std::vector<std::string> *list = &result.targets;
  const auto fin = [&] { list->push_back("a"); word = "b"; };
  fin(); fin();
  return result;
}
char p7() { std::string word = "aa"; const std::string *p = &word; std::vector<std::string> all; const auto fin = [&] { all.push_back(std::move(word)); }; fin(); return p->empty() ? 'a' : 'b'; }
char p8() { std::string word = "aa"; const char *p = word.data(); std::vector<std::string> all; const auto fin = [&] { all.push_back(std::move(word)); }; fin(); return *p; } // expected-error {{'p' was taken from 'word' before the call of 'fin', which changes 'word' [weavec-safe:stale-borrow]}}
struct F { std::string word; std::vector<std::string> all; void fin() { all.push_back(std::move(word)); word.clear(); } };
char p9() { F f; const std::string *p = &f.word; f.fin(); return p->empty() ? 'a' : 'b'; }
char pa() { F f; const char *p = f.word.data(); f.fin(); return *p; } // expected-error {{'p' points into 'f.word', which 'fin' may have changed [weavec-safe:stale-borrow]}}
char pb() { F f; f.all.push_back("x"); const std::string *p = &f.all[0]; f.fin(); return p->empty() ? 'a' : 'b'; } // expected-error {{'p' points into 'f.all', which 'fin' may have changed [weavec-safe:stale-borrow]}}
}
