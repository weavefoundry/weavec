// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 amendment 8: `race`, `all` and `with_timeout` take whatever waits: a
// receive, an event's `wait`, a scope's `join`. What they return refers to the
// channel, the event or the scope, as what they are given does.
#include <chrono>
#include <memory>
#include <string>
#include <vector>
#include <weavec/task.h>
#include <weavec.h>
using namespace std::chrono_literals;
namespace part0 {
weavec::task<bool> once(weavec::channel<int> &queue, weavec::event &stop) {
  const auto got = co_await weavec::race(queue.receive(), stop.wait());
  co_return got.index() == 0;
}
auto left() {
  weavec::channel<int> queue(1);
  weavec::event stop;
  auto t = weavec::race(queue.receive(), stop.wait());
  return t; // expected-error {{what is returned points into 'queue', which does not outlive the function [weavec-safe:escape]}}
}
weavec::task<> gone() {
  auto queue = std::make_unique<weavec::channel<int>>(1);
  weavec::event stop;
  auto t = weavec::race(queue->receive(), stop.wait());
  queue.reset();
  co_await std::move(t); // expected-error {{'t' points into 'queue', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
weavec::task<int> within(weavec::channel<int> &queue) {
  auto got = co_await weavec::with_timeout(5ms, queue.receive());
  co_return got && *got ? **got : 0;
}
auto late() {
  weavec::channel<int> queue(1);
  return weavec::with_timeout(5ms, queue.receive()); // expected-error {{what is returned points into 'queue', which does not outlive the function [weavec-safe:escape]}}
}
weavec::task<> both(weavec::event &a, weavec::event &b) {
  co_await weavec::all(a.wait(), b.wait(), weavec::sleep_for(1ms));
}
weavec::task<int> twice(weavec::channel<int> &queue) {
  auto next = queue.receive();
  auto t = weavec::with_timeout(5ms, std::move(next));
  auto u = weavec::with_timeout(5ms, std::move(next)); // expected-error {{'next' is used after it was moved [weavec-safe:owner-moved]}}
  co_await std::move(t);
  co_await std::move(u);
  co_return 1;
}
}
namespace part1 {
auto r1() {
  weavec::channel<int> queue(1);
  auto r = queue.receive();
  return r; // expected-error {{what is returned points into 'queue', which does not outlive the function [weavec-safe:escape]}}
}
auto r2() {
  weavec::event stop;
  return stop.wait(); // expected-error {{what is returned points into 'stop', which does not outlive the function [weavec-safe:escape]}}
}
weavec::task<int> next(weavec::channel<int> &queue) { co_return *co_await queue.receive(); }
auto r3() {
  weavec::channel<int> queue(1);
  return weavec::race(next(queue), next(queue)); // expected-error {{what is returned points into 'queue', which does not outlive the function [weavec-safe:escape]}}
}
template <class T> weavec::task<> my(T what) { co_await std::move(what); }
auto r4() {
  weavec::event stop;
  return my(stop.wait()); // expected-error {{what is returned points into 'stop', which does not outlive the function [weavec-safe:escape]}}
}
auto r5() {
  weavec::event stop;
  auto w = stop.wait();
  return my(std::move(w)); // expected-error {{what is returned points into 'stop', which does not outlive the function [weavec-safe:escape]}}
}
weavec::task<> r6() {
  auto stop = std::make_unique<weavec::event>();
  auto w = stop->wait();
  stop.reset();
  co_await std::move(w); // expected-error {{'w' points into 'stop', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
auto r7() {
  weavec::semaphore s(1);
  return my(s.acquire());
}
auto r8() {
  weavec::scope s;
  return my(s.join()); // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
}
namespace part2 {
weavec::task<> put(std::string &to) { co_await weavec::yield(); to += "x"; }
weavec::task<bool> a() {
  std::string v;
  weavec::scope t;
  t.spawn(put(v));
  const auto got = co_await weavec::race(t.join(), weavec::sleep_for(1ms));
  co_return got.index() == 0;
}
weavec::task<bool> b(std::string &v) {
  weavec::scope t;
  t.spawn(put(v));
  const auto got = co_await weavec::race(t.join(), weavec::sleep_for(1ms));
  co_return got.index() == 0;
}
weavec::task<> c(std::string &v) {
  weavec::scope t;
  t.spawn(put(v));
  co_await t.join();
}
weavec::task<> d() {
  std::string v;
  weavec::scope t;
  t.spawn(put(v));
  auto j = weavec::race(t.join(), weavec::sleep_for(1ms));
  v.clear();
  co_await std::move(j);
}
auto e() {
  weavec::scope t;
  return weavec::race(t.join(), weavec::sleep_for(1ms)); // expected-error {{what is returned points into 't', which does not outlive the function [weavec-safe:escape]}}
}
weavec::task<> f() {
  std::vector<std::string> v(3);
  weavec::scope t;
  t.spawn(put(v[0]));
  auto j = weavec::race(t.join(), weavec::sleep_for(1ms));
  v.clear();
  co_await std::move(j); // expected-error {{'j' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
} // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
weavec::task<> g(const weavec::channel<std::string> &to, std::string text) {
  co_await weavec::with_timeout(1ms, to.send(std::move(text)));
}
weavec::task<> h(const weavec::channel<std::string> &to) {
  auto got = co_await weavec::race(to.receive(), to.receive());
  if (auto *s = std::get_if<0>(&got); s != nullptr && *s)
    (*s)->push_back('x');
}
void s1(weavec::scope &WEAVEC_ESCAPES t, std::string &WEAVEC_ESCAPES v) { t.spawn(put(v)); }
weavec::task<> i1() {
  std::string v;
  weavec::scope t;
  s1(t, v);
  (void)co_await weavec::race(t.join(), weavec::sleep_for(1ms));
}
weavec::task<> i2() {
  std::string v = "a";
  const char *p = v.data();
  weavec::scope t;
  s1(t, v);
  (void)co_await weavec::race(t.join(), weavec::sleep_for(1ms));
  (void)*p; // expected-error {{'p' was taken from 'v' before the call to 's1', which may change what 'v' owns [weavec-safe:stale-borrow]}}
}
weavec::task<> i3() {
  weavec::scope t;
  std::string v;
  s1(t, v);
  (void)co_await weavec::race(t.join(), weavec::sleep_for(1ms));
} // expected-error {{'v' is destroyed before 't', whose destructor may use it [weavec-safe:stale-borrow]}}
}
