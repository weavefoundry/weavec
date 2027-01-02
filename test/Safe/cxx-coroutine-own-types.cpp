// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 §1: a program's own task and generator types, one of references.
#include <coroutine>
#include <exception>
#include <functional>
#include <memory>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
template <class T> struct WEAVEC_GUARDED task {
  struct promise_type {
    std::optional<T> value; std::coroutine_handle<> next;
    task get_return_object() { return task{std::coroutine_handle<promise_type>::from_promise(*this)}; }
    std::suspend_always initial_suspend() noexcept { return {}; }
    struct Final { bool await_ready() noexcept { return false; } std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> h) noexcept { return h.promise().next ? h.promise().next : std::noop_coroutine(); } void await_resume() noexcept {} };
    Final final_suspend() noexcept { return {}; }
    void return_value(T v) { value.emplace(std::move(v)); }
    void unhandled_exception() { std::terminate(); }
  };
  explicit task(std::coroutine_handle<promise_type> h) : h(h) {}
  task(task &&o) noexcept : h(std::exchange(o.h, {})) {}
  task &operator=(task &&o) noexcept { if (h) h.destroy(); h = std::exchange(o.h, {}); return *this; }
  ~task() { if (h) h.destroy(); }
  bool await_ready() { return false; }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> n) { h.promise().next = n; return h; }
  T await_resume() { return std::move(*h.promise().value); }
  std::coroutine_handle<promise_type> h;
};
template <> struct WEAVEC_GUARDED task<void> {
  struct promise_type {
    std::coroutine_handle<> next;
    task get_return_object() { return task{std::coroutine_handle<promise_type>::from_promise(*this)}; }
    std::suspend_always initial_suspend() noexcept { return {}; }
    struct Final { bool await_ready() noexcept { return false; } std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> h) noexcept { return h.promise().next ? h.promise().next : std::noop_coroutine(); } void await_resume() noexcept {} };
    Final final_suspend() noexcept { return {}; }
    void return_void() {}
    void unhandled_exception() { std::terminate(); }
  };
  explicit task(std::coroutine_handle<promise_type> h) : h(h) {}
  task(task &&o) noexcept : h(std::exchange(o.h, {})) {}
  task &operator=(task &&o) noexcept { if (h) h.destroy(); h = std::exchange(o.h, {}); return *this; }
  ~task() { if (h) h.destroy(); }
  bool await_ready() { return false; }
  std::coroutine_handle<> await_suspend(std::coroutine_handle<> n) { h.promise().next = n; return h; }
  void await_resume() {}
  std::coroutine_handle<promise_type> h;
};
/* An awaitable that is no task. */
struct WEAVEC_GUARDED sleep_for {
  int ms;
  bool await_ready() const { return ms <= 0; }
  void await_suspend(std::coroutine_handle<>) const {}
  void await_resume() const {}
};
template <class T> struct WEAVEC_GUARDED generator {
  struct promise_type {
    std::add_pointer_t<T> value;
    generator get_return_object() { return generator{std::coroutine_handle<promise_type>::from_promise(*this)}; }
    std::suspend_always initial_suspend() noexcept { return {}; }
    std::suspend_always final_suspend() noexcept { return {}; }
    std::suspend_always yield_value(std::remove_reference_t<T> &v) { value = std::addressof(v); return {}; }
    std::suspend_always yield_value(std::remove_reference_t<T> &&v) { value = std::addressof(v); return {}; }
    void return_void() {}
    void unhandled_exception() { std::terminate(); }
  };
  struct sentinel {};
  struct WEAVEC_GUARDED iterator {
    std::coroutine_handle<promise_type> h;
    std::remove_reference_t<T> &operator*() const { return *h.promise().value; }
    iterator &operator++() { h.resume(); return *this; }
    bool operator==(sentinel) const { return h.done(); }
  };
  explicit generator(std::coroutine_handle<promise_type> h) : h(h) {}
  generator(generator &&o) noexcept : h(std::exchange(o.h, {})) {}
  ~generator() { if (h) h.destroy(); }
  iterator begin() { h.resume(); return {h}; }
  sentinel end() { return {}; }
  std::coroutine_handle<promise_type> h;
};
template <class T> T run(task<T> WEAVEC_BORROWED t) WEAVEC_GUARDED;
template <class T> T run(task<T> WEAVEC_BORROWED t) { while (!t.h.done()) t.h.resume(); return t.await_resume(); }
struct Store { std::vector<std::string> names; std::string title; };
generator<int> upto(int n) { for (int i = 0; i < n; ++i) co_yield i; }
generator<std::string> lines(std::string text) {
  std::string line;
  for (char c : text) {
    if (c == '\n') { co_yield line; line.clear(); } else line += c;
  }
}
generator<std::string_view> words(std::string_view text) {
  while (!text.empty()) {
    const std::size_t end = text.find(' ');
    co_yield text.substr(0, end);
    if (end == std::string_view::npos) co_return;
    text.remove_prefix(end + 1);
  }
}
generator<const std::string &> names_of(const Store &s) {
  for (const std::string &n : s.names) co_yield n;
}
generator<std::string_view> views_of(const Store &s) {
  for (const std::string &n : s.names) co_yield n;
}
generator<std::string &> edits(Store &s) {
  for (std::string &n : s.names) // expected-error {{the loop over 's.names' continues after the suspension here, during which 's' may change [weavec-safe:stale-borrow]}}
    co_yield n;
}
generator<std::string_view> local_view(std::string text) {
  std::string mine = text;
  co_yield mine; // expected-error {{what the coroutine yields points into 'mine', which its frame holds [weavec-safe:escape]}}
}
generator<std::string_view> param_view(std::string text) {
  co_yield std::string_view(text); // expected-error {{what the coroutine yields points into 'text', which its frame holds [weavec-safe:escape]}}
}
int sum() { int n = 0; for (int i : upto(4)) n += i; return n; }
std::vector<std::string_view> collect(std::string_view text) {
  std::vector<std::string_view> all;
  for (std::string_view w : words(text)) all.push_back(w);
  return all;
}
std::vector<std::string> collect_names(const Store &s) {
  std::vector<std::string> all;
  for (const std::string &n : names_of(s)) all.push_back(n);
  return all;
}
std::vector<std::string_view> collect_views(const Store &s) {
  std::vector<std::string_view> all;
  for (std::string_view n : views_of(s)) all.push_back(n);
  return all;
}
std::vector<std::string_view> collect_lines_bad() {
  std::vector<std::string_view> all;
  for (const std::string &n : lines("a b")) all.push_back(n);
  return all; // expected-error {{'all' points into 'lines("a b")', which 'operator++' may have changed [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 'lines("a b")', which does not outlive the function [weavec-safe:escape]}}
}
int change_bad(Store &s) {
  int n = 0;
  for (const std::string &each : names_of(s)) { // expected-error {{the loop over 'names_of(s)' continues after 'push_back' may have changed 's.names' [weavec-safe:stale-borrow]}}
    s.names.push_back("x");
    n += static_cast<int>(each.size()); // expected-error {{'each' points into 's.names', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  } // expected-error {{the loop over 'names_of(s)' continues after 'push_back' may have changed 's.names' [weavec-safe:stale-borrow]}}
  return n;
}
int change_other(Store &s) {
  int n = 0;
  for (std::string_view w : words(s.title)) {
    s.names.push_back(std::string(w));
    ++n;
  }
  return n;
}
int temp_ok() {
  int n = 0;
  auto g = words("a b c");
  for (std::string_view w : g) n += static_cast<int>(w.size());
  return n;
}
int temp_bad() {
  int n = 0;
  auto g = words(std::string("a b") + " c");
  for (std::string_view w : g) n += static_cast<int>(w.size()); // expected-error {{'g' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}} // expected-error {{'g' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return n;
}
int range_temp_bad() {
  int n = 0;
  for (std::string_view w : words(std::string("a b") + " c")) // expected-error {{'words(std::string("a b") + " c")' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
    n += static_cast<int>(w.size());
  return n;
}
int step_bad() {
  auto g = lines("a\nb\n");
  auto it = g.begin();
  const std::string &first = *it;
  ++it;
  return static_cast<int>(first.size()); // expected-error {{'first' points into 'g', which 'operator++' may have changed [weavec-safe:stale-borrow]}}
}
int step_ok() {
  auto g = lines("a\nb\n");
  auto it = g.begin();
  const std::string first = *it;
  ++it;
  return static_cast<int>(first.size() + (*it).size());
}
generator<int> tree(int depth) {
  if (depth == 0) co_return;
  for (int each : tree(depth - 1)) co_yield each;
  co_yield depth;
}
