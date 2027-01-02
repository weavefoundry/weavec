// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 233: indexes, buses, buttons and visitors that hold
// callables, given elements of what the callables change or read.
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
struct Item { std::vector<int> v; std::string name; };
class Index {
public:
  void watch(std::function<void(int)> f) { watch_ = std::move(f); }
  void add(std::string_view w) { words_.push_back(w); if (watch_) watch_((int)words_.size()); }
  void ext(std::string_view w);
  int count(std::string_view w) const { int n = 0; for (auto x : words_) n += x == w; return n; }
private:
  std::vector<std::string_view> words_;
  std::function<void(int)> watch_;
};
int o1(const std::string &text) { Index i; i.add(text); i.add(text); return i.count(text); }
int o2(const std::string &text) { Index i; int n = 0; i.watch([&](int k) { n += k; }); i.add(text); i.add(text); i.ext(text); i.ext(text); return n; }
int o3() { std::string text = "abc"; Index i; std::vector<int> log; i.watch([&](int k) { log.push_back(k); }); i.add(text); i.add(text); i.ext(text); i.ext(text); return i.count(text); }
struct Bus { std::vector<std::function<void(const Item &)>> hs; void on(std::function<void(const Item &)> h) { hs.push_back(std::move(h)); } void emit(const Item &t) { for (auto &h : hs) h(t); } void emitx(const Item &t); };
int o4() { Bus b; std::vector<std::string> log; std::vector<Item> items(3); b.on([&](const Item &t) { log.push_back(t.name); }); for (auto &t : items) b.emit(t); b.emitx(items[0]); return (int)log.size(); }
int o5() { Bus b; std::vector<Item> items(3); int total = 0; b.on([&](const Item &t) { total += (int)items.size() + (int)t.v.size(); }); for (auto &t : items) b.emit(t); return total; }
void b1() { Bus b; std::vector<Item> items(3); b.on([&](const Item &) { items.push_back({}); }); b.emit(items[0]); } // expected-error {{a callable in 'b' may change 'items', which is passed with it [weavec-safe:call-alias]}}
void b2() { Bus b; std::vector<Item> items(3); b.on([&](const Item &) { items.push_back({}); }); b.emitx(items[0]); } // expected-error {{a callable in 'b' may change 'items', which is passed with it [weavec-safe:call-alias]}}
int o6() { Bus b; Item one; std::vector<Item> seen; b.on([&](const Item &t) { seen.push_back(t); }); b.emit(one); b.emit(one); return (int)seen.size(); }
struct Button { std::function<void()> click; std::string label; void press() { if (click) click(); } void press2(const std::string &l) { if (click) click(); label = l; } };
int o7() { Button b; Item it; b.click = [&] { it.v.push_back(1); }; b.press(); b.press2("x"); return (int)it.v.size(); }
void b3() { /* its body may read it first */ Button b; Item it; b.click = [&] { it.name = "other, long enough to be on the heap"; }; b.press2(it.name); } // expected-error {{a callable in 'b' may change 'it', which is passed with it [weavec-safe:call-alias]}}
void b4() { Button b; std::vector<std::string> it(2); b.click = [&] { it.clear(); }; b.press2(it[0]); } // expected-error {{a callable in 'b' may change 'it', which is passed with it [weavec-safe:call-alias]}}
struct Visitor { std::function<bool(Item &)> pred; std::vector<Item *> found; void run(std::vector<Item> &all) { for (auto &i : all) if (pred(i)) found.push_back(&i); } };
int o8() { std::vector<Item> all(3); int n = 0; Visitor v; v.pred = [&](Item &i) { n++; return i.v.empty(); }; v.run(all); return n; }
void b5() { std::vector<Item> all(3); Visitor v; v.pred = [&](Item &) { all.clear(); return true; }; v.run(all); } // expected-error {{a callable in 'v' may change 'all', which is passed with it [weavec-safe:call-alias]}}
