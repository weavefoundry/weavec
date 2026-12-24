// Which callables hold a lock, what holds one past it, and a lock taken where
// it is held already (RFC 0046, amendments 23 to 27).
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <condition_variable>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <ranges>
#include <string>
#include <thread>
#include <vector>

void use(const auto &...);
void calls(const std::function<void()> &f);
struct Runs { std::function<void()> f; explicit Runs(std::function<void()> f) : f(std::move(f)) {} void go() { f(); } };
template <class F> struct AtExit { F f; explicit AtExit(F f) : f(std::move(f)) {} ~AtExit() { f(); } };

class Queue {
  std::mutex mu_;
  std::condition_variable ready_;
  int items_ = 0;
  std::vector<int> order_;
  std::map<int, std::string> entries_;
  void clears() { const std::lock_guard lock(mu_); order_.clear(); }
  void indirectly() { clears(); }
  void trims(std::unique_lock<std::mutex> &) { order_.clear(); }

public:
  // Two members under one guard.
  std::string find(int key) { const std::lock_guard lock(mu_); const auto it = entries_.find(key); if (it == entries_.end()) return ""; order_.push_back(key); return it->second; }
  std::string same(int key) { const std::lock_guard lock(mu_); const auto it = entries_.find(key); entries_.erase(key); return it->second; } // expected-error {{'it' points into 'entries_', which 'erase' may have changed [weavec-safe:stale-borrow]}}

  // A lambda with a name runs where it is called or passed.
  void waits() { std::unique_lock lock(mu_); const auto some = [this] { return items_ > 0; }; ready_.wait(lock, some); --items_; ready_.wait(lock, some); --items_; }
  void before() { const auto some = [this] { return items_ > 0; }; std::unique_lock lock(mu_); ready_.wait(lock, some); }
  void called() { const std::lock_guard lock(mu_); auto add = [&](int n) { items_ += n; }; add(1); add(2); }
  void passed() { const std::lock_guard lock(mu_); auto less = [this](int i) { return i < items_; }; std::erase_if(order_, less); }
  void unlocked() { const auto some = [this] { return items_ > 0; }; { std::unique_lock lock(mu_); ready_.wait(lock, some); } some(); } // expected-error {{'items_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  void released() { std::unique_lock lock(mu_); auto add = [this] { ++items_; }; add(); lock.unlock(); add(); } // expected-error {{'items_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  void copied() { std::unique_lock lock(mu_); auto add = [this] { ++items_; }; auto copy = add; lock.unlock(); copy(); } // expected-error {{'items_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  void erased() { std::unique_lock lock(mu_); auto add = [this] { ++items_; }; std::function<void()> f = add; lock.unlock(); f(); } // expected-error {{'items_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  void captured() { auto add = [this] { ++items_; }; auto twice = [&] { add(); add(); }; { std::unique_lock lock(mu_); add(); } twice(); } // expected-error {{'items_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}
  void started() { const std::lock_guard lock(mu_); auto add = [this] { ++items_; }; std::jthread t(add); } // expected-error {{'items_' is used without a lock on 'mu_' [weavec-safe:lock-held]}}

  // One written under a guard holds a borrow taken under it.
  void at_once() { const std::lock_guard lock(mu_); [&] { ++items_; }(); calls([this] { ++items_; }); }
  void sorts() { const std::lock_guard lock(mu_); std::ranges::sort(order_, [this](int x, int y) { return (x ^ items_) < (y ^ items_); }); }
  void function() { std::unique_lock lock(mu_); std::function<void()> f = [this] { ++items_; }; f(); lock.unlock(); f(); } // expected-error {{'f' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}}
  void holder() { std::unique_lock lock(mu_); Runs r([this] { ++items_; }); lock.unlock(); r.go(); } // expected-error {{'r' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}}
  void pointer() { std::unique_lock lock(mu_); auto p = std::make_unique<Runs>([this] { ++items_; }); lock.unlock(); p->go(); } // expected-error {{'p' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}}
  void leaves() { std::unique_lock lock(mu_); AtExit e([this] { ++items_; }); lock.unlock(); } // expected-error {{'e' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}}
  void in_time() { std::unique_lock lock(mu_); AtExit e([this] { ++items_; }); }
  void view() { std::unique_lock lock(mu_); std::vector<int> v; auto r = v | std::views::filter([this](int i) { return i > items_; }); lock.unlock(); for (int x : r) use(x); } // expected-error {{'r' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}} expected-error {{'__range1' was taken under the lock 'lock', which was released here [weavec-safe:stale-borrow]}}

