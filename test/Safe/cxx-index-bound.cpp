// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0071: `index-bound` in Safe C++, for members, parameters and arrays
// whose size a template gives.

#include <weavec.h>
#include <cstddef>
class Slice {
public:
  Slice(const char *WEAVEC_COUNTED_BY(n) WEAVEC_ESCAPES data, std::size_t n) : data_(data), size_(n) {}
  char past() const { return data_[size_]; } // expected-error {{'data_[size_]' is always out of bounds: 'data_' has 'size_' elements [weavec-safe:index-bound]}}
  char last() const { return data_[size_ - 1]; }
  int sum() const { int s = 0; for (std::size_t i = 0; i <= size_; ++i) s += data_[i]; return s; } // expected-error {{'data_[i]' is out of bounds in the last turn of its loop, which goes on while 'i <= size_': 'data_' has 'size_' elements [weavec-safe:index-bound]}}
private:
  const char *WEAVEC_COUNTED_BY(size_) data_ = nullptr;
  std::size_t size_ = 0;
};
template <int N> struct Fixed {
  int a[N] = {};
  int third() const { if constexpr (N > 2) return a[2]; else return 0; }
  int also() const { if (N > 2) return a[2]; return 0; }
  int always() const { return a[N]; } // expected-error {{'a[N]' is always out of bounds: 'a' has 2 elements [weavec-safe:index-bound]}}
};
int use() { Fixed<2> f; return f.third() + f.also() + f.always(); }
int lam(const int *WEAVEC_COUNTED_BY(n) a, int n) { return [&] { return a[n]; }(); }
