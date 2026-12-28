// `dynamic_cast` reads its operand's table of virtual functions in the
// library (`__dynamic_cast`, RFC 0035 section 2.5): on an object that is no
// more it stops the program, as `typeid` and a virtual call do.
//
// RUN: %weavec_cxx -std=c++20 -O1 %s -o %t
// RUN: %t | FileCheck --check-prefix=FINE %s
// RUN: not --crash %t released 2>&1 | FileCheck %s

#include <cstdio>

struct Shape {
  virtual ~Shape() = default;
  int sides = 0;
};
struct Square : Shape {
  int width = 2;
};

__attribute__((noinline)) static int widthOf(Shape *shape) {
  // CHECK: weavec: heap-use-after-free at {{.*}}cxx-dynamic-cast.cpp:[[@LINE+1]]:{{.*}}read of 8 bytes
  const Square *square = dynamic_cast<Square *>(shape);
  return square != nullptr ? square->width : 0;
}

int main(int argc, char **) {
  Shape *shape = new Square;
  Shape plain;
  // FINE: 2 0 0
  std::printf("%d %d %d\n", widthOf(shape), widthOf(&plain), widthOf(nullptr));
  delete shape;
  if (argc > 1)
    std::printf("%d\n", widthOf(shape));
}
