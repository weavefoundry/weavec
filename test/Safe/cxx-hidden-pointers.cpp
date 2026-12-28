// RFC 0053 amendment 171: a constructor that keeps the address of what it is given in
// a part that another file defines (`struct Impl;`), or in a polymorphic object, says
// so, whatever kind of member the address is stored in. A file that sees only the
// class takes one that says nothing to keep nothing.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %t/h.cpp
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %t/g3.cpp
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %t/u3.cpp

//--- h.h
#pragma once
#include <memory>
#include <string>
#include <vector>
struct Options { int threads = 1; std::string s; };
#define C(N) class N { public: explicit N(const Options &o); ~N(); private: struct Impl; std::unique_ptr<Impl> impl_; }
C(P1); C(P2); C(P3); C(P4); C(P5); C(P6); C(P7); C(P8); C(P9);

//--- g3.h
#pragma once
#include <memory>
#include <string>
#include <string_view>
struct Options { int threads = 1; std::string s; };
struct Base { virtual ~Base(); };
struct Other { std::string t; };
#define C(N, ...) class N { public: explicit N(const Options &o __VA_ARGS__); ~N(); void set(const Options &o); private: struct Impl; std::unique_ptr<Impl> impl_; std::unique_ptr<Base> base_; }
C(Q1,); C(Q2,); C(Q3, WEAVEC_LIFETIMEBOUND);
struct Part;
class Q4 { public: explicit Q4(const Options &o); std::shared_ptr<Part> p; const Options *q = nullptr; };

//--- h.cpp
#include "h.h"
#include <optional>
#include <utility>
#include <map>
#include <tuple>
struct H { const Options *o; };
struct P1::Impl { const Options *o; };
P1::P1(const Options &o) : impl_(std::make_unique<Impl>(&o)) {} // expected-error {{the address of 'o' is kept by 'impl_', and 'P1' only borrows it [weavec-safe:escape]}}
struct P2::Impl { const Options *o; };
P2::P2(const Options &o) { Impl i{&o}; impl_ = std::make_unique<Impl>(i); } // expected-error {{the address of 'o' is kept by 'this->impl_', and 'P2' only borrows it [weavec-safe:escape]}}
struct P3::Impl { H h; };
P3::P3(const Options &o) : impl_(std::make_unique<Impl>()) { impl_->h = H{&o}; } // expected-error {{the address of 'o' is kept by 'this->impl_->h', and 'P3' only borrows it [weavec-safe:escape]}}
struct P4::Impl { std::vector<H> h; };
P4::P4(const Options &o) : impl_(std::make_unique<Impl>()) { impl_->h.push_back({&o}); } // expected-error {{the address of 'o' is kept by 'this->impl_->h', and 'P4' only borrows it [weavec-safe:escape]}}
struct P5::Impl { std::vector<H> h; };
P5::P5(const Options &o) : impl_(std::make_unique<Impl>()) { impl_->h.emplace_back(&o); } // expected-error {{the address of 'o' is kept by 'this->impl_->h', and 'P5' only borrows it [weavec-safe:escape]}}
struct P6::Impl { std::optional<H> h; };
P6::P6(const Options &o) : impl_(std::make_unique<Impl>()) { impl_->h.emplace(&o); } // expected-error {{the address of 'o' is kept by 'this->impl_->h', and 'P6' only borrows it [weavec-safe:escape]}}
struct P7::Impl { std::pair<int, const Options *> h; };
P7::P7(const Options &o) : impl_(std::make_unique<Impl>()) { impl_->h = {1, &o}; } // expected-error {{the address of 'o' is kept by 'pair', and 'P7' only borrows it [weavec-safe:escape]}}
struct P8::Impl { std::map<int, const Options *> h; };
P8::P8(const Options &o) : impl_(std::make_unique<Impl>()) { impl_->h[1] = &o; } // expected-error {{the address of 'o' is kept by 'impl_->h[1]', and 'P8' only borrows it [weavec-safe:escape]}}
struct P9::Impl { std::tuple<int, const Options *> h; };
P9::P9(const Options &o) : impl_(std::make_unique<Impl>()) { impl_->h = std::make_tuple(1, &o); } // expected-error {{the address of 'o' is kept by 'this->impl_->h', and 'P9' only borrows it [weavec-safe:escape]}}

//--- g3.cpp
#include <weavec.h>
#include "g3.h"
struct D : Base { const Options &o; explicit D(const Options &o) : o(o) {} };
struct Q1::Impl { const Options *o; };
Q1::Q1(const Options &o) : impl_(std::make_unique<Impl>()), base_(std::make_unique<D>(o)) {} // expected-error {{'base_' would keep a borrow of the parameter 'o', which the type of the object does not show [weavec-safe:escape]}}
struct Q2::Impl { const Options *o; };
Q2::Q2(const Options &o) : impl_(std::make_unique<Impl>()) { impl_->o = &o; } // expected-error {{the address of 'o' is kept by 'impl_->o', and 'Q2' only borrows it [weavec-safe:escape]}}
struct Q3::Impl { const Options *o; };
Q3::Q3(const Options &o) : impl_(std::make_unique<Impl>()) { impl_->o = &o; }
struct Part { const Options *o; };
Q4::Q4(const Options &o) : p(std::make_shared<Part>(&o)) {} // expected-error {{the address of 'o' is kept by 'p', and 'Q4' only borrows it [weavec-safe:escape]}}

//--- u3.cpp
#include <weavec.h>
#include "g3.h"
#include <vector>
Q1 a1(const Options &o, std::string_view n) { return Q1(o); }
Q1 a2(std::string_view n) { Options o; return Q1(o); }
Q3 a3(std::string_view n) { Options o; return Q3(o); } // expected-error {{'Q3(o)' holds a borrow of 'o' and is returned [weavec-safe:escape]}}
Q4 a4(std::string_view n) { Options o; return Q4(o); }
std::unique_ptr<Q1> b1(const Options &o, std::string_view n) { return std::make_unique<Q1>(o); }
std::unique_ptr<Q3> b3(std::string_view n) { Options o; return std::make_unique<Q3>(o); } // expected-error {{'std::make_unique<Q3>(o)' holds a borrow of 'o' and is returned [weavec-safe:escape]}}
std::unique_ptr<Q4> b4(std::string_view n) { Options o; return std::make_unique<Q4>(o); }
void c4(std::vector<Q4> &v) { Options o; v.emplace_back(o); }
void c5(std::vector<std::unique_ptr<Q3>> &v) { Options o; v.push_back(std::make_unique<Q3>(o)); } // expected-error {{a borrow of 'o' is stored in 'v', which outlives it [weavec-safe:escape]}}
void c6(std::vector<std::unique_ptr<Q1>> &v) { Options o; v.push_back(std::make_unique<Q1>(o)); }
