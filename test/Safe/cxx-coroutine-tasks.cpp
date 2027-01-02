// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073: a task is a view of what its coroutine was given, and at each
// suspension others may change what the coroutine did not make itself.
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
struct Store {
  std::vector<std::string> names;
  std::map<std::string, int> counts;
};
task<int> number(int n) { co_return n; }
task<std::string> name_of(int n) { co_return std::to_string(n); }
task<int> plain(int n) {
  int total = 0;
  for (int i = 0; i < n; ++i) total += co_await number(i);
  co_return total;
}
task<std::string> owned(std::string text) {
  std::string mine = text + "!";
  const std::string &first = mine;
  co_await weavec::yield();
  co_return first + text;
}
task<int> by_ref(Store &s) {
  s.names.push_back("a");
  co_await weavec::yield();
  s.names.push_back("b");
  co_return static_cast<int>(s.names.size());
}
task<int> across(Store &s) {
  std::string &first = s.names.front();
  co_await weavec::yield();
  co_return static_cast<int>(first.size()); // expected-error {{'first' points into 's', which may change during the suspension here [weavec-safe:stale-borrow]}}
}
task<int> again(Store &s) {
  { std::string &first = s.names.front(); first += "x"; }
  co_await weavec::yield();
  std::string &first = s.names.front();
  co_return static_cast<int>(first.size());
}
task<int> loop_over(Store &s) {
  int total = 0;
  for (const std::string &n : s.names) { // expected-error {{the loop over 's.names' continues after the suspension here, during which 's' may change [weavec-safe:stale-borrow]}}
    co_await weavec::yield();
    total += static_cast<int>(n.size()); // expected-error {{'n' points into 's', which may change during the suspension here [weavec-safe:stale-borrow]}}
  }
  co_return total;
}
task<int> loop_copy(Store &s) {
  int total = 0;
  const std::vector<std::string> names = s.names;
  for (const std::string &n : names) {
    co_await weavec::yield();
    total += static_cast<int>(n.size());
  }
  co_return total;
}
task<int> view(std::string_view text) {
  co_await weavec::yield();
  co_return static_cast<int>(text.size());
}
task<int> view_const(const std::string &text) {
  std::string_view v = text;
  co_await weavec::yield();
  co_return static_cast<int>(v.size()); // expected-error {{'v' points into 'text', which may change during the suspension here [weavec-safe:stale-borrow]}}
}
task<int> count(const Store &s, std::string key) {
  co_await weavec::yield();
  auto it = s.counts.find(key);
  co_return it == s.counts.end() ? 0 : it->second;
}
task<int> iterator(Store &s, std::string key) {
  auto it = s.counts.find(key);
  if (it == s.counts.end()) co_return 0;
  co_await weavec::yield();
  co_return it->second; // expected-error {{'it' points into 's', which may change during the suspension here [weavec-safe:stale-borrow]}}
}
task<int> shared(std::shared_ptr<Store> s) {
  auto mine = s;
  Store &store = *mine;
  store.names.push_back("x"); // expected-error {{'store.names' is reached through a 'std::shared_ptr', and 'push_back' may change what it owns [weavec-safe:owner-path]}}
  co_await weavec::yield();
  co_return static_cast<int>(store.names.size());
}
task<int> shared_deep(std::shared_ptr<Store> s) {
  std::string &first = s->names.front();
  co_await weavec::yield();
  co_return static_cast<int>(first.size()); // expected-error {{'first' points into 's', which may change during the suspension here [weavec-safe:stale-borrow]}}
}
task<int> moved(std::string s) {
  std::string t = std::move(s);
  co_await weavec::yield();
  co_return static_cast<int>(s.size() + t.size()); // expected-error {{'s' is used after it was moved [weavec-safe:owner-moved]}}
}
task<void> nothing() { co_return; }
task<void> locks(std::mutex &m, int &n) {
  std::lock_guard<std::mutex> lock(m);
  ++n;
  co_await weavec::yield(); // expected-error {{the coroutine is suspended while 'lock' holds a lock [weavec-safe:lock-held]}}
}
task<void> locks_ok(std::mutex &m, int &n) {
  {
    std::lock_guard<std::mutex> lock(m);
    ++n;
  }
  co_await weavec::yield();
}
