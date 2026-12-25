// RFC 0058: a reference stored by another thread. The thread's store marks
// as the main thread's would: the block waits for a sweep.
// CLEAN
// FLAGS: -std=c++20 -O2 -fweavec-safe
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>

struct Entry {
  long key = 0;
  long value = 0;
};

struct Slot {
  Entry *entry = nullptr;
};

__attribute__((noinline)) long valueOf(const Slot &slot) { return slot.entry->value; }

int main() {
  // (In the heap: what the thread stores in a local `Slot`, the rules follow.)
  auto slot = std::make_unique<Slot>();
  auto first = std::make_unique<Entry>();
  first->value = 3;
  Entry *given = first.get();
  std::thread worker([&slot, given] { slot->entry = given; });
  worker.join();
  first.reset();
  auto second = std::make_unique<Entry>();
  second->value = 77;
  const long seen = valueOf(*slot);
  std::printf("%ld\n", seen);
  if (seen != 0 || second->value != 77)
    std::abort();
  return 0;
}
