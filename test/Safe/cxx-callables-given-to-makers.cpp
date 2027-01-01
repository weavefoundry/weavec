// RFC 0053 amendment 274: a callable that the library gives to a
// constructor of the program: one that takes it as const does not change
// it, and may call it; and a kept reference to one is good after it was
// assigned.
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
using F = std::function<int(int)>;
class Runs {
public:
  Runs(int v, const F &f) : n_(f(v)) {}
  int get() const { return n_; }

private:
  int n_;
};
int b1() {
  std::vector<int> all{1, 2};
  F f = [&all](int i) {
    all.clear();
    return i;
  };
  const int &first = all[0];
  std::optional<Runs> r;
  r.emplace(1, f);
  // expected-error@+1 {{'first' was taken from 'all' before the call to 'emplace', which may call 'f', which may change what 'f' holds, 'all' [weavec-safe:stale-borrow]}}
  return first;
}
int b2() {
  std::vector<int> all{1, 2};
  F f = [&all](int i) {
    all.clear();
    return i;
  };
  const int &first = all[0];
  std::optional<Runs> r;
  r.emplace(1, std::cref(f));
  // expected-error@+1 {{'first' was taken from 'all' before the call to 'cref', which may call 'f', which changes 'all' [weavec-safe:stale-borrow]}}
  return first;
}
int b3() {
  std::vector<int> all{1, 2};
  F f = [&all](int i) {
    all.clear();
    return i;
  };
  const int &first = all[0];
  auto r = std::make_unique<Runs>(1, f);
  // expected-error@+1 {{'first' was taken from 'all' before the call to 'make_unique', which may call 'f', which may change what 'f' holds, 'all' [weavec-safe:stale-borrow]}}
  return first;
}
int b4() {
  std::vector<int> all{1, 2};
  F f = [&all](int i) {
    all.clear();
    return i;
  };
  const int &first = all[0];
  auto r = std::make_optional<Runs>(1, f);
  // expected-error@+1 {{'first' was taken from 'all' before the call to 'make_optional', which may call 'f', which may change what 'f' holds, 'all' [weavec-safe:stale-borrow]}}
  return first;
}
int b5() {
  std::vector<int> all{1, 2};
  F f = [&all](int i) {
    all.clear();
    return i;
  };
  const int &first = all[0];
  std::vector<Runs> r;
  r.emplace_back(1, f);
  // expected-error@+1 {{'first' was taken from 'all' before the call to 'emplace_back', which may call 'f', which may change what 'f' holds, 'all' [weavec-safe:stale-borrow]}}
  return first;
}
int b6() {
  std::vector<int> all{1, 2};
  F f = [&all](int i) {
    all.clear();
    return i;
  };
  const int &first = all[0];
  std::vector<Runs> r;
  r.push_back(Runs(1, f));
  // expected-error@+1 {{'first' was taken from 'all' before the call to 'Runs', which may call 'f', which changes 'all' [weavec-safe:stale-borrow]}}
  return first;
}
int b7() {
  std::vector<int> all{1, 2};
  F f = [&all](int i) {
    all.clear();
    return i;
  };
  const int &first = all[0];
  std::invoke(f, 1);
  // expected-error@+1 {{'first' was taken from 'all' before the call to 'invoke', which may call 'f', which may change what 'f' holds, 'all' [weavec-safe:stale-borrow]}}
  return first;
}
int b8() {
  std::vector<int> all{1, 2};
  F f = [&all](int i) {
    all.clear();
    return i;
  };
  const int &first = all[0];
  auto r = std::make_shared<Runs>(1, f);
  // expected-error@+1 {{'first' was taken from 'all' before the call to 'make_shared', which may call 'f', which may change what 'f' holds, 'all' [weavec-safe:stale-borrow]}}
  return first;
}
int b9() {
  std::vector<int> all{1, 2};
  auto f = [&all](int i) {
    all.clear();
    return i;
  };
  const int &first = all[0];
  auto r = std::make_unique<Runs>(1, f);
  // expected-error@+1 {{'first' was taken from 'all' before the call to 'make_unique', which may call 'f', which changes 'all' [weavec-safe:stale-borrow]}}
  return first;
}
int b10(const F &f, std::vector<int> &all) {
  const int &first = all[0];
  auto r = std::make_unique<Runs>(1, f);
  return first;
}
int c1() {
  std::vector<int> all{1, 2};
  F f = [&all](int i) {
    all.clear();
    return i;
  };
  const int &first = all[0];
  auto r = std::make_unique<Runs>(1, std::move(f));
  // expected-error@+1 {{'first' was taken from 'all' before the call to 'make_unique', which may call 'std::move(f)', which may change what 'std::move(f)' holds, 'all' [weavec-safe:stale-borrow]}}
  return first;
}
template <class... A> int each(A &&...given) { return (given(1) + ...); }
int c2() {
  std::vector<int> all{1, 2};
  F f = [&all](int i) {
    all.clear();
    return i;
  };
  F g = [](int i) { return i; };
  const int &first = all[0];
  each(g, std::move(f));
  // expected-error@+1 {{'first' was taken from 'all' before the call to 'each', which may call 'std::move(f)', which may change what 'std::move(f)' holds, 'all' [weavec-safe:stale-borrow]}}
  return first;
}
int c3() {
  std::vector<int> all{1, 2};
  F f = [&all](int i) {
    all.clear();
    return i;
  };
  F g = [](int i) { return i; };
  const int &first = all[0];
  each(g, f);
  // expected-error@+1 {{'first' was taken from 'all' before the call to 'each', which may call 'f', which may change what 'f' holds, 'all' [weavec-safe:stale-borrow]}}
  return first;
}
int c4() {
  std::vector<int> all{1, 2};
  F f = [&all](int i) {
    all.clear();
    return i;
  };
  const int &first = all[0];
  std::vector<std::pair<int, F>> v;
  v.emplace_back(1, f);
  int k = first;
  std::map<int, F> m;
  m.try_emplace(1, f);
  m.emplace(2, std::move(f));
  return k + first;
}
class Solver {
public:
  Solver(std::span<const int> v WEAVEC_LIFETIMEBOUND,
         const F &f WEAVEC_LIFETIMEBOUND)
      : v_(v), f_(f) {}
  int run() const { return f_(1) + static_cast<int>(v_.size()); }

private:
  std::span<const int> v_;
  const F &f_;
};
int q0(std::span<const int> v) {
  std::optional<Solver> s;
  F f = [](int i) { return i; };
  s.emplace(v, f);
  return s->run();
}
int q1(std::span<const int> v) {
  std::optional<Solver> s;
  {
    F f = [](int i) { return i; };
    s.emplace(v, f);
  }
  // expected-error@+1 {{'s' points into 'f', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return s->run();
}
int q2(std::span<const int> v) {
  std::optional<Solver> s;
  F f = [](int i) { return i; };
  s.emplace(v, f);
  f = nullptr;
  return s->run();
}
class Keeps {
public:
  Keeps(std::string_view v WEAVEC_LIFETIMEBOUND,
        const F &f WEAVEC_LIFETIMEBOUND)
      : v_(v), f_(f) {}
  int get() const { return f_(1) + static_cast<int>(v_.size()); }

private:
  std::string_view v_;
  const F &f_;
};
class Changes {
public:
  Changes(std::string_view v, F &f) {
    f = nullptr;
    n_ = static_cast<int>(v.size());
  }
  int get() const { return n_; }

private:
  int n_;
};
int a5() {
  F f = [](int i) { return i; };
  std::vector<Keeps> r;
  r.emplace_back("x", f);
  return r[0].get();
}
int a6() {
  F f = [](int i) { return i; };
  std::optional<Keeps> r;
  r.emplace("x", f);
  f = [](int i) { return i + 1; };
  return r->get(); // maybe
}
int a7() {
  F f = [](int i) { return i; };
  std::optional<Keeps> r;
  r.emplace("x", f);
  std::optional<Changes> c;
  c.emplace("x", f);
  return r->get();
}
int a8() {
  F f = [](int i) { return i; };
  std::optional<Keeps> r;
  {
    std::string t(40, 'x');
    r.emplace(t, f);
  }
  // expected-error@+1 {{'r' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return r->get();
}
class Name {
public:
  explicit Name(
      const std::function<const std::string &()> &g WEAVEC_LIFETIMEBOUND)
      // expected-error@+1 {{'name_' would keep 'g', which may hold borrows of its caller's locals [weavec-safe:escape]}}
      : name_(g()) {}
  std::size_t size() const { return name_.size(); }

private:
  const std::string &name_;
};
std::size_t z1() {
  std::string text(40, 'x');
  std::function<const std::string &()> g = [&text]() -> const std::string & {
    return text;
  };
  Name n(g);
  text = "b";
  return n.size();
}
std::size_t z2() {
  std::function<const std::string &()> g;
  auto shared = std::make_shared<std::string>(40, 'x');
  g = [shared]() -> const std::string & { return *shared; };
  Name n(g);
  shared = nullptr;
  g = nullptr;
  // expected-error@+1 {{'n' points into 'g', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  return n.size();
}
std::size_t z3() {
  std::string text(40, 'x');
  std::function<const std::string &()> g = [text]() -> const std::string & {
    return text;
  };
  Name n(g);
  g = nullptr;
  // expected-error@+1 {{'n' points into 'g', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  return n.size();
}
std::size_t z4() {
  std::string text(40, 'x');
  std::function<const std::string &()> g = [text]() -> const std::string & {
    return text;
  };
  auto n = std::make_unique<Name>(g);
  g = nullptr;
  // expected-error@+1 {{'n' points into 'g', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  return n->size();
}
