// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 211: a lambda that keeps a view of what it is given is
// judged where it is called; so its function has to see everything that calls
// it.
#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>
#include <weavec.h>
namespace w63 {
struct Num { int v; }; struct Fun { std::string_view name; std::vector<int> xs; };
struct Node { int at; std::variant<Num, Fun> v; std::string_view title; };
template <class... F> struct Match : F... { using F::operator()...; };
class C1 { public: std::vector<std::string_view> scope_; std::vector<const Node *> seen_;
  void d(const Node &n) { scope_.push_back(n.title); }
  void g(const Node &n) { if (auto *f = std::get_if<Fun>(&n.v)) scope_.push_back(f->name); }
  void h(const Node &n) { std::visit(Match{[&](const Num &) {}, [&](const Fun &f) { scope_.push_back(f.name); }}, n.v); }
  void i(const Node &n) { std::visit([&](const auto &f) { if constexpr (requires { f.name; }) scope_.push_back(f.name); }, n.v); }
  void j(const Node &WEAVEC_ESCAPES n) { std::visit(Match{[&](const Num &) {}, [&](const Fun &f) { scope_.push_back(f.name); }}, n.v); }
  void k(const Node &n) { auto add = [&](const Fun &f) { scope_.push_back(f.name); }; add(std::get<Fun>(n.v)); }
};
} // namespace w63
namespace w64 {
struct Node; using Ptr = std::unique_ptr<Node>;
struct Num { int v; }; struct Fun { std::string_view name; Ptr body; };
struct Node { int at; std::variant<Num, Fun> v; };
template <class... F> struct Match : F... { using F::operator()...; };
class C1 { public: std::vector<std::string_view> scope_;
  void g(const Node &n) { if (auto *f = std::get_if<Fun>(&n.v)) scope_.push_back(f->name); }
  void h(const Node &n) { std::visit(Match{[&](const Num &) {}, [&](const Fun &f) { scope_.push_back(f.name); }}, n.v); }
  int j(const Node &n) { return std::visit(Match{[&](const Num &) { return 1; }, [&](const Fun &f) { scope_.push_back(f.name); int r = j(*f.body); scope_.pop_back(); return r; }}, n.v); }
  int k(const Node &n) { if (auto *f = std::get_if<Fun>(&n.v)) { scope_.push_back(f->name); int r = k(*f->body); scope_.pop_back(); return r; } return 1; }
};
} // namespace w64
namespace w65 {
struct Num { int v; }; struct Fun { std::string_view name; std::vector<int> xs; };
struct Node { int at; std::variant<Num, Fun> v; std::string_view title; };
struct Own { std::string text; std::string_view name; };
template <class... F> struct Match : F... { using F::operator()...; };
class C1 { public: std::vector<std::string_view> scope_;
  void d() { std::string s = "a"; Node n{0, Fun{s, {}}, s}; scope_.push_back(n.title); } // expected-error {{a borrow of 's' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
  void e() { std::string s = "a"; Node n{0, Fun{s, {}}, s}; std::visit(Match{[&](const Num &) {}, [&](const Fun &f) { scope_.push_back(f.name); }}, n.v); } // expected-error {{a borrow of 's' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
  void f() { std::string s = "a"; Node n{0, Fun{s, {}}, s}; std::visit([&](const auto &f) { if constexpr (requires { f.name; }) scope_.push_back(f.name); }, n.v); } // expected-error {{a borrow of 's' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
  void g() { std::string s = "a"; Node n{0, Fun{s, {}}, s}; auto add = [&](const Fun &f) { scope_.push_back(f.name); }; add(std::get<Fun>(n.v)); } // expected-error {{a borrow of 's' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
  void h() { std::string s = "a"; Node n{0, Fun{s, {}}, s}; auto add = [&](const Node &f) { scope_.push_back(f.title); }; add(n); } // expected-error {{a borrow of 's' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
  void i() { std::string s = "a"; Own n{"b", s}; auto add = [&](const Own &f) { scope_.push_back(f.name); }; add(n); } // expected-error {{a borrow of 's' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
  void j(const Own &n) { auto add = [&](const Own &f) { scope_.push_back(f.name); }; add(n); }
  void k(const Own &n) { auto add = [&](const Own &f) { scope_.push_back(f.text); }; add(n); } // expected-error {{'this->scope_' would keep a borrow of the parameter 'f.text', which is lent for the call only [weavec-safe:escape]}}
  void l() { Own n{"b", "a"}; auto add = [&](const Own &f) { scope_.push_back(f.text); }; add(n); } // expected-error {{'this->scope_' would keep a borrow of the parameter 'f.text', which is lent for the call only [weavec-safe:escape]}}
  void m(const Own &n) { scope_.push_back(n.text); } // expected-error {{'this->scope_' would keep a borrow of the parameter 'n.text', which is lent for the call only [weavec-safe:escape]}}
  void o(const Own &n) { scope_.push_back(n.name); }
  void p(const std::vector<Own> &ns) { for (const Own &n : ns) scope_.push_back(n.name); }
  void q(const std::vector<Own> &ns) { for (const Own &n : ns) scope_.push_back(n.text); } // expected-error {{'this->scope_' would keep a borrow of the parameter 'ns', which is lent for the call only [weavec-safe:escape]}}
};
} // namespace w65
namespace w66 {
struct Own { std::string text; std::string_view name; };
void run(const std::function<void(std::string_view)> &f);
void keep(std::function<void(std::string_view)> WEAVEC_ESCAPES f);
template <class F> void tpl(F f) { std::string s = "a"; f(s); }
class C1 { public: std::vector<std::string_view> scope_; std::function<void(std::string_view)> cb_;
  void a() { run([this](std::string_view s) { scope_.push_back(s); }); } // expected-error {{the lambda keeps what 'run' gives it in 'this->scope_', and 'run' may end it before it returns [weavec-safe:escape]}}
  void b() { cb_ = [this](std::string_view s) { scope_.push_back(s); }; } // expected-error {{the lambda is kept by 'this->cb_' and captures 'this' [weavec-safe:escape]}}
  auto c() { return [this](std::string_view s) { scope_.push_back(s); }; } // expected-error {{the lambda keeps what it is given in 'this->scope_', and this function does not see all that calls it [weavec-safe:escape]}}
  void d() { tpl([this](std::string_view s) { scope_.push_back(s); }); } // expected-error {{the lambda keeps what 'tpl' gives it in 'this->scope_', and 'tpl' may end it before it returns [weavec-safe:escape]}}
  void e() { std::function<void(std::string_view)> f = [this](std::string_view s) { scope_.push_back(s); }; std::string t = "a"; f(t); } // expected-error {{a borrow of 't' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
  void g() { auto f = [this](std::string_view s) { scope_.push_back(s); }; auto h = [&](std::string_view s) { f(s); }; std::string t = "a"; h(t); } // expected-error {{a borrow of 't' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
  void h(std::string_view t) { auto f = [this](std::string_view s) { scope_.push_back(s); }; auto h = [&](std::string_view s) { f(s); }; h(t); }
  void i(std::string_view t) { auto f = [this](std::string_view s) { scope_.push_back(s); }; auto g = f; g(t); }
  void j() { auto f = [this](std::string_view s) { scope_.push_back(s); }; auto g = f; g(std::string("a")); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
  void k() { [this](std::string_view s) { scope_.push_back(s); }(std::string("a")); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
};
} // namespace w66
namespace w67 {
struct Own { std::string text; std::string_view name; };
void run(const std::function<void(const Own &)> &f);
void keep(std::function<void(const Own &)> WEAVEC_ESCAPES f);
template <class F> void tpl(F f) { std::string q = "a"; Own s{"b", q}; f(s); }
class C1 { public: std::vector<std::string_view> scope_; std::function<void(const Own &)> cb_;
  void a() { run([this](const Own &s) { scope_.push_back(s.name); }); } // expected-error {{the lambda keeps what 'run' gives it in 'this->scope_', and 'run' may end it before it returns [weavec-safe:escape]}}
  void b() { cb_ = [this](const Own &s) { scope_.push_back(s.name); }; } // expected-error {{the lambda is kept by 'this->cb_' and captures 'this' [weavec-safe:escape]}}
  auto c() { return [this](const Own &s) { scope_.push_back(s.name); }; } // expected-error {{the lambda keeps what it is given in 'this->scope_', and this function does not see all that calls it [weavec-safe:escape]}}
  void d() { tpl([this](const Own &s) { scope_.push_back(s.name); }); } // expected-error {{the lambda keeps what 'tpl' gives it in 'this->scope_', and 'tpl' may end it before it returns [weavec-safe:escape]}}
  void e() { std::function<void(const Own &)> f = [this](const Own &s) { scope_.push_back(s.name); }; std::string q = "a"; Own t{"b", q}; f(t); } // expected-error {{a borrow of 'q' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
  void g() { auto f = [this](const Own &s) { scope_.push_back(s.name); }; auto h = [&](const Own &s) { f(s); }; std::string q = "a"; Own t{"b", q}; h(t); } // expected-error {{a borrow of 'q' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
  void h(const Own &t) { auto f = [this](const Own &s) { scope_.push_back(s.name); }; auto h = [&](const Own &s) { f(s); }; h(t); }
  void i(const Own &t) { auto f = [this](const Own &s) { scope_.push_back(s.name); }; auto g = f; g(t); }
  void j() { auto f = [this](const Own &s) { scope_.push_back(s.name); }; auto g = f; g(Own{"b", std::string("a")}); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
  void k() { [this](const Own &s) { scope_.push_back(s.name); }(Own{"b", std::string("a")}); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->scope_', which outlives it [weavec-safe:escape]}}
};
} // namespace w67
namespace w68 {
#define K [this](std::string_view s) { last_ = s; return 1; }
using V = std::vector<std::string>;
class C1 { public: std::string_view last_; 
  auto a() { return K; } // expected-error {{the lambda keeps what it is given in 'this->last_', and this function does not see all that calls it [weavec-safe:escape]}}
  auto b() { auto f = K; return f; } // expected-error {{the lambda keeps what it is given in 'this->last_', and this function does not see all that calls it [weavec-safe:escape]}}
  auto c() { return std::make_pair(K, 1); } // expected-error {{the lambda keeps what it is given in 'this->last_', and this function does not see all that calls it [weavec-safe:escape]}}
  auto d() { return std::tuple(1, K); } // expected-error {{the lambda keeps what it is given in 'this->last_', and this function does not see all that calls it [weavec-safe:escape]}}
  auto e() { auto f = K; return [f](std::string_view s) { return f(s); }; } // expected-error {{the lambda keeps what it is given in 'this->last_', and this function does not see all that calls it [weavec-safe:escape]}}
  auto f() { return std::bind(K, std::placeholders::_1); } // expected-error {{the lambda keeps what it is given in 'this->last_', and this function does not see all that calls it [weavec-safe:escape]}}
  auto g() { return std::views::transform(K); } // expected-error {{the lambda keeps what it is given in 'this->last_', and this function does not see all that calls it [weavec-safe:escape]}}
  void h() { V v{"a"}; int n = 0; for (int x : v | std::views::transform(K)) n += x; } // expected-error {{the lambda keeps what it is given in 'this->last_', and this function does not see all that calls it [weavec-safe:escape]}}
  void i() { V v{"a"}; auto w = std::views::transform(v, K); int n = 0; for (int x : w) n += x; } // expected-error {{a borrow of 'v' is stored in 'this->last_', which outlives it [weavec-safe:escape]}}
  void j() { V v{"a"}; std::ranges::for_each(v, K); } // expected-error {{a borrow of 'v' is stored in 'this->last_', which outlives it [weavec-safe:escape]}}
  void k(const V &v) { std::ranges::for_each(v, K); } // expected-error {{'this->last_' would keep a borrow of the parameter 'v', which is lent for the call only [weavec-safe:escape]}}
  void l(const std::vector<std::string_view> &v) { std::ranges::for_each(v, K); }
  void m(const std::vector<std::string_view> &v) { int n = 0; for (int x : v | std::views::transform(K)) n += x; } // expected-error {{the lambda keeps what it is given in 'this->last_', and this function does not see all that calls it [weavec-safe:escape]}}
  auto n() { std::vector v{K}; return v; } // expected-error {{the lambda keeps what it is given in 'this->last_', and this function does not see all that calls it [weavec-safe:escape]}}
  auto o() { std::optional f{K}; return f; } // expected-error {{the lambda keeps what it is given in 'this->last_', and this function does not see all that calls it [weavec-safe:escape]}}
  void q() { auto t = std::make_tuple(K); std::string s = "a"; std::get<0>(t)(s); } // expected-error {{the lambda keeps what it is given in 'this->last_', and this function does not see all that calls it [weavec-safe:escape]}}
  void r() { auto t = std::make_tuple(K); std::string s = "a"; std::apply([&](auto &f) { f(s); }, t); } // expected-error {{the lambda keeps what it is given in 'this->last_', and this function does not see all that calls it [weavec-safe:escape]}}
  auto s() { return std::make_unique<std::function<int(std::string_view)>>(K); } // expected-error {{what is returned may hold a borrow of 'this object', and its type 'std::unique_ptr<std::function<int (std::string_view)>>' does not show it [weavec-safe:escape]}}
};
} // namespace w68
