// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 171: a constructor of a class that is not a view says that it
// keeps the address of what it is given, however it is stored; a caller relies on one
// that says nothing.
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <weavec.h>
namespace n_ka {
struct Options { std::string s = "hello, a long enough string to be on the heap"; };
struct H { const Options *o; };
struct Hc { const Options *o; explicit Hc(const Options *WEAVEC_ESCAPES o) : o(o) {} };
class X1 { std::unique_ptr<H> h; public: explicit X1(const Options &o) : h(std::make_unique<H>(&o)) {} auto n() const { return h->o->s.size(); } }; // expected-error {{the address of 'o' is kept by 'h', and 'X1' only borrows it [weavec-safe:escape]}}
class X2 { std::unique_ptr<Hc> h; public: explicit X2(const Options &o) : h(std::make_unique<Hc>(&o)) {} auto n() const { return h->o->s.size(); } }; // expected-error {{the address of 'o' is kept by 'make_unique', and 'X2' only borrows it [weavec-safe:escape]}}
class X3 { std::vector<H> h; public: explicit X3(const Options &o) { h.push_back({&o}); } }; // expected-error {{the address of 'o' is kept by 'this->h', and 'X3' only borrows it [weavec-safe:escape]}}
class X4 { std::vector<H> h; public: explicit X4(const Options &o) { h.emplace_back(&o); } }; // expected-error {{the address of 'o' is kept by 'this->h', and 'X4' only borrows it [weavec-safe:escape]}}
class X5 { H h; public: explicit X5(const Options &o) : h{&o} {} }; // expected-error {{the address of 'o' is kept by 'h', and 'X5' only borrows it [weavec-safe:escape]}}
class X6 { std::optional<H> h; public: explicit X6(const Options &o) : h(&o) {} }; // expected-error {{the address of 'o' is kept by 'h', and 'X6' only borrows it [weavec-safe:escape]}}
class X7 { std::shared_ptr<H> h; public: explicit X7(const Options &o) { h = std::make_shared<H>(&o); } }; // expected-error {{the address of 'o' is kept by 'this->h', and 'X7' only borrows it [weavec-safe:escape]}}
class X8 { std::shared_ptr<Hc> h; public: explicit X8(const Options &o) { h = std::make_shared<Hc>(&o); } }; // expected-error {{the address of 'o' is kept by 'make_shared', and 'X8' only borrows it [weavec-safe:escape]}}
class X9 { std::vector<Hc> h; public: explicit X9(const Options &o) { h.emplace_back(&o); } }; // expected-error {{the address of 'o' is kept by 'emplace_back', and 'X9' only borrows it [weavec-safe:escape]}}
#ifdef MAIN
X1 make() { Options o; return X1(o); }
int main() { auto x = make(); std::string pad(100, 'x'); std::printf("%zu\n", x.n()); }
#endif
X1 a1() { Options o; X1 x(o); return x; }
X2 a2() { Options o; X2 x(o); return x; }
X3 a3() { Options o; X3 x(o); return x; }
X4 a4() { Options o; X4 x(o); return x; }
X5 a5() { Options o; X5 x(o); return x; }
X6 a6() { Options o; X6 x(o); return x; }
X7 a7() { Options o; X7 x(o); return x; }
X8 a8() { Options o; X8 x(o); return x; }
X9 a9() { Options o; X9 x(o); return x; }
}
namespace n_ke {
struct Options { std::string s; };
struct H { const Options *o; };
class E { const Options *p; public: explicit E(const Options &WEAVEC_ESCAPES o); };
class L { H h; public: explicit L(const Options &o WEAVEC_LIFETIMEBOUND); };
class N { const Options *p; public: explicit N(const Options &o); };
class I { const Options *p; public: explicit I(const Options &o) : p(nullptr) { (void)o.s.size(); } };
void a1(std::vector<E> &v) { Options o; v.emplace_back(o); }
void a2(std::vector<E> &v) { Options o; v.push_back(E(o)); } // expected-error {{a borrow of 'o' is stored in 'v', which outlives it [weavec-safe:escape]}}
void a3(std::vector<E> &v, const Options &o) { v.emplace_back(o); } // expected-error {{the address of 'o' is kept by 'emplace_back', and 'a3' only borrows it [weavec-safe:escape]}}
void a4(std::vector<E> &v, const Options &o) { v.push_back(E(o)); } // expected-error {{the address of 'o' is kept by 'E', and 'a4' only borrows it [weavec-safe:escape]}}
void a5(std::vector<E> &v, const Options &WEAVEC_ESCAPES o) { v.push_back(E(o)); v.emplace_back(o); }
void b1(std::vector<L> &v) { Options o; v.emplace_back(o); } // expected-error {{a borrow of 'o' is stored in 'v', which outlives it [weavec-safe:escape]}}
void b2(std::vector<L> &v) { Options o; v.push_back(L(o)); } // expected-error {{a borrow of 'o' is stored in 'v', which outlives it [weavec-safe:escape]}}
void c1(std::vector<N> &v) { Options o; v.emplace_back(o); }
void c2(std::vector<N> &v) { Options o; v.push_back(N(o)); }
void d1(std::vector<I> &v) { Options o; v.emplace_back(o); }
void d2(std::vector<I> &v) { Options o; v.push_back(I(o)); }
E a6() { Options o; return E(o); } // expected-error {{'E(o)' holds a borrow of 'o' and is returned [weavec-safe:escape]}}
N c6() { Options o; return N(o); }
}
namespace n_kd {
struct Options { std::string s; };
struct H { const Options *o; };
class V { const Options &r; public: explicit V(const Options &o); };
class X { H h; public: explicit X(const Options &o); };
void a1(std::vector<V> &v) { Options o; v.emplace_back(o); } // expected-error {{a borrow of 'o' is stored in 'v', which outlives it [weavec-safe:escape]}}
void a2(std::vector<X> &v) { Options o; v.emplace_back(o); }
void b1(std::vector<V> &v, const Options &o) { v.emplace_back(o); } // expected-error {{'v' would keep a borrow of the parameter 'o', which is lent for the call only [weavec-safe:escape]}}
void b2(std::vector<X> &v, const Options &o) { v.emplace_back(o); }
void b3(std::vector<X> &v, const Options &o) { v.push_back(X(o)); }
void b4(std::vector<H> &v, const Options &o) { v.emplace_back(&o); } // expected-error {{the address of 'o' is kept by 'v', and 'b4' only borrows it [weavec-safe:escape]}}
void b5(std::vector<H> &v) { Options o; v.emplace_back(&o); } // expected-error {{a borrow of 'o' is stored in 'v', which outlives it [weavec-safe:escape]}}
void d1(std::optional<X> &v) { Options o; v.emplace(o); }
void d2(std::map<int, X> &v) { Options o; v.emplace(1, o); }
void d3(std::map<int, X> &v) { Options o; v.try_emplace(1, o); }
void d4(std::map<int, X> &v) { Options o; v.insert({1, X(o)}); }
void d5(std::pair<int, X> &v) { Options o; v = std::pair<int, X>(1, o); }
}
