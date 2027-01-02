// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 amendment 1: a member function that keeps a parameter keeps it in its
// object, if the object can hold a view of it.
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
#include <weavec/task.h>
struct K { std::string_view at; void set(std::string &WEAVEC_ESCAPES s) { at = s; } };
struct L { std::string_view at; void set(std::string &WEAVEC_ESCAPES s); void put(const std::string &WEAVEC_ESCAPES s); };
std::size_t use(std::string_view);
void a() { std::vector<std::string> v(3); K k; k.set(v[0]); v.clear(); use(k.at); } // expected-error {{'k' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void b() { std::vector<std::string> v(3); L k; k.set(v[0]); v.clear(); use(k.at); } // expected-error {{'k' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void c() { std::vector<std::string> v(3); L k; k.put(v[0]); v.clear(); use(k.at); } // expected-error {{'k' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void d() { std::string v; L k; k.put(v); use(k.at); }
void e() { std::string v; K k; k.set(v); use(k.at); }
void f() { L k; { std::string v; k.put(v); } use(k.at); } // expected-error {{'k' points into 'v', whose lifetime has ended [weavec-safe:stale-borrow]}}
void g() { std::string v; L k; k.put(v); v = "x"; use(k.at); } // expected-error {{'k' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
weavec::task<void> put(std::string &to) { co_await weavec::yield(); to = std::string(100, 'b'); }
struct Server { weavec::scope beside; Server(const Server &) = delete; Server() = default;
  void go(std::string &WEAVEC_ESCAPES to) { beside.spawn(put(to)); }
  void of(std::string &WEAVEC_ESCAPES to); };
weavec::task<void> h() { std::vector<std::string> v(3); Server t; t.go(v[0]); v.clear(); co_await t.beside.join(); } // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
weavec::task<void> i() { std::vector<std::string> v(3); Server t; t.of(v[0]); v.clear(); co_await t.beside.join(); } // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
weavec::task<void> j() { std::string v; Server t; t.of(v); co_await t.beside.join(); }
weavec::task<void> l() { std::string v; Server t; t.go(v); co_await t.beside.join(); }
struct M { std::string_view at; explicit M(const std::string &WEAVEC_ESCAPES s); };
void m() { std::vector<std::string> v(3); M k(v[0]); v.clear(); use(k.at); } // expected-error {{'k' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct N { int n = 0; const std::string *p = nullptr; void set(std::string &WEAVEC_ESCAPES s); void count(int &WEAVEC_ESCAPES n); };
void o() { std::string v; N k; k.set(v); v = "x"; }
struct O { std::string_view at; int *p = nullptr; void count(int &WEAVEC_ESCAPES n); };
void p() { int v = 1; O k; k.count(v); v = 2; use(k.at); }
