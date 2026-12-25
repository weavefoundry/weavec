// RFC 0053 (amendment 68): a member function called through a pointer to it, by
// `->*`, `std::invoke` or what `std::mem_fn` and `std::bind_front` make, stores
// what it is given as one called by name does; a member named by a pointer to
// it is a part of the object.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
#include <functional>
#include <string>
#include <string_view>
#include <vector>
struct P { std::string_view cur; std::vector<std::string_view> v; std::vector<std::string> own;
  void keep(std::string_view t) { cur = t; }
  int look(std::string_view t) { return cur.size() + t.size(); }
  void a() { std::string s; auto p = &P::cur; this->*p = s; } // expected-error {{a borrow of 's' is stored in 'this ->* p', which outlives it [weavec-safe:escape]}}
  void b() { std::string s; std::invoke(&P::keep, this, s); } // expected-error {{a borrow of 's' is stored in 'this', which outlives it [weavec-safe:escape]}}
  void c() { std::string s; std::invoke(&P::keep, *this, s); } // expected-error {{a borrow of 's' is stored in '*this', which outlives it [weavec-safe:escape]}}
  void d() { std::string s; auto f = std::mem_fn(&P::keep); f(this, s); } // expected-error {{a borrow of 's' is stored in 'this', which outlives it [weavec-safe:escape]}}
  void e() { std::string s; auto f = std::mem_fn(&P::keep); f(*this, s); } // expected-error {{a borrow of 's' is stored in '*this', which outlives it [weavec-safe:escape]}}
  void f() { std::string s; auto f = &P::keep; (this->*f)(s); } // expected-error {{a borrow of 's' is stored in 'this', which outlives it [weavec-safe:escape]}}
  void g() { std::string s; auto f = &P::keep; std::invoke(f, this, s); } // expected-error {{a borrow of 's' is stored in 'this', which outlives it [weavec-safe:escape]}}
  void h() { auto p = &P::own; std::string &x = own.emplace_back("a"); (this->*p).clear(); x += "b"; } // expected-error {{'x' points into 'this object', which 'clear' may have changed [weavec-safe:stale-borrow]}}
};
int k(P &p) { std::string s; auto m = &P::cur; p.*m = s; return 1; } // expected-error {{a borrow of 's' is stored in 'p .* m', which outlives it [weavec-safe:escape]}}
int l() { P p; { std::string s = "abc"; auto m = &P::cur; p.*m = s; } return p.cur.size(); } // expected-error {{'p' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int m() { P p; { std::string s = "abc"; std::invoke(&P::keep, &p, s); } return p.cur.size(); } // expected-error {{'p' was taken from 's' before the call to 'invoke', which may change what 's' owns [weavec-safe:stale-borrow]}}
int n() { P p; { std::string s = "abc"; std::invoke(&P::keep, p, s); } return p.cur.size(); } // expected-error {{'p' was taken from 's' before the call to 'invoke', which may change what 's' owns [weavec-safe:stale-borrow]}}
int o() { P p; { std::string s = "abc"; std::bind(&P::keep, &p, std::placeholders::_1)(s); } return p.cur.size(); } // expected-error {{'p' was taken from 's' before the call to 'operator()', which may change what 's' owns [weavec-safe:stale-borrow]}}
int q() { P p; { std::string s = "abc"; std::bind_front(&P::keep, &p)(s); } return p.cur.size(); } // expected-error {{'p' was taken from 's' before the call to 'operator()', which may change what 's' owns [weavec-safe:stale-borrow]}}
struct Tokens { std::vector<std::string_view> all; std::vector<int> n;
  using Fn = void (Tokens::*)(std::string_view);
  void word(std::string_view t) { all.push_back(t); }
  void count(std::string_view t) { n.push_back(t.size()); }
  void run(std::string_view text) { const Fn table[] = {&Tokens::word, &Tokens::count}; for (Fn f : table) (this->*f)(text.substr(1)); }
  void runs(std::string_view text) { std::invoke(&Tokens::word, this, text); std::invoke(&Tokens::count, *this, text); }
  void temporary(const std::string &text) { std::invoke(&Tokens::count, this, text + "x"); }
  void bad(const std::string &text) { std::invoke(&Tokens::word, this, text + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this', which outlives it [weavec-safe:escape]}}
  int look(std::string_view t) const { return all.size() + t.size(); }
  int looks(const std::string &t) { int (Tokens::*f)(std::string_view) const = &Tokens::look; return (this->*f)(t + "x") + std::invoke(f, this, t + "y"); }
};
struct Plain { std::string s; int n = 0; void set(std::string_view t) { s = t; } };
void t1(Plain &p, const std::string &x) { void (Plain::*f)(std::string_view) = &Plain::set; (p.*f)(x + "y"); std::invoke(f, p, x + "z"); int Plain::*m = &Plain::n; p.*m = 3; ++(p.*m); }
