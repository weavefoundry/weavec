// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 §3: what is awaited uses each thing it is given, which must stay while
// it runs: of objects that refer to others, by the part that is given.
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
struct Bus { std::vector<int> events; };
struct Conn { Bus &bus; int fd; std::string in; std::vector<int> &pool; const std::string *name; std::string_view host; };
task<int> read(Conn &c) { co_await weavec::yield(); c.in += "x"; co_return c.fd; }
task<int> peek(const Conn &c) { co_await weavec::yield(); co_return c.fd; }
task<int> one(const int &x) { co_await weavec::yield(); co_return x; }
task<int> str(const std::string &x) { co_await weavec::yield(); co_return static_cast<int>(x.size()); }
task<int> view(std::string_view x) { co_await weavec::yield(); co_return static_cast<int>(x.size()); }
struct Wait { Conn &c; bool await_ready() const { return false; } void await_suspend(std::coroutine_handle<>) {} void await_resume() {} };
struct Wait2 { Conn &c; const int &x; bool await_ready() const { return false; } void await_suspend(std::coroutine_handle<>) {} void await_resume() {} };
task<int> a(Conn &c) { co_return co_await read(c); }
task<int> b(Conn &c) { auto t = read(c); co_return co_await std::move(t); }
task<int> d(const Conn &c) { co_return co_await peek(c); }
task<int> e(Conn &c) { co_return co_await one(c.fd); }
task<int> f(Conn &c) { co_return co_await one(c.pool[0]); } // expected-error {{what is awaited uses 'c.pool[0]', a borrow into what 'c' refers to, which may change before it is done [weavec-safe:stale-borrow]}}
task<int> g(Conn &c) { co_return co_await one(c.bus.events[0]); } // expected-error {{what is awaited uses 'c.bus.events[0]', a borrow into what 'c' refers to, which may change before it is done [weavec-safe:stale-borrow]}}
task<int> h(Conn &c) { co_return co_await str(c.in); }
task<int> i(Conn &c) { co_await Wait{c}; co_return 1; }
task<int> j(Conn &c) { co_await Wait2{c, c.pool[0]}; co_return 1; } // expected-error {{what is awaited uses 'c.pool[0]', a borrow into what 'c' refers to, which may change before it is done [weavec-safe:stale-borrow]}}
task<int> k(Conn &c) { co_await Wait2{c, c.fd}; co_return 1; }
task<int> l(Conn &c) { co_return co_await view(c.in); } // expected-error {{what is awaited uses 'c.in', a borrow into 'c', which may change before it is done [weavec-safe:stale-borrow]}}
task<int> m(Conn &c) { co_return co_await view(c.host); }
task<int> n(Conn &c) { co_return co_await str(*c.name); }
task<int> o(Bus &bus, std::vector<int> &pool) { Conn c{bus, 1, "", pool, nullptr, ""}; int r = co_await read(c); co_return r + co_await peek(c); }
task<int> p(Conn &c) { Bus &b = c.bus; int r = co_await read(c); b.events.push_back(r); co_return r; }
task<int> q(Conn &c) { std::string &in = c.in; std::vector<int> &pool = c.pool; co_await read(c); in.clear(); pool.clear(); co_return 1; }
task<void> all(std::vector<Conn> &cs) { for (std::size_t n = 0; n < cs.size(); ++n) co_await read(cs[n]); } // expected-error {{what is awaited uses 'cs[n]', a borrow into 'cs', which may change before it is done [weavec-safe:stale-borrow]}}
task<void> all2(std::vector<std::shared_ptr<Conn>> cs) { for (auto &c : cs) co_await read(*c); } // expected-error {{'*c' is reached through a 'std::shared_ptr', and 'read' may change what it owns [weavec-safe:owner-path]}}
task<void> all3(std::vector<std::unique_ptr<Conn>> cs) { for (auto &c : cs) co_await read(*c); }
task<void> all4(std::vector<Conn> cs) { for (auto &c : cs) co_await read(c); }
struct Srv {
  Conn &conn; std::vector<Conn> conns; Bus bus; std::shared_ptr<Conn> sh;
  task<int> a() { co_return co_await read(conn); }
  task<int> b() { co_return co_await one(bus.events[0]); } // expected-error {{what is awaited uses 'this->bus.events[0]', a borrow into 'this object', which may change before it is done [weavec-safe:stale-borrow]}}
  task<int> c() { co_return co_await one(conn.pool[0]); } // expected-error {{what is awaited uses 'this->conn.pool[0]', a borrow into what 'conn' refers to, which may change before it is done [weavec-safe:stale-borrow]}}
  task<int> d() { co_return co_await helper(conn) + co_await e(); }
  task<int> e() { auto s = sh; co_return co_await read(*s); } // expected-error {{'*s' is reached through a 'std::shared_ptr', and 'read' may change what it owns [weavec-safe:owner-path]}}
  task<int> helper(Conn &c) { co_await weavec::yield(); co_return c.fd; }
  task<void> loop() { while (co_await a() != 0) { bus.events.push_back(1); co_await e(); } }
};
