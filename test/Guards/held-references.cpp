// RFC 0048, amendment 32: a reference in a tuple or a struct is believed to be to
// an object, wherever it is read; each way of making one from an iterator, a
// pointer or an index that is wrong stops where it is made. Each case runs in a
// process of its own, first with what is right.
// UNSUPPORTED: libcxx-before-20
// RUN: %weavec_cxx -std=c++20 -w -O2 -fweavec-safe %s -o %t
// RUN: %t 2>/dev/null | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -w -O1 -fweavec-safe %s -o %t.o1
// RUN: %t.o1 2>/dev/null | FileCheck %s
// CHECK-NOT: case
// CHECK: 36 cases
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <tuple>
#include <utility>
#include <vector>
#include <sys/wait.h>
#include <unistd.h>
#include <weavec.h>

struct P {
  long x = 1;
  long y = 1;
};
struct S {
  P l[2];
  long k[4] = {7, 0, 7, 0};
};
struct R {
  const P &p;
};
struct RR {
  const P &p;
  const P &q;
};
template <class T> struct Lent {
  T v;
};
template <class... T> struct Row {
  std::tuple<T &...> refs;
  template <std::size_t I> auto &get() const { return std::get<I>(refs); }
};
template <class F> [[gnu::noinline]] long with(F f, const P &p) { return f(p); }
[[gnu::noinline]] std::tuple<const P &, int> item(std::span<const P> s,
                                                  std::size_t i) {
  return {s[i], 1};
}
[[gnu::noinline]] R ritem(std::span<const P> s, std::size_t i) {
  return {s[i]};
}
[[gnu::noinline]] const P &pick(const std::vector<P> &v, std::size_t n) {
  return *(v.begin() + static_cast<long>(n));
}
// clang-format off
[[gnu::noinline]] long run(int which, std::size_t n) {
  S s; std::vector<P> v(2); const P *e = s.l + n;
  switch (which) {
  case 0: { auto [p, k] = item(v, n); return p.y; }
  case 1: { auto [p] = ritem(v, n); return p.y; }
  case 2: { std::tuple<const P &> t(*e); return std::get<0>(t).y; }
  case 3: { auto t = std::tie(*e); return std::get<0>(t).y; }
  case 4: { R r{*e}; return r.p.y; }
  case 5: { RR r{s.l[0], s.l[n]}; auto &[a, b] = r; return a.y * b.y; }
  case 6: { auto t = std::forward_as_tuple(s.l[0], *e); return std::get<1>(t).y; }
  case 7: { Lent<const P &> r{e[0]}; return r.v.y; }
  case 8: { std::pair<const P &, int> r(*e, 1); return r.first.y; }
  case 9: { std::array<R, 2> a{R{s.l[0]}, R{s.l[n]}}; long t = 1; for (auto &[p] : a) t *= p.y; return t; }
  case 10: { auto f = [&r = *e] { return r.y; }; return f(); }
  case 11: { std::vector<std::reference_wrapper<const P>> w; w.push_back(*e); return w[0].get().y; }
  case 12: { auto w = std::cref(*e); const P &r = w; return r.y; }
  case 13: { std::optional<R> o; o.emplace(*e); return o->p.y; }
  case 14: { auto it = v.begin() + static_cast<long>(n); R r{*it}; return r.p.y; }
  case 15: { std::map<int, P> m; m[1]; auto it = m.find(static_cast<int>(n)); std::tuple<const P &> t(it == m.end() && n == 7 ? s.l[0] : it->second); return std::get<0>(t).y; }
  case 16: { auto it = v.begin() + static_cast<long>(n); std::tuple<const P &> t(*it); auto [p] = t; return p.y; }
  case 17: { std::optional<P> o; if (n == 1) o.emplace(); std::tuple<const P &> t(*o); return std::get<0>(t).y; }
  case 18: { std::unique_ptr<P> o; if (n == 1) o = std::make_unique<P>(); std::tuple<const P &> t(*o); return std::get<0>(t).y; }
  case 19: { std::vector<std::tuple<const P &>> w; w.emplace_back(*e); return std::get<0>(w[0]).y; }
  case 20: { std::vector<std::tuple<const P &>> w; w.push_back(std::tie(*e)); for (auto [p] : w) return p.y; return 0; }
  case 21: { auto t = std::tuple_cat(std::tie(s.l[0]), std::tie(*e)); return std::get<1>(t).y; }
  case 22: { auto t = std::make_tuple(std::cref(*e)); return std::get<0>(t).y; }
  case 23: { std::pair<const P &, const P &> q(s.l[0], *e); std::tuple<const P &, const P &> t = q; return std::get<1>(t).y; }
  case 24: { Row<const P> r{{*e}}; return r.get<0>().y; }
  case 25: { return std::apply([](const P &a, const P &b) { return a.y * b.y; }, std::forward_as_tuple(s.l[0], s.l[n])); }
  case 26: { std::tuple<const P &> t(pick(v, n)); return std::get<0>(t).y; }
  case 27: { std::list<P> d(1); auto it = d.begin(); if (n == 2) ++it; std::tuple<const P &> t(*it); return std::get<0>(t).y; }
  case 28: { auto f = [t = std::tuple<const P &>(*e)] { return std::get<0>(t).y; }; return f(); }
  case 29: { const P *q = e; auto t = std::tie(*q); return with([&](const P &) { return std::get<0>(t).y; }, s.l[0]); }
  case 30: { std::map<int, std::tuple<const P &>> w; w.emplace(1, std::tie(*e)); return std::get<0>(w.at(1)).y; }
  case 31: { std::array<const P *, 2> a{s.l, nullptr}; std::tuple<const P &> t(*a[n - 1]); return std::get<0>(t).y; }
  case 32: { std::tuple<const P &> t(v.at(0)); auto &[p] = t; std::tuple<const P &> u(*(&p + (n - 1) * 2)); return std::get<0>(u).y; }
  case 33: { std::tuple<const P &> t(std::span<const P>(s.l, 2).subspan(0)[n]); return std::get<0>(t).y; }
  case 34: { std::tuple<const P &> t(*std::next(v.begin(), static_cast<long>(n))); return std::get<0>(t).y; }
  case 35: { std::tuple<const P &> t(n == 1 ? s.l[0] : *std::max_element(v.end(), v.end(), [](const P &a, const P &b) { return a.x < b.x; })); return std::get<0>(t).y; }
  default: return 0;
  }
}
// clang-format on

WEAVEC_UNSAFE static int statusOf(int which, std::size_t n) {
  const pid_t child = fork();
  if (child == 0)
    _exit(run(which, n) == 1 ? 0 : 1);
  int status = 0;
  waitpid(child, &status, 0);
  return status;
}
WEAVEC_UNSAFE int main() {
  constexpr int Cases = 36;
  for (int which = 0; which < Cases; ++which) {
    if (statusOf(which, 1) != 0)
      std::printf("case %d stops though it is right\n", which);
    if (!WIFSIGNALED(statusOf(which, 2)))
      std::printf("case %d is not stopped\n", which);
  }
  std::printf("%d cases\n", Cases);
  return 0;
}
