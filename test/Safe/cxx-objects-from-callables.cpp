// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 241: an object that the callables which a call was given
// make holds what they put into it.
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>

namespace n1 {
using F = std::function<void()>;
struct Node { virtual ~Node() = default; virtual void run() = 0; };
struct Leaf : Node { explicit Leaf(F f) : f_(std::move(f)) {} void run() override { f_(); } F f_; };
using Ptr = std::unique_ptr<Node>;
struct C1 { Ptr m; C1() = default; explicit C1(F f) : m(std::make_unique<Leaf>(std::move(f))) {} };
struct C2 { Ptr m; C2() = default; template <class Fn> explicit C2(Fn f) : m(std::make_unique<Leaf>(std::move(f))) {} };
struct C3 { Ptr m; C3() = default; explicit C3(F f); };
C1 a1() { int n = 0; return C1([&n] { ++n; }); } // expected-error {{'C1([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
C2 a2() { int n = 0; return C2([&n] { ++n; }); } // expected-error {{'C2([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
C3 a3() { int n = 0; return C3([&n] { ++n; }); } // expected-error {{'C3([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
std::unique_ptr<C1> b1() { int n = 0; return std::make_unique<C1>([&n] { ++n; }); } // expected-error {{'std::make_unique<C1>([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
std::unique_ptr<C2> b2() { int n = 0; return std::make_unique<C2>([&n] { ++n; }); } // expected-error {{'std::make_unique<C2>([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
std::unique_ptr<C3> b3() { int n = 0; return std::make_unique<C3>([&n] { ++n; }); } // expected-error {{'std::make_unique<C3>([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
void c1(std::vector<C1> &v) { int n = 0; v.emplace_back([&n] { ++n; }); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void c2(std::vector<C2> &v) { int n = 0; v.emplace_back([&n] { ++n; }); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void c3(std::vector<C3> &v) { int n = 0; v.emplace_back([&n] { ++n; }); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void d1(std::vector<C1> &v) { int n = 0; v.push_back(C1([&n] { ++n; })); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void d2(std::vector<C2> &v) { int n = 0; v.push_back(C2([&n] { ++n; })); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void d3(std::vector<C3> &v) { int n = 0; v.push_back(C3([&n] { ++n; })); } // expected-error {{a borrow of 'n' is stored in 'v', which outlives it [weavec-safe:escape]}}
void e1() { C1 m; { int n = 0; m = C1([&n] { ++n; }); } m.m->run(); } // expected-error {{'m' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void e2() { C2 m; { int n = 0; m = C2([&n] { ++n; }); } m.m->run(); } // expected-error {{'m' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void e3() { C3 m; { int n = 0; m = C3([&n] { ++n; }); } m.m->run(); } // expected-error {{'m' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void f1() { int n = 0; C1 m([&n] { ++n; }); m.m->run(); C2 k([&n] { ++n; }); k.m->run(); C3 l([&n] { ++n; }); l.m->run(); }
} // namespace n1
namespace n2 {
using F = std::function<void()>;
struct Node { virtual ~Node() = default; virtual void run() = 0; };
struct Num : Node { explicit Num(int v) : v_(v) {} void run() override { ++v_; } int v_; };
struct Leaf : Node { explicit Leaf(F f) : f_(std::move(f)) {} void run() override { f_(); } F f_; };
using Ptr = std::unique_ptr<Node>;
template <class Fn> Ptr count(int n, Fn f) { int r = 0; for (int i = 0; i < n; ++i) r += f(i) ? 1 : 0; return std::make_unique<Num>(r); }
template <class Fn> Ptr countr(int n, Fn &&f) { int r = 0; for (int i = 0; i < n; ++i) r += f(i) ? 1 : 0; return std::make_unique<Num>(r); }
Ptr counte(int n, const std::function<bool(int)> &f) { int r = 0; for (int i = 0; i < n; ++i) r += f(i) ? 1 : 0; return std::make_unique<Num>(r); }
template <class Fn> Ptr take(std::vector<Ptr> &v, Fn f) {
  auto it = std::find_if(v.begin(), v.end(), [&](const Ptr &p) { return f(*p); });
  if (it == v.end()) return nullptr;
  Ptr out = std::move(*it); v.erase(it); return out;
}
Ptr a1(int k) { int n = 0; return count(k, [&n](int i) { n += i; return n > 3; }); }
Ptr a2(int k) { int n = 0; return countr(k, [&n](int i) { n += i; return n > 3; }); }
Ptr a3(int k) { int n = 0; return counte(k, [&n](int i) { n += i; return n > 3; }); }
Ptr a4(std::vector<Ptr> &v) { int n = 0; return take(v, [&n](const Node &) { return ++n > 3; }); }
Ptr a5(std::vector<Ptr> &v) { int n = 0; Ptr p = take(v, [&n](const Node &) { return ++n > 3; }); if (p) p->run(); return p; }
struct Tree { Ptr left, right; int k = 0; };
template <class Fn> std::unique_ptr<Tree> build(int depth, Fn gen) {
  if (depth == 0) return nullptr;
  auto t = std::make_unique<Tree>(); t->k = gen(); t->left = std::make_unique<Num>(gen()); return t;
}
std::unique_ptr<Tree> b1() { int n = 0; return build(3, [&n] { return ++n; }); }
template <class Fn> std::unique_ptr<Tree> grow(Fn f) { auto t = std::make_unique<Tree>(); t->left = std::make_unique<Leaf>(f); return t; }
std::unique_ptr<Tree> b2() { int n = 0; return grow([&n] { ++n; }); } // expected-error {{'grow([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
template <class Fn> Tree grow2(Fn f) { Tree t; t.right = std::make_unique<Leaf>(f); return t; }
Tree b3() { int n = 0; return grow2([&n] { ++n; }); } // expected-error {{'grow2([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
template <class Fn> std::vector<Ptr> many(int k, Fn f) { std::vector<Ptr> v; for (int i = 0; i < k; ++i) v.push_back(f(i)); return v; }
std::vector<Ptr> c1() { int n = 0; return many(3, [&n](int i) -> Ptr { n += i; return std::make_unique<Num>(n); }); }
std::vector<Ptr> c2() { int n = 0; return many(3, [&n](int) -> Ptr { return std::make_unique<Leaf>([&n] { ++n; }); }); } // expected-error {{the value holds a borrow of 'n' and is returned [weavec-safe:escape]}}
struct Reg { std::vector<Ptr> all; template <class Fn> Node &add(Fn f) { all.push_back(std::make_unique<Leaf>(std::move(f))); return *all.back(); } };
void d1() { int n = 0; Reg r; r.add([&n] { ++n; }).run(); }
void d2(Reg &r) { int n = 0; r.add([&n] { ++n; }).run(); } // expected-error {{the lambda is kept by what 'add' keeps and captures 'n' by reference [weavec-safe:escape]}}
} // namespace n2
namespace n3 {
using F = std::function<void()>;
struct Node { virtual ~Node() = default; virtual void run() = 0; };
struct Num : Node { explicit Num(int v) : v_(v) {} void run() override { ++v_; } int v_; };
struct Leaf : Node { explicit Leaf(F f) : f_(std::move(f)) {} void run() override { f_(); } F f_; };
using Ptr = std::unique_ptr<Node>;
Ptr c1(const std::function<bool(int)> &f) { return std::make_unique<Num>(f(1) ? 1 : 0); }
Ptr c2(std::function<bool(int)> f) { return std::make_unique<Num>(f(1) ? 1 : 0); }
Ptr c3(const F &f) { return std::make_unique<Leaf>(f); } 
Ptr c4(const F &f WEAVEC_LIFETIMEBOUND) { return std::make_unique<Leaf>(f); }
Ptr c5(const F &f WEAVEC_LIFETIMEBOUND);
Ptr c6(const F &f);
Ptr c7(F f);
struct M { int k = 0; Ptr c8(const F &f) { f(); return std::make_unique<Num>(k); } Ptr c9(const F &f) const; static Ptr c10(const F &f) { f(); return std::make_unique<Num>(1); } };
Ptr a1() { int n = 0; return c1([&n](int i) { n += i; return n > 3; }); }
Ptr a2() { int n = 0; return c2([&n](int i) { n += i; return n > 3; }); }
Ptr a4() { int n = 0; return c4([&n] { ++n; }); } // expected-error {{'c4([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
Ptr a5() { int n = 0; return c5([&n] { ++n; }); } // expected-error {{'c5([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
Ptr a6() { int n = 0; return c6([&n] { ++n; }); }
Ptr a7() { int n = 0; return c7([&n] { ++n; }); } // expected-error {{'c7([&n] { ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
Ptr a8(M &m) { int n = 0; return m.c8([&n] { ++n; }); }
Ptr a9(M &m) { int n = 0; return m.c9([&n] { ++n; }); }
Ptr a10() { int n = 0; return M::c10([&n] { ++n; }); }
std::vector<Ptr> each(const std::vector<int> &v, const std::function<Ptr(int)> &make) { std::vector<Ptr> all; for (int i : v) all.push_back(make(i)); return all; }
std::vector<Ptr> b1(const std::vector<int> &v) { int n = 0; return each(v, [&n](int i) -> Ptr { n += i; return std::make_unique<Num>(n); }); }
std::vector<Ptr> b2(const std::vector<int> &v) { int n = 0; return each(v, [&n](int) -> Ptr { return std::make_unique<Leaf>([&n] { ++n; }); }); } // expected-error {{the value holds a borrow of 'n' and is returned [weavec-safe:escape]}}
} // namespace n3
namespace n4 {
struct Node { virtual ~Node() = default; virtual int run() = 0; };
struct Num : Node { explicit Num(int v) : v_(v) {} int run() override { return v_; } int v_; };
struct View : Node { explicit View(const int &v WEAVEC_LIFETIMEBOUND) : v_(v) {} int run() override { return v_; } const int &v_; };
struct Str : Node { explicit Str(std::string_view v) : v_(v) {} int run() override { return (int)v_.size(); } std::string_view v_; };
using Ptr = std::unique_ptr<Node>;
template <class Fn> std::vector<Ptr> many(int k, Fn f) { std::vector<Ptr> v; for (int i = 0; i < k; ++i) v.push_back(f(i)); return v; }
template <class Fn> std::vector<Ptr> manyr(int k, Fn &&f) { std::vector<Ptr> v; for (int i = 0; i < k; ++i) v.push_back(f(i)); return v; }
template <class Fn> std::vector<Ptr> manyc(int k, const Fn &f) { std::vector<Ptr> v; for (int i = 0; i < k; ++i) v.push_back(f(i)); return v; }
template <class Fn> int two(Fn f) { Ptr a = f(1); Ptr b = f(2); return a->run() + b->run(); }
std::vector<Ptr> each(int k, const std::function<Ptr(int)> &make) { std::vector<Ptr> all; for (int i = 0; i < k; ++i) all.push_back(make(i)); return all; }
std::vector<Ptr> eachv(int k, std::function<Ptr(int)> make) { std::vector<Ptr> all; for (int i = 0; i < k; ++i) all.push_back(make(i)); return all; }
int h1() { std::vector<int> g{1}; auto r = many(3, [&g](int i) -> Ptr { g.push_back(i); return std::make_unique<View>(g[0]); }); return r[0]->run(); } // expected-error {{what the lambda returns refers to 'g', which it changes each time that 'many' calls it [weavec-safe:stale-borrow]}}
int h2() { std::vector<int> g{1}; auto r = manyr(3, [&g](int i) -> Ptr { g.push_back(i); return std::make_unique<View>(g[0]); }); return r[0]->run(); } // expected-error {{what the lambda returns refers to 'g', which it changes each time that 'manyr' calls it [weavec-safe:stale-borrow]}}
int h3() { std::vector<int> g{1}; auto r = manyc(3, [&g](int i) -> Ptr { g.push_back(i); return std::make_unique<View>(g[0]); }); return r[0]->run(); } // expected-error {{what the lambda returns refers to 'g', which it changes each time that 'manyc' calls it [weavec-safe:stale-borrow]}}
int h4() { std::vector<int> g{1}; auto r = each(3, [&g](int i) -> Ptr { g.push_back(i); return std::make_unique<View>(g[0]); }); return r[0]->run(); } // expected-error {{what the lambda returns refers to 'g', which it changes each time that 'each' calls it [weavec-safe:stale-borrow]}}
int h5() { std::vector<int> g{1}; auto r = eachv(3, [&g](int i) -> Ptr { g.push_back(i); return std::make_unique<View>(g[0]); }); return r[0]->run(); } // expected-error {{what the lambda returns refers to 'g', which it changes each time that 'eachv' calls it [weavec-safe:stale-borrow]}}
int h6() { std::vector<int> g{1}; return two([&g](int i) -> Ptr { g.push_back(i); return std::make_unique<View>(g[0]); }); } // expected-error {{what the lambda returns refers to 'g', which it changes each time that 'two' calls it [weavec-safe:stale-borrow]}}
int h7() { std::string g{"a"}; return two([&g](int) -> Ptr { g += "aaaaaaaaaaaaaaaaaaaaaaaa"; return std::make_unique<Str>(g); }); } // expected-error {{what the lambda returns refers to 'g', which it changes each time that 'two' calls it [weavec-safe:stale-borrow]}}
int g1() { std::vector<int> g{1}; auto r = many(3, [&g](int) -> Ptr { return std::make_unique<View>(g[0]); }); return r[0]->run(); }
int g2() { int n = 0; auto r = many(3, [&n](int i) -> Ptr { return std::make_unique<Num>(n += i); }); return r[0]->run(); }
int g3() { std::vector<int> g; auto r = many(3, [&g](int i) -> Ptr { g.push_back(i); return std::make_unique<Num>(i); }); return r[0]->run(); }
int g4() { std::vector<int> g; auto r = each(3, [&g](int i) -> Ptr { g.push_back(i); return std::make_unique<Num>(i); }); return r[0]->run() + (int)g.size(); }
int g5() { std::vector<int> g; auto r = eachv(3, [&g](int i) -> Ptr { g.push_back(i); return std::make_unique<Num>(i); }); return r[0]->run() + (int)g.size(); }
int g6() { std::vector<int> g; auto r = manyr(3, [&g](int i) -> Ptr { g.push_back(i); return std::make_unique<Num>(i); }); g.push_back(1); return r[0]->run() + (int)g.size(); }
} // namespace n4
namespace n5 {
struct Node { virtual ~Node() = default; virtual int run() = 0; };
struct Num : Node { explicit Num(int v) : v_(v) {} int run() override { return v_; } int v_; };
struct View : Node { explicit View(const int &v WEAVEC_LIFETIMEBOUND) : v_(v) {} int run() override { return v_; } const int &v_; };
using Ptr = std::unique_ptr<Node>;
using Make = std::function<Ptr(int)>;
struct Reg {
  std::map<std::string, Make> makers; std::vector<Ptr> made; Make one;
  void add(const std::string &n, Make m) { makers[n] = std::move(m); }
  Ptr make(const std::string &n, int k) { auto it = makers.find(n); return it == makers.end() ? nullptr : it->second(k); }
  void build(int k) { for (auto &[n, m] : makers) made.push_back(m(k)); }
  int two() { Ptr a = one(1); Ptr b = one(2); return a->run() + b->run(); }
  int two2() { Ptr a = make("a", 1); Ptr b = make("b", 2); return a && b ? a->run() + b->run() : 0; }
  void fill() { made.push_back(one(1)); made.push_back(one(2)); }
};
int main1() {
  Reg r; r.add("a", [](int k) -> Ptr { return std::make_unique<Num>(k); });
  r.add("b", [](int k) -> Ptr { return std::make_unique<Num>(k + 1); });
  r.one = [](int k) -> Ptr { return std::make_unique<Num>(k); };
  Ptr a = r.make("a", 1); Ptr b = r.make("b", 2); r.build(3); r.fill();
  return (a ? a->run() : 0) + (b ? b->run() : 0) + r.two() + r.two2();
}
int main2(const Make &m) { Ptr a = m(1); Ptr b = m(2); return a->run() + b->run(); }
int main3(Make m) { Ptr a = m(1); Ptr b = m(2); return a->run() + b->run(); }
int main4() { Make m = [](int k) -> Ptr { return std::make_unique<Num>(k); }; Ptr a = m(1); Ptr b = m(2); return a->run() + b->run(); }
int main5() { int n = 0; Make m = [&n](int k) -> Ptr { n += k; return std::make_unique<Num>(k); }; Ptr a = m(1); Ptr b = m(2); return a->run() + b->run() + n; }
int main6() { std::vector<int> n; Make m = [&n](int k) -> Ptr { n.push_back(k); return std::make_unique<Num>(k); }; Ptr a = m(1); Ptr b = m(2); return a->run() + b->run() + n[0]; }
int main7() { std::vector<int> n; auto m = [&n](int k) -> Ptr { n.push_back(k); return std::make_unique<View>(n.back()); }; Ptr a = m(1); Ptr b = m(2); return a->run() + b->run() + n[0]; } // expected-error {{'a' was taken from 'n' before the call of 'm', which changes 'n' [weavec-safe:stale-borrow]}} // expected-error {{'b' points into 'n', which the virtual call to 'run' may reach through 'a' [weavec-safe:stale-borrow]}}
int main8() { std::vector<int> n; Make m = [&n](int k) -> Ptr { n.push_back(k); return std::make_unique<View>(n.back()); }; Ptr a = m(1); Ptr b = m(2); return a->run() + b->run() + n[0]; } // expected-error {{'a' was taken from 'n' before the call of 'm', which changes 'n' [weavec-safe:stale-borrow]}} // expected-error {{'b' points into 'n', which the virtual call to 'run' may reach through 'a' [weavec-safe:stale-borrow]}}
int two(const Make &m) { Ptr a = m(1); Ptr b = m(2); return a->run() + b->run(); }
int via(const Make &m) { return two(m); }
int main9() { std::vector<int> n; return via([&n](int k) -> Ptr { n.push_back(k); return std::make_unique<View>(n.back()); }); } // expected-error {{what the lambda returns refers to 'n', which it changes each time that 'via' calls it [weavec-safe:stale-borrow]}}
int main10() { std::vector<int> n; Make m = [&n](int k) -> Ptr { n.push_back(k); return std::make_unique<View>(n.back()); }; return via(m); } // expected-error {{what the lambda returns refers to 'n', which it changes each time that 'via' calls it [weavec-safe:stale-borrow]}}
} // namespace n5
namespace n6 {
struct Node { virtual ~Node() = default; virtual int run() = 0; };
struct Num : Node { explicit Num(int v) : v_(v) {} int run() override { return v_; } int v_; };
struct View : Node { explicit View(const int &v WEAVEC_LIFETIMEBOUND) : v_(v) {} int run() override { return v_; } const int &v_; };
struct Leaf : Node { explicit Leaf(std::function<int()> f) : f_(std::move(f)) {} int run() override { return f_(); } std::function<int()> f_; };
using Ptr = std::unique_ptr<Node>;
struct Box { int v = 1; std::vector<int> all{1, 2}; };
template <class Fn> Ptr grab(Box &x, Fn f) { return f(x); }
template <class Fn> Ptr grabl(Fn f) { Box x; return f(x); }
Ptr grabe(Box &x, const std::function<Ptr(Box &)> &f) { return f(x); }
Ptr grabel(const std::function<Ptr(Box &)> &f) { Box x; return f(x); }
Ptr s1() { Box b; return grab(b, [](Box &x) -> Ptr { return std::make_unique<View>(x.v); }); } // expected-error {{what is returned holds a borrow of 'x.v', which its type 'Ptr' does not show [weavec-safe:escape]}}
Ptr s2() { return grabl([](Box &x) -> Ptr { return std::make_unique<View>(x.v); }); } // expected-error {{what is returned holds a borrow of 'x.v', which its type 'Ptr' does not show [weavec-safe:escape]}}
Ptr s3() { Box b; return grabe(b, [](Box &x) -> Ptr { return std::make_unique<View>(x.v); }); } // expected-error {{what is returned holds a borrow of 'x.v', which its type 'Ptr' does not show [weavec-safe:escape]}}
Ptr s4() { return grabel([](Box &x) -> Ptr { return std::make_unique<View>(x.v); }); } // expected-error {{what is returned holds a borrow of 'x.v', which its type 'Ptr' does not show [weavec-safe:escape]}}
Ptr s5() { Box b; return grab(b, [](Box &x) -> Ptr { return std::make_unique<Num>(x.v); }); }
Ptr s6() { return grabl([](Box &x) -> Ptr { return std::make_unique<Num>(x.v); }); }
Ptr s7() { Box b; return grabe(b, [](Box &x) -> Ptr { return std::make_unique<Num>(x.v); }); }
Ptr s8() { return grabel([](Box &x) -> Ptr { return std::make_unique<Num>(x.v); }); }
int s9() { Box b; return grab(b, [](Box &x) -> Ptr { return std::make_unique<View>(x.v); })->run(); } // expected-error {{what is returned holds a borrow of 'x.v', which its type 'Ptr' does not show [weavec-safe:escape]}}
int s10() { Ptr p; { Box b; p = grab(b, [](Box &x) -> Ptr { return std::make_unique<View>(x.v); }); } return p->run(); } // expected-error {{what is returned holds a borrow of 'x.v', which its type 'Ptr' does not show [weavec-safe:escape]}}
int s11() { Ptr p; { Box b; p = grabe(b, [](Box &x) -> Ptr { return std::make_unique<View>(x.v); }); } return p->run(); } // expected-error {{what is returned holds a borrow of 'x.v', which its type 'Ptr' does not show [weavec-safe:escape]}}
template <class Fn> Ptr copy1(Fn f) { auto g = f; return std::make_unique<Leaf>(g); }
template <class Fn> Ptr copy2(Fn f) { return std::make_unique<Leaf>([f] { return f(); }); }
template <class Fn> Ptr copy3(Fn f) { auto h = [&f] { return f(); }; return std::make_unique<Num>(h()); }
Ptr copy4(const std::function<int()> &f) { return std::make_unique<Leaf>(f); }
Ptr t1() { int n = 0; return copy1([&n] { return ++n; }); } // expected-error {{'copy1([&n] { return ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
Ptr t2() { int n = 0; return copy2([&n] { return ++n; }); } // expected-error {{'copy2([&n] { return ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
Ptr t3() { int n = 0; return copy3([&n] { return ++n; }); }
Ptr t4() { int n = 0; return copy4([&n] { return ++n; }); } // expected-error {{'copy4([&n] { return ++n; })' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
Ptr sum(const std::vector<int> &v, const std::function<int(int)> &f) { int s = 0; std::for_each(v.begin(), v.end(), [&](int i) { s += f(i); }); return std::make_unique<Num>(s); }
Ptr t5() { int n = 0; return sum({1, 2}, [&n](int i) { return n += i; }); }
} // namespace n6
