// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 156: what a function of the program makes of a callable
// that it is given by reference holds what that one holds, also where the
// callable is written in the call: `negated([&](int i) { … })`.
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include <weavec.h>
using H = std::function<bool(int)>;
H ext(const H &f); 
H extv(H f);
H exto(const std::string &s);
static H same(const H &h) { return h; }
static H wrap(const H &h) { return [h](int i) { return h(i); }; }
static H wrapv(H h) { return [h](int i) { return h(i); }; }
static H choose(bool b, const H &h) { return b ? h : H(); }
static H local(const H &h) { H g = h; return g; }
struct P { H h; };
static P pack(const H &h) { return P{h}; }
static std::vector<H> many(const H &h) { return {h, h}; }
static std::unique_ptr<P> own(const H &h) { return std::make_unique<P>(P{h}); }
struct W { static H st(const H &h) { return h; } H mem(const H &h) const { return h; } };
#define LAM [&](int i) { return i == x; }
H a1() { int x = 0; return ext(LAM); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
H a2() { int x = 0; return extv(LAM); } // expected-error {{the lambda is kept by what 'extv' keeps and captures 'x' by reference [weavec-safe:escape]}} // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
H a3() { int x = 0; return same(LAM); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
H a4() { int x = 0; return wrap(LAM); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
H a5() { int x = 0; return wrapv(LAM); } // expected-error {{the lambda is kept by what 'wrapv' keeps and captures 'x' by reference [weavec-safe:escape]}} // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
H a7() { int x = 0; return choose(true, LAM); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
H a8() { int x = 0; return local(LAM); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
P a9() { int x = 0; return pack(LAM); } // expected-error {{'pack([&](int i) { return i == x; })' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
std::vector<H> b1() { int x = 0; return many(LAM); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
std::unique_ptr<P> b2() { int x = 0; return own(LAM); } // expected-error {{'own([&](int i) { return i == x; })' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
H b3() { int x = 0; return W::st(LAM); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
H b4() { int x = 0; return W().mem(LAM); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
H b5() { int x = 0; H h = LAM; return wrap(h); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
H b6() { int x = 0; auto l = LAM; return wrap(l); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
H b7() { int x = 0; H h; h = wrap(LAM); return h; } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
struct K { H kept; void s() { int x = 0; kept = wrap(LAM); } }; // expected-error {{'wrap([&](int i) { return i == x; })' is kept by 'this->kept' and holds a borrow of 'x' [weavec-safe:escape]}}
struct K2 { H kept; void s(const H &h) { kept = wrap(h); } }; // expected-error {{'this->kept' would keep 'h', which may hold borrows of its caller's locals [weavec-safe:escape]}}
struct K3 { H kept; void s(H h) { kept = wrap(h); } };
bool ok1() { int x = 0; return wrap(LAM)(1) && ext(LAM)(2) && same(LAM)(3); }
bool ok2() { int x = 0; H h = wrap(LAM); return h(1); }
H ok3(int x) { return wrap([x](int i) { return i == x; }); }
H ok4(const H &h) { return wrap(h); }