  // A thread does not hold it.
  void referred() { const std::lock_guard lock(mu_); auto &x = items_; std::jthread t([&x] { ++x; }); } // expected-error {{'x' is used under the lock 'lock', which the thread does not hold [weavec-safe:thread-share]}}
  void given() { const std::lock_guard lock(mu_); std::function<void()> f = [this] { ++items_; }; std::jthread t(f); } // expected-error {{'f' is used under the lock 'lock', which the thread does not hold [weavec-safe:thread-share]}}
  void own() { std::jthread t([this] { const std::lock_guard lock(mu_); ++items_; }); }

  // A second lock waits for the first.
  void helper() { std::unique_lock lock(mu_); order_.push_back(1); trims(lock); }
  void after() { { const std::lock_guard lock(mu_); ++items_; } clears(); }
  void loop() { for (int i = 0; i < 2; ++i) { const std::lock_guard lock(mu_); ++items_; } }
  void other(Queue &o) { const std::lock_guard lock(mu_); o.clears(); }
  void deadlock() { const std::lock_guard lock(mu_); order_.push_back(1); clears(); } // expected-error {{'clears' takes a lock on 'mu_', which 'lock' already holds here, and would wait forever [weavec-safe:lock-held]}}
  void through() { const std::lock_guard lock(mu_); indirectly(); } // expected-error {{'indirectly' takes a lock on 'mu_', which 'lock' already holds here, and would wait forever [weavec-safe:lock-held]}}
  void twice() { const std::lock_guard lock(mu_); const std::lock_guard again(mu_); ++items_; } // expected-error {{a second lock on 'mu_', which 'lock' already holds here, waits forever [weavec-safe:lock-held]}}
  void others(Queue &o) { const std::lock_guard lock(o.mu_); o.clears(); } // expected-error {{'clears' takes a lock on 'mu_', which 'lock' already holds here, and would wait forever [weavec-safe:lock-held]}}
  void let_go() { std::unique_lock lock(mu_); lock.unlock(); clears(); }
};

// A `const` path to an object that locks its members writes under its lock.
struct Plain { std::vector<int> v; void add() { v.push_back(1); } };
void locks() { const auto queue = std::make_unique<Queue>(); queue->after(); }
void plain() { const auto p = std::make_unique<Plain>(); p->add(); } // expected-error {{'p' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}

// A `const` future is read by several threads; what it gives may not be.
struct Server { int port = 0; std::future<int> done; int get() const { return port; } int stop() { return done.get(); } };
void readers() { Server s; std::vector<std::thread> ts; for (int i = 0; i < 3; ++i) ts.emplace_back([&s] { (void)s.get(); }); for (auto &t : ts) t.join(); }
void stoppers() { Server s; std::vector<std::thread> ts; for (int i = 0; i < 3; ++i) ts.emplace_back([&s] { s.stop(); }); for (auto &t : ts) t.join(); } // expected-error {{'s' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
struct Cell { mutable int n = 0; int get() const { return ++n; } };
struct Cells { std::shared_future<Cell> done; int get() const { return done.get().get(); } };
void cells() { Cells s; std::vector<std::thread> ts; for (int i = 0; i < 3; ++i) ts.emplace_back([&s] { s.get(); }); for (auto &t : ts) t.join(); } // expected-error {{'s' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
