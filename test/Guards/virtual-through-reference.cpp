// A virtual call through a reference member loads its function from the vtable
// of the object the member refers to, wherever the function stands in it. The
// field's annotation, which Clang puts at that object, bounded the vtable by the
// size of the object's class (RFC 0048, amendment 23).
// RUN: %weavec_cxx -std=c++20 -O1 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-bounds=declared %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
#include <cstdio>
#include <memory>
#include <vector>

class Source {
public:
  virtual ~Source() = default;
  virtual int first() const { return 1; }
  virtual int read(int at) const = 0;
  virtual int last() const = 0;
};

class Sheet final : public Source {
public:
  explicit Sheet(int base) : base_(base) {}
  int read(int at) const override { return base_ + at; }
  int last() const override { return base_ + 9; }

private:
  int base_;
};

class Evaluator {
public:
  explicit Evaluator(const Source &cells) : cells_(cells) {}
  // IR-LABEL: define {{.*}}@_ZNK9Evaluator3oneEi(
  // IR-NOT: __weavec_rt_bounds_fail
  // IR: {{^}$}}
  __attribute__((noinline)) int one(int at) const { return cells_.read(at); }
  __attribute__((noinline)) int all() const {
    return cells_.first() + cells_.read(1) + cells_.last();
  }

private:
  const Source &cells_;
};

// A pointer that is the first member of what a reference member refers to: the
// objects it points to are more, and larger, than the struct that holds it.
struct Wide {
  long values[8] = {0, 1, 2, 3, 4, 5, 6, 7};
};
struct Holder {
  std::unique_ptr<Wide> wide = std::make_unique<Wide>();
};
struct Reader {
  const std::vector<int> &numbers;
  const Holder &holder;
  __attribute__((noinline)) int at(int i) const {
    return numbers[static_cast<unsigned>(i)];
  }
  __attribute__((noinline)) long wide(int i) const {
    return holder.wide->values[static_cast<unsigned>(i) % 8];
  }
};

int main() {
  const Sheet sheet(10);
  const Evaluator evaluator(sheet);
  // CHECK: 11 31
  std::printf("%d %d\n", evaluator.one(1), evaluator.all());
  const std::vector<int> numbers(100, 5);
  const Holder holder;
  const Reader reader{numbers, holder};
  // CHECK: 5 7
  std::printf("%d %ld\n", reader.at(99), reader.wide(7));
}
