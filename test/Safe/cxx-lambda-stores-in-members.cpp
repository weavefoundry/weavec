// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 203: a view that a lambda is given by value, or made for
// itself (`[x = std::string_view(text)]`), refers to what its function knows.
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
using SV = std::string_view;
namespace a {
struct C { SV m; void f(SV s) { auto g = [&](SV x) { m = x; }; g(s); } };
struct C1 { SV m; void f(const std::string &s) { auto g = [&](SV x) { m = x; }; g(s); } }; // expected-error {{'this->m' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
struct C2 { std::string t; SV m; void f() { auto g = [&](SV x) { m = x; }; g(t); } }; // expected-error {{'this->m' would point into 't', a part of the same object [weavec-safe:escape]}}
struct C3 { SV m; void f() { std::string t = "a"; auto g = [&](SV x) { m = x; }; g(t); } }; // expected-error {{a borrow of 't' is stored in 'this->m', which outlives it [weavec-safe:escape]}}
struct C4 { SV m; void f(SV s) { auto g = [&](SV x) { m = x; }; std::string t(s); g(t); } }; // expected-error {{a borrow of 't' is stored in 'this->m', which outlives it [weavec-safe:escape]}}
struct C5 { SV m; void set(SV x) { m = x; } void f(SV s) { set(s); } };
struct C6 { SV m; void set(SV x) { m = x; } void f() { std::string t = "a"; set(t); } }; // expected-error {{a borrow of 't' is stored in 'this', which outlives it [weavec-safe:escape]}}
void a(SV &o, SV s) { auto f = [&, x = s] { o = x; }; f(); }
void a1(SV &o, SV s) { auto f = [&o, x = s] { o = x; }; f(); }
void a2(SV &o, SV s) { auto f = [&, s] { o = s; }; f(); }
void a3(SV &o, SV s) { auto f = [&, x = std::string(s)] { o = x; }; f(); } // expected-error {{a borrow of 'x' is stored in 'o', which outlives it [weavec-safe:escape]}}
void a4(SV &o) { std::string t = "a"; auto f = [&, x = SV(t)] { o = x; }; f(); } // expected-error {{a borrow of 't' is stored in 'o', which outlives it [weavec-safe:escape]}}
void a5(SV &o, const std::string &s) { auto f = [&, x = SV(s)] { o = x; }; f(); } // expected-error {{'o' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a6(SV &o, const std::string &s) { SV x = s; auto f = [&o, x] { o = x; }; f(); } // expected-error {{'o' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void a7(SV &o) { std::string t = "a"; SV x = t; auto f = [&o, x] { o = x; }; f(); } // expected-error {{a borrow of 't' is stored in 'o', which outlives it [weavec-safe:escape]}}
void a8() { SV o; { std::string t = "a"; auto f = [&, x = SV(t)] { o = x; }; f(); } (void)o.size(); } // expected-error {{'o' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a9() { SV o; std::string t = "a"; auto f = [&, x = SV(t)] { o = x; }; f(); (void)o.size(); }
void b1() { SV o; std::string t = "a"; auto f = [&, x = SV(t)] { o = x; }; f(); t.clear(); (void)o.size(); } // expected-error {{'o' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void b2(std::vector<int *> &o, int &n) { auto f = [&, x = &n] { o.push_back(x); }; f(); } // expected-error {{a borrow of 'x' is stored in 'o', which outlives it [weavec-safe:escape]}}
void b3(SV *&o, SV s) { auto f = [&, x = s]() mutable { o = &x; }; f(); } // expected-error {{a borrow of 'x' is stored in 'o', which outlives it [weavec-safe:escape]}}
template <class F> void run(F f) { std::string t = "a"; f(t); }
template <class F> void run2(SV s, F f) { f(s); }
struct D { SV m; void f() { run([&](SV x) { m = x; }); } }; // expected-error {{the lambda keeps what 'run' gives it in 'this->m', and 'run' may end it before it returns [weavec-safe:escape]}}
struct D1 { SV m; void f(SV s) { run2(s, [&](SV x) { m = x; }); } }; // expected-error {{the lambda keeps what 'run2' gives it in 'this->m', and 'run2' may end it before it returns [weavec-safe:escape]}}
struct D2 { SV m; void f(const std::function<void(const std::function<void(SV)> &)> &w) { w([&](SV x) { m = x; }); } }; // expected-error {{the lambda keeps what 'w' gives it in 'this->m', and 'w' may end it before it returns [weavec-safe:escape]}} // expected-error {{'this->m' would keep 'w', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct D3 { SV m; std::function<void(SV)> f() { return [this](SV x) { m = x; }; } }; // expected-error {{the callable that is returned captures 'this object' by reference, and its type does not show it [weavec-safe:escape]}}
struct D4 { SV m; std::function<void(SV)> k; void f() { k = [this](SV x) { m = x; }; } }; // expected-error {{the lambda is kept by 'this->k' and captures 'this' [weavec-safe:escape]}}
struct D5 { std::vector<SV> m; void f(const std::vector<std::string> &v) { auto add = [&](SV x) { m.push_back(x); }; for (const auto &s : v) add(s); } }; // expected-error {{'this->m' would keep a borrow of the parameter 'v', which is lent for the call only [weavec-safe:escape]}}
struct D6 { std::vector<SV> m; void f(const std::vector<SV> &v) { auto add = [&](SV x) { m.push_back(x); }; for (const auto &s : v) add(s); } };
struct D7 { std::vector<SV> m; void f(std::string &t) { std::function<void(SV)> add = [&](SV x) { m.push_back(x); }; add(t); } }; // expected-error {{'this->m' would keep a borrow of the parameter 't', which is lent for the call only [weavec-safe:escape]}}
void c1(std::vector<SV> &o) { std::string t = "a"; auto f = [&o, x = SV(t).substr(1)] { o.push_back(x); }; f(); } // expected-error {{a borrow of 't' is stored in 'o', which outlives it [weavec-safe:escape]}}
void c2(std::vector<std::function<void()>> &k, SV &o, SV s) { k.push_back([&o, x = s] { o = x; }); } // expected-error {{the lambda is kept by 'k' and captures 'o' by reference [weavec-safe:escape]}}
std::function<SV()> c3(const std::string &s) { return [x = SV(s)] { return x; }; } // expected-error {{the callable that is returned captures 's' by reference, and its type does not show it [weavec-safe:escape]}}
SV c4(const std::string &s) { auto f = [x = SV(s)] { return x; }; return f(); }
SV c5() { std::string s = "a"; auto f = [x = SV(s)] { return x; }; return f(); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
SV c6() { std::string s = "a"; auto f = [x = s] { return SV(x); }; return f(); } // expected-error {{what is returned points into 'f', which does not outlive the function [weavec-safe:escape]}}
void c7(std::string &t) { auto f = [x = SV(t)] { return x.size(); }; t.clear(); f(); } // expected-error {{'f' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void c8(std::string &t) { auto f = [x = SV(t), &t] { t.clear(); return x.size(); }; f(); } // expected-error {{'x' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void c9(SV &o, SV s) { auto f = [&, x = s]() mutable { x.remove_prefix(1); o = x; }; f(); }
void c10(SV &o, SV s) { auto f = [&, x = s]() mutable { std::string t(x); x = t; o = x; }; f(); } // expected-error {{a borrow of 't' is stored in 'o', which outlives it [weavec-safe:escape]}} // expected-error {{a borrow of 't' is stored in 'x', which outlives it [weavec-safe:escape]}}
void c11(SV &o, SV s) { auto f = [&, x = s]() mutable { std::string t(x); o = x; x = t; }; f(); f(); } // expected-error {{a borrow of 't' is stored in 'x', which outlives it [weavec-safe:escape]}}
}
namespace b {
using W = std::function<void(const std::function<void(SV)> &)>;
void a(SV &o, const W &w) { w([&](SV x) { o = x; }); } // expected-error {{the lambda keeps what 'w' gives it in 'o', and 'w' may end it before it returns [weavec-safe:escape]}}
void b(std::vector<SV> &o, const W &w) { w([&](SV x) { o.push_back(x); }); } // expected-error {{the lambda keeps what 'w' gives it in 'o', and 'w' may end it before it returns [weavec-safe:escape]}}
void c(std::vector<SV> &o, void (*w)(const std::function<void(SV)> &)) { w([&](SV x) { o.push_back(x); }); } // expected-error {{the lambda keeps what a call gives it in 'o', and a call may end it before it returns [weavec-safe:escape]}}
void d(std::vector<SV> &o, const W &w) { auto f = [&](SV x) { o.push_back(x); }; w(f); } // expected-error {{the lambda keeps what 'w' gives it in 'o', and 'w' may end it before it returns [weavec-safe:escape]}}
void d1(std::vector<SV> &o, const W &w) { std::function<void(SV)> f = [&](SV x) { o.push_back(x); }; w(f); } // expected-error {{the lambda keeps what 'w' gives it in 'o', and 'w' may end it before it returns [weavec-safe:escape]}}
template <class F> void run(F f) { std::string t = "a"; f(t); }
void e(std::vector<SV> &o) { std::function<void(SV)> f = [&](SV x) { o.push_back(x); }; run(f); } // expected-error {{the lambda keeps what 'run' gives it in 'o', and 'run' may end it before it returns [weavec-safe:escape]}}
void e1(std::vector<SV> &o) { auto f = [&](SV x) { o.push_back(x); }; run(f); } // expected-error {{the lambda keeps what 'run' gives it in 'o', and 'run' may end it before it returns [weavec-safe:escape]}}
void e2(std::vector<SV> &o) { auto f = [&](SV x) { o.push_back(x); }; auto g = [&] { std::string t = "a"; f(t); }; g(); } // expected-error {{a borrow of 't' is stored in 'o', which outlives it [weavec-safe:escape]}}
void e3(std::vector<SV> &o) { auto f = [&](SV x) { o.push_back(x); }; auto g = [&] { run(f); }; g(); } // expected-error {{the lambda keeps what 'run' gives it in 'o', and 'run' may end it before it returns [weavec-safe:escape]}}
void g(std::vector<SV> &o, const std::string &s) { std::function<void(SV)> add = [&](SV x) { o.push_back(x); }; add(s); } // expected-error {{'o' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
void h() { std::vector<SV> o; { std::string t = "a"; std::function<void(SV)> add = [&](SV x) { o.push_back(x); }; add(t); } (void)o[0].size(); } // expected-error {{'o' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
struct S { std::function<void(SV)> k; void go() { std::string t = "a"; k(t); } };
void i(std::vector<SV> &o) { S s{[&](SV x) { o.push_back(x); }}; s.go(); } // expected-error {{the lambda keeps what 'go' gives it in 'o', and 'go' may end it before it returns [weavec-safe:escape]}}
void j(std::vector<SV> &o, S &s) { s.k = [&](SV x) { o.push_back(x); }; } // expected-error {{the lambda is kept by 's.k' and captures 'o' by reference [weavec-safe:escape]}}
}
namespace c {
struct A { std::string t; SV m; void f() { m = t; } }; // expected-error {{'this->m' would point into 't', a part of the same object [weavec-safe:escape]}}
struct A1 { std::string t; SV m; void set(SV x) { m = x; } void f() { set(t); } }; // expected-error {{'this' would point into 't', a part of the same object [weavec-safe:escape]}}
struct A2 { std::string t; SV m; void f() { auto g = [&](SV x) { m = x; }; g(t); } }; // expected-error {{'this->m' would point into 't', a part of the same object [weavec-safe:escape]}}
struct A3 { std::string t; SV m; void f() { SV y = t; auto g = [&] { m = y; }; g(); } }; // expected-error {{'this->m' would point into 't', a part of the same object [weavec-safe:escape]}}
struct A4 { std::string t; std::vector<SV> m; void f() { auto g = [&](SV x) { m.push_back(x); }; g(t); } }; // expected-error {{'this->m' would point into 't', a part of the same object [weavec-safe:escape]}}
struct A5 { std::string t; std::vector<SV> m; void f() { auto g = [&](SV x) { m.push_back(x); }; g(SV(t).substr(1)); } }; // expected-error {{'this->m' would point into 't', a part of the same object [weavec-safe:escape]}}
}
