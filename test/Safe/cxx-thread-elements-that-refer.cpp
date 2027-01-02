// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046, amendments 62 and 64: elements that are views. Threads may each
// store another one in an element of their own; what two of them refer to may be
// one object, so it may only be read.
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
struct D { std::string text; std::vector<SV> words; };
namespace a {
void e(std::vector<SV> &p) { for (auto part : weavec::chunks(p, 3)) { std::jthread t([part] { part[0] = "a"; }); } }
void f(std::vector<SV> &p) { std::vector<std::jthread> t; for (auto part : weavec::chunks(p, 3)) { t.emplace_back([part] { part[0] = "a"; }); } }
void g(std::vector<SV> &p) { std::vector<std::jthread> t; for (SV &w : p) { t.emplace_back([&w] { w = "a"; }); } }
void k(std::vector<const int *> &p) { std::vector<std::jthread> t; for (auto part : weavec::chunks(p, 3)) { t.emplace_back([part] { part[0] = nullptr; }); } }
void l(std::vector<SV> &p) { std::span<SV> q(p); for (auto part : weavec::chunks(q, 3)) { std::jthread t([part] { part[0] = "a"; }); } }
void m(std::vector<SV> &p) { std::jthread t([&p] { p[0] = "a"; }); }
void o(std::vector<SV> &p) { SV &w = p[0]; std::jthread t([&p] { p[0] = "a"; }); (void)w; } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
namespace b {
void f() { std::vector<SV> v(3); std::jthread t; { std::string x = "abc"; t = std::jthread([&x, s = std::span<SV>(v)] { s[0] = x; }); } } // expected-error {{a borrow of 'x' is stored in what 's' points to, which outlives it [weavec-safe:escape]}} // expected-error {{the thread 't' is still running when 'x', which it uses, ends [weavec-safe:stale-borrow]}}
void g(std::vector<SV> &p) { SV &w = p[0]; std::jthread t([&p] { p[0] = "a"; }); w = "b"; } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
void h(std::vector<SV> &p) { SV *w = &p[0]; std::jthread t([&p] { p[0] = "a"; }); (void)w->size(); } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
void i(std::span<SV> p) { SV &w = p[0]; std::jthread t([p] { p[0] = "a"; }); (void)w.size(); } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
void j(std::vector<SV> &p) { std::jthread t([&p] { p[0] = "a"; }); (void)p[0].size(); } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
void k(std::vector<SV> &p) { std::vector<std::jthread> t; for (SV &w : p) t.emplace_back([&w, &p] { w = p[0]; }); } // expected-error {{'p' is changed while the thread 't' reads it [weavec-safe:thread-lent]}} // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
void l(std::vector<SV> &p) { std::vector<std::jthread> t; for (SV &w : p) { t.emplace_back([&w] { w = "a"; }); p[0] = "b"; } } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
void m(std::vector<std::string> &p) { std::vector<std::jthread> t; for (std::string &w : p) { SV x = w; t.emplace_back([x] { (void)x.size(); }); w.clear(); } } // expected-error {{'p' is changed while the thread 't' reads it [weavec-safe:thread-lent]}} // expected-error {{'t' points into 'p', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void n(std::vector<SV> &p, std::string &s) { std::vector<std::jthread> t; for (SV &w : p) t.emplace_back([&w] { (void)w.size(); }); s.clear(); } // expected-error {{'s' is changed while the thread 't' reads 'p', which may be the same object [weavec-safe:thread-lent]}}
void o(D &p) { std::jthread t([w = p.words[0]] { (void)w.size(); }); p.text.clear(); } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
namespace c {
void i(std::span<SV> p) { SV &w = p[0]; std::jthread t([p] { p[0] = "a"; }); (void)w.size(); } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
void i1(std::span<int> p) { int &w = p[0]; std::jthread t([p] { p[0] = 1; }); w = 2; } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
void i2(std::span<int> p) { std::jthread t([p] { p[0] = 1; }); p[0] = 2; } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
void i3(std::span<SV> p) { std::jthread t([p] { p[0] = "a"; }); p[0] = "b"; } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
void i4(std::span<SV> p) { SV &w = p[0]; std::jthread t([p] { p[0] = "a"; }); w = "b"; } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
void i5(std::span<SV> p) { SV w = p[0]; std::jthread t([p] { p[0] = "a"; }); (void)w.size(); }
void a6() { std::vector<SV> v(3); { std::string t = "abc"; std::jthread f([s = std::span<SV>(v), &t] { s[0] = t; }); } (void)v[0].size(); } // expected-error {{a borrow of 't' is stored in what 's' points to, which outlives it [weavec-safe:escape]}} // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a7() { std::vector<SV> v(3); { std::string t = "abc"; std::span<SV> s(v); std::jthread f([s, &t] { s[0] = t; }); } (void)v[0].size(); } // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct Row { std::size_t y; std::span<int> pixels; };
void rows(std::vector<Row> &rows) { std::vector<std::jthread> t; for (Row &r : rows) t.emplace_back([&r] { r.pixels[0] = 1; }); } // expected-error {{each thread is given another 'Row', and two of them may refer to one object, which both threads may change [weavec-safe:thread-lent]}}
void read(const std::vector<Row> &rows, int &sum) { std::vector<std::jthread> t; for (const Row &r : rows) t.emplace_back([&r] { (void)r.pixels[0]; }); sum = 0; } // expected-error {{each thread is given another 'Row', and two of them may refer to one object, which both threads may change [weavec-safe:thread-lent]}}
void pointers(std::vector<int *> &p) { std::vector<std::jthread> t; for (int *w : p) t.emplace_back([w] { *w = 1; }); } // expected-error {{'w' is shared with a thread, and 'int' is not safe to share [weavec-safe:thread-share]}}
void one(std::vector<int *> &p) { std::jthread t([&p] { *p[0] = 1; }); }
