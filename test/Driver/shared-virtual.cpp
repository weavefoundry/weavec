// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cxx -std=c++20 -O2 %shared %t/shapes.cpp -o %t/libshapes%so
// RUN: %weavec_cxx -std=c++20 -O2 %t/main.cpp %t/libshapes%so -Wl,-rpath,%t -o %t/main
// RUN: %t/main | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %shared %t/shapes.cpp -o %t/libshapes%so
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %t/main.cpp %t/libshapes%so -Wl,-rpath,%t -o %t/main
// RUN: %t/main | FileCheck %s

// RFC 0056 amendment 71: a library's tables and other globals that another
// image may define have no address that is relative to a place in the library:
// the loader refuses such a relocation.
// CHECK: square of 4
// CHECK: table 3
// CHECK: 4

//--- shapes.h
#pragma once
#include <memory>
#include <string>
struct Shape {
  virtual ~Shape() = default;
  virtual std::string name() const { return "shape"; }
};
inline constexpr int Primes[] = {2, 3, 5, 7};
inline const char *const Names[] = {"one", "two"};
template <typename T> struct Table {
  static constexpr T Values[3] = {1, 2, 3};
  static const T &last(int i) { return Values[i]; }
};
std::unique_ptr<Shape> square(int side);
int third(int i);
int common(int i);

//--- shapes.cpp
#include "shapes.h"
struct Square final : Shape {
  int side = 0;
  std::string name() const override {
    return "square of " + std::to_string(side);
  }
};
std::unique_ptr<Shape> square(int side) {
  auto made = std::make_unique<Square>();
  made->side = side;
  return made;
}
int third(int i) { return Table<int>::last(i); }
int common(int i) { return Primes[i] - (Names[i & 1][0] == 't' ? 3 : 0); }

//--- main.cpp
#include "shapes.h"
#include <iostream>
int main(int argc, char **) {
  std::cout << square(4)->name() << "\n";
  std::cout << "table " << third(argc + 1) << "\n";
  std::cout << common(argc + 2) << "\n";
}
