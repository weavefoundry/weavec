// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 233: a callable in an object does not change what it only
// reads, nor what a view beside it in the object names.
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
struct Item { std::vector<int> v; std::string name; };
struct Index { std::vector<std::string_view> words_; std::function<void(int)> watch_;
  void add(std::string_view w) { words_.push_back(w); if (watch_) watch_((int)words_.size()); } };
void touch(Index &i, std::string_view w) { i.watch_((int)w.size()); }
int o1(const std::string &text) { Index i; i.add(text); touch(i, text); return 0; }
struct Bus { std::vector<std::function<void(const Item &)>> hs; void on(std::function<void(const Item &)> h) { hs.push_back(std::move(h)); } };
void emit(Bus &b, const Item &t) { for (auto &h : b.hs) h(t); }
int o5() { Bus b; std::vector<Item> items(3); int total = 0; b.on([&](const Item &t) { total += (int)items.size() + (int)t.v.size(); }); for (auto &t : items) emit(b, t); return total; }
int o6() { Bus b; std::vector<Item> items(3); int total = 0; b.on([&](const Item &t) { total += (int)items.size() + (int)t.v.size(); }); emit(b, items[0]); return total; }
int o7() { Bus b; std::vector<Item> items(3); int total = 0; b.hs.push_back([&](const Item &t) { total += (int)items.size() + (int)t.v.size(); }); emit(b, items[0]); return total; }
int o8() { Bus b; std::vector<Item> items(3); int total = 0; b.on([&](const Item &t) { total += (int)items.size(); }); emit(b, items[0]); return total; }
struct Names { std::vector<std::string> v; int size() const { return (int)v.size(); } };
struct Ref { Names &n; void add() { n.v.push_back("x"); } int size() const { return n.size(); } void sneak() const { n.v.clear(); } };
void b1() { Names n; Ref r{n}; std::vector<std::string> &w = n.v; w.push_back("a"); Index i; i.watch_ = [&](int) { r.sneak(); }; touch(i, n.v[0]); } // expected-error {{a callable in 'i' may change 'n', which is passed with it [weavec-safe:call-alias]}}
void b2() { std::vector<std::string> v(2); Index i; i.watch_ = [&](int k) { if (k) v.clear(); }; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void b3() { std::vector<std::string> v(2); Index i; i.watch_ = [&](int k) { auto &w = v; w.clear(); }; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void b4() { std::vector<std::string> v(2); Index i; auto f = [&] { v.clear(); }; i.watch_ = [&](int) { f(); }; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void b5() { std::vector<std::string> v(2); Index i; auto *p = &v; i.watch_ = [p](int) { p->clear(); }; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
void b6() { std::vector<std::string> v(2); Index i; std::function<void()> f = [&] { v.clear(); }; i.watch_ = [f](int) { f(); }; touch(i, v[0]); } // expected-error {{a callable in 'i' may change 'v', which is passed with it [weavec-safe:call-alias]}}
