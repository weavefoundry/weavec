// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 160: a member function whose class has no place for a view
// that it is given stores it in no object of a derived class either.
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <any>
#include <weavec.h>
struct E;
struct D { virtual ~D() = default; void a(std::string_view t); void b(std::string_view t); void c(std::string_view t, E &e); void d(std::string_view t); void e(std::string_view t); void f(std::string_view t); void g(std::string_view t); void h(std::string_view t);
  virtual void vkeep(std::string_view WEAVEC_ESCAPES t); virtual E &peer(); int n = 0; std::string own; void j(std::string_view t); };
struct E : D { std::string_view v; std::vector<std::string_view> vs; void setv(std::string_view t); };
void D::a(std::string_view t) { static_cast<E *>(this)->v = t; } // expected-error {{a borrow of the parameter 't' is stored in 'static_cast<E *>(this)->v', and the class of the object does not show it [weavec-safe:escape]}}
void D::b(std::string_view t) { static_cast<E &>(*this).vs.push_back(t); } // expected-error {{a borrow of the parameter 't' is stored in 'static_cast<E &>(*this).vs', and the class of the object does not show it [weavec-safe:escape]}}
void D::c(std::string_view t, E &e) { e.v = t; }
void D::d(std::string_view t) { static_cast<E &>(*this).setv(t); } // expected-error {{a borrow of the parameter 't' is stored in 'static_cast<E &>(*this)', and the class of the object does not show it [weavec-safe:escape]}}
void D::e(std::string_view t) { peer().v = t; } // expected-error {{a borrow of the parameter 't' is stored in 'this->peer().v', and the class of the object does not show it [weavec-safe:escape]}}
void D::f(std::string_view t) { peer().setv(t); } // expected-error {{a borrow of the parameter 't' is stored in 'this->peer()', and the class of the object does not show it [weavec-safe:escape]}}
void D::g(std::string_view t) { E &x = peer(); x.vs.emplace_back(t); } // expected-error {{a borrow of the parameter 't' is stored in 'x.vs', and the class of the object does not show it [weavec-safe:escape]}}
void D::h(std::string_view t) { this->vkeep(t.substr(1)); } // expected-error {{a borrow of the parameter 't' is stored in what 'vkeep' keeps, and the class of the object does not show it [weavec-safe:escape]}}

void D::j(std::string_view t) { auto l = [&] { vkeep(t); }; l(); } // expected-error {{a borrow of the parameter 't' is stored in what 'vkeep' keeps, and the class of the object does not show it [weavec-safe:escape]}}
struct Y { std::string s; virtual ~Y() = default; void i(std::string_view t) { s = t; put(t); } virtual void put(std::string_view t); };
