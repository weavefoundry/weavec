// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// C++23's member operators with no implicit object: a `static` one
// (`Pick()(1, v)`), which a call gives an object that it does not use, and one
// whose object is a parameter (`this Self &&self`). Each argument is the one of
// its own parameter (RFC 0053, amendment 173).
#include <weavec.h>

#include <memory>
#include <string>
#include <vector>
using Vs = std::vector<std::string>;
void use(const std::string &s);
struct First {
  static const std::string &operator()(const Vs &v WEAVEC_LIFETIMEBOUND) {
    return v[0];
  }
};
struct Pick {
  static const std::string &operator()(int n,
                                       const Vs &v WEAVEC_LIFETIMEBOUND) {
    return v[std::size_t(n)];
  }
};
struct Add {
  static void operator()(Vs &v, const std::string &s) {
    v.push_back(s);
    v.push_back(s);
  }
};
struct Take {
  static void operator()(std::unique_ptr<int> p) { (void)p; }
};
struct Clear {
  static void operator()(Vs &v) { v.clear(); }
};
struct At {
  static const std::string &operator[](const Vs &v WEAVEC_LIFETIMEBOUND,
                                       std::size_t i) {
    return v[i];
  }
};
struct Keep {
  const std::string *p = nullptr;
};
struct Store {
  static void operator()(Keep &k, const std::string &WEAVEC_ESCAPES s) {
    k.p = &s;
  }
};
void s1(Vs &v) {
  const auto &s = First()(v);
  v.clear();
  use(s); // expected-error {{'s' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void s2(Vs &v) {
  const auto &s = Pick()(1, v);
  v.clear();
  use(s); // expected-error {{'s' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void s3(Vs &v) {
  Add()(v, v[0]); // expected-error {{'v[0]' points into 'v', which 'operator()' may change [weavec-safe:call-alias]}}
}
void s4() {
  auto p = std::make_unique<int>(1);
  Take()(std::move(p));
  *p = 3; // expected-error {{'p' is used after it was moved [weavec-safe:owner-moved]}}
}
void s5(Vs &v) {
  const auto &s = v[0];
  Clear()(v);
  use(s); // expected-error {{'s' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
}
void s6(Vs &v) {
  const auto &s = At()[v, 0];
  v.clear();
  use(s); // expected-error {{'s' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void s7(Vs &v) {
  const auto f = [](const Vs &w) static -> const std::string & { return w[0]; };
  const auto &s = f(v);
  v.clear();
  use(s); // expected-error {{'s' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void s8(Vs &v) {
  const auto f = [](int, Vs &w) static { w.clear(); };
  const auto &s = v[0];
  f(1, v);
  use(s); // expected-error {{'s' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
}
const std::string &s9() {
  Vs v;
  return First()(v); // expected-error {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
}
const std::string &sa() {
  return First()(Vs{"a"}); // expected-error {{what is returned points into a temporary 'Vs', which does not outlive the function [weavec-safe:escape]}}
}
int *sb(std::vector<int> &v) {
  const auto f = [](std::vector<int> &w) static { return &w[0]; };
  return f(v);
}
struct Bag {
  Vs v;
  const std::string &operator()(this const Bag &self, int n) {
    return self.v[std::size_t(n)];
  }
  const std::string &at(this const Bag &self, int n) {
    return self.v[std::size_t(n)];
  }
  void operator+=(this Bag &self, const std::string &s) {
    self.v.push_back(s);
    self.v.push_back(s);
  }
  void clear(this Bag &self) { self.v.clear(); }
  template <class Self>
  auto &&first(this Self &&self) {
    return self.v[0];
  }
  auto take(this Bag self) { return self.v; }
};
void t1(Bag &b) {
  const auto &s = b(1);
  b.clear();
  use(s); // expected-error {{'s' was taken from 'b' before the call to 'clear', which may change what 'b' owns [weavec-safe:stale-borrow]}}
}
void t2(Bag &b) {
  const auto &s = b.at(1);
  b.clear();
  use(s); // expected-error {{'s' was taken from 'b' before the call to 'clear', which may change what 'b' owns [weavec-safe:stale-borrow]}}
}
void t3(Bag &b) {
  b += b.v[0]; // expected-error {{'b.v[0]' points into 'b', which 'operator+=' may change [weavec-safe:call-alias]}}
}
void t4(Bag &b) {
  auto &s = b.first();
  b.clear();
  use(s); // expected-error {{'s' was taken from 'b' before the call to 'clear', which may change what 'b' owns [weavec-safe:stale-borrow]}}
}
const std::string &t5() {
  Bag b;
  return b(1); // expected-error {{what is returned points into 'b', which does not outlive the function [weavec-safe:escape]}}
}
const std::string &t6() {
  return Bag().at(1); // expected-error {{what is returned points into a temporary 'Bag', which does not outlive the function [weavec-safe:escape]}}
}
const std::string &t7(const Bag &b) {
  return b.at(1);
}
void t8(Bag &b) {
  Bag c = b;
  auto v = std::move(c).take();
  use(v[0]);
  c = b;
  use(c.v[0]);
}
void t9(Bag b) {
  auto v = std::move(b).take();
  use(b.v[0]); // expected-error {{'b' is used after it was moved [weavec-safe:owner-moved]}}
}
int ta(int n) {
  auto f = [](this auto self, int k) -> int {
    return k <= 1 ? 1 : k * self(k - 1);
  };
  return f(n);
}
void tb(Vs &v) {
  auto f = [&v](this auto, int k) {
    v.clear();
    (void)k;
  };
  const auto &s = v[0];
  f(1);
  use(s); // expected-error {{'s' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}
void tc(Vs &v) {
  auto f = [](this auto, Vs &w) { w.clear(); };
  const auto &s = v[0];
  f(v);
  use(s); // expected-error {{'s' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
}
