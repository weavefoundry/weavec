// RFC 0053, amendments 39 and 40: what a lambda's body leaves in the views it
// captured, what a library function hands a lambda, and what an object with a
// view and a destructor borrows.
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

void use(const auto &...);
std::string name(int i);
struct Header { std::string name; std::string_view value; };

// A local of the body.
void localPointer() { int *p = nullptr; auto f = [&] { int x = 0; p = &x; }; f(); use(*p); } // expected-error {{a borrow of 'x' is stored in 'p', which outlives it [weavec-safe:escape]}}
void localText() { std::string_view p; auto f = [&] { std::string x = "a"; p = x; }; f(); use(p); } // expected-error {{a borrow of 'x' is stored in 'p', which outlives it [weavec-safe:escape]}}
void localAdded() { std::vector<std::string_view> p; auto f = [&] { std::string x = "a"; p.push_back(x); }; f(); use(p); } // expected-error {{a borrow of 'x' is stored in 'p', which outlives it [weavec-safe:escape]}}
void byValueParameter() { std::vector<std::string_view> all; auto f = [&](std::string s) { all.emplace_back(s); }; f("a"); use(all); } // expected-error {{a borrow of 's' is stored in 'all', which outlives it [weavec-safe:escape]}}
void inInnerLambda() { int *p = nullptr; auto g = [&] { auto f = [&] { int x = 1; p = &x; }; f(); }; g(); use(*p); } // expected-error {{a borrow of 'x' is stored in 'p', which outlives it [weavec-safe:escape]}}
void ownCapture() { int *p = nullptr; { auto f = [&, i = 1]() mutable { p = &i; }; f(); } use(*p); } // expected-error {{a borrow of 'i' is stored in 'p', which outlives it [weavec-safe:escape]}}
void ownCopy() { std::string_view p; auto f = [p]() mutable { const auto n = p.size(); std::string s = "a"; p = s; return n; }; f(); use(f()); } // expected-error {{a borrow of 's' is stored in 'p', which outlives it [weavec-safe:escape]}}

// What it captured, through elements and by an assignment that replaces.
void element(std::vector<int> &v) { std::vector<int *> ps(1); auto f = [&] { ps[0] = &v[0]; }; f(); v.clear(); use(*ps[0]); } // expected-error {{'ps' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void tupleElement(std::vector<int> &v) { std::tuple<int *> t; auto f = [&] { std::get<0>(t) = &v[0]; }; f(); v.clear(); use(*std::get<0>(t)); } // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void again(std::vector<int> &v) { int *p = nullptr; auto pick = [&] { p = &v[0]; }; pick(); v.push_back(1); pick(); use(*p); }
void maybeAgain(std::vector<int> &v) { int *p = nullptr; auto pick = [&] { if (v.size() < 9) return; p = &v[0]; }; pick(); v.push_back(1); pick(); use(*p); } // expected-error {{'p' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void fromItself(std::vector<int> &v, std::vector<int> &w) { int *p = nullptr; auto pick = [&](bool b) { p = b ? &w[0] : p; }; p = &v[0]; v.clear(); pick(false); use(*p); } // expected-error {{'pick' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}} expected-error {{'p' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}

void renamed(std::vector<int> &v) { int *p = nullptr; auto f = [q = &p, &v] { *q = &v[0]; }; f(); v.clear(); use(*p); } // expected-error {{'p' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void renamedReference(std::vector<int> &v) { int *p = nullptr; auto f = [&q = p, &v] { q = &v[0]; }; f(); v.clear(); use(*p); } // expected-error {{'p' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}

// Under a lock.
class Shared {
public:
  void leaves() { std::string_view p; auto f = [&] { const std::lock_guard lock(m_); p = names_[0]; }; f(); use(p); } // expected-error {{a borrow of a locked member is stored in 'p', which outlives the lock 'lock' [weavec-safe:escape]}}
  void copies() { std::string p; auto f = [&] { const std::lock_guard lock(m_); p = names_[0]; }; f(); use(p); }

private:
  std::mutex m_;
  std::vector<std::string> names_;
};

// In the captured object.
struct Parser {
  std::string_view text, token;
  std::size_t at = 0;
  std::vector<std::string_view> all;
  void own() { auto next = [&] { token = text.substr(at, 1); ++at; }; next(); next(); use(token); }
  void given(const std::vector<std::string> &v) { std::ranges::for_each(v, [this](std::string_view s) { token = s; }); } // expected-error {{'this->token' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
  void added(const std::vector<std::string> &v) { std::ranges::for_each(v, [this](const std::string &s) { all.push_back(s); }); } // expected-error {{'this->all' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
};

