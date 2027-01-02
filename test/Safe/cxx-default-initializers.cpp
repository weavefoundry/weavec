// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 226: the default initializers of members, and the lambdas
// in them and in the initializers of a constructor, are checked.
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
namespace w162 {
struct A { std::vector<int> v{1}; int n = [this] { int &r = v[0]; v.clear(); return r; }(); }; // expected-error {{'r' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct B { std::vector<int> v{1}; int grow() { v.push_back(1); return 1; } int f(int &x) { return x; } int n = f(v[0]); A a; explicit B(int) {} };
int use(int &x, int) { return x; }
struct C { std::vector<int> &v; int n = use(v[0], (v.clear(), 1)); explicit C(std::vector<int> &v) : v(v) {} }; // expected-error {{'this->v[0]' points into 'v', which 'clear' may change before it is used [weavec-safe:stale-borrow]}}
struct D { std::string s = "x"; std::string t = std::move(s); std::size_t n = s.size(); D() {} }; // expected-error {{'s' is used after it was moved [weavec-safe:owner-moved]}}
struct E { std::string s = "x"; std::string t = std::move(s); std::size_t n = s.size(); }; // expected-error {{'s' is used after it was moved [weavec-safe:owner-moved]}}
E e() { return E{}; }
struct Cat { std::vector<int> all; int add(int n) { all.push_back(n); return n; } };
struct F { Cat &c; int n = c.add(1); explicit F(Cat &c) : c(c) {} };
int f(Cat &c) { int &x = c.all[0]; F g(c); return x; } // expected-error {{'x' was taken from 'c' before the call to 'F', which may change what 'c' owns [weavec-safe:stale-borrow]}}
struct G { Cat &c; int n = c.add(1); };
int g(Cat &c) { int &x = c.all[0]; G g{c}; return x; } // expected-error {{'x' was taken from 'c' before the call to 'G', which may change what 'c' owns [weavec-safe:stale-borrow]}}
int h(Cat &c) { int &x = c.all[0]; G g{c, 1}; return x; }
} // namespace w162
namespace w163 {
int use(int &x, int) { return x; }
int use2(int, int &x) { return x; }
int a1(std::vector<int> &v) { return use(v[0], (v.clear(), 1)); } // expected-error {{'v[0]' points into 'v', which 'clear' may change before it is used [weavec-safe:stale-borrow]}}
int a2(std::vector<int> &v) { return use2((v.clear(), 1), v[0]); } // expected-error {{'v[0]' points into 'v', which 'clear' may change before it is used [weavec-safe:stale-borrow]}}
int grow(std::vector<int> &v) { v.push_back(1); return 1; }
int a3(std::vector<int> &v) { return use(v[0], grow(v)); } // expected-error {{'v[0]' points into 'v', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
struct C { std::vector<int> &v; int n = use(v[0], grow(v)); explicit C(std::vector<int> &v) : v(v) {} }; // expected-error {{'this->v[0]' points into 'v', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
struct C2 { std::vector<int> &v; int n; explicit C2(std::vector<int> &v) : v(v), n(use(v[0], grow(v))) {} }; // expected-error {{'v[0]' points into 'v', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
struct C3 { std::vector<int> &v; int n; explicit C3(std::vector<int> &w) : v(w), n(use(v[0], grow(v))) {} }; // expected-error {{'this->v[0]' points into 'v', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
struct C4 { std::vector<int> &v; int f() { return use(v[0], grow(v)); } }; // expected-error {{'this->v[0]' points into 'v', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
struct C5 { std::vector<int> v; int f() { return use(v[0], grow(v)); } }; // expected-error {{'this->v[0]' points into 'v', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
struct C6 { std::vector<int> v; int f() { return use(v[0], (v.clear(), 1)); } }; // expected-error {{'this->v[0]' points into 'v', which 'clear' may change before it is used [weavec-safe:stale-borrow]}}
} // namespace w163
namespace w164 {
struct E { std::string s = "x"; std::string t = std::move(s); std::size_t n = s.size(); }; // expected-error {{'s' is used after it was moved [weavec-safe:owner-moved]}}
struct E2 { std::string s = "x"; std::string t = std::move(s); std::size_t n = s.size(); E2() = default; }; // expected-error {{'s' is used after it was moved [weavec-safe:owner-moved]}}
struct E3 { std::string s = "x"; std::string t = std::move(s); std::size_t n = s.size(); E3() {} E3(int) {} }; // expected-error {{'s' is used after it was moved [weavec-safe:owner-moved]}}
template <class T> struct E4 { T s = "x"; T t = std::move(s); std::size_t n = s.size(); }; // expected-error {{'s' is used after it was moved [weavec-safe:owner-moved]}}
E4<std::string> e4; // expected-error {{every thread can reach the global 'e4', and 'E4<std::string>' is not safe to share [weavec-safe:thread-share]}}
struct A { std::vector<int> v{1}; std::vector<int> w = v; int n = v[0]; std::function<int()> f = nullptr; };
struct B { std::vector<int> v{1}; int n = [this] { int &r = v[0]; v.clear(); return r; }(); }; // expected-error {{'r' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct C { std::vector<int> v{1}; int n; C() : n([this] { int &r = v[0]; v.clear(); return r; }()) {} }; // expected-error {{'r' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct D { std::string s{"abc"}; std::string_view t = s; }; // expected-error {{'t' would point into 's', a part of the same object [weavec-safe:escape]}}
struct F { int a = 1; int b = a + 1; std::string name = std::to_string(b); std::vector<std::string> all{name, name}; };
int f() { F x; F y{1}; return x.b + y.b; }
struct G { std::string a = "x"; std::string b = std::exchange(a, "y"); std::string c = a; };
struct H { std::vector<std::string> v{"a"}; std::function<int()> f; H() : f([] { std::vector<int> a{1}; int &r = a[0]; a.clear(); return r; }) {} }; // expected-error {{'r' points into 'a', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct I { std::function<int()> f = [] { std::vector<int> a{1}; int &r = a[0]; a.clear(); return r; }; }; // expected-error {{'r' points into 'a', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct J { std::function<int()> f = [] { std::vector<int> a{1}; int &r = a[0]; a.clear(); return r; }; J() {} J(int) {} }; // expected-error {{'r' points into 'a', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct K { std::function<int(int)> f; K() : f([](auto n) { std::vector<int> a{n}; int &r = a[0]; a.clear(); return r; }) {} }; // expected-error {{'r' points into 'a', which 'clear' may have changed [weavec-safe:stale-borrow]}}
} // namespace w164
namespace w165 {
struct Cat { std::vector<int> all; int add(int n) { all.push_back(n); return n; } int size() const { return (int)all.size(); } };
struct G { Cat &c; int n = c.add(1); };
int a1(Cat &c) { int &x = c.all[0]; G g{c}; return x; } // expected-error {{'x' was taken from 'c' before the call to 'G', which may change what 'c' owns [weavec-safe:stale-borrow]}}
struct H { Cat &c; int n = c.size(); std::string s = "x"; int m = 2; };
int a2(Cat &c) { int &x = c.all[0]; H g{c}; return x + g.n; }
struct I { std::string name; int n = (int)name.size(); std::vector<int> v{1, 2}; };
int a3(std::string &s) { char &x = s[0]; I i{s}; I j{std::move(s)}; return i.n + j.n; } // expected-error {{'s' is left moved when the function returns [weavec-safe:owner-moved]}}
struct J { Cat *c; int n = c->add(1); }; // expected-error {{'this->c' is reached through a pointer kept in memory, and 'add' may change what it owns [weavec-safe:owner-path]}}
int a4(Cat &c) { int &x = c.all[0]; J g{.c = &c}; return x; } // expected-error {{'x' was taken from 'c' before the call to 'J', which may change what 'c' owns [weavec-safe:stale-borrow]}}
struct K { Cat &c; std::function<int(int)> on; int n = on(1); };
int a5(Cat &c) { int &x = c.all[0]; K g{c, [&](int i) { return c.add(i); }}; return x; } // expected-error {{'c' is what, or a part of what, 'K' may change through its member 'on' [weavec-safe:call-alias]}}
int a6(Cat &c) { int &x = c.all[0]; G g{c, 1}; return x; }
struct L { G g; int k = 1; };
int a7(Cat &c) { int &x = c.all[0]; L g{{c}}; return x; } // expected-error {{'x' was taken from 'c' before the call to 'G', which may change what 'c' owns [weavec-safe:stale-borrow]}}
} // namespace w165
