// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 §2, §4: what a coroutine that is kept may use, functions that take one,
// and what a coroutine returns.
#include <weavec/generator.h>
#include <weavec/task.h>
#include <map>
#include <mutex>
#include <functional>
#include <span>
#include <string>
#include <string_view>
using weavec::generator;
using weavec::run;
using weavec::task;
struct Store { std::vector<std::string> names; std::string title; };
struct WEAVEC_GUARDED Loop {
  void spawn(task<void> WEAVEC_ESCAPES t);
  void now(task<void> WEAVEC_BORROWED t);
  void vague(task<void> t);
};
template <class A, class B> task<std::pair<A, B>> both(task<A> a, task<B> b) WEAVEC_GUARDED;
template <class A, class B> task<std::pair<A, B>> both(task<A> a, task<B> b) { auto x = co_await std::move(a); auto y = co_await std::move(b); co_return std::pair<A, B>(std::move(x), std::move(y)); }
task<void> uses(Store &s) { s.names.push_back("x"); co_return; }
task<void> reads(const Store &s) { co_await weavec::yield(); (void)s.names.size(); }
task<void> owns(std::shared_ptr<Store> s) { co_await weavec::yield(); (void)s->names.size(); }
task<int> len(std::string_view s) { co_await weavec::yield(); co_return static_cast<int>(s.size()); }
task<std::string_view> pick(std::string_view a) { co_await weavec::yield(); co_return a.substr(1); }
task<std::string_view> pick_bad(std::string a) { co_await weavec::yield(); co_return a; } // expected-error {{what the coroutine returns points into 'a', which its frame holds [weavec-safe:escape]}}
task<std::string_view> pick_store(Store &s) { co_await weavec::yield(); co_return s.title; } // expected-error {{what the coroutine returns points into 's', which may change before its caller has it [weavec-safe:escape]}}
void spawn_bad(Loop &loop) { Store s; loop.spawn(uses(s)); } // expected-error {{a coroutine that uses what 's' points to is stored in what 'spawn' keeps, which may outlive it [weavec-safe:escape]}}
void spawn_param(Loop &loop, Store &s) { loop.spawn(uses(s)); } // expected-error {{a coroutine that uses the parameter 's' is stored in what 'spawn' keeps, and may go on after the call [weavec-safe:escape]}}
void spawn_shared(Loop &loop) { auto s = std::make_shared<Store>(); loop.spawn(owns(s)); }
void spawn_deref(Loop &loop) { auto s = std::make_shared<Store>(); loop.spawn(reads(*s)); } // expected-error {{a coroutine that uses what 's' points to is stored in what 'spawn' keeps, which may outlive it [weavec-safe:escape]}}
void now_ok(Loop &loop) { Store s; loop.now(uses(s)); }
void vague_bad(Loop &loop) { Store s; loop.vague(uses(s)); } // expected-error {{'vague' does not say whether it keeps the coroutine that it is given, which uses 's' [weavec-safe:escape]}}
task<int> pair_ok(const std::string &a) { std::string b = "x"; auto [x, y] = co_await both(len(a), len(b)); co_return x + y; } // expected-error {{what is awaited uses 'len(a)', a borrow into 'a', which may change before it is done [weavec-safe:stale-borrow]}}
task<int> pair_ok2(std::string a) { std::string b = "x"; auto [x, y] = co_await both(len(a), len(b)); co_return x + y; }
task<int> views(std::string a) { std::string_view v = co_await pick(a); co_return static_cast<int>(v.size()); }
task<int> views_bad(std::string a) { std::string_view v = co_await pick(a); a += "x"; co_return static_cast<int>(v.size()); } // expected-error {{'v' points into 'a', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
task<int> views_temp(std::string a) { std::string_view v = co_await pick(a + "x"); co_return static_cast<int>(v.size()); } // expected-error {{'v' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
task<int> lambda_bad() {
  std::string text = "x";
  auto t = [&text]() -> task<int> { co_await weavec::yield(); co_return static_cast<int>(text.size()); }();
  co_return co_await std::move(t); // expected-error {{'t' points into a temporary lambda, which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
task<int> lambda_ok() {
  std::string text = "x";
  auto f = [&text]() -> task<int> { co_await weavec::yield(); co_return static_cast<int>(text.size()); };
  co_return co_await f();
}
task<int> lambda_param() {
  std::string text = "x";
  auto t = [](std::string s) -> task<int> { co_await weavec::yield(); co_return static_cast<int>(s.size()); }(text);
  co_return co_await std::move(t);
}
void lambda_spawn(Loop &loop) { int n = 0; loop.spawn([&]() -> task<void> { ++n; co_return; }()); } // expected-error {{a borrow of a temporary lambda is stored in what 'spawn' keeps, which outlives it [weavec-safe:escape]}}
void lambda_spawn_value(Loop &loop) { auto s = std::make_shared<Store>(); loop.spawn([s]() -> task<void> { s->names.size(); co_return; }()); } // expected-error {{a borrow of a temporary lambda is stored in what 'spawn' keeps, which outlives it [weavec-safe:escape]}}
void lambda_spawn_arg(Loop &loop) { auto s = std::make_shared<Store>(); loop.spawn([](std::shared_ptr<Store> s) -> task<void> { (void)s->names.size(); co_return; }(s)); }
struct Server {
  std::vector<std::string> names_;
  std::string title_;
  std::shared_ptr<Store> store_;
  std::unique_ptr<Store> own_;
  const std::unique_ptr<Store> fixed_;
  Loop &loop_;
  task<void> log(const std::string &text) { co_await weavec::yield(); names_.push_back(text); }
  task<void> run() {
    co_await log(title_);
    co_await log(names_[0]); // expected-error {{'this->names_[0]' points into 'this object', which 'log' may change through 'this' [weavec-safe:call-alias]}} // expected-error {{what is awaited uses 'this->names_[0]', a borrow into 'this object', which may change before it is done [weavec-safe:stale-borrow]}}
    const std::string first = names_[0];
    co_await log(first);
    co_await reads(*store_); // expected-error {{what is awaited uses '*this->store_', a borrow into 'store_', which may change before it is done [weavec-safe:stale-borrow]}}
    auto store = store_;
    co_await reads(*store);
    co_await reads(*own_); // expected-error {{what is awaited uses '*this->own_', a borrow into 'this object', which may change before it is done [weavec-safe:stale-borrow]}}
    co_await reads(*fixed_);
  }
  void start() { loop_.spawn(run()); } // expected-error {{'spawn' may change what this object refers to, and 'this->loop_' is passed with it [weavec-safe:call-alias]}} // expected-error {{a coroutine that uses this object is stored in what 'spawn' keeps, which may outlive it [weavec-safe:escape]}}
};
task<int> callback(std::function<task<int>(const std::string &)> handler) {
  std::string mine = "x";
  co_return co_await handler(mine);
}
task<int> callback_temp(std::function<task<int>(const std::string &)> handler) {
  auto t = handler("x");
  co_return co_await std::move(t); // expected-error {{'t' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
int twice(std::string a) { task<int> t = len(a); int n = run(std::move(t)); return n + run(std::move(t)); } // expected-error {{'t' is used after it was moved [weavec-safe:owner-moved]}}
struct Node { std::string name; std::vector<std::unique_ptr<Node>> kids; };
task<int> walk(const Node &n) {
  int total = 0;
  for (const auto &k : n.kids) total += co_await walk(*k); // expected-error {{the loop over 'n.kids' continues after the suspension here, during which 'n' may change [weavec-safe:stale-borrow]}} // expected-error {{what is awaited uses '*k', a borrow into 'n', which may change before it is done [weavec-safe:stale-borrow]}}
  co_return total;
}
task<int> walk_shared(std::shared_ptr<const Node> n) { co_return static_cast<int>(n->name.size()); }
task<int> generic(auto f) { co_return co_await f(); }
int with_generic() { std::string s = "x"; return run(generic([&]() -> task<int> { co_return static_cast<int>(s.size()); })); }
struct Move { std::unique_ptr<Store> p; task<void> bad() { auto q = std::move(p); co_await weavec::yield(); p = std::move(q); } }; // expected-error {{'p' is left moved while the coroutine is suspended [weavec-safe:owner-moved]}}

namespace group {
struct Store { std::string title; };
task<std::string_view> p1(Store &s) { co_await weavec::yield(); co_return s.title; } // expected-error {{what the coroutine returns points into 's', which may change before its caller has it [weavec-safe:escape]}}
task<std::string_view> p2(Store &s) { co_await weavec::yield(); co_return std::string_view(s.title); } // expected-error {{what the coroutine returns points into 's', which may change before its caller has it [weavec-safe:escape]}}
task<std::string_view> p3(Store &s) { co_await weavec::yield(); std::string_view v = s.title; co_return v; } // expected-error {{what the coroutine returns points into 's', which may change before its caller has it [weavec-safe:escape]}}
task<std::string_view> p4(const std::string &s) { co_await weavec::yield(); co_return s; } // expected-error {{what the coroutine returns points into 's', which may change before its caller has it [weavec-safe:escape]}}
task<std::string_view> p5(std::string &s) { co_await weavec::yield(); co_return s; } // expected-error {{what the coroutine returns points into 's', which may change before its caller has it [weavec-safe:escape]}}
task<std::string_view> p6(std::string_view s) { co_await weavec::yield(); co_return s; }
task<std::string> p7(Store &s) { co_await weavec::yield(); co_return s.title; }
task<void> adds(Store &s) { co_await weavec::yield(); s.title += "x"; }
struct Holder { task<void> t; std::string name; Holder(task<void> x) : t(std::move(x)) {} };
class Group { weavec::scope all; public: void add(task<void> WEAVEC_ESCAPES x) { all.spawn(std::move(x)); } task<void> done() { co_await all.join(); } };
task<void> g1() { Store s; Group g; g.add(adds(s)); co_await g.done(); }
task<void> g2() { Group g; Store s; g.add(adds(s)); co_await g.done(); } // expected-error {{'s' is destroyed before 'g', whose destructor may use it [weavec-safe:stale-borrow]}}
task<void> g3(Group &g) { Store s; g.add(adds(s)); co_await g.done(); } // expected-error {{a coroutine that uses what 's' points to is stored in what 'add' keeps, which may outlive it [weavec-safe:escape]}}
class Group2 { std::vector<task<void>> all; public: void add(task<void> x) { all.push_back(std::move(x)); } };
void g5(Group2 &g) { Store s; g.add(adds(s)); } // expected-error {{a coroutine that uses what 's' points to is stored in 'g', which may outlive it [weavec-safe:escape]}}
void g6() { Group2 g; Store s; g.add(adds(s)); } // expected-error {{'s' is destroyed before 'g', whose destructor may use it [weavec-safe:stale-borrow]}}
void g7(Group2 &g, Store &s) { g.add(adds(s)); } // expected-error {{a coroutine that uses the parameter 's' is stored in 'g', and may go on after the call [weavec-safe:escape]}}
Holder hold(Store &s) { return Holder(adds(s)); }
Holder hold2() { Store s; return Holder(adds(s)); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
class Group3 { std::unique_ptr<weavec::scope> all; public: void add(task<void> WEAVEC_ESCAPES x) { all->spawn(std::move(x)); } };
void g4() { Group3 g; Store s; g.add(adds(s)); } // expected-error {{'s' is destroyed before 'g', whose destructor may use it [weavec-safe:stale-borrow]}}
}
