// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 233: a lambda with a copy of a `std::function`, or of a
// struct that has one, brings what that one holds to the object it is put in.
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
struct Index { std::function<void(int)> w; };
struct Two { std::vector<std::string_view> q; std::function<void(int)> w; };
void touch(Index &i, const std::string &w) { i.w(1); (void)w.size(); }
void touch2(Two &i, const std::string &w) { i.w(1); (void)w.size(); }
void c1() { std::vector<std::string> v(2); std::function<void()> f = [&] { v.clear(); }; Index i; i.w = [f](int) { f(); }; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void c2() { std::vector<std::string> v(2); std::function<void()> f = [&] { v.clear(); }; Two i; i.w = [f](int) { f(); }; touch2(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void c3() { std::vector<std::string> v(2); std::function<void()> f = [&] { v.clear(); }; Index i{[f](int) { f(); }}; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void c4() { std::vector<std::string> v(2); std::function<void()> f = [&] { v.clear(); }; Index i{[f = std::move(f)](int) { f(); }}; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void c5() { std::vector<std::string> v(2); std::function<void()> f = [&] { v.clear(); }; Index i; std::string &x = v[0]; i.w = [f](int) { f(); }; i.w(1); x += "a"; } // expected-error {{'x' was taken from 'v' before the call of 'i.w', which may change what 'i.w' holds, 'v' [weavec-safe:stale-borrow]}}
void c6() { std::vector<std::string> v(2); std::function<void()> f = [&] { v.clear(); }; std::function<void(int)> g; std::string &x = v[0]; g = [f](int) { f(); }; g(1); x += "a"; } // expected-error {{'x' was taken from 'v' before the call of 'g', which changes 'v' [weavec-safe:stale-borrow]}}
void c7() { std::vector<std::string> v(2); auto f = [&] { v.clear(); }; Index i; std::string &x = v[0]; i.w = [f](int) { f(); }; i.w(1); x += "a"; } // expected-error {{'x' was taken from 'v' before the call of 'i.w', which may change what 'i.w' holds, 'v' [weavec-safe:stale-borrow]}}
void c8() { std::vector<std::string> v(2); auto f = [&] { v.clear(); }; Index i; i.w = [f](int) { f(); }; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void c9() { std::vector<std::string> v(2); auto f = [&] { v.clear(); }; Index i; i.w = [&f](int) { f(); }; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void d1() { std::vector<std::string> v(2); std::function<void(int)> f = [&](int) { v.clear(); }; Index i; i.w = f; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void d2() { std::vector<std::string> v(2); std::function<void(int)> f = [&](int) { v.clear(); }; Index i{f}; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
struct Many { std::vector<std::function<void(int)>> all; void add(std::function<void(int)> f) { all.push_back(std::move(f)); } void run(const std::string &w) { for (auto &f : all) f(1); (void)w.size(); } };
void d3() { std::vector<std::string> v(2); std::function<void()> f = [&] { v.clear(); }; Many i; i.all.push_back([f](int) { f(); }); i.run(v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void d4() { std::vector<std::string> v(2); std::function<void()> f = [&] { v.clear(); }; Many i; i.add([f](int) { f(); }); i.run(v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void d5() { std::vector<std::string> v(2); std::function<void()> f = [&] { v.clear(); }; Many i; i.all.emplace_back([f](int) { f(); }); i.run(v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
struct Cmd { std::string n; std::function<void()> f; };
void d6() { std::vector<std::string> v(2); Cmd c{"a", [&] { v.clear(); }}; Index i; i.w = [c](int) { c.f(); }; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void d7() { std::vector<std::string> v(2); Cmd c{"a", [&] { v.clear(); }}; Index i; i.w = [&c](int) { c.f(); }; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
int ok1() { std::vector<std::string> v(2); int n = 0; std::function<void()> f = [&] { n++; }; Index i; i.w = [f](int) { f(); }; touch(i, v[0]); return n; }
