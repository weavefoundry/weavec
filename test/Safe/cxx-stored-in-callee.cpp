// RFC 0053 (amendment 64): the ways in which a member function stores the view
// it is given, each found in its body: its caller's temporary would not last.
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
#include <algorithm>
#include <array>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <queue>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <variant>
#include <vector>
struct Base { std::string_view base; void put(std::string_view t) { base = t; } };
struct Id { std::string_view name; void set(std::string_view t) { name = t; } };
inline std::string_view pick(std::string_view a, std::string_view b) { return a.empty() ? b : a; }
struct P : Base {
  std::string_view cur, other; std::vector<std::string_view> v; std::map<int, std::string_view> m; std::optional<std::string_view> o;
  std::variant<int, std::string_view> var; std::queue<std::string_view> q; std::array<std::string_view, 2> a; std::string_view c[2]; Id id; int n = 0; std::string_view *where = nullptr;
  std::unique_ptr<std::string_view> owned;
  std::string_view &slot() { return cur; }
  void keep(std::string_view t) { cur = t; }
  void s0(std::string_view t) { slot() = t; }
  void s1(std::string_view t) { std::tie(cur, n) = std::pair(t, 1); }
  void s2(std::string_view t) { o = t; }
  void s3(std::string_view t) { o.emplace(t); }
  void s4(std::string_view t) { v.at(0) = t; }
  void s5(std::string_view t) { m.insert_or_assign(1, t); }
  void s6(std::string_view t) { m.try_emplace(1, t); }
  void s7(std::string_view t) { (n ? cur : other) = t; }
  void s8(std::string_view t) { cur.swap(t); }
  void s9(std::string_view t) { *where = t; }
  void s10(std::string_view t) { static_cast<Base &>(*this).base = t; }
  void s11(std::string_view t) { var = t; }
  void s12(std::string_view t) { var.emplace<1>(t); }
  void s13(std::string_view t) { std::generate(v.begin(), v.end(), [&] { return t; }); }
  void s14(std::string_view t) { std::transform(v.begin(), v.end(), v.begin(), [&](auto) { return t; }); }
  void s15(std::string_view t) { std::ranges::transform(v, v.begin(), [&](auto) { return t; }); }
  void s16(std::string_view t) { std::ranges::transform(v, std::back_inserter(v), [t](auto) { return t.substr(1); }); } // expected-error {{'this->v' is read while 'operator()' adds to the container that it is in [weavec-safe:call-alias]}}
  void s17(std::string_view t) { q.push(t); }
  void s18(std::string_view t) { v.assign(3, t); }
  void s19(std::string_view t) { std::fill_n(std::back_inserter(v), 2, t); }
  void s20(std::string_view t) { *std::back_inserter(v)++ = t; }
  void s21(std::string_view t) { std::swap(v[0], t); }
  void s22(std::string_view t) { a[0] = t; }
  void s23(std::string_view t) { c[0] = t; }
  void s24(std::string_view t) { id.set(t); }
  void s25(std::string_view t) { put(t); }
  void s26(std::string_view t) { Base::put(t); }
  void s27(std::string_view t) { std::ranges::fill(v, t); }
  void s28(std::string_view t) { v.insert(v.end(), {t, t}); }
  void s29(std::string_view t) { auto s = std::span(v); s.front() = t; }
  void s30(std::string_view t) { auto r = std::ref(cur); r.get() = t; }
  void s31(std::string_view t) { auto *p = &cur; *p = t; }
  void s32(std::string_view t) { auto p = &Base::base; this->*p = t; }
  void s33(std::string_view t) { std::invoke(&P::keep, this, t); }
  void s34(std::string_view t) { std::invoke(&P::keep, *this, t); }
  void s36(std::string_view t) { (this->*&P::keep)(t); }
  void s37(std::string_view t) { for (auto &[k, x] : m) x = t; }
  void s38(std::string_view t) { std::vector<std::string_view> w; w.push_back(t); v.swap(w); }
  void s39(std::string_view t) { std::vector<std::string_view> w; w.push_back(t); v = std::move(w); }
  void s40(std::string_view t) { std::pair<int, std::string_view> w(1, t); cur = w.second; }
  void s41(std::string_view t) { struct In { std::string_view x; } in{t}; cur = in.x; }
  void s42(std::string_view t) { auto l = [t] { return t; }; cur = l(); }
  void s43(std::string_view t) { auto l = [&](std::string_view &to) { to = t; }; l(cur); }
  void s44(std::string_view t) { auto l = [&](std::string_view &to) { to = t; }; std::ranges::for_each(v, l); }
  void s45(std::string_view t) { if (auto it = m.find(1); it != m.end()) it->second = t; }
  void s46(std::string_view t) { cur = std::string_view(t.begin(), t.end()); }
  void s47(std::string_view t) { cur = {t.data(), t.size()}; }
  void s48(std::string_view t) { cur = std::max(cur, t); }
  void s49(std::string_view t) { cur = pick(cur, t); }
  void s50(std::string_view t) { std::unique_ptr<std::string_view> u = std::make_unique<std::string_view>(t); cur = *u; }
  void s51(std::string_view t) { owned = std::make_unique<std::string_view>(t); }
  void s52(std::string_view t) { *owned = t; }
  void s54(std::string_view t) { try { cur = t; } catch (...) {} }
  void s55(std::string_view t) { switch (n) { case 1: cur = t; break; default: break; } }
  void s56(std::string_view t) { while (n-- > 0) { other = cur; cur = t; t.remove_prefix(1); } }
  void s57(std::string_view t) { std::copy_n(&t, 1, std::back_inserter(v)); }
  void s58(std::string_view t) { v.push_back(std::move(t)); }
  void s59(std::string_view t) { std::ranges::copy(std::views::single(t), std::back_inserter(v)); }
  void s61(std::string_view t) { std::construct_at(&cur, t); }
  void s62(std::string_view t) { std::sort(v.begin(), v.end(), [&](auto x, auto y) { cur = t; return x < y; }); }
  void s63(std::string_view t) { std::visit([&](auto &x) { if constexpr (std::is_same_v<std::decay_t<decltype(x)>, std::string_view>) x = t; }, var); }
  void s64(std::string_view t) { std::get<1>(var) = t; }
  void s66(std::string_view t) { [self = this, t] { self->cur = t; }(); }
  void s67(std::string_view t) { [&, self = this] { self->keep(t); }(); }
};
struct Q { P p;
  void q0(const std::string &x) { p.s0(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q1(const std::string &x) { p.s1(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q2(const std::string &x) { p.s2(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q3(const std::string &x) { p.s3(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q4(const std::string &x) { p.s4(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q5(const std::string &x) { p.s5(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q6(const std::string &x) { p.s6(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q7(const std::string &x) { p.s7(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q8(const std::string &x) { p.s8(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q9(const std::string &x) { p.s9(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q10(const std::string &x) { p.s10(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q11(const std::string &x) { p.s11(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q12(const std::string &x) { p.s12(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q13(const std::string &x) { p.s13(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q14(const std::string &x) { p.s14(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q15(const std::string &x) { p.s15(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q16(const std::string &x) { p.s16(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q17(const std::string &x) { p.s17(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q18(const std::string &x) { p.s18(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q19(const std::string &x) { p.s19(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q20(const std::string &x) { p.s20(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q21(const std::string &x) { p.s21(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q22(const std::string &x) { p.s22(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q23(const std::string &x) { p.s23(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q24(const std::string &x) { p.s24(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q25(const std::string &x) { p.s25(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q26(const std::string &x) { p.s26(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q27(const std::string &x) { p.s27(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q28(const std::string &x) { p.s28(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q29(const std::string &x) { p.s29(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q30(const std::string &x) { p.s30(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q31(const std::string &x) { p.s31(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q32(const std::string &x) { p.s32(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q33(const std::string &x) { p.s33(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q34(const std::string &x) { p.s34(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q36(const std::string &x) { p.s36(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q37(const std::string &x) { p.s37(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q38(const std::string &x) { p.s38(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q39(const std::string &x) { p.s39(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q40(const std::string &x) { p.s40(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q41(const std::string &x) { p.s41(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q42(const std::string &x) { p.s42(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q43(const std::string &x) { p.s43(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q44(const std::string &x) { p.s44(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q45(const std::string &x) { p.s45(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q46(const std::string &x) { p.s46(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q47(const std::string &x) { p.s47(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q48(const std::string &x) { p.s48(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q49(const std::string &x) { p.s49(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q50(const std::string &x) { p.s50(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q51(const std::string &x) { p.s51(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q52(const std::string &x) { p.s52(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q54(const std::string &x) { p.s54(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q55(const std::string &x) { p.s55(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q56(const std::string &x) { p.s56(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q57(const std::string &x) { p.s57(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q58(const std::string &x) { p.s58(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q59(const std::string &x) { p.s59(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q61(const std::string &x) { p.s61(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q62(const std::string &x) { p.s62(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q63(const std::string &x) { p.s63(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q64(const std::string &x) { p.s64(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q66(const std::string &x) { p.s66(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
  void q67(const std::string &x) { p.s67(x + "x"); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'this->p', which outlives it [weavec-safe:escape]}}
};
