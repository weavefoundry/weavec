// RFC 0057 §3.3, amendment 22: a foreign struct's member with a contract
// (WEAVEC_FOREIGN_FIELD) is one of typed memory, and foreign code that is
// given the struct believes the member's bound. Safe C++ that fills the
// struct by an initializer, which names no member, stores the checked pair
// in a fast unit, in a checked one and without optimization: a count the
// pointer's object does not have stops where the struct is made.
// RUN: rm -rf %t && mkdir -p %t
// RUN: %weavec_cc -fno-weavec -O1 -c %S/Inputs/foreign-lib.c -o %t/lib.o
// RUN: %weavec_cxx -std=c++20 -O2 -g -fweavec-safe %s %t/lib.o -o %t/fast
// RUN: %weavec_cxx -std=c++20 -O2 -g -fweavec-safe -fweavec-safe-checks=full %s %t/lib.o -o %t/full
// RUN: %weavec_cxx -std=c++20 -O0 -g -fweavec-safe %s %t/lib.o -o %t/plain
// RUN: %t/fast | FileCheck %s --check-prefix=OK
// RUN: %t/full | FileCheck %s --check-prefix=OK
// RUN: %t/plain | FileCheck %s --check-prefix=OK
// RUN: not --crash %t/fast braces 2>&1 | FileCheck %s --check-prefix=BRACES
// RUN: not --crash %t/full braces 2>&1 | FileCheck %s --check-prefix=BRACES
// RUN: not --crash %t/plain braces 2>&1 | FileCheck %s --check-prefix=BRACES
// RUN: not --crash %t/fast parens 2>&1 | FileCheck %s --check-prefix=PARENS
// RUN: not --crash %t/full parens 2>&1 | FileCheck %s --check-prefix=PARENS
// RUN: not --crash %t/plain parens 2>&1 | FileCheck %s --check-prefix=PARENS
extern "C" {
#include "Inputs/foreign-lib-contracts.h"
}
#include <cstdio>
#include <string_view>
#include <vector>

static int braces(const std::vector<char> &bytes, int count) {
  lib_slice slice{bytes.data(), count};
  return lib_slice_sum(&slice);
}

static int parens(const std::vector<char> &bytes, int count) {
  lib_slice slice(bytes.data(), count);
  return lib_slice_sum(&slice);
}

int main(int argc, char **argv) {
  const std::string_view mode = argc > 1 ? argv[1] : "ok";
  const std::vector<char> bytes(8, 1);
  if (mode == "braces")
    return braces(bytes, 40);
  if (mode == "parens")
    return parens(bytes, 40);
  std::printf("%d %d\n", braces(bytes, 8), parens(bytes, 8));
  return 0;
}
// OK: 8 8

// BRACES: weavec: heap-buffer-overflow at {{.*}}foreign-member.cpp:29:18: read of 40 bytes at 0x{{[0-9a-f]+}}
// BRACES: weavec: 0x{{[0-9a-f]+}} is 0 bytes inside the 8-byte heap object
// PARENS: weavec: heap-buffer-overflow at {{.*}}foreign-member.cpp:34:18: read of 40 bytes at 0x{{[0-9a-f]+}}
// PARENS: weavec: 0x{{[0-9a-f]+}} is 0 bytes inside the 8-byte heap object
