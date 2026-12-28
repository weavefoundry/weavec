// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 §1: what a caller sees change when a coroutine it holds, or gave away,
// runs; and tasks in locals, containers and members.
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
void run2(task<void> WEAVEC_BORROWED t) WEAVEC_GUARDED;
task<void> adds(Store &s) { s.names.push_back("x"); co_return; }
generator<int> gadds(Store &s) { for (int i = 0; i < 3; ++i) { s.names.push_back("x"); co_yield i; } }
struct WEAVEC_GUARDED Loop { void spawn(task<void> WEAVEC_ESCAPES t); void tick(); };
struct WEAVEC_GUARDED Scope { void spawn(task<void> WEAVEC_ESCAPES t); task<void> all(); std::vector<task<void>> tasks; };
int later(Store &s) {
  auto t = adds(s);
  const std::string &n = s.names[0];
  run2(std::move(t));
  return static_cast<int>(n.size()); // expected-error {{'n' points into 's', which the call to 'run2' may reach through 'std::move(t)' [weavec-safe:stale-borrow]}}
}
int gen_changes(Store &s) {
  const std::string &n = s.names[0];
  int k = 0;
  for (int i : gadds(s)) k += i;
  return k + static_cast<int>(n.size()); // expected-error {{'n' was taken from 's' before the call to 'gadds', which may change what 's' owns [weavec-safe:stale-borrow]}}
}
int gen_changes2(Store &s) {
  auto g = gadds(s);
  auto it = g.begin();
  const std::string &n = s.names[0];
  ++it;
  return *it + static_cast<int>(n.size()); // expected-error {{'n' was taken from 's' before the call to 'operator++', which may change what 's' owns [weavec-safe:stale-borrow]}}
}
int gen_begin(Store &s) {
  auto g = gadds(s);
  const std::string &n = s.names[0];
  auto it = g.begin();
  return *it + static_cast<int>(n.size()); // expected-error {{'n' was taken from 's' before the call to 'begin', which may change what 's' owns [weavec-safe:stale-borrow]}}
}
int gen_ok(Store &s) {
  auto g = gadds(s);
  auto it = g.begin();
  const std::string &n = s.names[0];
  return *it + static_cast<int>(n.size());
}
void scope_member(Store &s) { Scope all; all.spawn(adds(s)); (void)all; }
struct App {
  Loop loop; std::vector<task<void>> tasks; Store store;
  void start() { tasks.push_back(adds(store)); } // expected-error {{'this->tasks' would point into 'store', a part of the same object [weavec-safe:escape]}}
  void start2(Store &s) { tasks.push_back(adds(s)); } // expected-error {{a coroutine that uses the parameter 's' is stored in 'this->tasks', and may go on after the call [weavec-safe:escape]}}
  void start3(std::shared_ptr<Store> s) { tasks.push_back([](std::shared_ptr<Store> s) -> task<void> { s->names.size(); co_return; }(std::move(s))); }
};
std::vector<task<void>> many(Store &s) { std::vector<task<void>> all; for (int i = 0; i < 3; ++i) all.push_back(adds(s)); return all; }
int many_use(Store &s) { auto all = many(s); const std::string &n = s.names[0]; for (auto &t : all) run2(std::move(t)); return static_cast<int>(n.size()); } // expected-error {{'n' points into 's', which the call to 'run2' may reach through 'std::move(t)' [weavec-safe:stale-borrow]}}
void many_bad() { std::vector<task<void>> all; { Store s; all = many(s); } run2(std::move(all[0])); } // expected-error {{'all' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
task<int> await_loop(Store &s) {
  std::vector<task<int>> all;
  for (const auto &n : s.names) all.push_back([](std::string t) -> task<int> { co_return static_cast<int>(t.size()); }(n));
  int total = 0;
  for (auto &t : all) total += co_await std::move(t);
  co_return total;
}
task<int> await_ref(Store &s) {
  std::vector<task<int>> all;
  for (const auto &n : s.names) all.push_back([](const std::string &t) -> task<int> { co_return static_cast<int>(t.size()); }(n));
  int total = 0;
  for (auto &t : all) total += co_await std::move(t); // expected-error {{the loop over 'all' continues after the suspension here, during which 's' may change [weavec-safe:stale-borrow]}} // expected-error {{'t' points into 's', which may change during the suspension here [weavec-safe:stale-borrow]}} // expected-error {{what is awaited uses 't', a borrow into 's', which may change before it is done [weavec-safe:stale-borrow]}}
  co_return total; // expected-error {{'all' points into 's', which may change during the suspension here [weavec-safe:stale-borrow]}}
}
task<int> in_condition(Store &s) {
  const std::string &n = s.names[0];
  if (co_await [](int x) -> task<bool> { co_return x > 1; }(2)) co_return 0;
  co_return static_cast<int>(n.size()); // expected-error {{'n' points into 's', which may change during the suspension here [weavec-safe:stale-borrow]}}
}
task<int> same_statement(Store &s) {
  co_return static_cast<int>(s.names[0].size()) + co_await [](int x) -> task<int> { co_return x; }(2);
}
int take(const std::string &a, int b);
task<int> arg_held(Store &s) {
  co_return take(s.names[0], co_await [](int x) -> task<int> { co_return x; }(2)); // expected-error {{'s.names[0]' points into 's', which may change while the coroutine is suspended, before it is used [weavec-safe:stale-borrow]}}
}
task<int> try_it(Store &s) {
  try { co_await weavec::yield(); } catch (...) { co_return -1; }
  const std::string &n = s.names[0];
  co_return static_cast<int>(n.size());
}
struct WEAVEC_ALIASED Peer { std::string name; std::vector<Peer *> others; };
task<int> peer(Peer &p) { Peer *q = p.others[0]; co_await weavec::yield(); co_return static_cast<int>(q->name.size()); }
task<int> peer_name(Peer &p) { const std::string &n = p.others[0]->name; co_await weavec::yield(); co_return static_cast<int>(n.size()); }
task<int> peer_chars(Peer &p) { std::string_view n = p.others[0]->name; co_await weavec::yield(); co_return static_cast<int>(n.size()); } // expected-error {{'n' points into what an object of a WEAVEC_ALIASED class owns, which a call may have changed through another pointer to it [weavec-safe:stale-borrow]}}
Store global_store; // expected-error {{every thread can reach the global 'global_store', and 'Store' is not safe to share [weavec-safe:thread-share]}}
struct Moves { std::unique_ptr<Store> p; };
task<int> moved_task(Store &s) { auto t = [](const Store &s) -> task<int> { co_return static_cast<int>(s.names.size()); }(s); int a = co_await std::move(t); int b = co_await std::move(t); co_return a + b; } // expected-error {{'t' is used after it was moved [weavec-safe:owner-moved]}}
struct Holder { task<void> t; std::string name; Holder(task<void> x) : t(std::move(x)) {} };
Holder hold(Store &s) { return Holder(adds(s)); }
void hold_bad() { std::optional<Holder> h; { Store s; h.emplace(adds(s)); } h->name.clear(); } // expected-error {{'h' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
std::unique_ptr<Holder> hold_unique(Store &s) { return std::make_unique<Holder>(adds(s)); }
std::unique_ptr<Holder> hold_unique_bad() { Store s; return std::make_unique<Holder>(adds(s)); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::function<task<void>()> fn(Store &s WEAVEC_LIFETIMEBOUND) { return [&s] { return adds(s); }; } // expected-error {{the callable that is returned captures 's' by reference, and its type does not show it [weavec-safe:escape]}}
