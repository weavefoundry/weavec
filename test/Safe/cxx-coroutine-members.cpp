// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073: coroutines that are member functions or lambdas use their object, or
// their closure, for as long as they run.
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
  task<int> size() { co_await weavec::yield(); co_return static_cast<int>(names.size()); }
  task<int> first() {
    const std::string &n = names.front();
    co_await weavec::yield();
    co_return static_cast<int>(n.size()); // expected-error {{'n' points into 'this object', which may change during the suspension here [weavec-safe:stale-borrow]}}
  }
  task<void> add(std::string n) { names.push_back(std::move(n)); co_return; }
  task<int> both() { co_await add("x"); const int n = co_await size(); co_return n; }
};
task<int> len(const std::string &s) { co_return static_cast<int>(s.size()); }
task<int> vlen(std::string_view s) { co_return static_cast<int>(s.size()); }
task<int> number(int n) { co_return n; }

int run_local() { std::string s = "abc"; return run(len(s)); }
int run_task() { std::string s = "abc"; task<int> t = len(s); return run(std::move(t)); }
task<int> make_dangling() { std::string s = "abc"; return len(s); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
task<int> make_temp() { return len("abc"); } // expected-error {{what is returned points into a temporary 'std::string', which does not outlive the function [weavec-safe:escape]}}
task<int> make_view() { return vlen("abc"); }
task<int> make_view_of(const std::string &s) { return vlen(s); }
task<int> make_of(const std::string &s) { return len(s); }
int temp_ok() { return run(len(std::string("abc") + "d")); }
int temp_bad() {
  task<int> t = len(std::string("abc") + "d");
  return run(std::move(t)); // expected-error {{'t' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
int scope_bad() {
  std::optional<task<int>> t;
  {
    std::string s = "abc";
    t.emplace(len(s));
  }
  return run(std::move(*t)); // expected-error {{'t' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int changed_bad() {
  std::vector<std::string> v{"a"};
  task<int> t = len(v[0]);
  v.push_back("b");
  return run(std::move(t)); // expected-error {{'t' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int changed_ok() {
  std::vector<std::string> v{"a"};
  task<int> t = len(v[0]);
  const int n = run(std::move(t));
  v.push_back("b");
  return n;
}
task<int> await_local() {
  std::string s = "abc";
  const int a = co_await len(s);
  s += "d";
  const int b = co_await len(s);
  co_return a + b;
}
task<int> await_named() {
  std::string s = "abc";
  auto t = len(s);
  const int a = co_await std::move(t);
  s += "d";
  co_return a + static_cast<int>(s.size());
}
task<int> await_two() {
  std::string s = "abc";
  auto t = len(s);
  auto u = len(s);
  const int a = co_await std::move(t);
  const int b = co_await std::move(u);
  co_return a + b;
}
task<int> await_element(Store &s) {
  co_return co_await len(s.names.front()); // expected-error {{what is awaited uses 's.names.front()', a borrow into 's', which may change before it is done [weavec-safe:stale-borrow]}}
}
task<int> await_element_copy(Store &s) {
  const std::string n = s.names.front();
  co_return co_await len(n);
}
task<int> await_whole(Store &s) { co_return co_await s.size(); }
int methods() { Store s; return run(s.both()); }
int method_dead() {
  std::optional<task<int>> t;
  { Store s; t.emplace(s.size()); }
  return run(std::move(*t)); // expected-error {{'t' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int numbers() { std::vector<task<int>> v; for (int i = 0; i < 3; ++i) v.push_back(number(i)); int n = 0; for (auto &t : v) n += run(std::move(t)); return n; }
int in_vector_bad() {
  std::vector<task<int>> v;
  { std::string s = "x"; v.push_back(len(s)); }
  int n = 0;
  for (auto &t : v) n += run(std::move(t)); // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{'t' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return n;
}
struct Holder { task<int> t; };
Holder hold(const std::string &s) { return Holder{len(s)}; }
Holder hold_bad() { std::string s; return Holder{len(s)}; } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
struct Keeps {
  std::vector<task<int>> pending;
  std::string name;
  void add(task<int> WEAVEC_ESCAPES t) { pending.push_back(std::move(t)); }
  void own() { pending.push_back(len(name)); } // expected-error {{'this->pending' would point into 'name', a part of the same object [weavec-safe:escape]}}
};
