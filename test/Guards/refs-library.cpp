// RFC 0058 amendment 15 (G4's findings): a pointer the program stores
// inside a library algorithm (a lambda std::for_each calls, the result of
// the program's function std::transform stores), and an owner's pointer a
// view's constructor copies (std::span over a std::vector's buffer), are
// not moved by the library: each marks its block. The fast build reads the
// dead objects, zeroed, never the new ones.
// UNSUPPORTED: libcxx-before-20
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
#include <weavec.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <memory>
#include <span>
#include <vector>

struct Job {
  long id = 0;
  long cost = 0;
};

__attribute__((noinline)) static Job *pick(std::unique_ptr<Job> &owner) { return owner.get(); }

class Scheduler {
public:
  void build() {
    for (long i = 0; i < 4; ++i) {
      owned.push_back(std::make_unique<Job>());
      owned.back()->id = i;
      owned.back()->cost = 1;
    }
    std::for_each(owned.begin(), owned.end(), [&](std::unique_ptr<Job> &held) {
      if (held->id == 0)
        first = held.get();
    });
    std::transform(owned.begin(), owned.end(), queue.begin(), pick);
  }
  void cancelAll() { owned.clear(); }
  void make(long cost) {
    owned.push_back(std::make_unique<Job>());
    owned.back()->id = 100;
    owned.back()->cost = cost;
  }
  __attribute__((noinline)) long seen() const {
    long sum = first->cost;
    for (const Job *job : queue)
      sum += job->cost;
    return sum;
  }

private:
  std::vector<std::unique_ptr<Job>> owned;
  std::array<Job *, 4> queue{};
  Job *first = nullptr;
};

struct Prices {
  std::vector<long> values;
};
struct Report {
  std::vector<std::span<long>> seen;
};

// (The rules reject a use of what 'main' lets it keep.)
WEAVEC_GUARDED static Report Kept;
__attribute__((noinline)) WEAVEC_GUARDED void
watch(Prices &WEAVEC_ESCAPES prices) {
  Kept.seen.push_back(std::span<long>(prices.values));
}

__attribute__((noinline)) long at(int i) { return Kept.seen[0][i]; }

int main() {
  auto scheduler = std::make_unique<Scheduler>();
  scheduler->build();
  scheduler->cancelAll();
  for (long i = 0; i < 4; ++i)
    scheduler->make(1000);
  // CHECK: jobs 0
  std::printf("jobs %ld\n", scheduler->seen());

  auto prices = std::make_unique<Prices>();
  prices->values = {1, 2, 3, 4};
  watch(*prices);
  prices->values.push_back(5); // grows: the old buffer is released
  auto other = std::make_unique<Prices>();
  other->values = {7777, 8888, 9999, 1111};
  // CHECK-NEXT: span 0 0, other 7777
  std::printf("span %ld %ld, other %ld\n", at(0), at(3),
              other->values[0]);
  return 0;
}
