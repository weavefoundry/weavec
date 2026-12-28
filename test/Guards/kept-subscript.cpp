// RFC 0048 amendment 24: `vars[name] = &p` keeps what `p` refers to, as a
// member does, so a local that a caller lends for it is placed in typed memory:
// what is written through the map afterwards never reaches another function's
// frame. (What the map holds is read against the shadow, RFC 0056 amendment 74,
// which tells that the local is gone.)
// RUN: %weavec_cxx -std=c++20 -O2 -w -fweavec-safe %s -o %t
// RUN: not --crash %t 2>&1 | FileCheck %s
// CHECK: weavec: heap-use-after-free at {{.*}}kept-subscript.cpp:
// CHECK-NOT: written
#include <cstdio>
#include <map>
#include <string>
#include <weavec.h>

struct Cell {
  double value = 0;
};
struct Vars {
  std::map<std::string, Cell *> vars;
  void define(const std::string &name, Cell &WEAVEC_ESCAPES p) {
    vars[name] = &p;
  }
};
void fill(Vars &v) {
  Cell mine{3};
  v.define("a", mine);
}
[[gnu::noinline]] void other(Vars &v) {
  volatile double theirs[16] = {};
  v.vars["a"]->value = 42;
  bool touched = false;
  for (int i = 0; i < 16; ++i)
    touched |= theirs[i] != 0;
  std::puts(touched ? "written" : "untouched");
}
int main() {
  Vars v;
  fill(v);
  other(v);
}
