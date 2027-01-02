// RFC 0073 amendment 8: `race`, `all` and `with_timeout` over what waits and is
// no task: a receive, an event, a timer, a permit, a scope.
// RUN: %weavec_cxx -std=c++20 -O2 %s -o %t.o2 && %t.o2 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -g -O0 -fweavec-safe %s -o %t.s0 && %t.s0 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe %s -o %t.s2 && %t.s2 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe -fweavec-checks=verify %s -o %t.v2 && %t.v2 | FileCheck %s
// CHECK: 0
// CHECK-NEXT: 0
// CHECK-NEXT: 34
// CHECK-NEXT: 1
// CHECK-NEXT: 010
// CHECK-NEXT: 0
#include <iostream>

#include <weavec/task.h>
using namespace std::chrono_literals;
weavec::task<int> serve(const weavec::channel<int> &work,
                        const weavec::event &stop) {
  int done = 0;
  while (true) {
    auto next = co_await weavec::race(work.receive(), stop.wait());
    const std::optional<int> *job = std::get_if<0>(&next);
    if (job == nullptr || !*job)
      co_return done;
    done += **job;
  }
}
weavec::task<int> all() {
  const weavec::channel<int> work(4);
  const weavec::event stop;
  weavec::scope beside;
  std::cout << (co_await weavec::with_timeout(1ms, work.receive())).has_value()
            << "\n";
  std::cout << co_await weavec::with_timeout(1ms, stop.wait()) << "\n";
  co_await work.send(3);
  co_await work.send(4);
  const auto [a, b, c] = co_await weavec::all(
      work.receive(), weavec::sleep_for(1ms), work.receive());
  std::cout << *a << *c << "\n";
  co_await work.send(5);
  auto run = serve(work, stop);
  const auto got =
      co_await weavec::race(std::move(run), weavec::sleep_for(20ms));
  std::cout << got.index() << "\n";
  weavec::semaphore one(1);
  {
    const auto held = co_await one.acquire();
    std::cout
        << (co_await weavec::with_timeout(1ms, one.acquire())).has_value();
  }
  std::cout << (co_await weavec::with_timeout(1ms, one.acquire())).has_value()
            << one.available() << "\n";
  const auto r = co_await weavec::race(beside.join(), stop.wait());
  std::cout << r.index() << "\n";
  co_return 0;
}
int main() {
  return weavec::run(all());
}
