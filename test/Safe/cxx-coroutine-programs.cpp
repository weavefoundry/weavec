// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073: a server, a pool and a parser over <weavec/task.h>, as they are
// written first, and as the rules want them.
#include <weavec.h>
#include <weavec/task.h>
#include <weavec/generator.h>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <span>
using namespace std::chrono_literals;
using weavec::task;
void sink(std::string_view s);
struct Room { std::map<std::string, std::shared_ptr<weavec::channel<std::string>>> members; std::vector<std::string> log; };
class Server {
public:
  task<void> session(std::string name) {
    auto mine = std::make_shared<weavec::channel<std::string>>(8);
    room.members.insert_or_assign(name, mine);
    while (std::optional<std::string> line = co_await mine->receive()) {
      room.log.push_back(name + ": " + *line);
      for (const auto &[who, to] : room.members) // expected-error {{the loop over 'this->room.members' continues after the suspension here, during which 'this object' may change [weavec-safe:stale-borrow]}}
        if (who != name) co_await to->send(*line); // expected-error {{what is awaited uses 'to', a borrow into 'room', which may change before it is done [weavec-safe:stale-borrow]}}
    }
    room.members.erase(name);
  }
  task<void> session2(std::string name) {
    auto mine = std::make_shared<weavec::channel<std::string>>(8);
    room.members.insert_or_assign(name, mine);
    while (std::optional<std::string> line = co_await mine->receive()) {
      std::vector<std::shared_ptr<weavec::channel<std::string>>> others;
      for (const auto &[who, to] : room.members)
        if (who != name) others.push_back(to);
      for (const auto &to : others) co_await to->send(*line);
    }
    room.members.erase(name);
  }
  task<void> serve(std::vector<std::string> names) {
    weavec::scope all;
    for (std::string &name : names) all.spawn(session2(std::move(name)));
    co_await all.join();
  }
  task<void> serveBad(std::vector<std::string> names) {
    for (std::string &name : names) weavec::spawn(session2(std::move(name))); // expected-error {{a coroutine that uses this object is stored in what 'spawn' keeps, which may outlive it [weavec-safe:escape]}}
    co_await weavec::yield();
  }
private:
  Room room;
};
task<std::string> get(std::string_view url) { co_await weavec::sleep_for(1ms); co_return std::string(url); }
task<std::string> ok1() { co_return co_await get("a"); }
task<std::string> ok2() { const std::string u = "x"; co_return co_await get(u); }
task<std::string> bad1() { return get(std::string("x")); } // expected-error {{what is returned points into a temporary 'std::string', which does not outlive the function [weavec-safe:escape]}}
task<std::string> bad2(std::string u) { return get(u); } // expected-error {{what is returned points into 'u', which does not outlive the function [weavec-safe:escape]}}
task<std::string> ok3(std::string u) { co_return co_await get(u); }
task<int> ok4(const std::vector<std::string> &urls) {
  std::vector<task<std::string>> t;
  for (const std::string &u : urls) t.push_back(get(u));
  int n = 0;
  for (const std::string &s : co_await weavec::all(std::move(t))) n += static_cast<int>(s.size()); // expected-error {{what is awaited uses 'std::move(t)', a borrow into 'urls', which may change before it is done [weavec-safe:stale-borrow]}}
  co_return n;
}
task<int> bad3(std::vector<std::string> urls) {
  std::vector<task<std::string>> t;
  for (const std::string &u : urls) t.push_back(get(u));
  urls.clear();
  int n = 0;
  for (const std::string &s : co_await weavec::all(std::move(t))) n += static_cast<int>(s.size()); // expected-error {{'t' points into 'urls', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  co_return n;
}
task<void> incr(int &n) { co_await weavec::yield(); ++n; }
task<int> ok5() { int n = 0; { weavec::scope s; s.spawn(incr(n)); s.spawn(incr(n)); co_await s.join(); } co_return n; }
task<int> bad4() { weavec::scope s; int n = 0; s.spawn(incr(n)); co_await s.join(); co_return n; } // expected-error {{'n' is destroyed before 's', whose destructor may use it [weavec-safe:stale-borrow]}}
task<int> bad5() { int n = 0; weavec::spawn(incr(n)); co_await weavec::yield(); co_return n; } // expected-error {{a coroutine that uses what 'n' points to is stored in what 'spawn' keeps, which may outlive it [weavec-safe:escape]}}
task<int> ok6() { const auto r = co_await weavec::with_timeout(5ms, get("x")); co_return r ? 1 : 0; }
struct Conn { int fd; std::string in; task<std::size_t> fill() { co_await weavec::readable(fd); in += "data"; co_return in.size(); } task<std::string> line() { while (in.find('\n') == std::string::npos) co_await fill(); std::string l = in.substr(0, in.find('\n')); in.erase(0, l.size() + 1); co_return l; } };
task<void> handle(Conn c) { for (;;) { const std::string l = co_await c.line(); if (l == "quit") co_return; sink(l); } }
task<void> accept_loop(int fd) { weavec::scope conns; for (;;) { co_await weavec::readable(fd); conns.spawn(handle(Conn{fd, {}})); } }
task<void> handleRef(Conn &c) { co_await c.line(); }
task<void> accept_bad(int fd) { weavec::scope conns; for (;;) { co_await weavec::readable(fd); Conn c{fd, {}}; conns.spawn(handleRef(c)); } } // expected-error {{'conns' points into 'c', whose lifetime has ended [weavec-safe:stale-borrow]}}
task<void> worker(std::shared_ptr<weavec::channel<int>> jobs, std::shared_ptr<weavec::channel<int>> out) { while (const auto j = co_await jobs->receive()) co_await out->send(*j * 2); }
task<int> pool(int n) {
  auto jobs = std::make_shared<weavec::channel<int>>(4); auto out = std::make_shared<weavec::channel<int>>(4);
  weavec::scope s;
  for (int i = 0; i < 3; ++i) s.spawn(worker(jobs, out));
  s.spawn([](std::shared_ptr<weavec::channel<int>> to, int k) -> task<void> { for (int i = 0; i < k; ++i) co_await to->send(i); to->close(); }(jobs, n));
  int t = 0; for (int i = 0; i < n; ++i) t += (co_await out->receive()).value_or(0);
  co_return t;
}
task<int> lam(int n) { auto f = [n]() -> task<int> { co_await weavec::yield(); co_return n; }; co_return co_await f(); }
task<int> lamBad(int n) { auto t = [n]() -> task<int> { co_await weavec::yield(); co_return n; }(); co_return co_await std::move(t); } // expected-error {{'t' points into a temporary lambda, which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
weavec::generator<std::string> lines(std::string_view text) { while (!text.empty()) { const auto at = text.find('\n'); co_yield std::string(text.substr(0, at)); text.remove_prefix(at == std::string_view::npos ? text.size() : at + 1); } }
weavec::generator<std::string_view> views(std::string_view text) { while (!text.empty()) { const auto at = text.find('\n'); co_yield text.substr(0, at); text.remove_prefix(at == std::string_view::npos ? text.size() : at + 1); } }
int count(const std::string &s) { int n = 0; for (const std::string &l : lines(s)) n += static_cast<int>(l.size()); for (std::string_view l : views(s)) n += static_cast<int>(l.size()); return n; }
std::vector<std::string_view> collect(const std::string &s) { std::vector<std::string_view> v; for (std::string_view l : views(s)) v.push_back(l); return v; }
int main() { return weavec::run(ok4({"a", "b"})) + weavec::run(ok5()); }
task<int> ok7(std::span<const std::string> urls) { int n = 0; for (const std::string &u : urls) n += static_cast<int>((co_await get(u)).size()); co_return n; }
task<int> ok8(std::vector<std::string> urls) { int n = 0; for (const std::string &u : urls) n += static_cast<int>((co_await get(u)).size()); co_return n; }
task<int> bad8(const std::vector<std::string> &urls) { int n = 0; for (const std::string &u : urls) { co_await weavec::yield(); n += static_cast<int>(u.size()); } co_return n; } // expected-error {{the loop over 'urls' continues after the suspension here, during which 'urls' may change [weavec-safe:stale-borrow]}} // expected-error {{'u' points into 'urls', which may change during the suspension here [weavec-safe:stale-borrow]}}
class Hub { public: void go() { all.spawn(tick()); } task<void> tick() { co_await weavec::yield(); ++n; } private: int n = 0; weavec::scope all; };
task<int> bad9() { std::vector<task<void>> t; int n = 0; t.push_back(incr(n)); co_return 1; } // expected-error {{'n' is destroyed before 't', whose destructor may use it [weavec-safe:stale-borrow]}}
class Hub2 { public: void go() { all.push_back(tick()); } task<void> tick() { co_await weavec::yield(); ++n; } private: int n = 0; std::vector<task<void>> all; }; // expected-error {{'this->all' would hold a reference to the object it is a part of [weavec-safe:escape]}}
task<int> ok9(std::span<const std::string> urls) { std::string s = urls[0]; for (const auto &u : urls) { co_await weavec::yield(); s += u; } co_return static_cast<int>(s.size()); }
task<int> ok10() { std::vector<std::string> v{"a"}; co_return co_await ok9(v); }
task<int> bad10() { std::vector<std::string> v{"a"}; auto t = ok9(v); v[0].clear(); co_return co_await std::move(t); } // expected-error {{'t' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
task<void> mut(std::string &s) { co_await weavec::yield(); s.clear(); }
task<int> bad11() { std::vector<std::string> v{"a"}; weavec::scope s; s.spawn(mut(v[0])); co_return co_await ok9(v); } // expected-error {{what is awaited uses 'v', a borrow into 'v', which may change before it is done [weavec-safe:stale-borrow]}}
struct Own { std::vector<std::string> v; task<int> bad() { co_return co_await ok9(v); } }; // expected-error {{what is awaited uses 'this->v', a borrow into 'this object', which may change before it is done [weavec-safe:stale-borrow]}}
task<int> bad12(const std::vector<std::string> &v) { co_return co_await ok9(v); } // expected-error {{what is awaited uses 'v', a borrow into 'v', which may change before it is done [weavec-safe:stale-borrow]}}
