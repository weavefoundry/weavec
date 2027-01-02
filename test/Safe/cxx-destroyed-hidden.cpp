// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 §2: what a std::function, a std::any or a std::shared_ptr<void> holds
// is destroyed with it, and may use what it refers to; a reference that a
// lambda captured is not used by its end.
#include <any>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
struct Loud { std::string &r; ~Loud(); };
struct Plain { std::string &r; };
struct File { int fd = 0; File(); File(const File &); ~File(); };
struct Guard { std::function<void()> f; ~Guard(); };
struct App { File file; std::function<void()> cb; std::vector<std::function<void()>> all; };
struct Item { virtual ~Item() = default; };
struct Poly { std::vector<std::unique_ptr<Item>> items; std::function<void()> cb; };
void a1() { std::function<void()> f; std::string n; f = [&n] { n += "x"; }; }
void a2() { std::function<void()> f; std::string n; f = [l = Loud{n}] { (void)l; }; } // expected-error {{'n' is destroyed before 'f', whose destructor may use it [weavec-safe:stale-borrow]}}
void a3() { std::any f; std::string n; f = Loud{n}; } // expected-error {{'n' is destroyed before 'f', whose destructor may use it [weavec-safe:stale-borrow]}}
void a4() { std::any f; std::string n; f = std::string_view(n); }
void a5() { App a; std::string n; a.cb = [&n] { n += "x"; }; a.cb(); }
void a6() { App a; std::string n; a.all.push_back([&n] { n += "x"; }); }
void a7() { Guard a; std::string n; a.f = [&n] { n += "x"; }; } // expected-error {{'n' is destroyed before 'a', whose destructor may use it [weavec-safe:stale-borrow]}}
void a8() { Poly a; std::string n; a.cb = [&n] { n += "x"; }; } // expected-error {{'n' is destroyed before 'a', whose destructor may use it [weavec-safe:stale-borrow]}}
void a9() { std::shared_ptr<void> f; std::string n; f = std::make_shared<Loud>(Loud{n}); } // expected-error {{'n' is destroyed before 'f', whose destructor may use it [weavec-safe:stale-borrow]}}
void b1() { std::vector<Plain> f; std::string n; f.push_back(Plain{n}); }
void b2() { std::vector<App> v; std::string n; v.resize(0); v.at(0).cb = [&n] { n += "x"; }; }
void b3() { std::vector<std::function<void()>> v; std::string n; v.push_back([l = Loud{n}] { (void)l; }); } // expected-error {{'n' is destroyed before 'v', whose destructor may use it [weavec-safe:stale-borrow]}}
void b4() { std::function<void()> f; { std::string n; f = [&n] { n += "x"; }; } }
void b5() { std::function<void()> f; { std::string n; f = [l = Loud{n}] { (void)l; }; } } // expected-error {{'f' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
void b6() { std::function<void()> f; std::string n; f = [l = std::make_shared<Loud>(Loud{n})] { (void)l; }; } // expected-error {{'n' is destroyed before 'f', whose destructor may use it [weavec-safe:stale-borrow]}}
std::shared_ptr<void> c1() { std::string n; return std::make_shared<Loud>(Loud{n}); } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
std::shared_ptr<const void> c2() { std::string n; std::shared_ptr<const void> p = std::make_shared<Plain>(Plain{n}); return p; } // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
void c3() { std::shared_ptr<void> p; { std::string n; p = std::make_shared<Loud>(Loud{n}); } } // expected-error {{'p' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
struct Keep { std::shared_ptr<void> p; };
void c4(Keep &k, std::string &n) { k.p = std::make_shared<Loud>(Loud{n}); } // expected-error {{'k.p' would keep a borrow of the parameter 'n', which is lent for the call only [weavec-safe:escape]}}
void c7() { std::function<void()> f; std::string n; const auto g = [l = Loud{n}] { (void)l; }; f = g; } // expected-error {{'n' is destroyed before 'f', whose destructor may use it [weavec-safe:stale-borrow]}}
void c8() { std::string n; std::string_view v = n; { auto g = [l = Loud{n}] { (void)l; }; } (void)v.size(); } // expected-error {{'v' points into 'n', which the end of a lambda may change [weavec-safe:stale-borrow]}}
void c9() { std::string n; std::string_view v = n; { auto g = [&n] { (void)n; }; } (void)v.size(); }
void d1() { std::string n; std::string_view v = n; { std::function<void()> g = [&n] { (void)n; }; } (void)v.size(); }
void d2() { std::string n; std::string_view v = n; { std::function<void()> g = [l = Loud{n}] { (void)l; }; } (void)v.size(); } // expected-error {{'v' points into 'n', which the end of a lambda may change [weavec-safe:stale-borrow]}}
void d3() { std::function<void()> f; std::string n; std::function<void()> g = [l = Loud{n}] { (void)l; }; f = std::move(g); } // expected-error {{'n' is destroyed before 'f', whose destructor may use it [weavec-safe:stale-borrow]}}
void d4() { std::map<int, std::function<void()>> f; std::string n; f.emplace(1, [l = Loud{n}] { (void)l; }); } // expected-error {{'n' is destroyed before 'f', whose destructor may use it [weavec-safe:stale-borrow]}}
void d5() { std::function<void()> f; std::string n; f = std::bind([](Loud &) {}, Loud{n}); } // expected-error {{'n' is destroyed before 'f', whose destructor may use it [weavec-safe:stale-borrow]}}
void d6() { File file; std::function<void()> f; f = [r = std::ref(file)] { r.get().fd++; }; }
void d7() { std::function<void()> f; File file; f = [r = std::ref(file)] { r.get().fd++; }; }
void d8() { std::function<void()> f; File file; f = [&file] { file.fd++; }; }
