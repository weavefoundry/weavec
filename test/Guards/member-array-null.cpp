// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: not --crash %t 0 2>&1 | FileCheck %s --check-prefix=MADE
// RUN: not --crash %t 1 2>&1 | FileCheck %s --check-prefix=MADE
// RUN: not --crash %t 2 2>&1 | FileCheck %s
// RUN: %t 0 a b c d e | FileCheck --check-prefix=FINE %s

// RFC 0048, amendment 27: an element of an array in a large object, whose
// address a null pointer's fault may not cover, is checked for null.
// CHECK: weavec: null-dereference at {{.*}}member-array-null.cpp:{{.*}}: read of 8 bytes at 0x{{50[0-9a-f]+}}
// (A reference is made only to an object: amendment 31.)
// MADE: weavec: null-dereference at {{.*}}member-array-null.cpp:{{.*}}: read of 32768 bytes at 0x0
// FINE: 0

#include <cstdio>
#include <cstdlib>

class Matrix {
public:
  [[gnu::noinline]] double at(int i, int j) const { return cells_[i][j]; }
  [[gnu::noinline]] static double row(const Matrix &m, int i) { return m.cells_[i][2]; }
  double cells_[64][64] = {};
};
[[gnu::noinline]] static Matrix *find(int count) {
  static thread_local Matrix matrix;
  return count > 5 ? &matrix : nullptr;
}
int main(int argc, char **argv) {
  const int which = std::atoi(argv[1]);
  const Matrix *matrix = find(argc);
  const double value = which == 0   ? matrix->at(40, 3)
                       : which == 1 ? Matrix::row(*matrix, 40)
                                    : matrix->cells_[40][which];
  std::printf("%g\n", value);
}
