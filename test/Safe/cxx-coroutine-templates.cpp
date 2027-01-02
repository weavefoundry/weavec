// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 §3: suspensions in templates, lambdas, loops and handlers.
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
#include <map>
#include <optional>
#include <thread>
struct Store { std::vector<std::string> names; std::map<int, std::string> by; };
void sink(std::string_view s);
template <class T> task<int> tsize(const T &x) { co_await weavec::yield(); co_return static_cast<int>(x.size()); }
template <class T> task<int> tbad(T &x) { auto &f = x[0]; co_await weavec::yield(); co_return static_cast<int>(f.size()); } // expected-error {{'f' points into 'x', which may change during the suspension here [weavec-safe:stale-borrow]}}
void inst(std::vector<std::string> v) { run(tsize(v)); run(tbad(v)); }
task<int> gen(Store &s) {
  auto l = [&](auto &x) -> task<int> { co_await weavec::yield(); co_return static_cast<int>(x.size()); };
  co_return co_await l(s.names);
}
struct Pair { task<int> a; task<int> b; };
task<int> pairs(Store &s) {
  std::string x = "a", y = "b";
  Pair p{tsize(x), tsize(y)};
  const int a = co_await std::move(p.a);
  const int b = co_await std::move(p.b);
  co_return a + b;
}
Pair leak() { std::string x = "a"; return Pair{tsize(x), tsize(x)}; } // expected-error {{what is returned points into 'x', which does not outlive the function [weavec-safe:escape]}}
task<int> tryit(Store &s) {
  try { co_await weavec::yield(); s.names.push_back("x"); } catch (const std::exception &e) { sink(e.what()); }
  co_return 1;
}
task<int> tryb(Store &s) {
  std::string_view v = s.names.at(0);
  try { co_await weavec::yield(); } catch (const std::exception &e) { sink(v); } // expected-error {{'v' points into 's', which may change during the suspension here [weavec-safe:stale-borrow]}}
  co_return 1;
}
generator<int> inner(const std::vector<int> &v) { for (int x : v) co_yield x; }
generator<int> outer(const std::vector<int> &v) { for (int x : inner(v)) co_yield x * 2; }
generator<int> outer2() { std::vector<int> v{1, 2}; for (int x : inner(v)) co_yield x; }
int total(const std::vector<int> &v) { int t = 0; for (int x : outer(v)) t += x; return t; }
int bad1(std::vector<int> v) { int t = 0; for (int x : outer(v)) { v.push_back(x); t += x; } return t; } // expected-error {{the loop over 'outer(v)' continues after 'push_back' may have changed 'v' [weavec-safe:stale-borrow]}} // expected-error {{the loop over 'outer(v)' continues after 'push_back' may have changed 'v' [weavec-safe:stale-borrow]}}
generator<int> esc() { std::vector<int> v{1}; return inner(v); } // expected-error {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
void thr(std::vector<std::string> v) { auto t = tsize(v); std::jthread j([t = std::move(t)]() mutable { run(std::move(t)); }); } // expected-error {{'t' is a coroutine ('weavec::task<int>'), which does not say what it keeps, and is handed to a thread [weavec-safe:thread-send]}}
struct Srv {
  std::vector<std::string> log; int n = 0;
  task<int> one(std::string s) { log.push_back(s); co_await weavec::yield(); ++n; co_return n; }
  task<int> two() { const auto a = co_await one("x"); co_return a + co_await one("y"); }
  task<int> three() { auto &l = log.at(0); co_await one("y"); co_return static_cast<int>(l.size()); } // expected-error {{'l' points into 'log', which 'one' may have changed [weavec-safe:stale-borrow]}}
  task<int> four() { auto t = one("a"); auto u = one("b"); co_return co_await std::move(t) + co_await std::move(u); }
  task<int> five() { for (auto &l : log) co_await one(l); co_return 1; } // expected-error {{the loop over 'this->log' continues after 'one' may have changed 'log' [weavec-safe:stale-borrow]}}
  task<int> six() { for (std::size_t i = 0; i < log.size(); ++i) co_await one(log[i]); co_return 1; }
};
int main1() { Srv s; return run(s.two()); }
task<int> mk() { Srv s; return s.two(); } // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
task<int> cond(Store &s, bool b) {
  std::string v;
  if (b) v = s.names.at(0);
  else { co_await weavec::yield(); }
  const std::string &r = b ? v : s.names.at(1);
  co_await weavec::yield();
  co_return static_cast<int>(r.size()); // expected-error {{'r' points into 's', which may change during the suspension here [weavec-safe:stale-borrow]}}
}
task<int> looped(Store &s) {
  while (true) {
    std::string_view v = s.names.at(0);
    if (v.empty()) break;
    sink(v);
    co_await weavec::yield();
  }
  co_return 1;
}
task<int> loopb(Store &s) {
  std::string_view v = s.names.at(0);
  while (true) {
    sink(v); // expected-error {{'v' points into 's', which may change during the suspension here [weavec-safe:stale-borrow]}}
    co_await weavec::yield();
  }
}
