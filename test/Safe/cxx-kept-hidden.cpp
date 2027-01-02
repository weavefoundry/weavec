// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// A view that a function is given and stores in a member that hides what it
// holds (a 'std::any', a 'std::function' made from a functor or a binder) is one
// that no caller sees kept: it is 'escape', unless the parameter says
// WEAVEC_ESCAPES, and callers then hold it. So an object whose only place for a
// view would be such a callable keeps none that a member function is given,
// called by name or through a pointer (RFC 0053, amendment 100).

#include <weavec.h>
#include <any>
#include <functional>
#include <string>
#include <string_view>
#include <iostream>
#include <memory>
#include <vector>
struct S11 { std::function<void(int)> w; void set(std::string_view a) { w = std::bind([](std::string_view, int) {}, a, std::placeholders::_1); } }; // expected-error {{'this->w' would keep a borrow of the parameter 'a', which its type does not show [weavec-safe:escape]}}
struct S12 { std::function<void(int)> w; void set(std::string_view a) { w = std::bind_front([](std::string_view, int) {}, a); } }; // expected-error {{'this->w' would keep a borrow of the parameter 'a', which its type does not show [weavec-safe:escape]}}
struct F { std::string_view a; void operator()(int) const {} };
struct S13 { std::function<void(int)> w; void set(std::string_view a) { w = F{a}; } }; // expected-error {{'this->w' would keep a borrow of the parameter 'a', which its type does not show [weavec-safe:escape]}}
struct S14 { std::function<void(int)> w; void set(std::string_view a) { F f{a}; w = f; } }; // expected-error {{'this->w' would keep a borrow of the parameter 'a', which its type does not show [weavec-safe:escape]}}
struct S15 { std::any w; void set(std::string_view a) { w = a; } }; // expected-error {{'this->w' would keep a borrow of the parameter 'a', which its type does not show [weavec-safe:escape]}}
struct S17 { std::function<void(int)> w; explicit S17(std::string_view a) : w(F{a}) {} }; // expected-error {{'w' would keep a borrow of the parameter 'a', which its type does not show [weavec-safe:escape]}}
struct S18 { std::vector<std::function<void(int)>> w; void set(std::string_view a) { w.push_back(F{a}); } }; // expected-error {{'this->w' would keep a borrow of the parameter 'a', which its type does not show [weavec-safe:escape]}}
struct S19 { std::function<void(int)> w; void set(std::string_view a) { w = [s = std::string(a)](int) { (void)s; }; } };
struct S20 { std::string_view n; std::any w; void set(std::string_view a) { w = a; } };
struct S21 { std::function<void(int)> w; void set(F f) { w = f; } }; // expected-error {{'this->w' would keep a borrow of the parameter 'f', which its type does not show [weavec-safe:escape]}}
struct T2 { std::function<void(int)> w; void set(std::string_view a); void run(const std::string &l) { set(l); } };
struct T3 { std::ostream &o; void set(std::string_view a); void run(const std::string &l) { set(l); } };
struct T4 { std::ostream &o; std::function<void(int)> w; void set(std::string_view a); void run(const std::string &l) { set(l); auto h = &T4::set; (this->*h)(l); std::invoke(h, this, l); std::mem_fn(h)(this, l); } };
struct T5 { std::ostream &o; std::string_view w; void set(std::string_view a);
 void run(const std::string &l) { auto h = &T5::set; (this->*h)(l); } }; // expected-error {{the address of 'l' is kept by 'this', and 'run' only borrows it [weavec-safe:escape]}}
struct T6 { std::ostream &o; std::any w; void set(std::string_view a);
 void run(const std::string &l) { auto h = &T6::set; (this->*h)(l); } }; // expected-error {{the address of 'l' is kept by 'this', and 'run' only borrows it [weavec-safe:escape]}}
struct T9 { std::vector<std::string_view> &o; std::function<void(int)> w; void set(std::string_view a);
 void run(const std::string &l) { auto h = &T9::set; (this->*h)(l); } }; // expected-error {{the address of 'l' is kept by 'this', and 'run' only borrows it [weavec-safe:escape]}}
struct T10 { std::ostream &o; std::function<void(int)> w; void set(std::string_view a) { w = std::bind([](std::string_view, int) {}, a, std::placeholders::_1); } }; // expected-error {{'this->w' would keep a borrow of the parameter 'a', which its type does not show [weavec-safe:escape]}}
struct T11 { std::function<void(int)> w; void set(std::string_view WEAVEC_ESCAPES a) { w = F{a}; } };
void u1() { T11 t; { std::string s = "a"; t.set(s); } t.w(1); } // expected-error {{'t' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
void u2() { std::string s = "a"; T11 t; t.set(s); t.w(1); }
struct T12 { std::function<void(int)> w; explicit T12(std::string_view WEAVEC_ESCAPES a) : w(F{a}) {} }; // expected-error {{'w' would keep a borrow of the parameter 'a', which its type does not show [weavec-safe:escape]}}
struct T13 { std::string_view a; std::function<void(int)> w; explicit T13(std::string_view a) : a(a), w(F{a}) {} };
struct T14 { F f; explicit T14(std::string_view a) : f{a} {} };
void u3(std::unique_ptr<T14> &t) { std::string s = "a"; t = std::make_unique<T14>(s); } // expected-error {{a borrow of 's' is stored in 't', which outlives it [weavec-safe:escape]}}
void u4() { std::unique_ptr<T14> t; { std::string s = "a"; t = std::make_unique<T14>(s); } t->f(1); } // expected-error {{'t' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
