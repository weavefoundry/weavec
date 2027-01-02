// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 188: what is taken out of a std::any by value borrows
// what the object was given, and nothing of the object.
#include <any>
#include <memory>
#include <string>
#include <string_view>
#include <map>
#include <optional>
struct Store { virtual ~Store() = default; virtual int next() = 0; };
struct Holds { std::string_view v; };
std::string_view a1() { std::string s = "x"; std::any a = std::string_view(s); return std::any_cast<std::string_view>(a); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::string_view a2(std::string_view t) { std::any a = t; return std::any_cast<std::string_view>(a); }
std::string a3() { std::any a = std::string("x"); return std::any_cast<std::string>(a); }
const std::string &a4() { std::any a = std::string("x"); return std::any_cast<const std::string &>(a); } // expected-error {{what is returned points into 'a', which does not outlive the function [weavec-safe:escape]}}
std::string *a5(std::any &a) { return std::any_cast<std::string>(&a); }
std::shared_ptr<Store> a6(std::any &a) { return std::any_cast<std::shared_ptr<Store>>(a); }
std::shared_ptr<Store> a7(std::shared_ptr<Store> p) { std::any a = p; return std::any_cast<std::shared_ptr<Store>>(a); }
std::shared_ptr<Store> a8(std::shared_ptr<Store> p) { std::any a = std::move(p); return std::any_cast<std::shared_ptr<Store>>(std::move(a)); }
struct S { std::map<int, std::any> m; std::any one; std::string text; std::shared_ptr<Store> g(int k) { return std::any_cast<std::shared_ptr<Store>>(m.at(k)); } 
 std::shared_ptr<Store> h() const { return std::any_cast<std::shared_ptr<Store>>(one); }
 std::string_view v() const { return std::any_cast<std::string_view>(one); }
 void put() { one = std::string_view(text); } // expected-error {{'this->one' would point into 'text', a part of the same object [weavec-safe:escape]}}
};
std::optional<std::string_view> b1() { std::string s = "y"; std::any a = Holds{s}; return std::any_cast<Holds>(a).v; } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
Holds b2(std::string_view s) { std::any a = Holds{s}; return std::any_cast<Holds>(a); }
struct Ref : Store { const std::string &r; explicit Ref(const std::string &s) : r(s) {} int next() override { return int(r.size()); } };
std::shared_ptr<Store> c1() { std::string s = "x"; std::any a = std::shared_ptr<Store>(std::make_shared<Ref>(s)); return std::any_cast<std::shared_ptr<Store>>(a); } // expected-error {{the value holds a borrow of 's' and is returned [weavec-safe:escape]}}
int c2() { std::any a; { std::string s = "x"; a = std::string_view(s); } return int(std::any_cast<std::string_view>(a).size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int c3() { std::any a; std::string_view v; { std::string s = "x"; a = std::string_view(s); v = std::any_cast<std::string_view>(a); } return int(v.size()); } // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int c4(S &s) { std::string_view v; { std::string t = "x"; v = t; s.one = 3; } v = s.v(); s.one = 4; return int(v.size()); }
void use(std::string_view);
void c5(S &s) { std::string_view v = s.v(); s.text = "changed"; use(v); }
void c6(std::any &a) { std::string &t = std::any_cast<std::string &>(a); a.reset(); t += "x"; } // expected-error {{'t' points into 'a', which 'reset' may have changed [weavec-safe:stale-borrow]}}
void c7(std::any &a) { std::string t = std::any_cast<std::string>(a); a.reset(); t += "x"; }
void c8(std::any a) { auto *t = std::any_cast<std::string>(&a); a = 3; *t += "x"; } // expected-error {{'t' points into 'a', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
