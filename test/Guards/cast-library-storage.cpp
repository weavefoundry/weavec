// RFC 0054 amendment 43: an object that the standard library keeps in raw
// storage, or in a union of its own, is found there: the value of a map's node,
// the object of std::make_shared, of std::optional.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// (The blocks of the nodes that libc++ makes before 20 have no type, in which an
// object is believed.)
// RUN: %if !libcxx-before-20 %{ not --crash %t x 2>&1 | FileCheck %s --check-prefix=OTHER %}
// CHECK: 1 2 3 4 5
// OTHER: weavec: bad-cast at {{.*}}cast-library-storage.cpp
#include <cstdio>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>

struct Tag {
  long value = 0;
  const char *name = "tag";
};
struct Other {
  const char *name = "other";
  long value = 0;
};

static long use(void *handle) { return static_cast<Tag *>(handle)->value; }

int main(int argc, char **) {
  auto shared = std::make_shared<Tag>();
  shared->value = 1;
  std::map<int, Tag> map;
  map[1].value = 2;
  std::unordered_map<int, Tag> table;
  table[1].value = 3;
  std::list<Tag> list(1);
  list.front().value = 4;
  auto maybe = std::make_unique<std::optional<Tag>>(Tag{});
  (*maybe)->value = 5;
  std::printf("%ld %ld %ld %ld %ld\n", use(shared.get()), use(&map[1]),
              use(&table[1]), use(&list.front()), use(&**maybe));
  if (argc > 1) {
    std::map<int, Other> others;
    return static_cast<int>(use(&others[1]));
  }
}
