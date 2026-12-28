// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// A lambda returns a reference into what it captured with an initializer
// (`[v = make()]`), which is a part of it, as a copy is: its callers take the
// result to point into the lambda (RFC 0053, amendment 174).
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
using Vs = std::vector<std::string>;
Vs make();
void use(const std::string &s);
void use(std::string_view s, int);
void a2() {
  auto f = [v = make()](int n) -> const std::string & {
    return v[std::size_t(n)];
  };
  const auto &s = f(0);
  use(s);
}
void a3() {
  auto f = [v = make()]() mutable -> std::string & { return v[0]; };
  const auto &s = f();
  use(s);
}
auto a4() {
  return
      [v = make()](int n) -> const std::string & { return v[std::size_t(n)]; };
}
void a5() {
  const std::string &s = a4()(0);
  use(s); // expected-error {{'s' points into a temporary lambda, which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
const std::string &a6() {
  auto f = [v = make()]() -> const std::string & { return v[0]; };
  return f(); // expected-error {{what is returned points into 'f', which does not outlive the function [weavec-safe:escape]}}
}
void a7() {
  const std::string *p = nullptr;
  {
    auto f = [v = make()]() -> const std::string & { return v[0]; };
    p = &f();
  }
  use(*p); // expected-error {{'p' points into 'f', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
void a8() {
  auto f = [v = make()]() mutable -> std::string & {
    v.push_back("a");
    return v[0];
  };
  const auto &s = f();
  f();
  use(s); // expected-error {{'s' points into 'f', which 'operator()' may have changed [weavec-safe:stale-borrow]}}
}
void b1() {
  auto f = [p = std::make_unique<Vs>(make())]() -> const std::string & {
    return (*p)[0];
  };
  const auto &s = f();
  {
    auto g = std::move(f);
  }
  use(s); // expected-error {{'s' points into 'f', which was moved [weavec-safe:stale-borrow]}}
}
void b3() {
  auto f = [v = make()]() -> const Vs & { return v; };
  const auto &s = f();
  auto g = std::move(f);
  use(s[0]); // expected-error {{'s' points into 'f', which was moved [weavec-safe:stale-borrow]}}
}
void b5() {
  auto f = [s = std::string("a")]() -> std::string_view { return s; };
  std::string_view w;
  {
    auto g = f;
    w = g();
  }
  use(w, 1); // expected-error {{'w' points into 'g', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
void b6() {
  std::string_view w = [s = std::string("a")]() -> std::string_view {
    return s;
  }();
  use(w, 1); // expected-error {{'w' points into a temporary lambda, which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
void b7() {
  std::function<std::string_view()> f =
      [s = std::string("a")]() -> std::string_view { return s; };
  auto w = f();
  f = nullptr;
  use(w, 1); // expected-error {{'w' points into 'f', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
void b8() {
  std::function<const std::string &()> f =
      [s = std::string("a")]() -> const std::string & { return s; };
  const auto &w = f();
  use(w);
}
void b9() {
  auto f = [s = std::string("a")]() { return std::string_view(s); };
  auto w = f();
  use(w, 1);
}
template <class F>
const std::string &call(F f) {
  return f();
}
template <class F>
const std::string &run(const F &f [[clang::lifetimebound]]) {
  return f();
}
void c2() {
  const auto &s = run([v = make()]() -> const std::string & { return v[0]; });
  use(s); // expected-error {{'s' points into a temporary lambda, which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
void c3() {
  std::string_view w;
  auto g = [&w] {
    auto f = [s = std::string("a")]() -> std::string_view { return s; };
    w = f(); // expected-error {{a borrow of 'f' is stored in 'w', which outlives it [weavec-safe:escape]}}
  };
  g();
  use(w, 1);
}
struct K {
  std::function<std::string_view()> f;
  std::string_view get() { return f(); }
};
void c4() {
  std::string_view w;
  {
    K k{[s = std::string("a")]() -> std::string_view { return s; }};
    w = k.get();
  }
  use(w, 1); // expected-error {{'w' points into 'k', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
