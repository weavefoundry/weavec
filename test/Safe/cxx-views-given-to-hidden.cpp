// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 221: a view that is given to what a 'std::function' holds
// is kept only where the types of the other parameters show a place for it.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
namespace w135 {
struct Room { std::string name; };
struct User { std::string name; std::vector<std::string> inbox; Room *current = nullptr; };
struct Srv { std::vector<User> u; int n = 0; };
void c1(const std::function<void(Srv &, std::string_view)> &f, Srv &s, std::string_view l) { f(s, l); }
void c2(void (*f)(Srv &, std::string_view), Srv &s, std::string_view l) { f(s, l); }
void c3(const std::function<void(User &, std::string_view)> &f, User &s, std::string_view l) { f(s, l); }
void c4(void (*f)(User &, std::string_view), User &s, std::string_view l) { f(s, l); }
void c5(const std::function<void(User &, const std::string &)> &f, User &s, const std::string &l) { f(s, l); }
void ext(User &, std::string_view);
void c6(User &s, std::string_view l) { ext(s, l); }
struct VU { std::string_view last; };
void c7(const std::function<void(VU &, std::string_view)> &f, VU &s) { std::string l = "x"; f(s, l); } // expected-error {{a borrow of 'l' is stored in 's', which outlives it [weavec-safe:escape]}}
void c8(void (*f)(VU &, std::string_view), VU &s) { std::string l = "x"; f(s, l); } // expected-error {{a borrow of 'l' is stored in 's', which outlives it [weavec-safe:escape]}}
void c9(const std::function<void(VU &, std::string_view)> &f) { VU s; { std::string l = "x"; f(s, l); } (void)s.last.size(); } // expected-error {{'s' points into 'l', whose lifetime has ended [weavec-safe:stale-borrow]}}
void c10(const std::function<void(std::vector<std::string_view> &, std::string_view)> &f) { std::vector<std::string_view> s; { std::string l = "x"; f(s, l); } (void)s[0].size(); } // expected-error {{'s' points into 'l', whose lifetime has ended [weavec-safe:stale-borrow]}}
struct Srv2 { std::vector<User> u; int n = 0; void in(std::string_view l) { static const std::map<std::string, std::function<void(Srv2 &, std::string_view)>> t; if (auto it = t.find("x"); it != t.end()) it->second(*this, l); } };
struct Fs { std::vector<std::function<void()>> f; Room *r = nullptr; };
struct Shape { virtual ~Shape() = default; virtual void draw() const = 0; };
struct View final : Shape { explicit View(std::string_view s WEAVEC_LIFETIMEBOUND) : s_(s) {} void draw() const override { (void)s_.size(); } std::string_view s_; };
struct Ps { std::vector<std::unique_ptr<Shape>> f; Room *r = nullptr; };
void d1(const std::function<void(Fs &, std::string_view)> &f) { Fs s; { std::string l = "x"; f(s, l); } (void)s.f.size(); }
void d2(const std::function<void(Ps &, std::string_view)> &f) { Ps s; { std::string l = "x"; f(s, l); } (void)s.f.size(); }
void d3() { d1([](Fs &s, std::string_view l) { s.f.push_back([l] { (void)l.size(); }); }); } // expected-error {{the lambda is kept by 's.f' and captures 'l', which holds a borrow [weavec-safe:escape]}}
void d4() { d2([](Ps &s, std::string_view l) { s.f.push_back(std::make_unique<View>(l)); }); } // expected-error {{'s.f' would keep a borrow of the parameter 'l', which its type does not show [weavec-safe:escape]}}
void k1(Fs &s, std::string_view l) { s.f.push_back([l] { (void)l.size(); }); } // expected-error {{the lambda is kept by 's.f' and captures 'l', which holds a borrow [weavec-safe:escape]}}
void k2(Ps &s, std::string_view l) { s.f.push_back(std::make_unique<View>(l)); } // expected-error {{'s.f' would keep a borrow of the parameter 'l', which its type does not show [weavec-safe:escape]}}
void d5() { d1(k1); d2(k2); }
void d6(const std::function<void(Fs &, std::vector<std::string_view>)> &f) { Fs s; { std::string l = "x"; f(s, {l}); } (void)s.f.size(); } // expected-error {{'s' points into 'l', whose lifetime has ended [weavec-safe:stale-borrow]}}
void d7() { d6([](Fs &s, std::vector<std::string_view> l) { s.f.push_back([l] { (void)l[0].size(); }); }); } // expected-error {{the lambda is kept by 's.f' and captures 'l', which holds a borrow [weavec-safe:escape]}}
} // namespace w135
