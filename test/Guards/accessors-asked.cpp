// RFC 0074 §3: the runtime is asked where a node of a list or a map is, and
// nothing about the value of a `std::optional`, of a `std::expected` or of a
// smart pointer, whose operators convert the object itself to a base: a
// pointer, a flag, and values whose size is that of the base.
// REQUIRES: cxx-format
// RUN: %weavec_cxx -std=c++23 -O0 -fweavec-safe %s -o %t.0
// RUN: %t.0 | FileCheck %s
// RUN: %weavec_cxx -std=c++23 -O2 -fweavec-safe %s -o %t.2
// RUN: %t.2 | FileCheck %s
// RUN: %weavec_cxx -std=c++23 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full | FileCheck %s
#include <cstdio>
#include <expected>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

template <std::size_t Words> struct Block {
  long words[Words] = {};
  long first() const { return words[0]; }
};
struct Holder {
  std::optional<const Block<2> *> block;
};

template <std::size_t Words> [[gnu::noinline]] long pointers() {
  const Block<Words> block{{3}};
  std::optional<const Block<Words> *> maybe;
  maybe = &block;
  std::expected<const Block<Words> *, int> either = &block;
  std::vector<std::optional<const Block<Words> *>> many(3);
  many[1] = &block;
  return (*maybe)->first() + (*either)->first() + (*many[1])->first() +
         maybe.value()->first();
}
template <typename Value> [[gnu::noinline]] long values(Value value) {
  std::optional<Value> maybe = value;
  std::expected<Value, int> either = value;
  auto owned = std::make_unique<std::optional<Value>>(value);
  auto shared = std::make_shared<Value>(value);
  std::list<Value> list{value};
  std::map<int, std::optional<Value>> map;
  map[1] = value;
  long sum = 0;
  if (const auto found = map.find(1); found != map.end())
    sum += *found->second == value;
  return sum + (*maybe == value) + (*either == value) + (**owned == value) +
         (*shared == value) + (*list.begin() == value);
}

int main() {
  // CHECK: 12 12 12 12
  std::printf("%ld %ld %ld %ld\n", pointers<1>(), pointers<2>(), pointers<3>(),
              pointers<4>());
  // CHECK: 6 6 6 6 6 6
  std::printf("%ld %ld %ld %ld %ld %ld\n", values(true), values('a'),
              values(1), values(1.5), values(static_cast<short>(2)),
              values(std::string("text")));
  Holder holder;
  const Block<2> block{{4}};
  holder.block = &block;
  // CHECK: 4
  std::printf("%ld\n", (*holder.block)->first());
}
