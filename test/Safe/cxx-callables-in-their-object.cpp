// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 233: an object that holds a callable, on which a member
// function is called, is one that the function may call beside what it is
// given: `bus.emit(items[0])`, where a handler changes `items`.
#include <functional>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
struct Item { std::vector<int> v; };
struct P { std::function<void()> f; int n = 0; void run(Item &t) { f(); n += (int)t.v.size(); } };
class Q { public: void set(std::function<void()> g) { f = std::move(g); } void run(Item &t) { f(); n += (int)t.v.size(); } private: std::function<void()> f; int n = 0; };
struct R { std::function<void()> f; int n = 0; void run(Item &t); };
struct C { std::function<void()> f; void run(const Item &t) const { f(); (void)t.v.size(); } };
int free1(P &p, Item &t) { p.f(); return (int)t.v.size(); }
int free2(const P &p, const Item &t) { p.f(); return (int)t.v.size(); }
int free3(const std::function<void()> &f, const Item &t) { f(); return (int)t.v.size(); }
void b1() { std::vector<Item> all(2); P b; b.f = [&] { all.clear(); }; b.run(all[0]); } // expected-error {{a callable in 'b' may change 'all', which is passed with it [weavec-safe:call-alias]}}
void b2() { std::vector<Item> all(2); P b{.f = [&] { all.clear(); }}; b.run(all[0]); } // expected-error {{a callable in 'b' may change 'all', which is passed with it [weavec-safe:call-alias]}}
void b3() { std::vector<Item> all(2); Q b; b.set([&] { all.clear(); }); b.run(all[0]); } // expected-error {{a callable in 'b' may change 'all', which is passed with it [weavec-safe:call-alias]}}
void b4() { std::vector<Item> all(2); R b; b.f = [&] { all.clear(); }; b.run(all[0]); } // expected-error {{a callable in 'b' may change 'all', which is passed with it [weavec-safe:call-alias]}}
void b5() { std::vector<Item> all(2); C b{[&] { all.clear(); }}; b.run(all[0]); } // expected-error {{a callable in 'b' may change 'all', which is passed with it [weavec-safe:call-alias]}}
void b6() { std::vector<Item> all(2); P b; b.f = [&] { all.clear(); }; free1(b, all[0]); } // expected-error {{a callable in 'b' may change 'all', which is passed with it [weavec-safe:call-alias]}}
void b7() { std::vector<Item> all(2); P b; b.f = [&] { all.clear(); }; free2(b, all[0]); } // expected-error {{a callable in 'b' may change 'all', which is passed with it [weavec-safe:call-alias]}}
void b8() { std::vector<Item> all(2); std::function<void()> f = [&] { all.clear(); }; free3(f, all[0]); } // expected-error {{'f' may change 'all', which is passed with it [weavec-safe:call-alias]}}
void b9() { std::vector<Item> all(2); P b; b.f = [&] { all.clear(); }; Item &x = all[0]; b.run(x); } // expected-error {{a callable in 'b' may change 'all', which is passed with it [weavec-safe:call-alias]}}
void b10() { std::vector<Item> all(2); P b; b.f = [&] { all.clear(); }; Item &x = all[0]; b.f(); x.v.clear(); } // expected-error {{'x' was taken from 'all' before the call of 'b.f', which may change what 'b.f' holds, 'all' [weavec-safe:stale-borrow]}}
void b11() { std::vector<Item> all(2); P b; b.f = [&] { all.clear(); }; Item &x = all[0]; Item y; b.run(y); x.v.clear(); } // expected-error {{'x' was taken from 'all' before the call to 'run', which may call the lambda, which changes 'all' [weavec-safe:stale-borrow]}}
