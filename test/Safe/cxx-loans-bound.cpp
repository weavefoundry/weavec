// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 163: what std::bind keeps a copy of, whether or not that
// has a destructor.
#include <functional>
#include <string>
#include <string_view>
struct Loud { std::string &r; ~Loud(); };
void take(Loud &);
void a1() { std::string n; std::string_view v = n; { auto b = std::bind(take, Loud{n}); } (void)v.size(); } // expected-error {{'v' points into 'n', which the call to 'bind' may reach through 'Loud{n}' [weavec-safe:stale-borrow]}}
void a2() { std::string n; auto b = std::bind(take, Loud{n}); b(); }
void a3() { std::function<void()> f; std::string n; auto b = std::bind(take, Loud{n}); f = b; } // expected-error {{'n' is destroyed before 'f', whose destructor may use it [weavec-safe:stale-borrow]}}
void a4() { std::function<void()> f; std::string n; f = std::bind(take, Loud{n}); } // expected-error {{'n' is destroyed before 'f', whose destructor may use it [weavec-safe:stale-borrow]}}
void a5() { std::function<void()> f; { std::string n; f = std::bind(take, Loud{n}); } } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void a6() { std::function<void()> f; { std::string n; f = std::bind(take, Loud{n}); } f(); } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
struct Plain { std::string &r; };
struct View { std::string_view r; };
void take(Plain &); void see(View &); void look(std::string_view);
void aa1() { std::function<void()> f; { std::string n; f = std::bind(take, Plain{n}); } f(); } // expected-error {{no matching function for call to 'bind'}}
void aa2() { std::function<void()> f; { std::string n; f = std::bind(see, View{n}); } f(); } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void aa3() { std::function<void()> f; { std::string n; f = std::bind(look, std::string_view(n)); } f(); } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void aa4() { std::function<void()> f; { std::string n; Plain p{n}; f = std::bind(take, p); } f(); } // expected-error {{no matching function for call to 'bind'}}
void aa6() { std::function<void()> f; { std::string n; auto b = std::bind(take, Plain{n}); f = b; } f(); } // expected-error {{no matching function for call to 'bind'}}
struct A { std::string &r; std::string own; };
struct B { std::string &r; ~B(); };
struct C { std::string &r; ~C() {} };
struct D { std::string_view r; ~D(); };
template <class T> void gets(T &);
int k1(B); int k2(const B &);
void e1() { std::function<void()> f; { std::string n; f = std::bind(gets<A>, A{n, ""}); } f(); } // expected-error {{'f' points into a temporary 'A', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
void e2() { std::function<void()> f; { std::string n; f = std::bind(gets<B>, B{n}); } f(); } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void e3() { std::function<void()> f; { std::string n; f = std::bind(gets<C>, C{n}); } f(); } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void e4() { std::function<void()> f; { std::string n; f = std::bind(gets<D>, D{n}); } f(); } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void e5() { std::function<void()> f; { std::string n; B b{n}; f = std::bind(gets<B>, b); } f(); } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void e6() { std::function<void()> f; { std::string n; f = [b = B{n}] { k2(b); }; } f(); } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
struct Fn { B b; void operator()() { k2(b); } };
void e7() { std::function<void()> f; { std::string n; f = Fn{B{n}}; } f(); } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
std::function<void()> e8(std::string &n) { return std::bind(gets<B>, B{n}); } // expected-error {{the callable that is returned captures 'n' by reference, and its type does not show it [weavec-safe:escape]}}
std::function<void()> e9() { std::string n; return std::bind(gets<B>, B{n}); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
