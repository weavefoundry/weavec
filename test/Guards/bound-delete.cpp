// RFC 0039 amendment 21: a library that is linked with -Bsymbolic-functions
// and has an `operator delete` of its own (Ubuntu's libc++abi) calls that one,
// which calls `free`: it may release what `operator new` allocated. A `free` of
// the program's may not.
// UNSUPPORTED: host-darwin
// RUN: split-file %s %t
// RUN: %weavec_cxx -std=c++20 -O1 -fPIC -shared -fno-weavec %t/library.cpp -Wl,-Bsymbolic-functions -o %t/library.so
// RUN: %weavec_cxx -std=c++20 -O1 -g %t/main.cpp -o %t/main
// RUN: %t/main %t/library.so | FileCheck --check-prefix=FINE %s
// RUN: not --crash %t/main 2>&1 | FileCheck --check-prefix=BAD %s
// FINE: released
// BAD: weavec: alloc-release-mismatch at {{.*}}main.cpp:{{[0-9:]+}}: free of {{.*}}: allocated by operator new

//--- library.cpp
#include <cstdlib>
#include <new>
void *operator new(std::size_t size) {
  void *p = std::malloc(size);
  if (p == nullptr)
    throw std::bad_alloc();
  return p;
}
void operator delete(void *p) noexcept { std::free(p); }
extern "C" int release(int *p) {
  static int released;
  ::operator delete(p);
  return ++released;
}

//--- main.cpp
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>
int main(int argc, char **argv) {
  if (argc < 2) {
    std::free(new int(1));
    return 0;
  }
  void *library = dlopen(argv[1], RTLD_NOW);
  if (library == nullptr)
    return 1;
  auto release = reinterpret_cast<int (*)(int *)>(dlsym(library, "release"));
  for (int i = 0; i < 3; ++i)
    release(new int(i));
  std::puts("released");
}
