// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t0
// RUN: %t0 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %tf
// RUN: not --crash %tf 2>&1 | FileCheck --check-prefix=FULL %s

// RFC 0053, amendment 125: what is returned keeps a reference to a parameter
// marked WEAVEC_ESCAPES. The object it names may end first: the reference then
// reads that object's own memory, zeroed.

#include <cstdio>
#include <memory>
#include <vector>

#include <weavec.h>

struct Plain {
  int rows[4] = {5, 5, 5, 5};
};
class WEAVEC_ALIASED Table {
public:
  int rows[4] = {6, 6, 6, 6};
};
class Operator {
public:
  virtual ~Operator() = default;
  virtual int next() = 0;
};
template <class T> class Scan final : public Operator {
public:
  explicit Scan(const T &WEAVEC_ESCAPES table) : table_(table) {}
  int next() override { return table_.rows[1]; }

private:
  const T &table_;
};
template <class T> std::unique_ptr<Operator> scan(const T &WEAVEC_ESCAPES table) { return std::make_unique<Scan<T>>(table); }

template <class T> int local() {
  std::unique_ptr<Operator> made;
  {
    T table;
    made = scan(table);
    std::printf("%d ", made->next());
  }
  return made->next();
}
template <class T> int heap() {
  auto table = std::make_unique<T>();
  std::unique_ptr<Operator> made = scan(*table);
  table.reset();
  std::vector<std::unique_ptr<T>> others;
  for (int i = 0; i < 200; ++i)
    others.push_back(std::make_unique<T>());
  return made->next();
}

int main() {
  // CHECK: 5 0
  std::printf("%d\n", local<Plain>());
  // CHECK-NEXT: 6 0
  std::printf("%d\n", local<Table>());
  // CHECK-NEXT: {{^}}0
  std::printf("%d\n", heap<Plain>());
  // CHECK-NEXT: {{^}}0
  std::printf("%d\n", heap<Table>());
}
// FULL: weavec: {{heap-use-after-free|stack-use-after-(scope|return)}} at {{.*}}refs-returned.cpp
