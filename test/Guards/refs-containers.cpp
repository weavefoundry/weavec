// RFC 0058 amendment 28: a container's own code marks no block of its own:
// an iterator that it steps and puts back where it was, what it stores in a
// `try` block, the address of a member that one of its functions returns, and
// an iterator that a function only compares. The blocks go back to their
// pools. (Not with libc++ before LLVM 20, amendment 21.)
// UNSUPPORTED: libcxx-before-20
// RUN: %weavec_cxx -std=c++20 -O2 -g -fweavec-safe %s -o %t
// RUN: env WEAVEC_RT_STATS=1 %t 2>&1 | FileCheck %s
// CHECK: deque 4950
// CHECK: queue 9900
// CHECK: stack 100
// CHECK: shared 4950
// CHECK: set 0 99
// CHECK: find 4950
// CHECK: weavec: runtime: {{[1-9][0-9]*}} releases to a pool
// CHECK: weavec: runtime: 0 typed releases referenced (to the quarantine)
// CHECK-NOT: referenced releases of
#include <cstdio>
#include <deque>
#include <memory>
#include <queue>
#include <set>
#include <stack>
#include <string>
#include <unordered_map>
#include <vector>

__attribute__((noinline)) long deque() {
  long sum = 0;
  std::deque<std::string> all;
  for (int i = 0; i < 100; ++i)
    all.push_back(std::to_string(i));
  while (!all.empty()) {
    sum += std::stol(all.front());
    all.pop_front();
  }
  return sum;
}

__attribute__((noinline)) long queue() {
  long sum = 0;
  for (int i = 0; i < 100; ++i) {
    std::queue<int> each;
    each.push(i);
    each.push(i);
    while (!each.empty()) {
      sum += each.front();
      each.pop();
    }
  }
  return sum;
}

__attribute__((noinline)) long stack() {
  long sum = 0;
  for (int i = 0; i < 100; ++i) {
    std::stack<std::string> each;
    each.push("a");
    while (!each.empty()) {
      sum += static_cast<long>(each.top().size());
      each.pop();
    }
  }
  return sum;
}

__attribute__((noinline)) long shared() {
  long sum = 0;
  std::vector<std::shared_ptr<int>> all;
  for (int i = 0; i < 100; ++i)
    all.push_back(std::make_shared<int>(i));
  const auto copies = all;
  all.clear();
  for (const auto &each : copies)
    sum += *each;
  return sum;
}

__attribute__((noinline)) std::set<int> numbers(int count) {
  std::set<int> made;
  for (int i = 0; i < count; ++i)
    made.insert(i);
  const std::set<int> copy(made);
  return copy;
}

__attribute__((noinline)) long find(std::unordered_map<int, int> &map) {
  long sum = 0;
  for (int i = 0; i < 200; ++i)
    if (auto found = map.find(i); found != map.end())
      sum += found->second;
  map.clear();
  return sum;
}

int main() {
  std::printf("deque %ld\n", deque());
  std::printf("queue %ld\n", queue());
  std::printf("stack %ld\n", stack());
  std::printf("shared %ld\n", shared());
  const std::set<int> all = numbers(100);
  if (!all.empty())
    std::printf("set %d %d\n", *all.begin(), *all.rbegin());
  std::unordered_map<int, int> map;
  for (int i = 0; i < 100; ++i)
    map.emplace(i, i);
  std::printf("find %ld\n", find(map));
  std::fflush(stdout);
}
