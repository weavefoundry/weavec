// RFC 0058: references kept in a std::vector<T *> member, their objects
// owned by a std::vector<std::unique_ptr<T>> member. Erasing the owners
// releases the objects, which wait for a sweep: the stale elements read
// their dead objects, zeroed.
// CLEAN
// FLAGS: -std=c++20 -O2 -fweavec-safe
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

struct Job {
  long id = 0;
  long cost = 0;
};

class Scheduler {
public:
  void add(long id, long cost) {
    owned.push_back(std::make_unique<Job>());
    owned.back()->id = id;
    owned.back()->cost = cost;
    queue.push_back(owned.back().get());
  }
  void cancelAll() { owned.clear(); }
  void make(long cost) {
    owned.push_back(std::make_unique<Job>());
    owned.back()->cost = cost;
  }
  __attribute__((noinline)) long total() const {
    long sum = 0;
    for (const Job *job : queue)
      sum += job->cost;
    return sum;
  }

private:
  std::vector<std::unique_ptr<Job>> owned;
  std::vector<Job *> queue;
};

int main() {
  Scheduler scheduler;
  for (long i = 0; i < 4; ++i)
    scheduler.add(i, 1);
  scheduler.cancelAll();
  for (long i = 0; i < 4; ++i)
    scheduler.make(1000);
  const long seen = scheduler.total();
  std::printf("%ld\n", seen);
  if (seen != 0)
    std::abort();
  return 0;
}
