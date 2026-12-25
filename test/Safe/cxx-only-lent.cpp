// RFC 0053 (amendment 64): what a function whose body the unit has stores of
// the views it is given, and of its object, is read from the body. A class
// that holds a view or a reference (a parser on its tokens, a printer on its
// stream) only reads what most of its functions are given.
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
#include <algorithm>
#include <functional>
#include <iterator>
#include <map>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

template <class... Ts> struct overloaded : Ts... { using Ts::operator()...; };
struct Printer {
  std::ostream &out;
  void line(std::string_view text) { out << text << '\n'; }
  void plain(const std::string &s) { line("x" + s); }
  void inner(const std::string &s) {
    const auto print = [this](const std::string &each) { line("x" + each); };
    print(s);
  }
  void visit(const std::variant<int, std::string> &v) {
    std::visit(overloaded{[this](int i) { line(std::to_string(i)); },
                          [this](const std::string &s) { line("x" + s); }},
               v);
  }
};
// A member function given something that can hold a view, which stores nothing
// of its object in it, or stores what is in the object's blocks.
struct Names { std::vector<std::string_view> log; void add(std::string_view s) { log.push_back(s); } int size() { return log.size(); } };
struct Name {
  std::string text; std::vector<std::string> all;
  int own(Names &w) { return w.size() + text.size(); }
  int call(Names &w) { return own(w); }
  int give(Names &w);
  int unseen(Names &w) { return give(w); } // expected-error {{'this' is kept by 'w', and 'unseen' only borrows it [weavec-safe:escape]}}
  void put(Names &w) { for (const auto &s : all) w.add(s); }
  void puts(Names &w) { put(w); }
};
int f(Name &n, Names &w) { return n.own(w); }
int g() { Names w; { Name n; n.own(w); } return w.size(); }
int h() { Names w; { Name n; n.put(w); } return w.log[0].size(); } // expected-error {{'w' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
int i() { Names w; { Name n; n.call(w); } return w.size(); }
int j() { Names w; { Name n; n.puts(w); } return w.log[0].size(); } // expected-error {{'w' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
int k(Names &w) { Name n; n.own(w); return w.size(); }
int l(Names &w) { Name n; n.puts(w); return w.size(); } // expected-error {{a borrow of 'n.all' is stored in 'w', which outlives it [weavec-safe:escape]}}
struct World { std::vector<std::string> log; void add(std::string s) { log.push_back(std::move(s)); } };
struct Unit2 { std::variant<int, std::string> state; 
  int lam(World &w) { return std::visit([&](auto &s) { return go(s, w); }, state); } 
  int go(int &s, World &w) { w.add("i"); return s; } int go(std::string &s, World &w) { w.add(s); return 1; } };
struct Words { std::vector<std::string_view> log; void add(std::string_view s) { log.push_back(s); } int size() { return log.size(); } };
struct Unit3 { std::variant<int, std::string> state; 
  int lam(Words &w) { return std::visit([&](auto &s) { return go(s, w); }, state); } 
  int bad(Words &w) { return std::visit([&](auto &s) { return no(s, w); }, state); }
  int no(int &s, Words &) { return s; } int no(std::string &s, Words &w) { w.add(s); return 1; } // expected-error {{'w' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
  int go(int &s, Words &w) { return s + w.size(); } int go(std::string &s, Words &w) { return w.log.size() + s.size(); } };
