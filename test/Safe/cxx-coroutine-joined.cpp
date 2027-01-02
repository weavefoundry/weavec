// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 amendment 3: after `join` was awaited, or `end` was called, a scope
// runs nothing, and its coroutines use nothing.
#include <string>
#include <vector>
#include <weavec.h>
#include <weavec/task.h>
weavec::task<void> put(std::string &to) { co_await weavec::yield(); to = std::string(100, 'b'); }
weavec::task<void> a1() { std::string v; weavec::scope t; t.spawn(put(v)); t.end(); v = "x"; t.spawn(put(v)); co_await t.join(); }
weavec::task<void> a2() { std::vector<std::string> v(2); weavec::scope t; t.spawn(put(v[0])); co_await t.join(); v.clear(); v.resize(3); t.spawn(put(v[0])); co_await t.join(); }
weavec::task<void> a3() { std::vector<std::string> v(2); weavec::scope t; t.spawn(put(v[0])); co_await t.join(); v.clear(); }
void a4() { std::vector<std::string> v(2); weavec::scope t; t.spawn(put(v[0])); t.end(); v.clear(); }
void a5() { std::vector<std::string> v(2); weavec::scope t; t.spawn(put(v[0])); v.clear(); } // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
weavec::task<void> b1() { weavec::scope t; { std::string v; t.spawn(put(v)); co_await t.join(); } } // expected-error {{'v' is destroyed before 't', whose destructor may use it [weavec-safe:stale-borrow]}}
weavec::task<void> b2() { weavec::scope t; { std::string v; t.spawn(put(v)); co_await weavec::yield(); t.end(); } } // expected-error {{'v' is destroyed before 't', whose destructor may use it [weavec-safe:stale-borrow]}}
weavec::task<void> b3() { std::string v; weavec::scope t; for (int i = 0; i < 2; ++i) { t.spawn(put(v)); co_await t.join(); v += "x"; } }
void b4() { weavec::scope t; { std::string v; t.spawn(put(v)); t.end(); } }
weavec::task<void> b5() { std::vector<std::string> v(2); weavec::scope t; t.spawn(put(v[0])); auto j = t.join(); v.clear(); co_await j; } // expected-error {{'j' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}} expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
weavec::task<void> b6() { std::vector<std::string> v(2); weavec::scope t; t.spawn(put(v[0])); (void)co_await t.join_for(std::chrono::seconds(1)); v.clear(); } // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
weavec::task<void> b7(std::vector<std::string> &v, bool b) { weavec::scope t; t.spawn(put(v[0])); if (b) co_await t.join(); v.clear(); } // expected-error {{'t' points into 'v', which may change during the suspension here [weavec-safe:stale-borrow]}}
