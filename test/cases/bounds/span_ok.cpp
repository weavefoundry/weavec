// RFC 0056 §7: the twin of span.cpp: the index is the last element.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <cstddef>
#include <cstdio>
#include <weavec.h>

class Ints {
public:
  Ints(const int *WEAVEC_ESCAPES data, std::size_t size) : data(data), count(size) {}
  int operator[](std::size_t i) const { return data[i]; }
  std::size_t size() const { return count; }

private:
  const int *data;
  std::size_t count;
};

__attribute__((noinline)) int last(const Ints &ints) { return ints[ints.size() - 1]; }

WEAVEC_GUARDED int main() {
  int *values = new int[6]();
  std::printf("%d\n", last(Ints(values, 6)));
  delete[] values;
  return 0;
}
