// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 267: a member that is a reference to a 'std::function'
// shows that its object borrows it.

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>
#include <weavec.h>
namespace here {
using F = std::function<int(int)>;
class Solver {
public:
  Solver(std::span<const int> values, const F &measure)
      : values_(values), measure_(measure) {}
  int run() const {
    int sum = 0;
    for (int v : values_)
      sum += measure_(v);
    return sum;
  }

private:
  std::span<const int> values_;
  const F &measure_;
};
struct Plain {
  const F &f;
  int run() const { return f(1); }
};
class Far {
public:
  Far(const F &f);
  int run() const;

private:
  const F &f_;
};
class Copies {
public:
  // expected-error@+1 {{'f_' would keep 'f', which may hold borrows of its caller's locals [weavec-safe:escape]}}
  explicit Copies(const F &f) : f_(f) {}

private:
  F f_;
};
int a(std::span<const int> v, const F &f) { return Solver(v, f).run(); }
int b(std::span<const int> v, const F &f) {
  Solver s(v, f);
  return s.run();
}
// expected-error@+1 {{what is returned points into 'f', which the declaration of 'c' does not show [weavec-safe:escape]}}
Solver c(std::span<const int> v, const F &f) { return Solver(v, f); }
Solver d(std::span<const int> v, const F &f WEAVEC_LIFETIMEBOUND) {
  return Solver(v, f);
}
int e(std::span<const int> v) {
  F f = [](int i) { return i; };
  Solver s(v, f);
  {
    int k = 1;
    f = [&k](int) { return k; };
  }
  // expected-error@+1 {{'s' points into 'k', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return s.run();
}
int g(std::span<const int> v) {
  int k = 2;
  F f = [&k](int i) { return i + k; };
  Solver s(v, f);
  k = 3;
  return s.run();
}
int h(std::span<const int> v) {
  std::vector<int> w{1};
  F f = [&w](int i) { return i + w[0]; };
  Solver s(v, f);
  w.push_back(1);
  return s.run();
}
int i(std::span<const int> v) {
  std::vector<int> w{1};
  F f = [p = &w[0]](int i) { return i + *p; };
  Solver s(v, f);
  w.push_back(1);
  // expected-error@+1 {{'s' points into 'w', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  return s.run();
}
Solver j(std::span<const int> v) {
  F f = [](int i) { return i; };
  // expected-error@+1 {{what is returned points into 'f', which does not outlive the function [weavec-safe:escape]}}
  return Solver(v, f);
}
int k(std::span<const int> v) {
  Solver s(v, [](int i) { return i; });
  // expected-error@+1 {{'s' points into a temporary 'F', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return s.run();
}
int l(const F &f) {
  Plain p{f};
  return p.run();
}
Plain m(const F &f) { return Plain{f}; }
int n(const F &f) {
  Far p{f};
  return p.run();
}
Far o(const F &f) { return Far{f}; }
struct Holds {
  std::vector<Solver> all;
  // expected-error@+1 {{'this->all' would keep 'f', which may hold borrows of its caller's locals [weavec-safe:escape]}}
  void add(std::span<const int> v, const F &f) { all.emplace_back(v, f); }
};
int q(std::span<const int> v) {
  std::optional<Solver> s;
  {
    F f = [](int i) { return i; };
    s.emplace(v, f);
  }
  // expected-error@+1 {{'s' points into 'f', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return s->run();
}
int r(std::span<const int> v, const F &f) {
  auto s = std::make_unique<Solver>(v, f);
  return s->run();
}
} // namespace here
namespace elsewhere {
using F = std::function<int(int)>;
struct Plain {
  const F &f;
  int run() const { return f(1); }
};
class Far {
public:
  Far(const F &f);
  int run() const;

private:
  const F &f_;
};
class Solver {
public:
  Solver(std::span<const int> values, const F &measure)
      : values_(values), measure_(measure) {}
  int run() const;

private:
  std::span<const int> values_;
  const F &measure_;
};
Plain m(const F &f);
Far o(const F &f);
Solver s(std::span<const int> v, const F &f);
int a() {
  Plain p = m([](int i) { return i; });
  // expected-error@+1 {{'p' points into a temporary 'F', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return p.run();
}
int b() {
  Far p = o([](int i) { return i; });
  // expected-error@+1 {{'p' points into a temporary 'F', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return p.run();
}
int c(std::span<const int> v) {
  Solver p = s(v, [](int i) { return i; });
  return p.run();
}
int d() {
  int k = 0;
  F f = [&k](int i) { return i + k; };
  Far p = o(f);
  return p.run();
}
int e() {
  F f;
  Far p = o(f);
  {
    int k = 0;
    f = [&k](int i) { return i + k; };
  }
  // expected-error-re@+1 {{'p' points into {{('f', which 'operator=' may have changed|'k', whose lifetime has ended)}} [weavec-safe:stale-borrow]}}
  return p.run();
}
Plain g(const F &f) { return m(f); }
int h() {
  Plain p = g([](int i) { return i; });
  // expected-error@+1 {{'p' points into a temporary 'F', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return p.run();
}
} // namespace elsewhere
