// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 237: a class that shows a reference to the whole of what
// it is given, and hides what its callables and polymorphic members hold: its
// callers take it to borrow the whole, and storing more is an error in it.
#include <any>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

namespace n1 {
struct Cmd { virtual ~Cmd() = default; virtual void go() = 0; };
struct Editor { std::vector<std::unique_ptr<Cmd>> h; };
class A1 { public: explicit A1(std::ostream &out); void run(); private: std::ostream &out_; Editor e_; };
class A2 { public: explicit A2(std::ostream &out); void run(); private: std::ostream &out_; std::unique_ptr<Editor> e_; };
class A3 { public: explicit A3(std::ostream &out); void run(); private: std::ostream &out_; std::unique_ptr<Editor> e_; std::map<std::string, std::function<void()>> c_; };
class A4 { public: explicit A4(std::ostream &out) WEAVEC_ESCAPES; void run(); private: std::ostream &out_; std::unique_ptr<Editor> e_; std::map<std::string, std::function<void()>> c_; };
struct Node { std::string n; std::vector<std::unique_ptr<Node>> kids; };
void a1() { std::ostringstream o; A1 a(o); a.run(); }
void a2() { std::ostringstream o; A2 a(o); a.run(); }
void a3() { std::ostringstream o; A3 a(o); a.run(); }
void a4() { std::ostringstream o; A4 a(o); a.run(); }
} // namespace n1
namespace n2 {
using Rows = std::vector<std::string>;
struct Cmd { virtual ~Cmd() = default; virtual void go() = 0; };
struct Show : Cmd { std::string_view t; explicit Show(std::string_view x) : t(x) {} void go() override; };
struct ShowR : Cmd { Rows &t; explicit ShowR(Rows &x) : t(x) {} void go() override; };
struct Editor { std::vector<std::unique_ptr<Cmd>> h; };
class A1 { public: explicit A1(Rows &r) : r_(r) { h_.push_back(std::make_unique<Show>(r[0])); } void run() { r_.clear(); } private: Rows &r_; std::vector<std::unique_ptr<Cmd>> h_; }; // expected-error {{'this->h_' would keep a borrow of the parameter 'r', which the type of the object does not show [weavec-safe:escape]}} // expected-error {{'h_' keeps a borrow of 'r_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class A2 { public: explicit A2(Rows &r) : r_(r) { e_.h.push_back(std::make_unique<Show>(r[0])); } void run() { r_.clear(); } private: Rows &r_; Editor e_; }; // expected-error {{'this->e_.h' would keep a borrow of the parameter 'r', which the type of the object does not show [weavec-safe:escape]}} // expected-error {{'e_' keeps a borrow of 'r_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class A3 { public: explicit A3(Rows &r) : r_(r) { e_->h.push_back(std::make_unique<Show>(r[0])); } void run() { r_.clear(); } private: Rows &r_; std::unique_ptr<Editor> e_ = std::make_unique<Editor>(); }; // expected-error {{'this->e_->h' would keep a borrow of the parameter 'r', which the type of the object does not show [weavec-safe:escape]}} // expected-error {{'e_' keeps a borrow of 'r_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class A4 { public: explicit A4(Rows &r) : r_(r), c_(std::make_unique<Show>(r[0])) {} void run() { r_.clear(); } private: Rows &r_; std::unique_ptr<Cmd> c_; }; // expected-error {{'c_' would keep a borrow of the parameter 'r', which the type of the object does not show [weavec-safe:escape]}} // expected-error {{'c_' keeps a borrow of 'r_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class A5 { public: explicit A5(Rows &r) : r_(r), c_(std::make_unique<ShowR>(r)) {} void run() { r_.clear(); } private: Rows &r_; std::unique_ptr<Cmd> c_; };
class A6 { public: explicit A6(Rows &r) : r_(r), c_([v = std::string_view(r[0])] {}) {} void run() { r_.clear(); } private: Rows &r_; std::function<void()> c_; }; // expected-error {{the lambda is kept by 'c_' and captures 'v', which holds a borrow [weavec-safe:escape]}}
class A7 { public: explicit A7(Rows &WEAVEC_ESCAPES r) : r_(r), c_(std::make_unique<Show>(r[0])) {} void run() { r_.clear(); } private: Rows &r_; std::unique_ptr<Cmd> c_; }; // expected-error {{'c_' keeps a borrow of 'r_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class A8 { public: explicit A8(Rows &r) : r_(r) {} void set() { c_ = std::make_unique<Show>(r_[0]); } void run() { r_.clear(); } private: Rows &r_; std::unique_ptr<Cmd> c_; }; // expected-error {{'this->c_' would keep a borrow of what 'r_' owns, which the type of the object does not show [weavec-safe:escape]}} // expected-error {{'c_' keeps a borrow of 'r_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
} // namespace n2
namespace n3 {
using Rows = std::vector<std::string>;
struct Cmd { virtual ~Cmd() = default; virtual void go() = 0; };
struct Show : Cmd { std::string_view t; explicit Show(std::string_view x) : t(x) {} void go() override; };
class B1 { public: explicit B1(Rows &r) : r_(r), c_(std::make_unique<Show>(r[0])) {} void run() { r_.clear(); } private: Rows &r_; std::unique_ptr<Show> c_; }; // expected-error {{'c_' keeps a borrow of 'r_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class B2 { public: explicit B2(Rows &r) : r_(r), c_(r[0]) {} void run() { r_.clear(); } private: Rows &r_; Show c_; }; // expected-error {{'c_' keeps a borrow of 'r_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class B3 { public: explicit B3(Rows &r) : r_(r) { c_.emplace_back(r[0]); } void run() { r_.clear(); } private: Rows &r_; std::vector<Show> c_; }; // expected-error {{'c_' keeps a borrow of 'r_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class B4 { public: explicit B4(Rows &r) : r_(r) { c_.push_back(r[0]); } void run() { r_.clear(); } private: Rows &r_; std::vector<std::string_view> c_; }; // expected-error {{'c_' keeps a borrow of 'r_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class B5 { public: explicit B5(Rows &r) : r_(r), c_(std::make_unique<Show>(r[0])) {} void run() { r_.clear(); } private: Rows &r_; std::unique_ptr<Cmd> c_; }; // expected-error {{'c_' would keep a borrow of the parameter 'r', which the type of the object does not show [weavec-safe:escape]}} // expected-error {{'c_' keeps a borrow of 'r_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
class B6 { public: explicit B6(Rows &r) : r_(r) { c_.push_back(std::make_unique<Show>(r[0])); } void run() { r_.clear(); c_.clear(); } private: Rows &r_; std::vector<std::unique_ptr<Cmd>> c_; }; // expected-error {{'this->c_' would keep a borrow of the parameter 'r', which the type of the object does not show [weavec-safe:escape]}}
class B7 { public: explicit B7(Rows &r) : r_(r) { c_.push_back(std::make_unique<Show>(r[0])); } void run() { c_.clear(); r_.clear(); } private: Rows &r_; std::vector<std::unique_ptr<Cmd>> c_; }; // expected-error {{'this->c_' would keep a borrow of the parameter 'r', which the type of the object does not show [weavec-safe:escape]}}
} // namespace n3
namespace n4 {
using Rows = std::vector<std::string>;
struct Cmd { virtual ~Cmd() = default; virtual void go() = 0; };
struct Show : Cmd { std::string_view t; explicit Show(std::string_view x) : t(x) {} void go() override; };
struct ShowR : Cmd { Rows &t; explicit ShowR(Rows &x) : t(x) {} void go() override; };
class A1 { public: explicit A1(Rows &r) : r_(r) { h_.push_back(std::make_unique<Show>(r[0])); } void go(); private: Rows &r_; std::vector<std::unique_ptr<Cmd>> h_; }; // expected-error {{'this->h_' would keep a borrow of the parameter 'r', which the type of the object does not show [weavec-safe:escape]}}
class A2 { public: explicit A2(Rows &r) : r_(r) {} void set() { h_.push_back(std::make_unique<Show>(r_[0])); } void go(); private: Rows &r_; std::vector<std::unique_ptr<Cmd>> h_; }; // expected-error {{'this->h_' would keep a borrow of what 'r_' owns, which the type of the object does not show [weavec-safe:escape]}}
class A3 { public: explicit A3(Rows &r) : r_(r), h_(std::make_unique<Show>(r[0])) {} void go(); private: Rows &r_; std::unique_ptr<Cmd> h_; }; // expected-error {{'h_' would keep a borrow of the parameter 'r', which the type of the object does not show [weavec-safe:escape]}}
class A4 { public: explicit A4(Rows &r) : r_(r) {} void set() { h_ = std::make_unique<Show>(r_[0]); } void go(); private: Rows &r_; std::unique_ptr<Cmd> h_; }; // expected-error {{'this->h_' would keep a borrow of what 'r_' owns, which the type of the object does not show [weavec-safe:escape]}}
class A5 { public: explicit A5(Rows &r) : r_(r), h_(std::make_unique<ShowR>(r)) {} void set() { h_ = std::make_unique<ShowR>(r_); } void go(); private: Rows &r_; std::unique_ptr<Cmd> h_; };
class A6 { public: explicit A6(Rows &r WEAVEC_LIFETIMEBOUND) : r_(r), h_(std::make_unique<Show>(r[0])) {} void set() { h_ = std::make_unique<Show>(r_[0]); } void go(); private: Rows &r_; std::unique_ptr<Cmd> h_; };
class A7 { public: explicit A7(Rows &r) : r_(r) {} void set() { f_ = [v = std::string_view(r_[0])] { }; } void go(); private: Rows &r_; std::function<void()> f_; }; // expected-error {{the lambda is kept by 'this->f_' and captures 'v', which holds a borrow [weavec-safe:escape]}}
class A8 { public: explicit A8(Rows &r) : r_(r) {} void set() { f_ = std::string_view(r_[0]); } void go(); private: Rows &r_; std::any f_; }; // expected-error {{'this->f_' would keep a borrow of what 'r_' owns, which the type of the object does not show [weavec-safe:escape]}}
class A9 { public: explicit A9(Rows &r) : r_(r) {} void set(); void go(); private: Rows &r_; std::unique_ptr<Cmd> h_; std::vector<std::function<void()>> f_; };
class B1 { public: explicit B1(Rows &r) : r_(r) {} void set(); void go(); private: Rows &r_; std::unique_ptr<Cmd> h_; std::string_view f_; };
void a1() { Rows r; A1 a(r); a.go(); r.clear(); a.go(); }
void a6() { Rows r; A6 a(r); a.go(); r.clear(); a.go(); } // expected-error {{'a' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void a9() { Rows r; A9 a(r); a.go(); r.clear(); a.go(); }
void b1() { Rows r; B1 a(r); r.clear(); a.go(); } // expected-error {{'a' points into 'r', which 'clear' may have changed [weavec-safe:stale-borrow]}}
A9 c1() { Rows r; return A9(r); } // expected-error {{what is returned points into 'r', which does not outlive the function [weavec-safe:escape]}}
void c2() { std::unique_ptr<A9> p; { Rows r; p = std::make_unique<A9>(r); } p->go(); } // expected-error {{'p' points into 'r', whose lifetime has ended [weavec-safe:stale-borrow]}}
void c3() { Rows r; auto p = std::make_unique<A9>(r); p->go(); r.clear(); p->go(); }
} // namespace n4
namespace n5 {
using Rows = std::vector<std::string>;
class B1 { public: explicit B1(Rows &r) : r_(r) {} void set(); void go(); private: Rows &r_; std::string_view f_; };
struct Fn { std::string_view v; void operator()() const {} };
class B5 { public: explicit B5(Rows &r) : r_(r) {} void set(std::string_view s) { f_ = std::bind_front([](std::string_view) {}, s); } void go(); private: Rows &r_; std::function<void()> f_; }; // expected-error {{'this->f_' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
class B6 { public: explicit B6(Rows &r) : r_(r) {} void set() { f_ = Fn{r_[0]}; } void go(); private: Rows &r_; std::function<void()> f_; }; // expected-error {{'this->f_' would keep a borrow of what 'r_' owns, which the type of the object does not show [weavec-safe:escape]}}
class B7 { public: explicit B7(Rows &r) : r_(r), f_(Fn{r[0]}) {} void go(); private: Rows &r_; std::function<void()> f_; }; // expected-error {{'Fn{r[0]}' is kept by 'f_' and holds a borrow of 'r' [weavec-safe:escape]}}
class B8 { public: explicit B8(Rows &r) : r_(r) { f_ = Fn{r[0]}; } void go(); private: Rows &r_; std::function<void()> f_; }; // expected-error {{'Fn{r[0]}' is kept by 'this->f_' and holds a borrow of 'r' [weavec-safe:escape]}}
class B9 { public: explicit B9(Rows &r) : r_(r) {} void set() { f_.push_back(Fn{r_[0]}); } void go(); private: Rows &r_; std::vector<std::function<void()>> f_; }; // expected-error {{'this->f_' would keep a borrow of what 'r_' owns, which the type of the object does not show [weavec-safe:escape]}}
class C1 { public: explicit C1(Rows &r) : r_(r) {} void set() { f_.push_back(std::bind_front([](std::string_view) {}, std::string_view(r_[0]))); } void go(); private: Rows &r_; std::vector<std::function<void()>> f_; }; // expected-error {{'this->f_' would keep a borrow of what 'r_' owns, which the type of the object does not show [weavec-safe:escape]}}
class C2 { public: explicit C2(Rows &r) : r_(r) {} void set() { f_ = std::bind_front([](const Rows &) {}, std::ref(r_)); } void go(); private: Rows &r_; std::function<void()> f_; };
} // namespace n5
namespace n6 {
using Rows = std::vector<std::string>;
class B1 { public: explicit B1(Rows &r) : r_(r) {} void set(); void go(); private: Rows &r_; std::string_view f_; };
class C3 { public: explicit C3(Rows &r) : r_(r) {} void set() { std::string_view s = r_[0]; f_ = std::bind_front([](std::string_view) {}, s); } void go(); private: Rows &r_; std::function<void()> f_; }; // expected-error {{'this->f_' would keep a borrow of what 'r_' owns, which the type of the object does not show [weavec-safe:escape]}}
class C4 { public: explicit C4(Rows &r) : r_(r) {} void set() { std::string_view s = r_[0]; f_ = [s] { (void)s; }; } void go(); private: Rows &r_; std::function<void()> f_; }; // expected-error {{the lambda is kept by 'this->f_' and captures 's', which holds a borrow [weavec-safe:escape]}}
class C5 { public: explicit C5(Rows &r) : r_(r) {} void set() { f_ = std::bind([](std::string_view) {}, std::string_view(r_[0])); } void go(); private: Rows &r_; std::function<void()> f_; }; // expected-error {{'this->f_' would keep a borrow of what 'r_' owns, which the type of the object does not show [weavec-safe:escape]}}
class C6 { public: explicit C6(Rows &r) : r_(r) {} void set() { auto b = std::bind_front([](std::string_view) {}, std::string_view(r_[0])); f_ = b; } void go(); private: Rows &r_; std::function<void()> f_; }; // expected-error {{'this->f_' would keep a borrow of what 'r_' owns, which the type of the object does not show [weavec-safe:escape]}}
class C7 { public: explicit C7(Rows &r) : r_(r) {} void set() { f_ = std::bind_front([](std::string) {}, r_[0]); } void go(); private: Rows &r_; std::function<void()> f_; };
} // namespace n6
