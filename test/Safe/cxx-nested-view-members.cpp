// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 170: the views in the members of a struct within a struct are
// told apart, by the function and by its callers.
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
namespace n_mu {
struct Token { unsigned index = 0; };
struct Value { std::shared_ptr<const Token> token; };
struct Mut { Value &v; unsigned &c; Mut(Value &v, unsigned &c) : v(v), c(c) {} };
struct Cols { std::span<Value> values; std::span<unsigned> changed; };
struct A { Cols c; Mut get(int r) const { return Mut(c.values[r], c.changed[r]); } };
struct B { Cols c; Mut get(int r) const { return Mut(c.values[r], c.changed[r]); } static B make(std::vector<Value> &v, std::vector<unsigned> &n) { return B{{v, n}}; } };
struct Own { std::vector<Value> values; std::vector<unsigned> changed; };
struct C { Own c; Mut get(int r) { return Mut(c.values[r], c.changed[r]); } };
struct One { std::vector<Value> values; unsigned bad(int r) { Mut m(values[r], const_cast<unsigned &>(values[r].token->index)); return m.c; } }; // expected-error {{a cast removes 'const' [weavec-safe:pointer-cast]}} // expected-error {{'const_cast<unsigned &>(values[r].toke...' points into 'values', which 'Mut' may change through 'this->values[r]' [weavec-safe:call-alias]}}
Mut fr(Cols &c, int r) { return Mut(c.values[r], c.changed[r]); }
Mut fs(const Cols &c, int r) { return Mut(c.values[r], c.changed[r]); }
Mut ft(Cols c, int r) { return Mut(c.values[r], c.changed[r]); }
struct Deep { std::vector<Cols> cs; Mut get(int r) { return Mut(cs[r].values[r], cs[r].changed[r]); } }; // expected-error {{'this->cs[r].values[r]', which 'Mut' may change, may be 'this->cs[r].changed[r]' [weavec-safe:call-alias]}}
struct Ptr { Cols *c; Mut get(int r) { return Mut(c->values[r], c->changed[r]); } }; // expected-error {{'this->c->values[r]' is reached through a pointer kept in memory, and 'Mut' may change what it owns [weavec-safe:owner-path]}}
struct Vw { std::span<std::string> all; std::string_view one; };
struct Nst { Vw v; void go() { v.all[0].clear(); n = v.one.size(); } std::size_t n; };
void go1(Vw v) { v.all[0].clear(); (void)v.one[0]; }
void go2(Vw &v) { v.all[0].clear(); (void)v.one[0]; }
struct Two { Vw v; int n; };
void go3(Two t) { t.v.all[0].clear(); (void)t.v.one[0]; }
void c1(std::vector<std::string> &s) { Vw v{s, s[0]}; go1(v); } // expected-error {{'one' of 'v' may point into 's', which 'go1' may change through its member 'all' [weavec-safe:call-alias]}}
void c2(std::vector<std::string> &s) { Vw v{s, s[0]}; go2(v); } // expected-error {{'one' of 'v' may point into 's', which 'go2' may change through its member 'all' [weavec-safe:call-alias]}}
void c3(std::vector<std::string> &s) { Two v{{s, s[0]}, 1}; go3(v); } // expected-error {{'one' of 'v' may point into 's', which 'go3' may change through its member 'v' [weavec-safe:call-alias]}}
void c4(std::vector<std::string> &s) { Nst v{{s, s[0]}, 1}; v.go(); } // expected-error {{'one' of 'v' may point into 's', which 'go' may change through its member 'v' [weavec-safe:call-alias]}}
void c5(std::vector<std::string> &s) { Two v{{s, s[0]}, 1}; v.v.all[0].clear(); (void)v.v.one[0]; } // expected-error {{'v' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void c6(Vw v) { v.one = v.all[0]; v.all[0].clear(); (void)v.one[0]; } // expected-error {{'v' points into 'v.all', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void c7(Two v) { v.v.one = v.v.all[0]; v.v.all[0].clear(); (void)v.v.one[0]; } // expected-error {{'v' points into 'v.v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
struct Sto { Vw v; void put() { v.one = v.all[0]; } void both() { put(); v.all[0].clear(); (void)v.one[0]; } };
}
namespace n_mv {
struct Vw { std::span<std::string> all; std::string_view one; };
void g1(Vw v);
void g2(int, const Vw &v);
void c1(std::vector<std::string> &s) { Vw v{s, s[0]}; g1(v); } // expected-error {{'one' of 'v' may point into 's', which 'g1' may change through its member 'all' [weavec-safe:call-alias]}}
void c2(std::vector<std::string> &s) { Vw v{s, s[0]}; g2(1, v); } // expected-error {{'one' of 'v' may point into 's', which 'g2' may change through its member 'all' [weavec-safe:call-alias]}}
void c3(std::vector<std::string> &s) { g2(1, Vw{s, s[0]}); } // expected-error {{'one' of 'Vw{s, s[0]}' may point into 's', which 'g2' may change through its member 'all' [weavec-safe:call-alias]}}
void c4(std::vector<std::string> &s) { g1(Vw{s, s[0]}); } // expected-error {{'one' of 'Vw{s, s[0]}' may point into 's', which 'g1' may change through its member 'all' [weavec-safe:call-alias]}}
void c5(std::vector<std::string> &s) { g1({s, s[0]}); } // expected-error {{'one' of '{s, s[0]}' may point into 's', which 'g1' may change through its member 'all' [weavec-safe:call-alias]}}
void c6(std::vector<std::string> &s, std::string &o) { g1({s, o}); }
Vw c7(std::vector<std::string> &s) { return {s, s[0]}; }
}
namespace n_my {
struct Vw { std::span<std::string> all; std::string_view one; };
struct Two { Vw v; int n; };
void a1(std::span<std::string> s) { Two t{}; t.v.one = s[0]; s[0].clear(); (void)t.v.one[0]; } // expected-error {{'t' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void a2(std::span<std::string> s, Two t) { t.v.one = s[0]; s[0].clear(); (void)t.v.one[0]; } // expected-error {{'t' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void a3(Two t) { t.v.one = t.v.all[0]; t.v.all[0].clear(); (void)t.v.one[0]; } // expected-error {{'t' points into 't.v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void a4(Two t) { std::string_view o = t.v.all[0]; t.v.one = o; t.v.all[0].clear(); (void)t.v.one[0]; } // expected-error {{'t' points into 't.v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void a5(Vw t) { t.one = t.all[0]; t.all[0].clear(); (void)t.one[0]; } // expected-error {{'t' points into 't.all', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
