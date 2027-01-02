// RFC 0053 (amendment 65): a view of callables (a `std::span` of them) borrows
// the place they are in; it is not a callable that a function keeps.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
#include <functional>
#include <span>
#include <vector>
using F = std::function<int(int)>;
int run(int x, std::span<const F> rest) { return rest.empty() ? x : rest.front()(x) + run(x, rest.subspan(1)); }
struct R { std::vector<F> all; int go(int x) const { return run(x, all); } int two(int x) { return run(x, all); } };
struct K { std::span<const F> kept; explicit K(std::span<const F> k) : kept(k) {} void set(std::span<const F> k) { kept = k; } };
int k1(const std::vector<F> &v) { K k(v); return k.kept[0](1); }
int k2(std::vector<F> v) { K k(v); v.clear(); return k.kept[0](1); } // expected-error {{'k' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int k3(K &k, std::vector<F> v) { k.set(v); return 1; } // expected-error {{a borrow of 'v' is stored in 'k', which outlives it [weavec-safe:escape]}}
std::vector<std::span<const F>> global_like(std::span<const F> f) { return {f}; }
int local(int n) {
  F add = [n](int x) { return x + n; };
  std::vector<F> all{add};
  return run(n, all);
}
std::span<const F> given(int n) {
  std::vector<F> all{[n](int x) { return x + n; }};
  return all; // expected-error {{what is returned points into 'all', which does not outlive the function [weavec-safe:escape]}}
}
