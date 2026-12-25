// RFC 0042 amendment 24, in C++: the array of a member of a class template,
// and a base's last array that a derived class puts its own members after.
// (A checked C++ unit is compiled as a guarded one, whose bound of an array
// of one element is its object: RFC 0056 amendment 32.)
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t.0
// RUN: not --crash %t.0 2>&1 | FileCheck %s --check-prefix=BOX
// RUN: not --crash %t.0 1 2>&1 | FileCheck %s --check-prefix=BASE
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t.2
// RUN: not --crash %t.2 2>&1 | FileCheck %s --check-prefix=BOX
// RUN: not --crash %t.2 1 2>&1 | FileCheck %s --check-prefix=BASE
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: not --crash %t.full 2>&1 | FileCheck %s --check-prefix=BOX

template <class T> struct Box { T values[4]; };
struct Named {
  Box<char> name;
  int *next;
};
[[gnu::noinline]] static void put(Named &named, int i) {
  // BOX: weavec: index-out-of-bounds at {{.*}}nested-arrays.cpp:[[@LINE+1]]:{{[0-9]+}}: index 8
  named.name.values[i] = 'x';
}

struct Tail { int n; char name[1]; };
struct Derived : Tail { int *next; };
[[gnu::noinline]] static void put(Derived *derived, int i) {
  // BASE: weavec: pointer-out-of-bounds at {{.*}}nested-arrays.cpp:[[@LINE+1]]:{{[0-9]+}}: write of 1 bytes at
  derived->name[i] = 'x';
}

int main(int argc, char **) {
  Named named{};
  Derived derived{};
  if (argc == 1)
    put(named, 8);
  else
    put(&derived, 4);
  return named.next != nullptr || derived.next != nullptr;
}
