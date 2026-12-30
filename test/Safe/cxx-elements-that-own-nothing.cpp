// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 201: storing over an element that owns nothing (a
// `std::string_view`, a pointer, a number) ends no borrow, also through what a
// lambda captured; and what a lambda stores in such an element is held there.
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
namespace a {
void a(std::vector<SV> &p) { auto [m, n] = weavec::split_at(p, 3); m[0] = "a"; (void)n[0]; }
void b(std::vector<SV> &p) { auto [m, n] = weavec::split_at(p, 3); auto f = [m] { m[0] = "a"; }; f(); (void)n[0]; }
void c(std::vector<SV> &p) { std::span<SV> m(p); auto f = [m] { m[0] = "a"; }; f(); (void)m[0]; }
void d(std::vector<SV> &p) { for (auto part : weavec::chunks(p, 3)) { auto f = [part] { part[0] = "a"; }; f(); } }
void h(std::vector<SV> &p) { SV &x = p[0]; SV y = p[1]; auto f = [&x] { x = "a"; }; f(); (void)y; }
void i(std::vector<SV> &p) { SV &x = p[0]; SV y = p[1]; auto f = [&p] { p[0] = "a"; }; f(); (void)y; x = "b"; }
void j(std::vector<std::string> &p) { SV y = p[1]; auto f = [&p] { p[1] = "a"; }; f(); (void)y; } // expected-error {{'y' was taken from 'p' before the call of 'f', which changes 'p' [weavec-safe:stale-borrow]}}
}
namespace b {
void a(std::string &t) { std::vector<SV> v(3); std::span<SV> s(v); auto f = [s, &t] { s[0] = t; }; f(); t.clear(); (void)v[0].size(); } // expected-error {{'v' points into 't', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void b(std::vector<std::string> &p) { SV y = p[1]; std::span<std::string> s(p); auto f = [s] { s[1] = "a"; }; f(); (void)y.size(); } // expected-error {{'y' was taken from 'p' before the call of 'f', which changes 'p' [weavec-safe:stale-borrow]}}
void c(std::vector<std::vector<int>> &p) { int &y = p[1][0]; std::span<std::vector<int>> s(p); auto f = [s] { s[1].clear(); }; f(); y = 2; } // expected-error {{'y' was taken from 'p' before the call of 'f', which changes 'p' [weavec-safe:stale-borrow]}}
void d(std::vector<std::unique_ptr<int>> &p) { int &y = *p[1]; std::span<std::unique_ptr<int>> s(p); auto f = [s] { s[1] = nullptr; }; f(); y = 2; } // expected-error {{'y' was taken from 'p' before the call of 'f', which changes 'p' [weavec-safe:stale-borrow]}}
void e() { std::vector<SV> v(3); { std::string t = "abc"; std::span<SV> s(v); auto f = [s, &t] { s[0] = t; }; f(); } (void)v[0].size(); } // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
void q(std::vector<SV> &p) { SV &w = p[0]; std::span<SV> s(p); auto f = [s, &p] { p.clear(); (void)s; }; f(); w = "a"; } // expected-error {{'w' was taken from 'p' before the call of 'f', which changes 'p' [weavec-safe:stale-borrow]}} expected-error {{'s' points into 'p', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void r(std::vector<SV> &p, std::string &t) { SV w = p[0]; std::span<SV> s(p); auto f = [s, &t] { t.clear(); s[0] = "a"; }; f(); (void)w.size(); }
void u(std::vector<SV> &p) { auto [m, n] = weavec::split_at(p, 3); auto f = [m, &p] { p.push_back(m[0]); }; f(); (void)n[0].size(); } // expected-error {{'[m, n]' was taken from 'p' before the call of 'f', which changes 'p' [weavec-safe:stale-borrow]}}
}
namespace c {
void e() { std::vector<SV> v(3); { std::string t = "abc"; std::span<SV> s(v); auto f = [s, &t] { s[0] = t; }; f(); } (void)v[0].size(); } // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
void e2() { std::vector<SV> v(3); { std::string t = "abc"; auto f = [&v, &t] { v[0] = t; }; f(); } (void)v[0].size(); } // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
void e3() { std::vector<SV> v(3); { std::string t = "abc"; std::span<SV> s(v); s[0] = t; } (void)v[0].size(); } // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
void e4() { std::vector<SV> v(3); { std::string t = "abc"; std::span<SV> s(v); auto f = [&s, &t] { s[0] = t; }; f(); } (void)v[0].size(); } // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
void e5() { SV v; { std::string t = "abc"; SV *s = &v; auto f = [s, &t] { *s = t; }; f(); } (void)v.size(); } // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a2(std::vector<SV> &p, std::string &t) { std::span<SV> s(p); auto f = [s, &t] { s[0] = t; }; f(); } // expected-error {{what 's' points to would keep a borrow of the parameter 't', which is lent for the call only [weavec-safe:escape]}}
void a3() { std::vector<SV> v(3); { std::string t = "abc"; auto it = v.begin(); auto f = [it, &t] { *it = t; }; f(); } (void)v[0].size(); } // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a4() { std::vector<SV> v(3); std::string t = "abc"; std::span<SV> s(v); auto f = [s, &t] { s[0] = t; }; f(); t += "x"; (void)v[0].size(); } // expected-error {{'v' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
void a5() { std::string t = "abc"; std::vector<SV> v(3); std::span<SV> s(v); auto f = [s, &t] { s[0] = t; }; f(); (void)v[0].size(); }
void a8(std::vector<SV> &out, const std::vector<std::string> &in) { std::span<SV> s(out); auto f = [s, &in] { s[0] = in[0]; }; f(); } // expected-error {{what 's' points to would keep a borrow of the parameter 'in', which is lent for the call only [weavec-safe:escape]}}
void a9(std::span<std::string> out, const std::vector<std::string> &in) { auto f = [out, &in] { out[0] = in[0]; }; f(); }
}
