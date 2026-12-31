// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 249: programs with `thread_local` buffers, caches,
// contexts and callbacks. Storage that changes type in place (a callable's, a
// variant's) is not used while a call may change it, by its name or as `*this`.
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
#include <weavec.h>
namespace stored {
using F = std::function<void()>;
namespace { thread_local std::vector<F> all; thread_local F one; }
void g1(F WEAVEC_ESCAPES f) { all.push_back(f); }
void g2(F WEAVEC_ESCAPES f) { all.push_back(std::move(f)); }
void g3(F f) { all.push_back(std::move(f)); }
void g4(F f) { one = f; }
void g5(F WEAVEC_ESCAPES f) { one = std::move(f); }
void g6() { int n = 0; g3([&n] { ++n; }); } // expected-error {{the lambda is kept by what 'g3' keeps and captures 'n' by reference [weavec-safe:escape]}}
void g7() { int n = 0; all.push_back([&n] { ++n; }); } // expected-error {{the lambda is kept by 'all' and captures 'n' by reference [weavec-safe:escape]}}
} // namespace stored
namespace called {
using F = std::function<void()>;
namespace { thread_local std::vector<int> ints; thread_local std::vector<std::string> strs; thread_local std::vector<F> all; thread_local F one; thread_local std::unique_ptr<int> up; }
void a1() { ints.push_back(1); }
void a2(std::string s) { strs.push_back(std::move(s)); }
void a3(const std::string &s) { strs.push_back(s); }
void a4() { all.push_back([] {}); }
void a5() { one = [] {}; }
void a6() { one = nullptr; }
void a7() { if (one) one(); } // expected-error {{'one' is called where it is kept, in the global 'one', and what it runs may store another callable there [weavec-safe:call-alias]}}
void a8() { for (const F &f : all) f(); } // expected-error {{'f' is called where it is kept, in the global 'all', and what it runs may store another callable there [weavec-safe:call-alias]}}
void a9() { auto x = std::move(all); all.clear(); for (const F &f : x) f(); }
void a10() { up = std::make_unique<int>(3); }
void a11() { for (const std::string &s : strs) { strs.push_back(s); } } // expected-error {{the loop over 'strs' continues after 'push_back' may have changed the global 'strs' [weavec-safe:stale-borrow]}}
struct Log { std::function<void(const std::string &)> sink; };
static Log &log() { thread_local Log l; return l; }
void a12(std::function<void(const std::string &)> WEAVEC_ESCAPES f) { log().sink = std::move(f); }
void a13(std::function<void(const std::string &)> f) { log().sink = std::move(f); }
void a14(const std::string &s) { if (log().sink) log().sink(s); } // expected-error {{'log().sink' is called where it is kept, in the global 'l', and what it runs may store another callable there [weavec-safe:call-alias]}}
void a15(const std::string &s) { if (auto f = log().sink) f(s); }
void a16() { int n = 0; a13([&n](const std::string &) { ++n; }); } // expected-error {{the lambda is kept by what 'a13' keeps and captures 'n' by reference [weavec-safe:escape]}}
void a17() { auto n = std::make_shared<int>(0); a13([n](const std::string &) { ++*n; }); }
struct Reg { std::vector<F> fs; void add(F f) { fs.push_back(std::move(f)); } };
static Reg &reg() { thread_local Reg r; return r; }
void a18(F f) { reg().add(std::move(f)); }
void a19() { int n = 0; reg().add([&n] { ++n; }); } // expected-error {{the lambda is kept by what 'add' keeps and captures 'n' by reference [weavec-safe:escape]}}
} // namespace called
namespace programs {
// a scratch buffer
static thread_local std::string scratch;
std::string quote(std::string_view s) { scratch.clear(); scratch += '"'; for (char c : s) { if (c == '"') scratch += '\\'; scratch += c; } scratch += '"'; return scratch; }
std::string quote2(std::string_view s) { return quote(quote(s)); }
std::string quote3(const std::string &s) { quote(s); return quote(scratch); } // expected-error {{'quote' may change the global 'scratch', which 'scratch' points into [weavec-safe:call-alias]}}
// an interner
class Interner { public: static Interner &local() { thread_local Interner i; return i; } int id(const std::string &s) { auto [it, fresh] = ids_.try_emplace(s, static_cast<int>(names_.size())); if (fresh) names_.push_back(s); return it->second; } const std::string &name(int i) const { return names_[static_cast<std::size_t>(i)]; } private: std::map<std::string, int> ids_; std::vector<std::string> names_; };
int intern(const std::string &s) { return Interner::local().id(s); }
std::string joined(int a, int b) { return Interner::local().name(a) + Interner::local().name(b); }
int again(int a) { return intern(Interner::local().name(a)); } // one // expected-error {{'intern' may change the global 'i', which 'Interner::local().name(a)' points into [weavec-safe:call-alias]}}
int again2(int a) { return intern(std::string(Interner::local().name(a))); }
std::size_t len(int a) { const std::string &s = Interner::local().name(a); intern("x"); return s.size(); } // expected-error {{'s' points into the global 'i', which the call to 'intern' may change [weavec-safe:stale-borrow]}}
std::size_t len2(int a) { const std::string &s = Interner::local().name(a); const std::size_t n = s.size(); intern("x"); return n; }
// a context stack
struct Frame { std::string name; int depth = 0; };
static thread_local std::vector<Frame> frames;
class Scope { public: explicit Scope(std::string name) { frames.push_back({std::move(name), static_cast<int>(frames.size())}); } ~Scope() { frames.pop_back(); } Scope(const Scope &) = delete; Scope &operator=(const Scope &) = delete; };
std::string where() { std::string out; for (const Frame &f : frames) { if (!out.empty()) out += '/'; out += f.name; } return out; }
int nested(int n) { Scope s("n" + std::to_string(n)); return n == 0 ? static_cast<int>(where().size()) : nested(n - 1); }
int top() { const Frame &f = frames.back(); Scope s("x"); return f.depth; } // expected-error {{'f' points into the global 'frames', which the call to 'Scope' may change [weavec-safe:stale-borrow]}}
int top2() { const int d = frames.back().depth; Scope s("x"); return d; }
// a cache
static thread_local std::map<int, std::string> cache;
int slow(int n);
const std::string &lookup(int n) { auto it = cache.find(n); if (it == cache.end()) it = cache.emplace(n, std::to_string(slow(n))).first; return it->second; } // one // expected-error {{what is returned points into the global 'cache', which a call of the program may change [weavec-safe:escape]}}
std::string lookup2(int n) { if (auto it = cache.find(n); it != cache.end()) return it->second; std::string v = std::to_string(slow(n)); cache.emplace(n, v); return v; }
// an optional current thing
struct User { std::string name; int id = 0; };
static thread_local std::optional<User> current;
void login(User u) { current = std::move(u); }
void logout() { current.reset(); }
std::string who() { return current ? current->name : "nobody"; }
std::string bye() { if (!current) return {}; const std::string &n = current->name; logout(); return n; } // expected-error {{'n' points into the global 'current', which the call to 'logout' may change [weavec-safe:stale-borrow]}}
std::string bye2() { if (!current) return {}; std::string n = std::move(current->name); logout(); return n; }
// a variant
using Val = std::variant<int, std::string>;
static thread_local Val val;
void set(int n) { val = n; }
void show(const std::string &s);
void vis() { if (const auto *s = std::get_if<std::string>(&val)) show(*s); } // expected-error {{'show' may change the global 'val', and '*s' points into storage there that is used again for another type [weavec-safe:call-alias]}}
void vis2() { if (const auto *s = std::get_if<std::string>(&val)) { const std::string copy = *s; show(copy); } }
std::size_t vis3() { return std::visit([](const auto &v) -> std::size_t { if constexpr (std::is_same_v<std::decay_t<decltype(v)>, int>) return 4; else return v.size(); }, val); }
std::size_t vis4() { return std::visit([](const auto &v) -> std::size_t { if constexpr (std::is_same_v<std::decay_t<decltype(v)>, int>) return 4; else { set(3); return v.size(); } }, val); } // expected-error {{'visit' may change the global 'val', which 'val' is, or is a part of [weavec-safe:call-alias]}}
// events
using Handler = std::function<void(int)>;
static thread_local std::vector<Handler> handlers;
void on(Handler h) { handlers.push_back(std::move(h)); }
void fire(int n) { for (const Handler &h : handlers) h(n); } // expected-error {{'h' is called where it is kept, in the global 'handlers', and what it runs may store another callable there [weavec-safe:call-alias]}}
void fire2(int n) { const std::vector<Handler> now = handlers; for (const Handler &h : now) h(n); }
void fire3(int n) { for (std::size_t i = 0; i < handlers.size(); ++i) { const Handler h = handlers[i]; h(n); } }
void user() { auto total = std::make_shared<int>(0); on([total](int n) { *total += n; }); fire2(3); }
void user2() { int total = 0; on([&total](int n) { total += n; }); fire2(3); } // expected-error {{the lambda is kept by what 'on' keeps and captures 'total' by reference [weavec-safe:escape]}}
// tasks
class Loop { public: static Loop &get() { thread_local Loop l; return l; } void post(std::function<void()> f) { q_.push_back(std::move(f)); } void run() { while (!q_.empty()) { auto now = std::move(q_); q_.clear(); for (const auto &f : now) f(); } } private: std::vector<std::function<void()>> q_; };
void go() { Loop::get().post([] { Loop::get().post([] {}); }); Loop::get().run(); }
// sort a scratch
static thread_local std::vector<int> work;
int median(const std::vector<int> &v) { work.assign(v.begin(), v.end()); std::sort(work.begin(), work.end(), [](int a, int b) { return a > b; }); return work.empty() ? 0 : work[work.size() / 2]; }
int med2() { return median(work); } // one // expected-error {{'median' may change the global 'work', which 'work' is, or is a part of [weavec-safe:call-alias]}}
int each() { int n = 0; for (int &w : work) { std::for_each(work.begin(), work.end(), [&](int x) { n += x; }); w = n; } return n; }
int each2() { int n = 0; for (int &w : work) { std::for_each(work.begin(), work.end(), [&](int x) { work.push_back(x); }); w = n; } return n; } // expected-error {{'for_each' may change the global 'work', which 'work.begin()' points into [weavec-safe:call-alias]}}
} // namespace programs
namespace inside {
using F = std::function<void()>;
void log(const std::string &s);
struct A { std::string x; }; struct B { int n = 0; };
class Bus { public: static Bus &get() { thread_local Bus b; return b; }
  void set(F f) { h_ = std::move(f); }
  void fire() { if (h_) h_(); } // expected-error {{'h_' is called where it is kept, and what it runs may store another callable there [weavec-safe:call-alias]}}
  void fire2() { if (h_) { const F now = h_; now(); } }
  void a1() { if (auto *a = std::get_if<A>(&v_)) log(a->x); } // expected-error {{'log' may change 'v_', and 'a->x' points into storage there that is used again for another type [weavec-safe:call-alias]}}
  void a2() { if (auto *a = std::get_if<A>(&v_)) { log("x"); a->x += "b"; } } // expected-error {{'a' was taken from 'v_' before the call to 'log', which may change what 'v_' owns [weavec-safe:stale-borrow]}}
  void a3() { if (auto *a = std::get_if<A>(&v_)) { a->x += "b"; } log("x"); }
  void a4() { for (const std::string &s : names_) log(s); }
  void a5() { for (const F &f : all_) f(); } // expected-error {{'f' is called where it is kept, in 'all_', and what it runs may store another callable there [weavec-safe:call-alias]}}
  void a6() { const std::vector<F> now = all_; for (const F &f : now) f(); }
  void a7() { for (std::string &s : names_) { log("x"); s += "y"; } }
private: F h_; std::variant<B, A> v_; std::vector<std::string> names_; std::vector<F> all_; };
// not a thread_local
class Box { public: void set(F f) { h_ = std::move(f); } void fire() { if (h_) h_(); } void a1() { if (auto *a = std::get_if<A>(&v_)) log(a->x); } private: F h_; std::variant<B, A> v_; };
// one that has it as a part
struct Part { F h; void fire() { h(); } }; // expected-error {{'h' is called where it is kept, and what it runs may store another callable there [weavec-safe:call-alias]}}
struct Whole { Part p; std::vector<Part> ps; };
Whole &whole() { thread_local Whole w; return w; }
void f1(Whole &w) { w.p.h(); } // expected-error {{'w.p.h' is called where it is kept, in 'w.p', and what it runs may store another callable there [weavec-safe:call-alias]}}
void f2(const Part &p) { p.h(); } // expected-error {{'p.h' is called where it is kept, and what it runs may store another callable there [weavec-safe:call-alias]}}
void f3() { whole().p.h(); } // expected-error {{'whole().p.h' is called where it is kept, in a global, and what it runs may store another callable there [weavec-safe:call-alias]}}
void f4() { const Part p = whole().p; p.h(); }
} // namespace inside
