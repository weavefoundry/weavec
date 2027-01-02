// RFC 0053 amendment 92: a local that a template of the library gives to a
// constructor that keeps its address lives in typed memory, as one that is
// given to the constructor itself does.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 %s -o %t.guarded
// RUN: %t.guarded | FileCheck %s
// CHECK: 0
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <weavec.h>
struct P {
  std::string s;
};
class E {
public:
  E(P &WEAVEC_ESCAPES p, int n) : p(&p) {}
  P *p;
};
class F {
public:
  explicit F(P *WEAVEC_ESCAPES p) : p(p) {}
  P *p;
};
int ok9() {
  P p;
  auto e = std::make_shared<E>(p, 1);
  return e->p->s.size();
}
int ok10() {
  P p;
  std::vector<E> v;
  v.emplace_back(p, 1);
  return v[0].p->s.size();
}
int ok21() {
  P p;
  std::optional<E> v;
  v.emplace(p, 1);
  return v->p->s.size();
}
int ok22() {
  P p;
  std::map<int, E> v;
  v.try_emplace(1, p, 1);
  return v.at(1).p->s.size();
}
int ok23() {
  P p;
  auto e = std::make_unique<F>(&p);
  return e->p->s.size();
}
int ok24() {
  P p;
  std::vector<F> v;
  v.emplace_back(&p);
  return v[0].p->s.size();
}
int ok25() {
  P p;
  std::map<int, std::vector<E>> v;
  v[1].emplace_back(p, 1);
  return v.at(1)[0].p->s.size();
}
int main() {
  std::printf("%zu\n",
              static_cast<std::size_t>(ok9() + ok10() + ok21() + ok22() +
                                       ok23() + ok24() + ok25()));
}