// What a library function hands it: an element, or an object made for the call.
int greatest(std::vector<int> &v) { int *best = nullptr; std::ranges::for_each(v, [&](int &x) { if (!best || x > *best) best = &x; }); return best ? *best : 0; }
void texts(std::vector<std::string> &v) { std::vector<std::string_view> all; std::ranges::for_each(v, [&](std::string_view s) { all.push_back(s); }); use(all); }
void textsChanged(std::vector<std::string> &v) { std::vector<std::string_view> all; std::ranges::for_each(v, [&](std::string_view s) { all.push_back(s); }); v.clear(); use(all); } // expected-error {{'all' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void madeByView(const std::vector<int> &v) { std::string_view last; std::ranges::for_each(v | std::views::transform(name), [&](const std::string &s) { last = s; }); use(last); } // expected-error {{the lambda keeps what 'std::ranges::for_each' gives it in 'last', and 'std::ranges::for_each' may end it before it returns [weavec-safe:escape]}}
void madeByProjection(const std::vector<int> &v) { std::vector<std::string_view> all; std::ranges::for_each(v, [&](std::string_view s) { all.push_back(s); }, name); use(all); } // expected-error {{the lambda keeps what 'std::ranges::for_each' gives it in 'all', and 'std::ranges::for_each' may end it before it returns [weavec-safe:escape]}}
void madeByConversion(const std::vector<const char *> &v) { std::string_view last; std::ranges::for_each(v, [&](const std::string &s) { last = s; }); use(last); } // expected-error {{the lambda keeps what 'std::ranges::for_each' gives it in 'last', and 'std::ranges::for_each' may end it before it returns [weavec-safe:escape]}}
void copied(const std::vector<int> &v) { std::string last; std::ranges::for_each(v | std::views::transform(name), [&](const std::string &s) { last = s; }); use(last); }

// Ranges that are only compared, an iterator that is, and a `const` local.
template <class F> void each(const std::vector<Header> &v, F f) { for (const auto &h : v) f(h); }
bool find(std::string_view key, const std::vector<Header> &v) { bool found = false; each(v, [&](const Header &h) { found = found || std::ranges::equal(h.name, key); }); use(key); return found; }
bool same(std::string_view key) { auto f = [&](std::string a) { return std::ranges::equal(std::string_view(a), key); }; const bool b = f("a"); use(key); return b; }
void swapped() { std::string_view key; { std::string s = name(1); std::string_view m = s; std::ranges::swap(key, m); } use(key); } // expected-error {{'key' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
void skip(std::vector<int> &v) { auto it = v.begin(); auto next = [&] { while (it != v.end() && *it == 0) ++it; }; next(); if (it != v.end()) use(*it); }
void insertsInstead(std::vector<int> &v) { auto it = v.begin(); auto next = [&] { v.insert(v.end(), 1); }; next(); use(*it); } // expected-error {{'it' was taken from 'v' before the call of 'next', which changes 'v' [weavec-safe:stale-borrow]}}
void addresses(std::vector<Header> &v) { std::vector<const Header *> found; for (const auto &h : v) { [&] { found.push_back(&h); }(); } use(found); }

// A view in a class with a destructor.
struct Timer { explicit Timer(std::string_view label) : label(label) {} ~Timer() { use(label); } std::string_view label; };
struct Scope { explicit Scope(std::string_view label) : timer(label) {} Timer timer; };
struct Plain { explicit Plain(std::string_view label) : label(label) {} std::string_view label; std::vector<int> data; };
struct Base { virtual ~Base() = default; };
struct Derived : Base { explicit Derived(std::string_view label) : label(label) {} ~Derived() override { use(label); } std::string_view label; };
void used() { std::string s = "a"; Timer t(s); s.clear(); use(t.label); } // expected-error {{'t' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void destroyed() { std::string s = "a"; Timer t(s); s.clear(); } // expected-error {{'t' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void member() { std::string s = "a"; Scope t(s); s.clear(); } // expected-error {{'t' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void contained() { std::string s = "a"; std::vector<Timer> t; t.emplace_back(s); s.clear(); } // expected-error {{'t' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void owned() { std::string s = "a"; const auto t = std::make_unique<Timer>(s); s.clear(); } // expected-error {{'t' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void ofBase() { std::string s = "a"; const std::unique_ptr<Base> t = std::make_unique<Derived>(s); s.clear(); } // expected-error {{'t' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
Timer returned() { std::string s = "a"; return Timer(s); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
void before() { std::string s = "a"; { Timer t(s); } s.clear(); }
void noDestructor() { std::string s = "a"; Plain t(s); s.clear(); }
