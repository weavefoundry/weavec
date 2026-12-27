// RFC 0044 amendment 24: a std::locale owns the facet that `new` makes for it.
// RUN: %weavec_cxx -std=c++20 -O1 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// CHECK: 1,5
#include <iostream>
#include <locale>
#include <sstream>

struct Comma : std::numpunct<char> {
  char do_decimal_point() const override { return ','; }
};
std::locale german() { return std::locale(std::locale::classic(), new Comma); }

int main() {
  std::ostringstream out;
  out.imbue(german());
  out << 1.5;
  std::cout << out.str() << "\n";
}
