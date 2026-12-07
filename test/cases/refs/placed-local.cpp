// RFC 0058 with RFC 0048's placed locals: a local whose address a member
// keeps lives in typed memory for its scope. At the scope's end its block,
// referenced, waits for a sweep: the next local of its type placed is
// another block, and the stale reference reads the dead one, zeroed.
// CLEAN
// FLAGS: -std=c++20 -O2 -fweavec-safe
#include <cstdio>
#include <cstdlib>
#include <weavec.h>

struct Node {
  long id = 0;
  long value = 0;
};

struct Registry {
  Node *last = nullptr;
  void keep(Node &WEAVEC_ESCAPES node) { last = &node; }
};

__attribute__((noinline)) long lastValue(const Registry &registry) {
  return registry.last->value;
}

__attribute__((noinline)) void visit(Registry &registry, long value) {
  Node node;
  node.value = value;
  registry.keep(node);
}

__attribute__((noinline)) long other(Registry &registry, long value) {
  Node node;
  node.value = value;
  Registry mine;
  mine.keep(node);
  return lastValue(registry) + 0 * lastValue(mine);
}

int main() {
  Registry registry;
  visit(registry, 5);
  const long seen = other(registry, 900);
  std::printf("%ld\n", seen);
  if (seen != 0)
    std::abort();
  return 0;
}
