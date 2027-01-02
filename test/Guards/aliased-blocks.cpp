// RFC 0068 §1: a block that holds an object of an aliased class, wherever in
// it, is never reused at once: its release waits for a sweep. A block that
// only points to one is pooled as any other.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
#include <weavec.h>
#include <cstdint>
#include <cstdio>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <vector>

class WEAVEC_ALIASED Node {
public:
  int id = 7;
  std::string text;
};
class Leaf : public Node {
public:
  int more = 0;
};
struct Part {
  long before = 0;
  Node node;
};
struct Plain {
  int id = 7;
  std::string text;
};

// (A number, which keeps no block. libc++'s `std::hash` stores the pointer.)
template <typename T>
WEAVEC_UNSAFE std::uintptr_t placeOf(const T &object) {
  return reinterpret_cast<std::uintptr_t>(&object);
}

template <typename Make, typename Place>
void reuse(const char *what, Make make, Place place) {
  std::uintptr_t was = 0;
  {
    const auto first = make();
    was = place(first);
  }
  const auto second = make();
  std::printf("%s %s\n", what,
              was == place(second) ? "is reused" : "waits");
}

int main() {
  const auto pointee = [](const auto &owner) { return placeOf(*owner); };
  const auto front = [](const auto &all) { return placeOf(*all.begin()); };
  // CHECK: node waits
  reuse("node", [] { return std::make_unique<Node>(); }, pointee);
  // CHECK: leaf waits
  reuse("leaf", [] { return std::make_unique<Leaf>(); }, pointee);
  // CHECK: part waits
  reuse("part", [] { return std::make_unique<Part>(); }, pointee);
  // CHECK: shared waits
  reuse("shared", [] { return std::make_shared<Node>(); }, pointee);
  // CHECK: vector waits
  reuse("vector", [] { return std::vector<Node>(3); }, front);
  // CHECK: list waits
  reuse("list", [] { return std::list<Node>(1); }, front);
  // CHECK: map waits
  reuse("map", [] { return std::map<int, Node>{{1, Node()}}; }, front);
  // CHECK: plain is reused
  reuse("plain", [] { return std::make_unique<Plain>(); }, pointee);
  // (Whether a node or an array of the library's is reused at once is the
  // library's to say: some versions keep a pointer to it while they make it,
  // which marks it.)
  // CHECK: plain map {{is reused|waits}}
  reuse("plain map", [] { return std::map<int, Plain>{{1, Plain()}}; }, front);
  // CHECK: owners {{is reused|waits}}
  reuse("owners", [] { return std::vector<std::unique_ptr<Node>>(3); }, front);
}
