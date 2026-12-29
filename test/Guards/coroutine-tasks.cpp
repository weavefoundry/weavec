// RFC 0073 §8: what <weavec/generator.h> and <weavec/task.h> promise, in every
// kind of build: values, exceptions, scopes, what a scope ends, timeouts,
// channels, files, and more awaits than a stack would hold.
// RUN: %weavec_cxx -std=c++20 -g -O0 %s -o %t.o0 && %t.o0
// RUN: %weavec_cxx -std=c++20 -g -O2 %s -o %t.o2 && %t.o2
// RUN: %weavec_cxx -std=c++20 -g -O0 -fweavec-safe %s -o %t.s0 && %t.s0
// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe %s -o %t.s2 && %t.s2
// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.f2 && %t.f2
// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe -fweavec-checks=verify %s -o %t.v2 && %t.v2
#include <atomic>
#include <cstdio>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unistd.h>
#include <vector>
#include <weavec/generator.h>
#include <weavec/task.h>
using namespace std::chrono_literals;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %d: %s\n", __LINE__, #x); ++failed; } } while (0)
std::atomic<int> failed = 0;
weavec::generator<int> evens(const std::vector<int> &of) { for (int n : of) if (n % 2 == 0) co_yield n; }
weavec::generator<std::string> words() { co_yield "a"; std::string s(100, 'x'); co_yield s; co_yield s + "y"; }
weavec::generator<int> throws() { co_yield 1; throw std::runtime_error("g"); }
weavec::task<std::string> fetch(std::string name) { co_await weavec::sleep_for(5ms); co_return "<" + name + ">"; }
weavec::task<int> total(const std::vector<std::string> &names) {
  std::vector<weavec::task<std::string>> each;
  for (const std::string &name : names) each.push_back(fetch(name));
  int size = 0;
  for (const std::string &page : co_await weavec::all(std::move(each))) size += static_cast<int>(page.size());
  co_return size;
}
weavec::task<void> produce(const weavec::channel<int> &to, int n) { for (int i = 0; i != n; ++i) co_await to.send(i); to.close(); }
weavec::task<int> sum(const weavec::channel<int> &from) { int t = 0; while (const std::optional<int> n = co_await from.receive()) t += *n; co_return t; }
weavec::task<int> piped(std::size_t room, int n) {
  weavec::channel<int> ch(room);
  weavec::scope s;
  s.spawn(produce(ch, n));
  co_return co_await sum(ch);
}
weavec::task<int> bad() { co_await weavec::yield(); throw std::runtime_error("x"); }
weavec::task<int> catches() { try { co_return co_await bad(); } catch (const std::runtime_error &e) { co_return e.what()[0]; } }
weavec::task<int> deep(int n) { if (n == 0) co_return 0; co_return 1 + co_await deep(n - 1); }
weavec::task<int> one() { co_return 1; }
weavec::task<int> many(int n) { int t = 0; for (int i = 0; i < n; ++i) t += co_await one(); co_return t; }
struct Log { std::vector<std::string> lines; };
struct Loud { Log &l; std::string n; Loud(Log &l, std::string n) : l(l), n(std::move(n)) {} ~Loud() { l.lines.push_back(n); } };
weavec::task<void> never(Log &l, std::string n) { const Loud x(l, n); co_await weavec::sleep_for(1h); }
weavec::task<void> cancel(Log &l) { weavec::scope s; s.spawn(never(l, "a")); s.spawn(never(l, "b")); co_await weavec::yield(); co_await weavec::yield(); CHECK(s.running() == 2); }
weavec::task<int> slow() { co_await weavec::sleep_for(1h); co_return 3; }
weavec::task<int> timeouts() {
  const std::optional<int> a = co_await weavec::with_timeout(5ms, slow());
  const std::optional<int> b = co_await weavec::with_timeout(1h, one());
  const bool c = co_await weavec::with_timeout(5ms, []() -> weavec::task<void> { co_await weavec::sleep_for(1h); }());
  co_return (a ? 100 : 0) + b.value_or(0) + (c ? 10 : 0);
}
weavec::task<int> joins() {
  weavec::scope s; s.spawn([]() -> weavec::task<void> { co_await weavec::sleep_for(1h); }());
  s.spawn([]() -> weavec::task<void> { co_await weavec::yield(); throw std::runtime_error("j"); }());
  try { co_await s.join(); } catch (const std::runtime_error &e) { co_return s.running() == 0 ? e.what()[0] : 0; }
  co_return 0;
}
weavec::task<int> pipes() {
  int fd[2]; if (pipe(fd) != 0) co_return -1;
  weavec::scope s;
  s.spawn([](int to) -> weavec::task<void> { co_await weavec::sleep_for(3ms); co_await weavec::writable(to); const char c = 'q'; (void)!write(to, &c, 1); }(fd[1]));
  co_await weavec::readable(fd[0]);
  char c = 0; (void)!read(fd[0], &c, 1); close(fd[0]); close(fd[1]);
  co_return c;
}
weavec::task<int> tuple() { auto [a, b, c] = co_await weavec::all(one(), fetch("z"), []() -> weavec::task<void> { co_return; }()); (void)c; co_return a + static_cast<int>(b.size()); }
weavec::task<void> bg(std::shared_ptr<int> n) { for (;;) { ++*n; co_await weavec::sleep_for(1ms); } }
weavec::task<int> spawns() { auto n = std::make_shared<int>(0); weavec::spawn(bg(n)); while (*n <= 2) co_await weavec::sleep_for(1ms); co_return 1; }
weavec::task<int> spawnThrows() { weavec::spawn([]() -> weavec::task<void> { co_await weavec::yield(); throw std::runtime_error("s"); }()); co_await weavec::sleep_for(1h); co_return 1; }
int main() {
  int t = 0; const std::vector<int> four{1, 2, 3, 4}; for (int n : evens(four)) t += n; CHECK(t == 6);
  std::string w; for (const std::string &s : words()) w += s; CHECK(w.size() == 202);
  try { for (int n : throws()) t += n; CHECK(false); } catch (const std::runtime_error &e) { CHECK(t == 7); }
  CHECK(weavec::run(total({"a", "bc"})) == 7);
  for (std::size_t room : {0, 1, 5}) CHECK(weavec::run(piped(room, 100)) == 4950);
  CHECK(weavec::run(catches()) == 'x');
  CHECK(weavec::run(deep(1000)) == 1000);
  CHECK(weavec::run(many(200000)) == 200000);
  Log l; weavec::run(cancel(l)); CHECK(l.lines == (std::vector<std::string>{"b", "a"}));
  CHECK(weavec::run(timeouts()) == 1);
  CHECK(weavec::run(joins()) == 'j');
  CHECK(weavec::run(pipes()) == 'q');
  CHECK(weavec::run(tuple()) == 4);
  CHECK(weavec::run(spawns()) == 1);
  try { weavec::run(spawnThrows()); CHECK(false); } catch (const std::runtime_error &e) { CHECK(e.what()[0] == 's'); }
  try { weavec::run(bad()); CHECK(false); } catch (const std::runtime_error &e) {}
  return failed;
}
