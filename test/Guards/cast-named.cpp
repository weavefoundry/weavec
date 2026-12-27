// RFC 0054 amendment 39: the same in C++, with classes in namespaces, a
// template's, and one whose object is of a class derived from it.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %t/kinds.cpp %t/main.cpp -o %t/fast
// RUN: %weavec_cxx -std=c++20 -O1 -fweavec-safe -fweavec-safe-checks=full %t/kinds.cpp %t/main.cpp -o %t/full
// RUN: %t/fast | FileCheck %s
// RUN: %t/full | FileCheck %s
// RUN: not --crash %t/fast 1 2>&1 | FileCheck %s --check-prefix=BAD
// RUN: not --crash %t/full 1 2>&1 | FileCheck %s --check-prefix=BAD
// CHECK: 1 2 3 4
// BAD: weavec: bad-cast at {{.*}}main.cpp:{{.*}} is not a 'n::A'

//--- kinds.h
#include <cstdio>
#include <memory>
namespace n { class A; template <class T> class B; class P; }
struct Q;
using Visit = int (*)(void *);
int with_a(Visit), with_b(Visit), with_q(Visit), with_p(Visit);
int key(const n::A &); int key(const n::B<int> &); int key(const Q &); int key(const n::P &);

//--- kinds.cpp
#include "kinds.h"
namespace n { class A { public: char *p = nullptr; int k = 1; }; template <class T> class B { public: T *p = nullptr; int k = 2; };
class P { public: virtual ~P() = default; int k = 4; }; class R : public P { public: char *z = nullptr; }; }
struct Q { char *p = nullptr; int k = 3; };
int with_a(Visit v) { auto x = std::make_unique<n::A>(); return v(x.get()); }
int with_b(Visit v) { auto x = std::make_unique<n::B<int>>(); return v(x.get()); }
int with_q(Visit v) { Q q; return v(&q); }
int with_p(Visit v) { std::unique_ptr<n::P> x = std::make_unique<n::R>(); return v(x.get()); }
int key(const n::A &x) { return x.k; } int key(const n::B<int> &x) { return x.k; } int key(const Q &x) { return x.k; } int key(const n::P &x) { return x.k; }

//--- main.cpp
#include "kinds.h"
template <class T> [[gnu::noinline]] int in(void *ctx) { T *p = static_cast<T *>(ctx); return p == nullptr ? 0 : key(*p); }
int main(int argc, char **) {
  std::printf("%d %d %d %d\n", with_a(in<n::A>), with_b(in<n::B<int>>), with_q(in<Q>), with_p(in<n::P>));
  if (argc > 1) std::printf("%d\n", with_q(in<n::A>));
}
