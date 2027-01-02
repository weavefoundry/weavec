// RFC 0053 (amendment 67): the views in braces that a loop iterates, and those
// an algorithm copies from a range, point where they did: not into the array of
// the braces, or into the range.
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>
struct K { std::vector<std::string_view> v; std::vector<const char *> c;
  void keep(std::string_view t) { v.push_back(t); }
  void a() { for (std::string_view op : {"-", "!"}) keep(op); }
  void b() { for (const char *op : {"-", "!"}) keep(op); }
  void d() { std::string s = "x"; for (std::string_view op : {std::string_view(s), std::string_view("!")}) keep(op); } // expected-error {{a borrow of 's' is stored in 'this', which outlives it [weavec-safe:escape]}}
  void e() { for (const std::string &op : {std::string("-"), std::string("!")}) keep(op); } // expected-error {{a borrow of '{std::string("-"), std::string("!")}' is stored in 'this', which outlives it [weavec-safe:escape]}}
  void f(std::string_view t) { for (std::string_view op : {t, t}) keep(op); }
  void g() { v = {"a", "b"}; v.insert(v.end(), {"c", "d"}); }
  void h() { std::string s; std::vector<std::string_view> w{s}; std::copy(w.begin(), w.end(), std::back_inserter(v)); } // expected-error {{a borrow of 's' is stored in 'std::back_inserter(this->v)', which outlives it [weavec-safe:escape]}}
  void i() { std::vector<std::string> w{"a"}; std::copy(w.begin(), w.end(), std::back_inserter(v)); } // expected-error {{a borrow of 'w' is stored in 'std::back_inserter(this->v)', which outlives it [weavec-safe:escape]}}
  void j(const std::vector<std::string> &w) { std::copy(w.begin(), w.end(), std::back_inserter(v)); } // expected-error {{'std::back_inserter(this->v)' would keep a borrow of the parameter 'w', which is lent for the call only [weavec-safe:escape]}}
  void l(std::string_view t) { std::vector<std::string_view> w{t}; std::copy_if(w.begin(), w.end(), std::back_inserter(v), [](std::string_view x) { return !x.empty(); }); }
  void m() { std::string_view w[] = {"a", "b"}; std::copy(std::begin(w), std::end(w), std::back_inserter(v)); }
  void n(std::string s) { std::string_view w[] = {s, "b"}; std::copy(w, w + 2, std::back_inserter(v)); } // expected-error {{a borrow of 's' is stored in 'std::back_inserter(this->v)', which outlives it [weavec-safe:escape]}}
  void o() { for (std::string_view op : {"-", "!"}) { auto *p = &op; keep(*p); } }
  const std::string_view *p() { const std::string_view *q = nullptr; for (const std::string_view &op : {std::string_view("-"), std::string_view("!")}) q = &op; return q; } // expected-error {{'q' points into '{std::string_view("-"), std::string_v...', whose lifetime has ended [weavec-safe:stale-borrow]}}
};
