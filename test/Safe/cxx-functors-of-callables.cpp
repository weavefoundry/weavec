// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 156: an object of a class with a call operator, given by
// reference, may hold a callable that its class does not say it was lent, as
// a struct does: a function that keeps a copy of it, however it is made, is
// given none that holds a borrow of a local.
#include <functional>
using H = std::function<bool(int)>;
struct F { H h; bool operator()(int i) const { return h(i); } };
struct P { H h; };
struct M { H kept; void set(const F &f) { kept = f; } };
struct M2 { H kept; void set(const P &f) { kept = f.h; } };
struct M3 { H kept; void set(const F &f) { kept = f.h; } };
struct M4 { F kept; void set(const F &f) { kept = f; } };
void a(M &m) { int x = 0; F f{[&](int i) { return i == x; }}; m.set(f); } // expected-error {{'f' holds a callable that uses 'x', and 'set' may keep a copy of it [weavec-safe:escape]}}
void b(M2 &m) { int x = 0; P f{[&](int i) { return i == x; }}; m.set(f); } // expected-error {{'f' holds a callable that uses 'x', and 'set' may keep a copy of it [weavec-safe:escape]}}
void c(M3 &m) { int x = 0; F f{[&](int i) { return i == x; }}; m.set(f); } // expected-error {{'f' holds a callable that uses 'x', and 'set' may keep a copy of it [weavec-safe:escape]}}
void d(M4 &m) { int x = 0; F f{[&](int i) { return i == x; }}; m.set(f); } // expected-error {{'f' holds a callable that uses 'x', and 'set' may keep a copy of it [weavec-safe:escape]}}
struct K { std::function<bool()> kept; void set(const F &f) { kept = std::bind(f, 1); } };
struct L { std::function<bool()> kept; void set(const F &f) { kept = [f] { return f(1); }; } };
struct L2 { std::function<bool()> kept; void set(const F &f) { kept = [&f] { return f(1); }; } }; // expected-error {{the lambda is kept by 'this->kept' and captures 'f' by reference [weavec-safe:escape]}}
static H make(const F &f) { return f; }
static H make2(const H &f) { return [f](int i) { return f(i); }; }
static H make3(const H &f) { return std::bind_front(f); }
static std::function<bool()> make4(const F &f) { return std::bind(f, 1); }
struct N { H kept; void set(const F &f) { kept = make(f); } };
void e(K &m) { int x = 0; F f{[&](int i) { return i == x; }}; m.set(f); } // expected-error {{'f' holds a callable that uses 'x', and 'set' may keep a copy of it [weavec-safe:escape]}}
void g(L &m) { int x = 0; F f{[&](int i) { return i == x; }}; m.set(f); } // expected-error {{'f' holds a callable that uses 'x', and 'set' may keep a copy of it [weavec-safe:escape]}}
void h(N &m) { int x = 0; F f{[&](int i) { return i == x; }}; m.set(f); } // expected-error {{'f' holds a callable that uses 'x', and 'set' may keep a copy of it [weavec-safe:escape]}}
H i() { int x = 0; F f{[&](int i) { return i == x; }}; return make(f); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
H j() { int x = 0; return make2([&](int i) { return i == x; }); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
H k() { int x = 0; return make3([&](int i) { return i == x; }); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
bool l() { H h; { int x = 0; h = make3([&](int i) { return i == x; }); } return h(1); } // expected-error {{'h' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
bool m() { H h; { int x = 0; F f{[&](int i) { return i == x; }}; h = make(f); } return h(1); } // expected-error {{'h' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
std::function<bool()> n() { int x = 0; F f{[&](int i) { return i == x; }}; return make4(f); } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
