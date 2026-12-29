// RFC 0056 amendment 75, in C++: a member that the code beside its struct
// steps, or compares with one that it steps, may stand where the array ends, with no
// declaration. It is compared where it is read through, copied to a member that
// is declared to point to an object, or passed to a function. The array is a
// member too: what follows it are the object's other members, which no shadow
// tells.
// RUN: %weavec_cxx -std=c++20 -O2 -w -fweavec-safe %s -o %t.0
// RUN: %t.0 2>&1 | FileCheck %s --implicit-check-not=weavec:
// RUN: not --crash %t.0 2 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 3 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 4 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 5 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 6 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 7 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 8 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 9 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 10 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 11 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 12 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 13 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.0 14 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: %weavec_cxx -std=c++20 -O0 -w -fweavec-safe %s -o %t.1
// RUN: %t.1 2>&1 | FileCheck %s --implicit-check-not=weavec:
// RUN: not --crash %t.1 2 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 3 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 4 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 5 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 6 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 7 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 8 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 9 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 10 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 11 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 12 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 13 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.1 14 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe-checks=full -w -fweavec-safe %s -o %t.2
// RUN: %t.2 2>&1 | FileCheck %s --implicit-check-not=weavec:
// RUN: not --crash %t.2 2 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 3 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 4 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 5 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 6 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 7 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 8 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 9 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 10 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 11 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 12 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 13 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.2 14 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-checks=verify -w -fweavec-safe %s -o %t.3
// RUN: %t.3 2>&1 | FileCheck %s --implicit-check-not=weavec:
// RUN: not --crash %t.3 2 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 3 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 4 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 5 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 6 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 7 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 8 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 9 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 10 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 11 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 12 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 13 2>&1 | FileCheck %s --check-prefix=STOP
// RUN: not --crash %t.3 14 2>&1 | FileCheck %s --check-prefix=STOP
// CHECK-COUNT-5: sum 6
// CHECK-COUNT-7: sum 3
// STOP: weavec: {{pointer-out-of-bounds|bounds-conversion}} at {{.*}}stepped-members.cpp:
#include <weavec.h>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>
struct Slot {
  long key, value, more;
};
struct Table {
  Slot slots[4];
  long after[12];
};
// Its end is a pointer, which only a comparison names.
class Walk {
  const Slot *at_;
  const Slot *end_;

public:
  Walk(const Table &table WEAVEC_LIFETIMEBOUND)
      : at_(table.slots), end_(table.slots + 4) {}
  bool more() const { return at_ != end_; }
  long next() { return (at_++)->value; }
  long now() const { return at_->value; }
  const Slot &slot() const { return *at_; }
  const Slot *raw() const { return at_; }
  const Slot *end() const { return end_; }
  void move(long by) { at_ += by; }
};
// A count.
class Counted {
  const Slot *at_;
  std::size_t left_ = 4;

public:
  explicit Counted(const Table &table WEAVEC_LIFETIMEBOUND)
      : at_(table.slots) {}
  bool more() const { return left_ != 0; }
  long next() {
    long value = at_->value;
    at_ = at_ + 1;
    --left_;
    return value;
  }
};
// In a template.
template <typename T> class Cursor {
  const T *at_ = nullptr;
  const T *end_ = nullptr;

public:
  Cursor(const T *WEAVEC_COUNTED_BY(n) begin WEAVEC_LIFETIMEBOUND,
         std::size_t n)
      : at_{begin}, end_{begin + n} {}
  bool operator==(const Cursor &other) const { return at_ == other.at_; }
  const T &operator*() const { return *at_; }
  Cursor &operator++() {
    ++at_;
    return *this;
  }
};
struct Keep {
  const Slot *slot = nullptr;
};
static long valueOf(const Slot &slot) { return slot.value; }
static long valueAt(const Slot *slot) { return slot->value; }
template <typename T> static long sumOf(T it) {
  long sum = 0;
  while (it.more())
    sum += it.next();
  return sum;
}
static int run(int which, int turns) {
  auto table = std::make_unique<Table>();
  for (int i = 0; i < 4; i++)
    table->slots[i].value = i;
  auto it = std::make_unique<Walk>(*table);
  long sum = 0;
  switch (which) {
  case 0:
    sum = sumOf(Walk(*table));
    break;
  case 1:
    sum = sumOf(Counted(*table));
    break;
  case 2:
    for (int i = 0; i < turns; i++)
      sum += it->next();
    break;
  case 3: {
    Counted by(*table);
    for (int i = 0; i < turns; i++)
      sum += by.next();
    break;
  }
  case 4: {
    Cursor<Slot> by(table->slots, 4);
    for (int i = 0; i < turns; i++, ++by)
      sum += (*by).value;
    break;
  }
  case 5:
    it->move(turns - 1);
    sum = it->now();
    break;
  case 6:
    it->move(turns - 1);
    sum = valueOf(it->slot());
    break;
  case 7:
    it->move(turns - 1);
    sum = valueAt(it->raw());
    break;
  case 8: {
    it->move(turns - 1);
    auto keep = std::make_unique<Keep>();
    keep->slot = it->raw();
    sum = keep->slot->value;
    break;
  }
  case 9: {
    it->move(turns - 1);
    std::vector<const Slot *> kept;
    kept.push_back(it->raw());
    sum = kept[0]->value;
    break;
  }
  case 10: {
    it->move(turns - 1);
    Slot copy = it->slot();
    sum = copy.value;
    break;
  }
  case 11:
    it->move(turns - 1);
    sum = [slot = it->raw()] { return slot->value; }();
    break;
  case 12:
    it->move(turns - 6);
    sum = it->now();
    break;
  case 13:
    it->move(4000);
    sum = it->now();
    break;
  case 14: {
    auto keep = std::make_unique<Keep>();
    keep->slot = it->end();
    sum = keep->slot->value;
    break;
  }
  }
  std::printf("sum %ld\n", sum);
  return 0;
}
int main(int argc, char **argv) {
  if (argc > 1)
    return run(std::atoi(argv[1]), 5);
  for (int i = 0; i < 12; i++)
    run(i, 4);
}
