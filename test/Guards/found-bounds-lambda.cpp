// RFC 0056 (amendment: lambdas): the call operator of a lambda a safe C++
// function writes is safe code as its function is, so a pointer it indexes,
// a parameter or a capture, is compared with the bound that is found.
// RUN: %weavec_cxx -fweavec-safe -O2 %s -o %t.fast
// RUN: %weavec_cxx -fweavec-safe -O2 -fweavec-safe-checks=full %s -o %t.full
// RUN: %weavec_cxx -fweavec-safe -O0 %s -o %t.plain
// RUN: %t.fast pick 7 | FileCheck %s --check-prefix=OK
// RUN: %t.fast captured 7 | FileCheck %s --check-prefix=OK
// RUN: %t.plain captured 7 | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.fast pick 8 2>&1 | FileCheck %s --check-prefix=PICK
// RUN: not --crash %t.full pick 8 2>&1 | FileCheck %s --check-prefix=PICK
// RUN: not --crash %t.plain pick 8 2>&1 | FileCheck %s --check-prefix=PICK
// RUN: not --crash %t.fast captured 8 2>&1 | FileCheck %s --check-prefix=CAPTURED
// RUN: not --crash %t.full captured 8 2>&1 | FileCheck %s --check-prefix=CAPTURED
// RUN: not --crash %t.plain captured 8 2>&1 | FileCheck %s --check-prefix=CAPTURED
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <weavec.h>

// OK: ok
// PICK: weavec: pointer-out-of-bounds at {{.*}}found-bounds-lambda.cpp:[[@LINE+4]]:{{[0-9]+}}: read of 4 bytes at
// PICK: is 0 bytes after the 32-byte bounds of the pointer at
// PICK: weavec: the bounds were found: {{.*}} the 32-byte heap object of type 'int'
__attribute__((noinline)) int pick(const int *p, std::size_t i) {
  auto at = [](const int *q, std::size_t k) { return q[k]; };
  return at(p, i);
}

// CAPTURED: weavec: pointer-out-of-bounds at {{.*}}found-bounds-lambda.cpp:[[@LINE+3]]:{{[0-9]+}}: read of 4 bytes at
// CAPTURED: is 0 bytes after the 32-byte bounds of the pointer at
__attribute__((noinline)) int captured(const int *p, std::size_t i) {
  auto at = [p](std::size_t k) { return p[k]; };
  return at(i);
}

WEAVEC_GUARDED int main(int argc, char **argv) {
  int *eight = new int[8]();
  if (argc < 3)
    return 2;
  std::size_t i = static_cast<std::size_t>(std::atoi(argv[2]));
  int r = !std::strcmp(argv[1], "pick") ? pick(eight, i) : captured(eight, i);
  std::printf("ok %d\n", r);
  delete[] eight;
  return 0;
}
