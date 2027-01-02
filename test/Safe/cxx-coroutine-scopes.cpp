// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 amendment 1: a function that starts a coroutine in a scope of its
// caller's keeps what it gives it (WEAVEC_ESCAPES) there, not anywhere: the
// caller's scope is then a view of it, as if it had started the coroutine.
#include <iostream>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
#include <weavec/task.h>
weavec::task<void> put(std::string &to) { co_await weavec::yield(); to = std::string(100, 'b'); }
weavec::task<void> show(std::string_view of) { co_await weavec::yield(); std::cout << of; }
weavec::task<void> own(std::string of) { co_await weavec::yield(); std::cout << of; }
void s1(weavec::scope &in, std::string &WEAVEC_ESCAPES to) { in.spawn(put(to)); }
void s2(weavec::scope &in, std::string_view of) { in.spawn(show(of)); }
void s3(weavec::scope &in, std::string &to) { in.spawn(put(to)); } // expected-error {{a coroutine that uses the parameter 'to' is stored in what 'spawn' keeps, and may go on after the call [weavec-safe:escape]}}
void s4(weavec::scope &in, const std::string &of) { in.spawn(own(of)); }
void s5(weavec::scope &in, std::vector<std::string_view> all) { for (auto one : all) in.spawn(show(one)); }
void s6(weavec::scope &in, weavec::task<void> WEAVEC_ESCAPES one) { in.spawn(std::move(one)); }
weavec::task<void> a1() { std::vector<std::string> v(3); weavec::scope t; s1(t, v[0]); v.clear(); co_await t.join(); } // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
weavec::task<void> a2() { std::vector<std::string> v(3); weavec::scope t; s2(t, v[0]); v.clear(); co_await t.join(); } // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
weavec::task<void> a4() { std::vector<std::string> v(3); weavec::scope t; s4(t, v[0]); v.clear(); co_await t.join(); }
weavec::task<void> a5() { std::vector<std::string> v(3); weavec::scope t; s5(t, {v[0], v[1]}); v.clear(); co_await t.join(); } // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
weavec::task<void> a6() { std::vector<std::string> v(3); weavec::scope t; s6(t, put(v[0])); v.clear(); co_await t.join(); } // expected-error {{a coroutine that uses what 'v' points to is stored in what 's6' keeps, which may outlive it [weavec-safe:escape]}} // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
weavec::task<void> a7() { weavec::scope t; std::vector<std::string> v(3); s1(t, v[0]); co_await t.join(); } // expected-error {{'t' points into 'v', which may change during the suspension here [weavec-safe:stale-borrow]}}
weavec::task<void> a8() { weavec::scope t; { std::string v; s1(t, v); } co_await t.join(); } // expected-error {{'t' points into 'v', whose lifetime has ended [weavec-safe:stale-borrow]}}
weavec::task<void> a9() { std::string v; weavec::scope t; s1(t, v); co_await t.join(); std::cout << v; }
weavec::task<void> b1() { std::string v; weavec::scope t; s1(t, v); std::cout << v.size(); co_await t.join(); v = "x"; std::cout << v; }
struct Server { weavec::scope beside; std::string name; Server(const Server &) = delete; Server() = default;
  void go(std::string &WEAVEC_ESCAPES to) { s1(beside, to); }
  void of(std::string &to) { s1(beside, to); } // expected-error {{the address of 'to' is kept by 's1', and 'of' only borrows it [weavec-safe:escape]}} // expected-error {{a coroutine that uses the parameter 'to' is stored in 'this->beside', and may go on after the call [weavec-safe:escape]}}
};
weavec::task<void> c1() { std::vector<std::string> v(3); Server t; t.go(v[0]); v.clear(); co_await t.beside.join(); } // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct Two { weavec::scope &in; };
weavec::task<void> c2() { std::vector<std::string> v(3); weavec::scope t; Two two{t}; s1(two.in, v[0]); v.clear(); co_await t.join(); } // expected-error {{'t' points into 'v', which the call to 's1' may reach through 'two.in' [weavec-safe:stale-borrow]}}
void each(std::vector<weavec::task<void>> &in, std::string &WEAVEC_ESCAPES to) { in.push_back(put(to)); }
weavec::task<void> c3() { std::vector<std::string> v(3); std::vector<weavec::task<void>> all; each(all, v[0]); v.clear(); for (auto &one : all) co_await std::move(one); } // expected-error {{'all' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}} // expected-error {{the loop over 'all' continues after 'clear' may have changed 'v' [weavec-safe:stale-borrow]}} // expected-error {{'one' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}} // expected-error {{what is awaited uses 'one', a borrow into 'v', which may change before it is done [weavec-safe:stale-borrow]}}
void k1(weavec::scope &in, const std::string &WEAVEC_ESCAPES of) { in.spawn(show(of)); }
void k2(weavec::scope &in, std::string &WEAVEC_ESCAPES of) { in.spawn(show(of)); in.spawn(put(of)); } // expected-error {{'in' keeps a borrow of 'of', which 'put' may have changed [weavec-safe:stale-borrow]}}
void k3(weavec::scope &in, std::string &WEAVEC_ESCAPES of) { in.spawn(show(of)); }
weavec::task<void> d1() { std::string v; weavec::scope t; k1(t, v); k1(t, v); co_await t.join(); }
weavec::task<void> d2() { std::string v; weavec::scope t; k3(t, v); s1(t, v); co_await t.join(); } // expected-error {{'s1' may change 'v' through 't', which is passed with 'v' [weavec-safe:call-alias]}} // expected-error {{'t' was taken from 'v' before the call to 's1', which may change what 'v' owns [weavec-safe:stale-borrow]}}
weavec::task<void> d3() { std::string v; weavec::scope t; k3(t, v); t.spawn(put(v)); co_await t.join(); } // expected-error {{'t' was taken from 'v' before the call to 'put', which may change what 'v' owns [weavec-safe:stale-borrow]}}
weavec::task<void> d4() { std::string v; weavec::scope t; k3(t, v); v = "x"; co_await t.join(); } // expected-error {{'t' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
weavec::task<void> d5() { std::string v; weavec::scope t; std::string_view w = v; s1(t, v); co_await t.join(); std::cout << w; } // expected-error {{'w' was taken from 'v' before the call to 's1', which may change what 'v' owns [weavec-safe:stale-borrow]}}
weavec::task<void> d6() { std::string v; weavec::scope t; s1(t, v); std::string_view w = v; co_await t.join(); std::cout << w; } // expected-error {{'w' points into 'v', which may change during the suspension here [weavec-safe:stale-borrow]}}
weavec::task<void> d7() { std::string v; weavec::scope t, u; k3(t, v); u.spawn(put(v)); co_await t.join(); } // expected-error {{'t' was taken from 'v' before the call to 'put', which may change what 'v' owns [weavec-safe:stale-borrow]}}
