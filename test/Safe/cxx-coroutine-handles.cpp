// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 §1, §6, §7: coroutines that nothing owns, handles, locks across a
// suspension, values left moved, and types that hide a coroutine.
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
#include <any>
#include <variant>
struct Store { std::vector<std::string> names; std::string title; };
struct Detached { struct promise_type { Detached get_return_object() { return {}; } std::suspend_never initial_suspend() noexcept { return {}; } std::suspend_never final_suspend() noexcept { return {}; } void return_void() {} void unhandled_exception() {} }; };
Detached fire(Store &s) { co_await weavec::yield(); s.names.clear(); } // expected-error {{a coroutine is not checked if its return type does not own it [weavec-safe:not-modeled]}}
auto lam = [](int) -> Detached { co_return; }; // expected-error {{a coroutine is not checked if its return type does not own it [weavec-safe:not-modeled]}}
task<int> len(const std::string &s) { co_return static_cast<int>(s.size()); }
void handle(std::coroutine_handle<> h) { h.resume(); } // expected-error {{'resume' uses a coroutine by its handle, which does not own it [weavec-safe:raw-owner]}}
void handle2(std::coroutine_handle<> h) { h(); } // expected-error {{'operator()' uses a coroutine by its handle, which does not own it [weavec-safe:raw-owner]}}
void handle3(std::coroutine_handle<> h) { h.destroy(); } // expected-error {{'destroy' uses a coroutine by its handle, which does not own it [weavec-safe:raw-owner]}}
bool handle4(std::coroutine_handle<> h) { return static_cast<bool>(h) && h != nullptr; }
void *handle5(std::coroutine_handle<> h) { return h.address(); } // expected-error {{'address' uses a coroutine by its handle, which does not own it [weavec-safe:raw-owner]}} // expected-error {{what is returned points into 'h', which does not outlive the function [weavec-safe:escape]}}
std::coroutine_handle<> handle6(void *p) { return std::coroutine_handle<>::from_address(p); } // expected-error {{'from_address' uses a coroutine by its handle, which does not own it [weavec-safe:raw-owner]}}
struct Queue { std::vector<std::coroutine_handle<>> waiting; void add(std::coroutine_handle<> h) { waiting.push_back(h); } };
struct WaitOn { Queue &q; bool await_ready() const { return false; } void await_suspend(std::coroutine_handle<> h) { q.add(h); } void await_resume() {} };
task<void> waits(Queue &q) { co_await WaitOn{q}; }
std::any hide(const std::string &s) { std::any a = std::make_shared<task<int>>(len(s)); return a; } // expected-error {{what 'any' keeps would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}} // expected-error {{what is returned may hold a borrow of 's', and its type 'std::any' does not show it [weavec-safe:escape]}}
std::any hide_bad() { std::string s; std::any a = std::make_shared<task<int>>(len(s)); return a; } // expected-error {{a borrow of 's' is stored in what 'any' keeps, which outlives it [weavec-safe:escape]}} // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
std::variant<int, task<int>> var_bad() { std::string s; return len(s); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
struct Base { virtual ~Base() = default; virtual int go() = 0; };
struct Impl : Base { task<int> t; explicit Impl(task<int> x) : t(std::move(x)) {} int go() override { return run(std::move(t)); } }; // expected-error {{'t' is left moved when the function returns [weavec-safe:owner-moved]}}
std::unique_ptr<Base> poly_bad() { std::string s; return std::make_unique<Impl>(len(s)); } // expected-error {{'std::make_unique<Impl>(len(s))' holds a borrow of 's' and is returned [weavec-safe:escape]}}
std::unique_ptr<Base> poly(const std::string &s) { return std::make_unique<Impl>(len(s)); } // expected-error {{what is returned holds a borrow of 's', which its type 'std::unique_ptr<Base>' does not show [weavec-safe:escape]}}
auto cap_bad() { std::string s; return [t = std::make_shared<task<int>>(len(s))]() { return run(std::move(*t)); }; } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
struct Awaits { std::string name; auto operator co_await() const { return weavec::yield(); } };
task<int> op(Awaits a) { co_await a; co_return 1; }
task<int> op_ref(Store &s, Awaits &a) { co_await a; co_return static_cast<int>(s.names.size()); }
struct Service {
  std::map<std::string, std::string> cache; std::string prefix;
  task<std::string> fetch(std::string key) { co_await weavec::yield(); co_return prefix + key; }
  task<std::string> get(std::string key) {
    if (auto it = cache.find(key); it != cache.end()) co_return it->second;
    std::string value = co_await fetch(key);
    cache.emplace(key, value);
    co_return value;
  }
  task<std::string> get_bad(std::string key) {
    auto [it, fresh] = cache.try_emplace(key);
    if (fresh) it->second = co_await fetch(key); // expected-error {{'[it, fresh]' points into 'this object', which may change during the suspension here [weavec-safe:stale-borrow]}}
    co_return it->second;
  }
  task<std::string> get_bad2(std::string key) {
    std::string &slot = cache[key];
    slot = co_await fetch(key); // expected-error {{'slot' points into 'this object', which may change during the suspension here [weavec-safe:stale-borrow]}}
    co_return slot;
  }
  task<std::string> get_slot(std::string key) { cache[key] = co_await fetch(key); co_return cache[key]; }
  task<int> total() { int n = 0; for (std::size_t i = 0; i < cache.size(); ++i) n += static_cast<int>((co_await fetch("x")).size()); co_return n; }
  task<std::size_t> size_view() { co_return (co_await fetch("x")).size(); }
  task<std::string_view> view_temp() { std::string_view v = co_await fetch("x"); co_return v; } // expected-error {{'v' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}} // expected-error {{what the coroutine returns points into a temporary 'std::string', which its frame holds [weavec-safe:escape]}}
};
task<int> cond(bool b, std::string s) { std::string_view v = b ? std::string_view(s) : std::string_view("x"); co_await weavec::yield(); co_return static_cast<int>(v.size()); }
task<int> own_changes(std::string s) { std::string_view v = s; co_await weavec::yield(); s.clear(); co_return static_cast<int>(v.size()); } // expected-error {{'v' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
task<int> unique(std::unique_ptr<Store> p) { std::string &n = p->names[0]; co_await weavec::yield(); co_return static_cast<int>(n.size()); }
task<int> unique_ref(std::unique_ptr<Store> &p) { std::string &n = p->title; co_await weavec::yield(); co_return static_cast<int>(n.size()); } // expected-error {{'n' points into 'p', which may change during the suspension here [weavec-safe:stale-borrow]}}
task<int> child_changes(std::string s) { auto change = [&s]() -> task<void> { s.clear(); co_return; }; std::string_view v = s; co_await change(); co_return static_cast<int>(v.size()); } // expected-error {{'v' was taken from 's' before the call of 'change', which changes 's' [weavec-safe:stale-borrow]}}
task<int> child_later(std::string s) { auto change = [&s]() -> task<void> { s.clear(); co_return; }; auto t = change(); std::string_view v = s; co_await weavec::yield(); co_await std::move(t); co_return static_cast<int>(v.size()); } // expected-error {{'v' points into 's', which may change during the suspension here [weavec-safe:stale-borrow]}}
