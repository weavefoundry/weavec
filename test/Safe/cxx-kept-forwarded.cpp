// RFC 0053 amendment 92: an argument that a template of the library
// (std::make_shared, emplace_back) gives to a constructor of the program that
// keeps its address is kept.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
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
void no1(P &p) { auto e = std::make_shared<E>(p, 1); } // expected-error {{the address of 'p' is kept by 'make_shared', and 'no1' only borrows it [weavec-safe:escape]}}
void no2(P &p) { auto e = std::make_unique<E>(p, 1); } // expected-error {{the address of 'p' is kept by 'make_unique', and 'no2' only borrows it [weavec-safe:escape]}}
void no3(P &p) {
  std::vector<E> v;
  v.emplace_back(p, 1); // expected-error {{the address of 'p' is kept by 'emplace_back', and 'no3' only borrows it [weavec-safe:escape]}}
}
void no4(P &p) {
  std::optional<E> v;
  v.emplace(p, 1); // expected-error {{the address of 'p' is kept by 'emplace', and 'no4' only borrows it [weavec-safe:escape]}}
}
void no5(P &p) {
  std::map<int, E> v;
  v.try_emplace(1, p, 1); // expected-error {{the address of 'p' is kept by 'try_emplace', and 'no5' only borrows it [weavec-safe:escape]}}
}
void no6(P &p) { auto e = std::make_unique<F>(&p); } // expected-error {{the address of 'p' is kept by 'make_unique', and 'no6' only borrows it [weavec-safe:escape]}}
void no7(P &p) { E e(p, 1); } // expected-error {{the address of 'p' is kept by 'E', and 'no7' only borrows it [weavec-safe:escape]}}
void no8(P &p) {
  std::vector<F> v;
  v.emplace_back(&p); // expected-error {{the address of 'p' is kept by 'emplace_back', and 'no8' only borrows it [weavec-safe:escape]}}
}
class G {
public:
  G(P &p) : n(p.s.size()) {}
  std::size_t n;
};
void ok11(P &p) {
  auto e = std::make_shared<G>(p);
  std::vector<G> v;
  v.emplace_back(p);
}
void ok12(const std::string &p) {
  auto e = std::make_shared<P>(p);
  std::vector<P> v;
  v.emplace_back(p);
}
class H {
public:
  std::unique_ptr<E> no13() { return std::make_unique<E>(p, 1); } // expected-error {{'this' is kept by 'make_unique', and 'no13' only borrows it [weavec-safe:escape]}}
  P p;
};
