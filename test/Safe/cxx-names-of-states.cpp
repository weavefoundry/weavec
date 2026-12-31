// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 250: what a function returns that gives a literal, or a
// row of a constant table, for what it is given is no view of that, and
// numbers that a lambda stores refer to nothing. And visitors of nodes whose
// result is of what they captured.
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <weavec.h>
namespace names {
struct A {}; struct B { std::string s; };
using V = std::variant<A, B>;
template <typename... Fs> struct Overload : Fs... { using Fs::operator()...; };
std::string_view n1(const V &v) { return std::holds_alternative<A>(v) ? "a" : "b"; }
std::string_view n2(const V &v) { if (v.index() == 0) return "a"; return "b"; }
std::string_view n3(const V &v) { switch (v.index()) { case 0: return "a"; default: return "b"; } }
std::string_view n4(const V &v) { return std::visit([](const auto &) -> std::string_view { return "x"; }, v); }
std::string_view n5(const V &v) { return std::visit(Overload{[](const A &) -> std::string_view { return "a"; }, [](const B &) -> std::string_view { return "b"; }}, v); }
std::string_view n6(const V &v) { static constexpr std::string_view names[] = {"a", "b"}; return names[v.index()]; }
std::string_view n7(const V &v) { return std::visit(Overload{[](const A &) { return "a"; }, [](const B &) { return "b"; }}, v); }
std::string_view n8(const V &v) { std::string_view out = "a"; if (v.index() == 1) out = "b"; return out; }
std::string_view s1(const V &v) { if (const B *b = std::get_if<B>(&v)) return b->s; return "a"; }
std::string_view s2(const V &v) { return std::visit(Overload{[](const A &) -> std::string_view { return "a"; }, [](const B &b) -> std::string_view { return b.s; }}, v); }
std::string_view s3(const V &v) { return std::visit([](const auto &x) -> std::string_view { if constexpr (requires { x.s; }) return x.s; else return ""; }, v); }
struct O { V v; int n = 0; };
int f1(O &o) { std::string_view s = n1(o.v); o.v = B{"x"}; return s.size(); }
int f2(O &o) { std::string_view s = n2(o.v); o.v = B{"x"}; return s.size(); }
int f3(O &o) { std::string_view s = n3(o.v); o.v = B{"x"}; return s.size(); }
int f4(O &o) { std::string_view s = n4(o.v); o.v = B{"x"}; return s.size(); }
int f5(O &o) { std::string_view s = n5(o.v); o.v = B{"x"}; return s.size(); }
int f6(O &o) { std::string_view s = n6(o.v); o.v = B{"x"}; return s.size(); }
int f7(O &o) { std::string_view s = n7(o.v); o.v = B{"x"}; return s.size(); }
int f8(O &o) { std::string_view s = n8(o.v); o.v = B{"x"}; return s.size(); }
int g1(O &o) { std::string_view s = s1(o.v); o.v = B{"x"}; return s.size(); } // expected-error {{'s' points into 'o.v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
int g2(O &o) { std::string_view s = s2(o.v); o.v = B{"x"}; return s.size(); } // expected-error {{'s' points into 'o.v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
int g3(O &o) { std::string_view s = s3(o.v); o.v = B{"x"}; return s.size(); } // expected-error {{'s' points into 'o.v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
void each(const std::function<void(const O &)> &f);
int h1() { std::map<std::string_view, int> by; each([&](const O &o) { ++by[n1(o.v)]; }); return by.size(); }
int h2() { std::map<std::string_view, int> by; each([&](const O &o) { ++by[n5(o.v)]; }); return by.size(); }
int h3() { std::map<std::string_view, int> by; each([&](const O &o) { ++by[s1(o.v)]; }); return by.size(); } // expected-error {{the lambda keeps what 'each' gives it in 'by', and 'each' may end it before it returns [weavec-safe:escape]}}
int h4() { std::map<std::string_view, int> by; std::vector<O> l(2); for (const O &o : l) ++by[n5(o.v)]; l.clear(); return by.size(); }
int h5() { std::map<std::string_view, int> by; each([&](const O &o) { auto &[a, b] = *by.emplace(n1(o.v), 0).first; ++b; }); return by.size(); }
constexpr std::string_view table[] = {"x", "y"};
int h6() { std::map<std::string_view, int> by; each([&](const O &o) { ++by[table[o.n]]; }); return by.size(); }
int h7() { std::map<std::string_view, int> by; each([&](const O &o) { const auto k = n5(o.v); by.try_emplace(k, o.n); }); return by.size(); }
int h8() { std::vector<const int *> by; each([&](const O &o) { by.push_back(&o.n); }); return by.size(); } // expected-error {{the address of 'o' is kept by 'push_back', and 'h8' only borrows it [weavec-safe:escape]}} // expected-error {{the lambda keeps what 'each' gives it in 'by', and 'each' may end it before it returns [weavec-safe:escape]}}
int h9() { std::vector<std::string_view> by; each([&](const O &o) { by.push_back(s2(o.v)); }); return by.size(); } // expected-error {{the lambda keeps what 'each' gives it in 'by', and 'each' may end it before it returns [weavec-safe:escape]}}
const int &pick(const O &o, int n) { return n ? o.n : *&o.n; }
int h10() { std::vector<const int *> by; each([&](const O &o) { by.push_back(&pick(o, 1)); }); return by.size(); } // expected-error {{the lambda keeps what 'each' gives it in 'by', and 'each' may end it before it returns [weavec-safe:escape]}}
struct Shape { virtual ~Shape() = default; virtual std::string_view name() const = 0; int id = 0; std::string label; std::string_view kind() const { return "k"; } std::string_view lab() const { return label; } };
int k1(std::vector<std::unique_ptr<Shape>> &v) { std::string_view k = v[0]->kind(); v.clear(); return k.size(); }
int k2(std::vector<std::unique_ptr<Shape>> &v) { std::string_view k = v[0]->lab(); v.clear(); return k.size(); } // expected-error {{'k' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int k3(std::vector<std::unique_ptr<Shape>> &v) { std::string_view k = v[0]->name(); v.clear(); return k.size(); } // expected-error {{'k' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
const char *c1(const V &v) { return v.index() ? "a" : "b"; }
int k4(O &o) { const char *k = c1(o.v); o.v = B{"x"}; return k[0]; }
std::string_view n9(const V &v, std::string_view other) { return v.index() ? "a" : other; }
int k5(O &o) { std::string s = "x"; std::string_view k = n9(o.v, s); o.v = B{"x"}; return k.size(); }
int k6(O &o) { std::string s = "x"; std::string_view k = n9(o.v, s); s = "y"; return k.size(); } // expected-error {{'k' points into 's', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
std::string_view n10(const std::string &a, const std::string &b WEAVEC_LIFETIMEBOUND) { return a.empty() ? "e" : std::string_view(b); }
int k7() { std::string a, b; std::string_view k = n10(a, b); a = "z"; return k.size(); }
int k8() { std::string a, b; std::string_view k = n10(a, b); b = "z"; return k.size(); } // expected-error {{'k' points into 'b', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
struct Ptr { const int *p = nullptr; explicit Ptr(const int &n) : p(&n) {} }; // expected-error {{the address of 'n' is kept by 'p', and 'Ptr' only borrows it [weavec-safe:escape]}}
int h11() { std::vector<Ptr> by; each([&](const O &o) { by.emplace_back(o.n); }); return by.size(); } // expected-error {{the lambda keeps what 'each' gives it in 'by', and 'each' may end it before it returns [weavec-safe:escape]}}
int h12() { std::vector<std::reference_wrapper<const int>> by; each([&](const O &o) { by.emplace_back(o.n); }); return by.size(); } // expected-error {{the lambda keeps what 'each' gives it in 'by', and 'each' may end it before it returns [weavec-safe:escape]}}
int h13() { std::map<int, const int *> by; each([&](const O &o) { by.emplace(1, &o.n); }); return by.size(); } // expected-error {{the address of 'o' is kept by 'emplace', and 'h13' only borrows it [weavec-safe:escape]}} // expected-error {{the lambda keeps what 'each' gives it in 'by', and 'each' may end it before it returns [weavec-safe:escape]}}
int h14() { std::vector<std::pair<std::string_view, long>> by; each([&](const O &o) { by.emplace_back(n1(o.v), o.n); }); return by.size(); }
} // namespace names
namespace visitors {
template <class... Ts> struct overloaded : Ts... { using Ts::operator()...; };
struct Node; using P = std::unique_ptr<Node>;
struct Scan { std::string table; }; struct Lim { P input; int n = 0; }; struct Join { P l, r; };
struct Node { std::variant<Scan, Lim, Join> op; };
using Cat = std::map<std::string, std::vector<std::string>, std::less<>>;
using Set = std::set<std::string_view>;
Set c1(const Node &n, const Cat &c WEAVEC_LIFETIMEBOUND) { return std::visit([&](const auto &) { return Set(); }, n.op); }
Set c2(const Node &n, const Cat &c WEAVEC_LIFETIMEBOUND) { return std::visit([&](const auto &) { Set out; for (const auto &[k, v] : c) out.insert(k); return out; }, n.op); }
Set c3(const Node &n, const Cat &c WEAVEC_LIFETIMEBOUND) { return std::visit(overloaded{[&](const Scan &s) { Set out; if (auto it = c.find(s.table); it != c.end()) out.insert(it->second.begin(), it->second.end()); return out; }, [&](const auto &) { return Set(); }}, n.op); }
Set c4(const Node &n, const Cat &c WEAVEC_LIFETIMEBOUND) { return std::visit(overloaded{[&](const Lim &s) { return c4(*s.input, c); }, [&](const auto &) { return Set(); }}, n.op); }
Set c5(const Node &n, const Cat &c WEAVEC_LIFETIMEBOUND) { return std::visit(overloaded{[&](const Lim &s) { Set out; for (std::string_view x : c5(*s.input, c)) out.insert(x); return out; }, [&](const auto &) { return Set(); }}, n.op); }
Set c6(const Node &n, const Cat &c WEAVEC_LIFETIMEBOUND) { return std::visit(overloaded{[&](const Join &j) { auto l = c6(*j.l, c); l.merge(c6(*j.r, c)); return l; }, [&](const auto &) { return Set(); }}, n.op); }
Set d1(const Node &n, const Cat &c WEAVEC_LIFETIMEBOUND) { return std::visit(overloaded{[&](const Scan &s) { return Set{s.table}; }, [&](const auto &) { return Set(); }}, n.op); } // expected-error {{what is returned points into 'n.op', which is not marked WEAVEC_LIFETIMEBOUND [weavec-safe:escape]}}
Set d2(const Node &n WEAVEC_LIFETIMEBOUND, const Cat &c) { return std::visit(overloaded{[&](const Lim &s) { return d2(*s.input, c); }, [&](const Scan &s) { return Set{s.table}; }, [&](const Join &) { return Set(); }}, n.op); }
Set d3(const Node &n, const Cat &c WEAVEC_LIFETIMEBOUND) { return std::visit(overloaded{[&](const Lim &s) { return d2(*s.input, c); }, [&](const auto &) { return Set(); }}, n.op); } // expected-error {{what is returned points into 'n.op', which is not marked WEAVEC_LIFETIMEBOUND [weavec-safe:escape]}}
Set e1(const Node &n, const Cat &c WEAVEC_LIFETIMEBOUND) { if (auto *l = std::get_if<Lim>(&n.op)) return e1(*l->input, c); return {}; }
Set e2(const Node &n, const Cat &c WEAVEC_LIFETIMEBOUND) { Set out = e1(n, c); if (auto *j = std::get_if<Join>(&n.op)) { out.merge(e2(*j->l, c)); out.merge(e2(*j->r, c)); } return out; }
} // namespace visitors
