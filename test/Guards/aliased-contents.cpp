// RFC 0068, amendment 5: a borrow into what an aliased object owns, used after
// a call that changed the object through a pointer that no rule follows: what
// it is into is not reused while the function that borrows runs, so it reads
// zeros, and not another object's bytes. A function that keeps no such borrow
// holds nothing. (The blocks of an older libc++'s containers have no type:
// they wait, and keep what they held.)
//
// UNSUPPORTED: libcxx-before-20
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -S -emit-llvm %s -o /dev/null \
// RUN:   -mllvm -weavec-print-held > %t.held 2>&1
// RUN: FileCheck %s --check-prefix=HELD --input-file=%t.held
// RUN: FileCheck %s --check-prefix=NONE --input-file=%t.held
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s \
// RUN:   -o %t.full
// RUN: not --crash %t.full 2>&1 | FileCheck %s --check-prefix=FULL
//
// FULL: weavec: heap-use-after-free at {{.*}}aliased-contents.cpp:

#include <cstddef>
#include <cstdio>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

struct Helper;
struct Item {
  int price = 1;
  void visit(Helper &h);
};

class WEAVEC_ALIASED Order {
public:
  std::string text = std::string(60, 'a');
  std::vector<Item> items = std::vector<Item>(16);
  std::vector<int> counts = std::vector<int>(16, 1);
  void walk(Helper &h);
  int total() const {
    int sum = 0;
    for (const Item &item : items)
      sum += item.price;
    return sum;
  }
};

struct Helper {
  Order *order;
  std::vector<std::string> texts;
  std::vector<std::vector<Item>> items;
  std::vector<std::vector<int>> counts;

  /// Releases what the order owns, and makes more of the same types.
  int clear() {
    order->text = std::string();
    order->text.shrink_to_fit();
    order->items = std::vector<Item>();
    order->counts = std::vector<int>();
    for (int i = 0; i < 4; ++i) {
      texts.push_back(std::string(60, 'S'));
      items.push_back(std::vector<Item>(16, Item{.price = 7}));
      counts.push_back(std::vector<int>(16, 7));
    }
    return 0;
  }
  void fail() {
    clear();
    throw std::runtime_error("failed");
  }
};

// HELD-DAG: waiting: {{.*}}loop
// HELD-DAG: waiting: {{.*}}caught
// HELD-DAG: waiting: {{.*}}beside
// NONE-NOT: waiting: {{.*(unheld|before|total|show|print)}}

// CHECK: text 0
static void text(Order &order, Helper &h) {
  const std::string_view s = order.text;
  h.clear();
  std::printf("text %d\n", s[0]);
}

// CHECK-NEXT: loop 0
static void loop(Order &order, Helper &h) {
  for (const Item &item : order.items) {
    h.clear();
    std::printf("loop %d\n", item.price);
    break;
  }
}

// CHECK-NEXT: walk 0
void Order::walk(Helper &h) {
  for (const Item &item : items) {
    h.clear();
    std::printf("walk %d\n", item.price);
    break;
  }
}

// The call that changes the object is given the borrow: its own object.
// CHECK-NEXT: visit 0
void Item::visit(Helper &h) {
  h.clear();
  std::printf("visit %d\n", price);
}
static void visit(Order &order, Helper &h) { order.items[0].visit(h); }

// Or a parameter, changed by the call or by its other argument.
// CHECK-NEXT: given 0
static void show(const int &count, Helper &h) {
  h.clear();
  std::printf("given %d\n", count);
}
static void given(Order &order, Helper &h) { show(order.counts[0], h); }

// CHECK-NEXT: beside 0
static void print(const int &count, int) { std::printf("beside %d\n", count); }
static void beside(Order &order, Helper &h) {
  print(order.counts[0], h.clear());
}

// CHECK-NEXT: lambda 0
static void lambda(Order &order, Helper &h) {
  const auto f = [&h](auto &of) {
    const int &count = of.counts[0];
    h.clear();
    std::printf("lambda %d\n", count);
  };
  f(order);
}

// CHECK-NEXT: caught 0
static void caught(Order &order, Helper &h) {
  const int &count = order.counts[0];
  try {
    h.fail();
  } catch (const std::exception &) {
    std::printf("caught %d\n", count);
  }
}

// A view of bytes may be into an object of any type.
// CHECK-NEXT: bytes 0
static void bytes(Order &order, Helper &h) {
  const std::span<const std::byte> all =
      std::as_bytes(std::span<const int>(order.counts));
  h.clear();
  std::printf("bytes %d\n", std::to_integer<int>(all[0]));
}

// Nothing is borrowed across the call.
__attribute__((noinline)) void unheld(Order &order, Helper &h) {
  h.clear();
  std::printf("unheld %d\n", order.total());
}
__attribute__((noinline)) void before(Order &order, Helper &h) {
  const std::string_view s = order.text;
  std::printf("before %zu\n", s.size());
  h.clear();
}

using Case = void (*)(Order &, Helper &);

int main() {
  const Case cases[] = {text,   loop,   [](Order &o, Helper &h) { o.walk(h); },
                        visit,  given,  beside,
                        lambda, caught, bytes,
                        unheld, before};
  for (const Case each : cases) {
    auto order = std::make_unique<Order>();
    Helper h{.order = order.get(), .texts = {}, .items = {}, .counts = {}};
    each(*order, h);
  }
  // CHECK-NEXT: unheld 0
  // CHECK-NEXT: before 60
}
