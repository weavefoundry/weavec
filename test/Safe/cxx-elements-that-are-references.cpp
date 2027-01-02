// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 198: an element of a std::pair or a std::tuple that is a
// reference names an object, and nothing in it; and another element may lead
// into that object, which nothing checks where the library makes the pair.
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
namespace a {
int h(std::vector<int> &a, const int &b) { a.push_back(1); return b; }
int a1() { std::vector<int> v{1}; std::tuple<std::vector<int> &, const int &> t{v, v[0]}; auto &a = std::get<0>(t); auto &b = std::get<1>(t); a.push_back(1); return b; } // expected-error {{'b' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int a2() { std::vector<int> v{1}; std::tuple<std::vector<int> &, const int &> t{v, v[0]}; std::get<0>(t).push_back(1); return std::get<1>(t); } // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int a3() { std::vector<int> v{1}; std::pair<std::vector<int> &, const int &> t{v, v[0]}; t.first.push_back(1); return t.second; } // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int a4() { std::vector<int> v{1}; std::pair<std::vector<int> &, const int &> t{v, v[0]}; return h(t.first, t.second); } // expected-error {{'t.second' points into 'v', which 'h' may change through 't.first' [weavec-safe:call-alias]}}
struct Ctx { std::vector<int> &v; const int &x; };
int a5() { std::vector<int> v{1}; Ctx t{v, v[0]}; return h(t.v, t.x); } // expected-error {{'v[0]' points into 'v', which 'Ctx' may change through its member 'v' [weavec-safe:call-alias]}} // expected-error {{'t.x' points into 'v', which 'h' may change through 't.v' [weavec-safe:call-alias]}}
int a6() { std::vector<int> v{1}; Ctx t{v, v[0]}; t.v.push_back(1); return t.x; } // expected-error {{'v[0]' points into 'v', which 'Ctx' may change through its member 'v' [weavec-safe:call-alias]}} // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int a7() { std::vector<int> v{1}; std::tuple<std::vector<int> &, const int &> t{v, v[0]}; return h(std::get<0>(t), std::get<1>(t)); } // expected-error {{'std::get<1>(t)' points into 'v', which 'h' may change through 'std::get<0>(t)' [weavec-safe:call-alias]}}
}
namespace b {
int b1() { std::vector<int> v{1}; std::pair<std::vector<int> &, const int &> t{v, v[0]}; v.push_back(1); return t.second; } // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b2() { std::vector<int> v{1}; std::pair<std::vector<int> &, const int &> t(v, v[0]); t.first.push_back(1); return t.second; } // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b3() { std::vector<int> v{1}; std::pair<std::vector<int> &, const int &> t{v, v[0]}; auto &a = t.first; a.push_back(1); return t.second; } // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b4() { std::vector<int> v{1}; std::pair<std::vector<int> *, const int *> t{&v, &v[0]}; t.first->push_back(1); return *t.second; } // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b5() { std::vector<int> v{1}; std::vector<int> *p = &v; const int *q = &v[0]; p->push_back(1); return *q; } // expected-error {{'q' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b6() { std::vector<int> v{1}; std::pair<std::vector<int> *, std::vector<int>::iterator> t{&v, v.begin()}; t.first->push_back(1); return *t.second; } // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b7() { std::vector<int> v{1}; std::pair<std::vector<int> &, std::vector<int>::iterator> t{v, v.begin()}; t.first.push_back(1); return *t.second; } // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b8() { std::vector<int> v{1}; std::pair<std::vector<int> &, std::vector<int>::iterator> t{v, v.begin()}; t.first.push_back(1); auto it = t.second; return *it; } // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int b9() { std::vector<std::string> v{"a"}; std::pair<std::vector<std::string> &, std::string_view> t{v, v[0]}; t.first.clear(); return t.second[0]; } // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int c1() { std::vector<int> v{1}; std::pair<std::vector<int> &, int> t{v, v[0]}; t.first.push_back(1); return t.second; }
int c2() { std::vector<int> v{1}, w{2}; std::pair<std::vector<int> &, const int &> t{v, w[0]}; t.first.push_back(1); return t.second; }
}
namespace c {
struct A { std::vector<int> &v; std::vector<int>::iterator i; };
struct B { std::vector<std::string> &v; std::string_view s; };
int c1() { std::vector<int> v{1}; A t{v, v.begin()}; t.v.push_back(1); return *t.i; } // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int c2(A t) { t.v.push_back(1); return *t.i; }
int c3() { std::vector<std::string> v{"a"}; B t{v, v[0]}; t.v.clear(); return t.s[0]; } // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int c4(B t) { t.v.clear(); return t.s[0]; }
int c5(std::pair<std::vector<int> &, std::vector<int>::iterator> t) { t.first.push_back(1); return *t.second; }
int c6(std::tuple<std::vector<int> &, std::vector<int>::iterator> t) { std::get<0>(t).push_back(1); return *std::get<1>(t); }
int c7(std::pair<std::vector<int> &, const int &> t) { t.first.push_back(1); return t.second; }
int c8() { std::vector<int> v{1}; return c7({v, v[0]}); } // expected-error {{'second' of '{v, v[0]}' may point into 'v', which 'c7' may change through its element 'first' [weavec-safe:call-alias]}}
int c9() { std::vector<int> v{1}; return c7(std::pair<std::vector<int> &, const int &>(v, v[0])); } // expected-error {{'second' of 'std::pair<std::vector<int> &, const i...' may point into 'v', which 'c7' may change through its element 'first' [weavec-safe:call-alias]}}
int d1() { std::vector<int> v{1}; auto t = std::tie(v, v[0]); std::get<0>(t).push_back(1); return std::get<1>(t); } // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int d2() { std::vector<int> v{1}; auto [a, b] = std::tie(v, v[0]); a.push_back(1); return b; } // expected-error {{'[a, b]' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int d3() { std::vector<int> v{1}, w{2}; auto [a, b] = std::tie(v, w[0]); a.push_back(1); return b; }
int d4() { std::vector<int> v{1}; int n = 0; auto [a, b] = std::tie(v, n); a.push_back(1); b++; return b; }
int d5() { std::vector<int> v{1}; auto t = std::forward_as_tuple(v, v[0]); std::get<0>(t).push_back(1); return std::get<1>(t); } // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
struct P { std::vector<int> a, b; };
int d6(P &p) { auto [a, b] = std::tie(p.a, p.b); a.push_back(b[0]); b.push_back(a[0]); return b[0]; }
int d7(P &p) { std::pair<std::vector<int> &, std::vector<int> &> t{p.a, p.b}; t.first.push_back(1); t.second.push_back(2); return t.first[0] + t.second[0]; }
int d8(P &p) { std::pair<P &, std::vector<int> &> t{p, p.b}; t.first.b.push_back(1); return t.second[0]; }
}
namespace d {
struct A { std::vector<int> &v; std::vector<int>::iterator i; };
struct B { std::vector<std::string> &v; std::string_view s; };
int c2(A t) { t.v.push_back(1); return *t.i; }
int c4(B t) { t.v.clear(); return t.s[0]; }
int c5(std::pair<std::vector<int> &, std::vector<int>::iterator> t) { t.first.push_back(1); return *t.second; }
int c6(std::tuple<std::vector<int> &, std::vector<int>::iterator> t) { std::get<0>(t).push_back(1); return *std::get<1>(t); }
int c7(std::pair<std::vector<int> &, const int &> t) { t.first.push_back(1); return t.second; }
int e1(std::vector<int> &v) { return c2({v, v.begin()}); } // expected-error {{'i' of '{v, v.begin()}' may point into 'v', which 'c2' may change through its member 'v' [weavec-safe:call-alias]}}
int e2(std::vector<int> &v) { return c2(A{v, v.begin()}); } // expected-error {{'i' of 'A{v, v.begin()}' may point into 'v', which 'c2' may change through its member 'v' [weavec-safe:call-alias]}}
int e3(std::vector<int> &v) { A t{v, v.begin()}; return c2(t); } // expected-error {{'i' of 't' may point into 'v', which 'c2' may change through its member 'v' [weavec-safe:call-alias]}}
int e4(std::vector<std::string> &v) { return c4({v, v[0]}); } // expected-error {{'s' of '{v, v[0]}' may point into 'v', which 'c4' may change through its member 'v' [weavec-safe:call-alias]}}
int e5(std::vector<int> &v) { return c5({v, v.begin()}); } // expected-error {{'second' of '{v, v.begin()}' may point into 'v', which 'c5' may change through its element 'first' [weavec-safe:call-alias]}}
int e6(std::vector<int> &v) { return c6({v, v.begin()}); } // expected-error {{'std::get<1>' of '{v, v.begin()}' may point into 'v', which 'c6' may change through its element 'std::get<0>' [weavec-safe:call-alias]}}
int e7(std::vector<int> &v) { return c7({v, v[0]}); } // expected-error {{'second' of '{v, v[0]}' may point into 'v', which 'c7' may change through its element 'first' [weavec-safe:call-alias]}}
int e8(std::vector<int> &v) { return c5(std::pair<std::vector<int> &, std::vector<int>::iterator>(v, v.begin())); } // expected-error {{'second' of 'std::pair<std::vector<int> &, std::ve...' may point into 'v', which 'c5' may change through its element 'first' [weavec-safe:call-alias]}}
int e9(std::vector<int> &v) { std::pair<std::vector<int> &, const int &> t(v, v[0]); return c7(t); } // expected-error {{'second' of 't' may point into 'v', which 'c7' may change through its element 'first' [weavec-safe:call-alias]}}
int f1(std::vector<int> &v, std::vector<int> &w) { return c7({v, w[0]}); }
int f2(std::vector<int> &v, int k) { return c7({v, k}); }
int f3(std::vector<int> &v) { return c6(std::make_tuple(std::ref(v), v.begin())); } // expected-error {{'std::ref(v)' may change 'v', which is passed with it [weavec-safe:call-alias]}}
}
