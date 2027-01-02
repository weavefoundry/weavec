// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe %s -o %t
// RUN: %t 2>&1 | FileCheck --check-prefix=PLAIN %s
// RUN: %t 1 2 3 2>&1 | FileCheck --check-prefix=FAST %s
// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full 2>&1 | FileCheck --check-prefix=PLAIN %s
// RUN: not --crash %t.full 1 2 3 2>&1 | FileCheck --check-prefix=FULL %s
//
// RFC 0068, amendment 14: handlers that an object of an aliased class keeps
// change what it owns while a member function of it borrows that. The borrow
// reads its own block, zeroed, and never another object's; the checked mode
// stops. A handler that refers to a node that is gone reads that node's block.

// PLAIN: across 55097
// PLAIN-NEXT: under 7
// PLAIN-NEXT: late 0 7

// (A library's characters are in a pool of their own, or keep their bytes.)
// FAST: across 55{{000|097}}
// FAST-NEXT: under 0
// FAST-NEXT: late 0 7
// FAST-NEXT: late 0 0
// FAST-NEXT: another

// FULL: weavec: heap-use-after-free at {{.*}}aliased-handlers.cpp:

#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>

using Handler = std::function<void()>;

class WEAVEC_ALIASED Node {
public:
  virtual ~Node() = default;
  void on(Handler handler) {
    handlers.push_back(std::make_shared<const Handler>(std::move(handler)));
  }
  void fire() {
    const auto all = handlers;
    for (const auto &each : all)
      (*each)();
  }
  /// The name is borrowed while the handlers run.
  std::size_t across() {
    const std::string_view text = name;
    fire();
    const std::string other(54, 'y');
    return text.size() * 1000 + static_cast<unsigned char>(text[0]) +
           (other.empty() ? 1 : 0);
  }
  /// So is the child.
  int under() {
    Node &at = *child;
    fire();
    return at.number;
  }

  std::string name;
  int number = 7;
  std::unique_ptr<Node> child;

private:
  std::vector<std::shared_ptr<const Handler>> handlers;
};

/// A handler may keep a reference to a node that is gone when it runs.
static void late(Node &at, Node &outer, bool drop) {
  outer.child = std::make_unique<Node>();
  Node &inner = *outer.child;
  at.on([&inner] {
    std::printf("late %zu %d\n", inner.name.size(), inner.number);
  });
  at.fire();
  if (drop) {
    outer.child = nullptr;
    auto another = std::make_unique<Node>();
    another->name = "another";
    at.fire();
    std::printf("%s\n", another->name.c_str());
  }
}

int main(int count, char **) {
  auto node = std::make_unique<Node>();
  Node &at = *node;
  at.name = "a name that is longer than the small buffer of a string";
  if (count > 1)
    at.on([&at] { at.name = std::string(200, 'x'); });
  if (count > 2)
    at.on([&at] { at.child = nullptr; });
  std::printf("across %zu\n", at.across());
  at.child = std::make_unique<Node>();
  std::printf("under %d\n", at.under());
  Node outer;
  late(at, outer, count > 3);
}
