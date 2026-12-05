// RFC 0056 §1 in safe C++: a member, a parameter and a lambda's capture
// with no declared bound are indexed with no error, an element of a
// container is (its bound is found too), and a `constexpr` function that
// indexes its parameter is still a constant expression;
// `-fweavec-safe-bounds=declared` rejects what the program declares without
// a bound (`index-single`, `call-args`).
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify=found -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -fweavec-safe-bounds=declared -w -ferror-limit=0 -Xclang -verify=declared -Xclang -verify-ignore-unexpected=note %s
// found-no-diagnostics
#include <cstddef>
#include <cstring>
#include <span>
#include <vector>
#include <weavec.h>

struct Buffer {
  char *data;
  std::size_t length;
  char at(std::size_t i) const {
    return data[i];               // declared-error {{'data' points to one object and cannot be indexed or offset [weavec-safe:index-single]}}
  }
  void put(std::size_t i, char c) {
    data[i] = c;                  // declared-error {{[weavec-safe:index-single]}}
  }
};

int sum(const int *p, int n) {
  int total = 0;
  for (int i = 0; i < n; ++i)
    total += p[i];                // declared-error {{'p' points to one object and cannot be indexed or offset [weavec-safe:index-single]}}
  return total;
}

// What the compiler evaluates asks nothing.
constexpr int pick(const int *p, int i) {
  return p[i];                    // declared-error {{[weavec-safe:index-single]}}
}
constexpr int Fixed[3] = {1, 2, 3};
static_assert(pick(Fixed, 2) == 3);

int throughLambda(const int *p, int i) {
  auto read = [p](int k) {
    return p[k];                  // declared-error {{[weavec-safe:index-single]}}
  };
  return read(i);
}

int element(const std::vector<const char *> &names, std::size_t which, int i) {
  const char *name = names[which];
  return name[i];
}

// A container's `data()` has a known bound in both modes.
int dataOf(const std::vector<int> &v, int i) {
  const int *p = v.data();
  return p[i];
}

// §5: a view made from a pointer with no bound is compared with the found
// one where it is made.
std::span<const int> view(const int *p, std::size_t n) {
  return std::span<const int>(p, n); // declared-error {{argument 1 of 'span' must have bounds, and this pointer points to one object [weavec-safe:call-args]}}
}

bool same(const char *a, const char *b, std::size_t n) {
  return std::memcmp(a, b, n) == 0; // declared-error {{'a' points to one object, and 'memcmp' may access more than its 1 byte through it [weavec-safe:call-args]}} declared-error {{'b' points to one object, and 'memcmp' may access more than its 1 byte through it [weavec-safe:call-args]}}
}
