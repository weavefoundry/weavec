// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 183: a pointer that is moved, forwarded or exchanged
// points where it did, a class template keeps the pointers that it is given as
// its own type, and a lambda that copied something with a pointer borrows.
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>

namespace mv {
using P = const std::string *;
using C = const char *;
void a1(std::vector<P> &o) { std::string n = "x"; P p = &n; o.push_back(std::move(p)); } // expected-error {{a borrow of 'n' is stored in 'o', which outlives it [weavec-safe:escape]}}
void a2(std::vector<P> &o) { std::string n = "x"; P p = &n; o.emplace_back(std::move(p)); } // expected-error {{a borrow of 'n' is stored in 'o', which outlives it [weavec-safe:escape]}}
void a3(P &o) { std::string n = "x"; P p = &n; o = std::move(p); } // expected-error {{a borrow of 'n' is stored in 'o', which outlives it [weavec-safe:escape]}}
P a4() { std::string n = "x"; P p = &n; return std::move(p); } // expected-error {{a pointer to 'n' is returned, and it does not outlive the function [weavec-safe:escape]}}
P a5() { std::string n = "x"; P p = &n; return std::exchange(p, nullptr); } // expected-error {{a pointer to 'n' is returned, and it does not outlive the function [weavec-safe:escape]}}
P a6() { std::string n = "x"; P p = &n; return std::as_const(p); } // expected-error {{a pointer to 'n' is returned, and it does not outlive the function [weavec-safe:escape]}}
P a7() { std::string n = "x"; P p = &n; P q = std::move(p); return q; } // expected-error {{a pointer to 'n' is returned, and it does not outlive the function [weavec-safe:escape]}}
char a8() { std::string n = "x"; C p = n.c_str(); C q = std::move(p); n += "y"; return *q; } // expected-error {{'q' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
char a9() { std::string n = "x"; C p = n.c_str(); C q = std::exchange(p, nullptr); n += "y"; return *q; } // expected-error {{'q' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
struct A { std::vector<P> m; void add(P t) { m.push_back(std::move(t)); } }; // expected-error {{the address of 't' is kept by 'push_back', and 'add' only borrows it [weavec-safe:escape]}}
struct A2 { P m = nullptr; void set(P t) { m = std::move(t); } }; // expected-error {{the address of 't' is kept by 'm', and 'set' only borrows it [weavec-safe:escape]}}
struct A3 { P m; explicit A3(P t) : m(std::move(t)) {} }; // expected-error {{the address of 't' is kept by 'm', and 'A3' only borrows it [weavec-safe:escape]}}
char b1() { std::string n = "x"; C p = n.c_str(); auto f = [&p] { return *p; }; n += "y"; return f(); } // expected-error {{'f' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
char b2() { std::string n = "x"; C p = n.c_str(); C &r = p; n += "y"; return *r; } // expected-error {{'r' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
char b3() { std::string n = "x"; C p = n.c_str(); C *r = &p; n += "y"; return **r; } // expected-error {{'r' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
std::shared_ptr<P> b4() { std::string n = "x"; return std::make_shared<P>(&n); } // expected-error {{'std::make_shared<P>(&n)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
std::unique_ptr<P> b5() { std::string n = "x"; return std::make_unique<P>(&n); } // expected-error {{'std::make_unique<P>(&n)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
char b6() { std::string n = "x"; auto r = std::make_unique<C>(n.c_str()); n += "y"; return **r; } // expected-error {{'r' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
std::function<std::size_t()> b7() { std::string n = "abc"; auto c = std::make_shared<P>(&n); return [c] { return (*c)->size(); }; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::function<std::size_t()> b8() { std::string n = "abc"; auto c = std::make_shared<P>(&n); return [c] { return c.get() ? 1u : 0u; }; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::optional<P> b9() { std::string n = "x"; P p = &n; return std::optional<P>(std::move(p)); } // expected-error {{'std::optional<P>(std::move(p))' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
template <class T> struct Q { std::vector<T> q; void push(T t) { q.push_back(std::move(t)); } template <class U> void put(U &&u) { q.push_back(std::forward<U>(u)); } };
void c1(Q<P> &q) { std::string n = "x"; q.push(&n); } // expected-error {{a borrow of 'n' is stored in 'q', which outlives it [weavec-safe:escape]}}
void c2(Q<P> &q) { std::string n = "x"; q.put(&n); } // expected-error {{a borrow of 'n' is stored in 'q', which outlives it [weavec-safe:escape]}}
void c3(Q<P> &q) { std::string n = "x"; P p = &n; q.put(p); } // expected-error {{a borrow of 'n' is stored in 'q', which outlives it [weavec-safe:escape]}}
}

namespace cp {
using P = const char *;
using F = std::function<char()>;
F a1() { std::string n = "abc"; P c = n.c_str(); return [c] { return *c; }; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
F a2() { std::string n = "abc"; std::vector<P> c{n.c_str()}; return [c] { return *c[0]; }; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
F a3() { std::string n = "abc"; std::optional<P> c = n.c_str(); return [c] { return **c; }; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
F a4() { std::string n = "abc"; auto c = std::make_shared<P>(n.c_str()); return [c] { return **c; }; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
F a5() { std::string n = "abc"; struct W { P p; }; W c{n.c_str()}; return [c] { return *c.p; }; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
F a6() { std::string n = "abc"; std::vector<P> c{n.c_str()}; return [c = std::move(c)] { return *c[0]; }; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
char b1() { std::string n = "abc"; P c = n.c_str(); auto f = [c] { return *c; }; n += "x"; return f(); } // expected-error {{'f' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
char b2() { std::string n = "abc"; std::vector<P> c{n.c_str()}; auto f = [c] { return *c[0]; }; n += "x"; return f(); } // expected-error {{'f' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
char b3() { std::string n = "abc"; auto c = std::make_shared<P>(n.c_str()); auto f = [c] { return **c; }; n += "x"; return f(); } // expected-error {{'f' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
char b4() { std::string n = "abc"; auto c = std::make_shared<P>(n.c_str()); auto f = c; n += "x"; return **f; } // expected-error {{'f' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
char b5() { std::string n = "abc"; auto c = std::make_shared<P>(n.c_str()); auto f = [&c] { return **c; }; n += "x"; return f(); } // expected-error {{'f' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
char b6() { std::string n = "abc"; std::vector<P> c{n.c_str()}; auto f = [&c] { return *c[0]; }; n += "x"; return f(); } // expected-error {{'f' points into 'n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
}

namespace a2 {
using P = const char *;
using F = std::function<char()>;
F a2() { std::string n = "abc"; std::vector<P> c{n.c_str()}; return [c] { return *c[0]; }; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
auto a3() { std::string n = "abc"; std::vector<P> c{n.c_str()}; return [c] { return *c[0]; }; } // expected-error {{'[c] { return *c[0]; }' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
auto a4() { std::string n = "abc"; std::vector<P> c{n.c_str()}; auto f = [c] { return *c[0]; }; return f; } // expected-error {{'f' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
F a5() { std::string n = "abc"; std::vector<P> c{n.c_str()}; F f = [c] { return *c[0]; }; return f; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
void a6(F &o) { std::string n = "abc"; std::vector<P> c{n.c_str()}; o = [c] { return *c[0]; }; } // expected-error {{the lambda is kept by 'o' and captures 'c', which holds a borrow [weavec-safe:escape]}}
void a7(std::vector<F> &o) { std::string n = "abc"; std::vector<P> c{n.c_str()}; o.push_back([c] { return *c[0]; }); } // expected-error {{the lambda is kept by 'o' and captures 'c', which holds a borrow [weavec-safe:escape]}}
}
