// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 202: a lambda that stores a view of an element of what a
// parameter refers to is checked as its function would be.
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <weavec.h>
#include <weavec/parts.h>
using SV = std::string_view;
using V = std::vector<std::string>;
struct T { SV a; int n; };
void a(std::vector<SV> &out, const V &in) { out[0] = in[0]; } // expected-error {{'out[0]' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void b(std::vector<SV> &out, const V &in) { auto f = [&out, &in] { out[0] = in[0]; }; f(); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void c(std::vector<SV> &out, const V &in) { std::span<SV> s(out); s[0] = in[0]; } // expected-error {{'s[0]' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void d(SV &out, const V &in) { auto f = [&out, &in] { out = in[0]; }; f(); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void e(SV &out, V &in) { auto f = [&out, &in] { out = in[0]; }; f(); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void g(SV &out, const std::string &in) { auto f = [&out, &in] { out = in; }; f(); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void h(std::vector<SV> &out, const std::string &in) { auto f = [&out, &in] { out[0] = in; }; f(); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void i() { std::vector<SV> v(3); { V in{"a"}; auto f = [&v, &in] { v[0] = in[0]; }; f(); } (void)v[0].size(); } // expected-error {{'v' points into 'in', whose lifetime has ended [weavec-safe:stale-borrow]}}
void j(std::vector<SV> &out, const V &in) { auto f = [&](std::size_t i) { out[i] = in[i]; }; f(0); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void k(std::vector<SV> &out, const V &in) { auto f = [&](std::size_t i) { out.push_back(in[i]); }; f(0); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void l(std::vector<SV> &out, const V &in) { for (const auto &w : in) out.push_back(w); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void m(std::vector<SV> &out, const V &in) { std::ranges::for_each(in, [&](const std::string &w) { out.push_back(w); }); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}} // expected-error {{'out' would keep a borrow of the parameter 'w', which is lent for the call only [weavec-safe:escape]}}
void n(std::vector<T> &out, const V &in) { auto f = [&](std::size_t i) { out.push_back({in[i], 1}); }; f(0); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void n1(std::vector<T> &out, const V &in) { auto f = [&](std::size_t i) { out.push_back(T{.a = in[i], .n = 1}); }; f(0); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void n2(T &out, const V &in) { auto f = [&](std::size_t i) { out.a = in[i]; }; f(0); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void n3(std::optional<SV> &out, const V &in) { auto f = [&] { out = in[0]; }; f(); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void n4(std::map<SV, int> &out, const V &in) { auto f = [&] { out[in[0]] = 1; }; f(); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void n5(std::vector<SV> &out, const V &in) { auto f = [&](const std::string &w) { out.push_back(w); }; for (const std::string &w : in) f(w); } // expected-error {{'out' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}} // expected-error {{'out' would keep a borrow of the parameter 'w', which is lent for the call only [weavec-safe:escape]}}
void n6(std::vector<SV> &out, std::span<const std::string> in) { auto f = [&](std::size_t i) { out.push_back(in[i]); }; f(0); }
void n7(std::vector<SV> &out, const std::vector<SV> &in) { auto f = [&](std::size_t i) { out.push_back(in[i]); }; f(0); }
void n8(std::vector<SV> &out, SV in) { auto f = [&] { out.push_back(in.substr(1)); }; f(); }
void n9(std::vector<SV> &out, const V &WEAVEC_ESCAPES in) { auto f = [&](std::size_t i) { out.push_back(in[i]); }; f(0); }
struct C { std::vector<SV> v; std::string t; void a(const V &in) { auto f = [&] { v.push_back(in[0]); }; f(); } }; // expected-error {{'this->v' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
struct C2 { std::vector<SV> v; V t; void a() { auto f = [&] { v.push_back(t[0]); }; f(); } }; // expected-error {{'this->v' would point into 't', a part of the same object [weavec-safe:escape]}}
struct C3 { std::vector<std::span<const int>> v; void a(const std::vector<int> &in) { auto f = [&] { v.emplace_back(in); }; f(); } }; // expected-error {{'this->v' would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void o1(std::vector<SV> &out) { V in{"a"}; auto f = [&](std::size_t i) { out.push_back(in[i]); }; f(0); } // expected-error {{a borrow of 'in' is stored in 'out', which outlives it [weavec-safe:escape]}}