struct Bad { std::map<std::string, Words> m;
  void f(std::string_view t) { for (auto &[k, w] : m) w.add(t); }
  void g(const std::string &t) { for (auto &[k, w] : m) w.add(t); } // expected-error {{'w' would keep a borrow of the parameter 't', which is lent for the call only [weavec-safe:escape]}}
  void h(const std::string &t) { for (auto &[k, w] : m) w.add(t + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'w', which outlives it [weavec-safe:escape]}}
  int i(const std::string &t) { int n = 0; for (auto &[k, w] : m) n += j(w, t + "x"); return n; }
  static int j(Words &w, std::string_view t) { return w.size() + t.size(); }
};
struct Id { std::string_view name; int n = 0; };
struct Raw { const char *at = nullptr; };
struct Adds { std::vector<std::string_view> *to; void add(std::string_view s) const { to->push_back(s); } };
void put(std::vector<std::string_view> &to, std::string_view s) { to.push_back(s); }
void puts2(std::vector<std::string_view> *to, std::string_view s) { to->push_back(s); }
bool same(const std::vector<std::string_view> &to, std::string_view s) { return !to.empty() && to[0] == s; }
struct P {
  std::vector<std::string_view> v; std::string_view cur; Id id; std::map<std::string_view, int> m; const char *raw = nullptr; std::vector<Raw> raws;
  std::function<void(std::string_view)> cb;
  void k1(std::string_view t) { v.push_back(t); }
  void k2(std::string_view t) { cur = t.substr(1); }
  void k3(std::string_view t) { Id x{t}; id = x; }
  void k4(std::string_view t) { k1(t); }
  void k5(std::string_view t) { put(v, t); }
  void k6(std::string_view t) { Adds a{&v}; a.add(t); }
  void k7(std::string_view t) { [&] { v.push_back(t); }(); }
  void k8(std::string_view t) { auto f = [this, t] { cur = t; }; f(); }
  void k9(std::string_view t) { for (auto &x : v) x = t; }
  void k10(std::string_view t) { auto &c = cur; c = t; }
  void k11(std::string_view t) { std::vector<std::string_view> w{t}; std::copy(w.begin(), w.end(), std::back_inserter(v)); }
  void k12(std::string_view t) { std::vector<std::string_view> w{t}; v = w; }
  void k13(std::string_view t) { m[t] = 1; }
  void k14(std::string_view t) { m.emplace(t, 1); }
  void k15(std::string_view t) { id = {.name = t}; }
  void k16(std::string_view t) { std::swap(cur, t); }
  void k17(std::string_view t) { cur = t.empty() ? cur : t; }
  void k18(std::string_view t) { std::fill(v.begin(), v.end(), t); }
  void k19(std::string_view t) { std::for_each(v.begin(), v.end(), [&](std::string_view &x) { x = t; }); }
  void k20(std::string_view t) { puts2(&v, t); }
  void k21(std::string_view t) { Id x; x.name = t; id = x; }
  void k22(std::string_view t) { auto [a, b] = std::pair(t, 1); cur = a; }
  void k23(std::string_view t) { [&](std::vector<std::string_view> &o) { o.push_back(t); }(v); }
  void k24(std::string_view t) { std::string_view u; u = t; u.remove_prefix(1); v.insert(v.begin(), u); }
  void k25(std::string_view t, int n) { if (n > 0) k26(t, n - 1); }
  void k26(std::string_view t, int n = 0) { if (n == 0) cur = t; else k25(t, n - 1); }
  void k27(std::string_view t) { std::span<std::string_view> s(v); s[0] = t; }
  void k28(std::string_view t) { *v.begin() = t; }
  void k29(std::string_view t) { struct L { P *p; void go(std::string_view s) { p->cur = s; } } l{this}; l.go(t); }
  void k30(std::string_view t) { [&] { Adds a{&v}; a.add(t); }(); }
  void k31(std::string_view t) { v.resize(9, t); }
  void k32(std::string_view t) { auto g = [&](std::string_view s) { cur = s; }; g(t); } // expected-error {{'this->cur' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
  void k33(std::string_view t) { v = {t, t}; }
  void k34(std::string_view t) { std::ranges::copy(std::vector{t}, std::back_inserter(v)); }
  void k35(std::string_view t) { raw = t.data(); }
  void k36(std::string_view t) { Raw r; r.at = t.data(); raws.push_back(r); }
  void k37(std::string_view t) { Raw r{t.data()}; raws.push_back(r); }
  P &k38(std::string_view t) { k1(t); return *this; }
  void k39(std::string_view t) { auto it = v.begin(); *it = t; }
  void k40(std::string_view t) { std::exchange(cur, t); }
  void n1(std::string_view t) { if (cur == t) v.clear(); }
  bool n2(std::string_view t) const { return same(v, t); }
  void n3(std::string_view t) { std::string s(t); s += t; m[cur] = s.size(); }
  int n4(std::string_view t) { std::vector<std::string_view> w; w.push_back(t); return w.size() + v.size(); }
  void n5(std::string_view t) { if (cb) cb(t); }
  bool n6(std::string_view t) { return std::any_of(v.begin(), v.end(), [&](std::string_view x) { return x == t; }); }
  bool n7(std::string_view t, int n) { return n > 0 ? n8(t, n - 1) : cur == t; }
  bool n8(std::string_view t, int n) { return n7(t, n); }
  bool n9(std::string_view t) { cur = v[0]; return cur.starts_with(t); }
};
void out1(P &p, std::string_view t) { p.k1(t); }
void out2(P &p, std::string_view t) { p.n1(t); }
struct Q { P p; std::string_view z;
  void b1(const std::string &s) { p.k1(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b2(const std::string &s) { p.k2(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b3(const std::string &s) { p.k3(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b4(const std::string &s) { p.k4(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b5(const std::string &s) { p.k5(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b6(const std::string &s) { p.k6(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b7(const std::string &s) { p.k7(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b8(const std::string &s) { p.k8(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b9(const std::string &s) { p.k9(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b10(const std::string &s) { p.k10(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b11(const std::string &s) { p.k11(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b12(const std::string &s) { p.k12(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b13(const std::string &s) { p.k13(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b14(const std::string &s) { p.k14(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b15(const std::string &s) { p.k15(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b16(const std::string &s) { p.k16(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b17(const std::string &s) { p.k17(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b18(const std::string &s) { p.k18(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b19(const std::string &s) { p.k19(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b20(const std::string &s) { p.k20(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b21(const std::string &s) { p.k21(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b22(const std::string &s) { p.k22(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b23(const std::string &s) { p.k23(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b24(const std::string &s) { p.k24(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b26(const std::string &s) { p.k26(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b27(const std::string &s) { p.k27(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b28(const std::string &s) { p.k28(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b29(const std::string &s) { p.k29(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b30(const std::string &s) { p.k30(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b31(const std::string &s) { p.k31(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b32(const std::string &s) { p.k32(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b33(const std::string &s) { p.k33(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b34(const std::string &s) { p.k34(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b35(const std::string &s) { p.k35(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b36(const std::string &s) { p.k36(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b37(const std::string &s) { p.k37(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b38(const std::string &s) { p.k38(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b39(const std::string &s) { p.k39(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void b40(const std::string &s) { p.k40(s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void c1(const std::string &s) { p.n1(s + "x"); p.n2(s + "y"); p.n3(s + "x"); p.n4(s + "x"); p.n5(s + "x"); p.n6(s + "x"); p.n7(s + "x", 2); p.n9(s + "x"); }
  void d1(const std::string &s) { out1(p, s + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void d2(const std::string &s) { out2(p, s + "x"); }
};
int e1() { P p; { std::string s = "abc"; p.k1(s); } return p.v[0].size(); } // expected-error {{'p' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int e2() { P p; { std::string s = "abc"; p.n1(s); } return p.v.size(); }
int e3() { P p; { std::string s = "abc"; out1(p, s); } return p.v[0].size(); } // expected-error {{'p' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int e4() { P p; { std::string s = "abc"; out2(p, s); } return p.v.size(); }
