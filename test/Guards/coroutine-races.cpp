// RFC 0073 amendment 8: `race`, `event`, `semaphore`, the parts of a channel
// that do not wait, and a receiver that is ended after it was given a value.
// RUN: %weavec_cxx -std=c++20 -O2 %s -o %t.o2 && %t.o2 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -g -O0 -fweavec-safe %s -o %t.s0 && %t.s0 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe %s -o %t.s2 && %t.s2 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe -fweavec-checks=verify %s -o %t.v2 && %t.v2 | FileCheck %s
// CHECK: 111
// CHECK-NEXT: 1 text
// CHECK-NEXT: 4 4
// CHECK-NEXT: sent 1
// CHECK-NEXT: race 1 left 1
// CHECK-NEXT: 7
// CHECK-NEXT: 110
// CHECK-NEXT: most 2 left 2
// CHECK-NEXT: 110
#include <algorithm>
#include <iostream>
#include <string>

#include <weavec/task.h>
weavec::task<int> after(int ms, int n) {
  co_await weavec::sleep_for(std::chrono::milliseconds(ms));
  co_return n;
}
weavec::task<std::string> text(int ms) {
  co_await weavec::sleep_for(std::chrono::milliseconds(ms));
  co_return "text";
}
weavec::task<void> told(const weavec::event &stop) {
  co_await stop.wait();
}
weavec::task<int> next(const weavec::channel<int> &from) {
  const auto n = co_await from.receive();
  co_return n.value_or(-1);
}
weavec::task<void> say(const weavec::channel<int> &to,
                       const weavec::event &stop) {
  co_await weavec::yield();
  stop.set();
  std::cout << "sent " << co_await to.send(7) << "\n";
}
weavec::task<void> work(const weavec::semaphore &limit, int &most, int &now) {
  const weavec::semaphore::permit one = co_await limit.acquire();
  most = std::max(most, ++now);
  co_await weavec::yield();
  --now;
}
weavec::task<void> take(const weavec::channel<int> &from, int &received) {
  while (co_await from.receive())
    ++received;
}
// A receiver that ends after it was woken gives the value to another.
weavec::task<bool> none_lost() {
  const weavec::channel<int> queue(4);
  int sent = 0, received = 0;
  {
    weavec::scope tasks;
    tasks.spawn(take(queue, received));
    co_await weavec::sleep_for(std::chrono::milliseconds(1));
    if (co_await queue.send(1))
      ++sent;
  }
  (void)co_await weavec::with_timeout(std::chrono::milliseconds(5),
                                      take(queue, received));
  co_return sent == 1 && received == 1;
}
weavec::task<void> waits(const weavec::event &one, int &times) {
  for (int i = 0; i < 2; ++i) {
    co_await one.wait();
    ++times;
  }
}
// `notify` wakes who waits, and `set` who comes later too.
weavec::task<bool> events() {
  const weavec::event one;
  int times = 0;
  weavec::scope beside;
  beside.spawn(waits(one, times));
  co_await weavec::yield();
  one.notify();
  co_await weavec::yield();
  co_await weavec::yield();
  if (times != 1 || one.is_set())
    co_return false;
  one.set();
  co_await beside.join();
  one.reset();
  co_return times == 2 && !one.is_set();
}
weavec::task<bool> full() {
  const weavec::channel<int> queue(1);
  bool good = queue.try_send(1) && !queue.try_send(2);
  good = good && queue.try_receive() == 1;
  queue.close();
  co_return good && !queue.try_send(3) && !queue.try_receive();
}
weavec::task<int> all() {
  std::cout << co_await none_lost() << co_await events() << co_await full()
            << "\n";
  const auto won = co_await weavec::race(after(200, 1), text(5));
  std::cout << won.index() << " " << std::get<1>(won) << "\n";
  std::vector<weavec::task<int>> many;
  for (int i = 0; i < 5; ++i)
    many.push_back(after(100 - 20 * i, i));
  const auto [which, gave] = co_await weavec::race(std::move(many));
  std::cout << which << " " << gave << "\n";
  weavec::channel<int> queue(4);
  weavec::event stop;
  const weavec::semaphore limit(2);
  int most = 0, now = 0;
  weavec::scope beside;
  beside.spawn(say(queue, stop));
  const auto got = co_await weavec::race(next(queue), told(stop));
  std::cout << "race " << got.index() << " left " << queue.size() << "\n";
  const auto n = co_await queue.receive();
  std::cout << *n << "\n";
  std::cout << queue.try_send(1) << queue.try_receive().value()
            << queue.try_receive().has_value() << "\n";
  for (int i = 0; i < 6; ++i)
    beside.spawn(work(limit, most, now));
  co_await beside.join();
  std::cout << "most " << most << " left " << limit.available() << "\n";
  {
    auto p = limit.try_acquire();
    auto q = limit.try_acquire();
    auto r = limit.try_acquire();
    std::cout << p.has_value() << q.has_value() << r.has_value() << "\n";
  }
  co_return static_cast<int>(limit.available());
}
int main() {
  return weavec::run(all()) == 2 ? 0 : 1;
}
