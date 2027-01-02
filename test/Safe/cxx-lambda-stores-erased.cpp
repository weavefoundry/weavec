// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 251: a view that the body of a lambda stores in a
// `std::any`, or in a struct or a container with one, is seen where the lambda
// is called or given to a function; a copy of a string is no view.
#include <any>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
using SV = std::string_view;
struct H { std::any n; std::any &ref() { return n; } };
struct A { std::any n; void put(SV WEAVEC_ESCAPES t) { n = t; } };
struct B { std::any n; void put(SV t) { n.emplace<SV>(t); } }; // expected-error {{'this->n' would keep a borrow of the parameter 't', which its type does not show [weavec-safe:escape]}}
struct C { H h; void put(SV t) { h.ref().emplace<SV>(t); } }; // expected-error {{'this->h.ref()' would keep a borrow of the parameter 't', which its type does not show [weavec-safe:escape]}}
struct D { H h; void put(SV t) { auto f = [t](H &h) { h.n.emplace<SV>(t); }; f(h); } }; // expected-error {{'this->h' would keep a borrow of the parameter 't', which its type does not show [weavec-safe:escape]}}
struct E { H h; static void run(H &h, const std::function<void(H &)> &f) { f(h); } void put(SV t) { run(h, [t](H &h) { h.n.emplace<SV>(t); }); } }; // expected-error {{'this->h' would keep a borrow of the parameter 't', which its type does not show [weavec-safe:escape]}}
struct F { H h; static void run(H &h, const std::function<void(H &)> &f) { f(h); } void put(SV t) { run(h, [t](H &h) { h.n = t; }); } }; // expected-error {{'this->h' would keep a borrow of the parameter 't', which its type does not show [weavec-safe:escape]}}
struct G { H h; static void run(H &h, const std::function<void(H &)> &f) { f(h); } void put(SV t) { run(h, [t](H &h) { h.ref() = t; }); } }; // expected-error {{'this->h' would keep a borrow of the parameter 't', which its type does not show [weavec-safe:escape]}}
void c() { C x; x.put(std::string(40, 'a')); (void)x.h.n.has_value(); }
void e() { E x; x.put(std::string(40, 'a')); (void)x.h.n.has_value(); }
struct E2 { H h; void run(const std::function<void(H &)> &f) { f(h); } void put(SV t) { run([t](H &h) { h.n.emplace<SV>(t); }); } }; // expected-error {{'this' would keep a borrow of the parameter 't', which its type does not show [weavec-safe:escape]}}
void e2() { E2 x; x.put(std::string(40, 'a')); (void)x.h.n.has_value(); }
void e3(H &h, SV t) { E::run(h, [t](H &h) { h.n = t; }); } // expected-error {{'h' would keep a borrow of the parameter 't', which its type does not show [weavec-safe:escape]}}
struct V { std::vector<SV> n; };
struct Fn { std::function<std::size_t()> n; };
void run0(const std::function<void()> &f) { f(); }
void runV(V &h, const std::function<void(V &)> &f) { f(h); }
void runF(Fn &h, const std::function<void(Fn &)> &f) { f(h); }
void g1() { std::any a; { std::string s(40, 'a'); SV t = s; run0([&a, t] { a = t; }); } (void)a.has_value(); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
void g2() { std::any a; { std::string s(40, 'a'); SV t = s; auto f = [&a, t] { a = t; }; f(); } (void)a.has_value(); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
void g3(V &h, SV t) { runV(h, [t](V &h) { h.n.push_back(t); }); }
void g4(Fn &h, SV t) { runF(h, [t](Fn &h) { h.n = [t] { return t.size(); }; }); } // expected-error {{the lambda is kept by 'h.n' and captures 't', which holds a borrow [weavec-safe:escape]}}
void g5(H &h, SV t) { auto f = [&h, t] { h.n = t; }; f(); } // expected-error {{a borrow of 't' is stored in 'h', which outlives it [weavec-safe:escape]}}
void g6() { H h; { std::string s(40, 'a'); E::run(h, [&s](H &h) { h.n = SV(s); }); } (void)h.n.has_value(); } // expected-error {{'h' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
void g7() { H h; { std::string s(40, 'a'); E::run(h, [&s](H &h) { h.n = s; }); } (void)h.n.has_value(); }
void g8(H &h, SV t) { E::run(h, [t](H &h) { h.n = std::string(t); }); }
void g9(H &h, SV t) { E::run(h, [t](H &h) { h.n = t.size(); }); }
struct I { H h; void put(SV t) { auto f = [this, t] { h.ref() = t; }; f(); } }; // expected-error {{'this->h' would keep a borrow of the parameter 't', which its type does not show [weavec-safe:escape]}}
void g10(H &h, SV t) { E::run(h, [t](H &h) { h.ref() = std::string(t); }); }
void g11(std::vector<std::any> &h, SV t) { auto f = [&h, t] { h.push_back(std::string(t)); h.push_back(int(t.size())); }; f(); }
void g12(std::vector<std::any> &h, SV t) { auto f = [&h, t] { h.push_back(t); }; f(); } // expected-error {{'h' would keep a borrow of the parameter 't', which its type does not show [weavec-safe:escape]}}
void g13(std::vector<std::any> &h, SV t) { std::string s(t); auto f = [&h, &s] { h.push_back(s); h.emplace_back(s); }; f(); }
void a1(std::vector<std::any> &h, SV t) { h.push_back(std::string(t)); }
void a2(std::vector<std::any> &h, SV t) { h.push_back(int(t.size())); }
void a3(std::vector<std::any> &h, SV t) { std::string s(t); h.push_back(s); }
void a4(std::vector<std::any> &h, SV t) { std::string s(t); h.emplace_back(s); }
void b1(std::vector<std::any> &h, SV t) { auto f = [&h, t] { h.push_back(std::string(t)); }; f(); }
void b2(std::vector<std::any> &h, SV t) { auto f = [&h, t] { h.push_back(int(t.size())); }; f(); }
void b3(std::vector<std::any> &h, SV t) { std::string s(t); auto f = [&h, &s] { h.push_back(s); }; f(); }
void b4(std::vector<std::any> &h, SV t) { std::string s(t); auto f = [&h, &s] { h.emplace_back(s); }; f(); }
void b5(std::vector<std::any> &h, SV t) { std::string s(t); auto f = [&h, &s] { std::any a = s; h.push_back(a); h.push_back(std::any(s)); }; f(); }
