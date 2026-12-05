// RFC 0056 §7: a class that holds a pointer and a count with no
// declaration; its `operator[]` does not compare, and the caller's index is
// the count: the bound is the block the pointer points to.
// FLAGS: -O2 -fweavec-safe
#include <cstddef>
#include <cstdio>
#include <weavec.h>

class Ints {
public:
  Ints(const int *WEAVEC_ESCAPES data, std::size_t size) : data(data), count(size) {}
  int operator[](std::size_t i) const { return data[i]; } // TRAP: pointer-out-of-bounds
  std::size_t size() const { return count; }

private:
  const int *data;
  std::size_t count;
};

__attribute__((noinline)) int last(const Ints &ints) { return ints[ints.size()]; }

WEAVEC_GUARDED int main() {
  int *values = new int[6]();
  std::printf("%d\n", last(Ints(values, 6)));
  delete[] values;
  return 0;
}
