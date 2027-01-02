// RFC 0048, amendment 32: a reference that is read from an object, a local
// tuple or struct too, was compared where it was made: what it refers to has no
// guard, whether the function names it by a structured binding, calls
// `std::get`, or has the library call a lambda with it.
// REQUIRES: libstdcxx
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s
#include <cstddef>
#include <span>
#include <tuple>
struct P {
  float x, y;
};
struct R {
  P &p;
  const P &v;
};
[[gnu::always_inline]] static inline std::tuple<P &, const P &>
item(std::span<P> p, std::span<const P> v, std::size_t i) {
  return {p[i], v[i]};
}
[[gnu::always_inline]] static inline R refs(std::span<P> p,
                                            std::span<const P> v,
                                            std::size_t i) {
  return {p[i], v[i]};
}

// CHECK-LABEL: define {{.*}}@_Z5bound
// CHECK-NOT: __weavec_rt_{{guard|bound|range}}
// CHECK: ret void
void bound(std::span<P> p, std::span<const P> v) {
  for (std::size_t i = 0; i < p.size(); ++i) {
    auto [q, w] = item(p, v, i);
    q.x += w.x;
  }
}

// CHECK-LABEL: define {{.*}}@_Z5named
// CHECK-NOT: __weavec_rt_{{guard|bound|range}}
// CHECK: ret void
void named(std::span<P> p, std::span<const P> v) {
  for (std::size_t i = 0; i < p.size(); ++i) {
    std::tuple<P &, const P &> t = item(p, v, i);
    std::get<0>(t).x += std::get<1>(t).x;
  }
}

// CHECK-LABEL: define {{.*}}@_Z7applied
// CHECK-NOT: __weavec_rt_{{guard|bound|range}}
// CHECK: ret void
void applied(std::span<P> p, std::span<const P> v) {
  for (std::size_t i = 0; i < p.size(); ++i)
    std::apply([](P &q, const P &w) { q.x += w.x; }, item(p, v, i));
}

// CHECK-LABEL: define {{.*}}@_Z7members
// CHECK-NOT: __weavec_rt_{{guard|bound|range}}
// CHECK: ret void
void members(std::span<P> p, std::span<const P> v) {
  for (std::size_t i = 0; i < p.size(); ++i) {
    auto [q, w] = refs(p, v, i);
    q.x += w.x;
  }
}

// (A reference to what a pointer leads to is compared, where it is made.)
// CHECK-LABEL: define {{.*}}@_Z7pointed
// CHECK: call {{.*}}__weavec_rt_{{guard|bound}}
// CHECK: ret float
float pointed(const P *p, std::size_t i) {
  std::tuple<const P &> t(p[i]);
  return std::get<0>(t).x;
}
