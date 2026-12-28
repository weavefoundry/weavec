// RFC 0056 amendment 74: a pointer to a struct that no declaration of the
// program says points to an object (what a lambda captured, a reference or a
// pointer to a pointer leads to, a part of a `std::pair`, an element of a view)
// may be where an array ends; it is compared where it is read, and one that is
// stored in a member, a container or a local array is compared there. Here the
// array is a member, and what follows it are other members of the object, which
// no shadow tells apart. Each case runs in its own process: with a pointer to
// an element it gives its value, with the array's end it stops.
// RUN: %weavec_cxx -std=c++20 -O2 -w -fweavec-safe %s -o %t.2
// RUN: %t.2 2>%t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=REPORT < %t.err
// RUN: %weavec_cxx -std=c++20 -O1 -w -fweavec-safe %s -o %t.1
// RUN: %t.1 2>/dev/null | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe-checks=bounds -w -fweavec-safe %s -o %t.0
// RUN: %t.0 2>/dev/null | FileCheck %s
// CHECK-NOT: ran past
// CHECK: 56 cases
// REPORT-NOT: memory-fault
// REPORT: weavec: {{pointer-out-of-bounds|bounds-conversion}} at {{.*}}array-ends.cpp:
// REPORT-NOT: memory-fault
#include <weavec.h>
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
#include <sys/wait.h>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>
static const long one = 1;
struct P { long x = 1; const long *y = &one; [[gnu::noinline]] long get() const { return *y; } };
struct S { P l[2]; long k[4] = {0, 0x4141414141, 0, 0x4242424242}; };
struct A { std::array<P, 2> l; long k[4] = {0, 0x4141414141, 0, 0x4242424242}; };
struct H { const P *p; };
template <class T> struct Box { T v; template <class U> explicit Box(U &&u) : v(std::forward<U>(u)) {} long get() const { return *v->y; } };
struct Moved { const P *v; explicit Moved(const P *&&u) : v(u) {} };
struct Assigned { const P *v; explicit Assigned(const P *&&u) { v = u; } };
template <class T> struct Lent { T v; explicit Lent(const T &u) : v(u) {} };
[[gnu::noinline]] long first(std::span<const P *> s) { return *s[0]->y; }
[[gnu::noinline]] long each(std::span<const P *> s) { long t = 0; for (const P *p : s) t += *p->y; return t; }
[[gnu::noinline]] long element(const P **pp) { const P **q = pp; return *q[0]->y; }
template <class T> struct Cup { T v; };
[[gnu::noinline]] long usep(const P *const &p) { return *p->y; }
[[gnu::noinline]] long usepp(const P *const *p) { return *(*p)->y; }
[[gnu::noinline]] long usev(const std::vector<const P *> &v) { return *v.back()->y; }
[[gnu::noinline]] long usepair(const std::pair<const P *, const P *> &v) { return *v.second->y; }
[[gnu::noinline]] std::pair<const P *, const P *> range(const S &WEAVEC_ESCAPES s, int n) { return {s.l, s.l + n}; }
template <class... T> [[gnu::noinline]] long sum(T &&...p) { return (*p->y + ...); }
template <class F> [[gnu::noinline]] long call(F &&f) { return f(); }
[[gnu::noinline]] long run(int c, int n) {
  S s; A a; const P *e = s.l + n;
  switch (c) {
  case 0: return call([&] { return *e->y; });
  case 1: return call([e] { return *e->y; });
  case 2: return usep(e);
  case 3: return usepp(&e);
  case 4: { std::vector<const P *> z; z.push_back(e); return usev(z); }
  case 5: { std::vector<const P *> z(3, e); return usev(z); }
  case 6: { std::vector<const P *> z; z.assign(3, e); return usev(z); }
  case 7: { std::vector<const P *> z; z.resize(3, e); return usev(z); }
  case 8: { std::vector<const P *> z{s.l, e}; return usev(z); }
  case 9: { std::vector<const P *> z(3); std::fill(z.begin(), z.end(), e); return usev(z); }
  case 10: { const P *w[2] = {s.l, e}; std::vector<const P *> z(std::begin(w), std::end(w)); return usev(z); }
  case 11: { std::vector<const P *> z(3); std::generate(z.begin(), z.end(), [&] { return e; }); return usev(z); }
  case 12: { std::map<int, const P *> z; z[1] = e; return *z[1]->y; }
  case 13: { std::map<int, const P *> z; z.emplace(1, e); return *z.at(1)->y; }
  case 14: { std::map<int, const P *> z; z.insert({1, e}); return *z.at(1)->y; }
  case 15: { std::map<int, const P *> z; z.try_emplace(1, e); return *z.at(1)->y; }
  case 16: { std::list<const P *> z; z.push_front(e); return *z.front()->y; }
  case 17: return usepair({s.l, e});
  case 18: return usepair(range(s, n));
  case 19: { auto [b, f] = range(s, n); (void)b; return *f->y; }
  case 20: { auto r = range(s, n); auto &[b, f] = r; (void)b; return call([&g = f] { return *g->y; }); }
  case 21: { std::tuple<const P *, int> t{e, 1}; return *std::get<0>(t)->y; }
  case 22: { std::tuple<const P *, int> t{e, 1}; return std::get<0>(t)->get(); }
  case 23: { std::optional<const P *> t = e; return *(*t)->y; }
  case 24: { std::optional<const P *> t = e; return *t.value()->y; }
  case 25: { std::variant<int, const P *> t = e; return *std::get<1>(t)->y; }
  case 26: { H h{s.l}; std::swap(h.p, e); return *h.p->y; }
  case 27: { H h{s.l}; (void)std::exchange(h.p, e); return *h.p->y; }
  case 28: { Box<const P *> h(e); return h.get(); }
  case 29: { Cup<const P *> h{e}; return *h.v->y; }
  case 30: { auto h = std::make_unique<H>(e); return *h->p->y; }
  case 31: return sum(e, s.l);
  case 32: { auto f = std::find_if(a.l.begin(), a.l.end(), [](const P &q) { return q.x == 77; }); return n == 1 ? 1 : call([&] { return *f->y; }); }
  case 33: { const P *f = a.l.data() + n; return usep(f); }
  case 34: { std::function<long()> f = [e] { return *e->y; }; return f(); }
  case 35: { std::function<long(const P *)> f = [](const P *q) { return *q->y; }; return f(e); }
  case 36: { std::function<const P *()> f = [&] { return e; }; return *f()->y; }
  case 37: { const P *f = std::max(e, static_cast<const P *>(s.l)); return *f->y; }
  case 38: { const P *f = s.l; for (int i = 0; i < n; ++i) f = std::next(f); return usep(f); }
  case 39: { std::deque<const P *> z; z.emplace_back(e); return *z.back()->y; }
  case 40: { std::vector<H> z; z.emplace_back(e); return *z.back().p->y; }
  case 41: { std::vector<const P *> z; std::vector<const P *> w(1, s.l); z = {e}; return usev(z); }
  case 42: { std::reference_wrapper<const P *> r(e); return *r.get()->y; }
  case 43: { auto g = [f = e] { return *f->y; }; auto h = g; return call(h); }
  case 44: { std::vector<std::pair<int, const P *>> z; z.emplace_back(1, e); return *z.back().second->y; }
  case 45: { std::vector<std::pair<int, const P *>> z; z.push_back({1, e}); for (auto &[k, q] : z) { (void)k; return *q->y; } return 0; }
  case 46: { std::vector<const P *> z; std::vector<const P *> w(1); std::replace(w.begin(), w.end(), static_cast<const P *>(nullptr), e); return usev(w); }
  case 47: { const P *f = std::lower_bound(s.l, s.l + n, 99, [](const P &q, int k) { return q.x < k; }); return call([&] { return f->get(); }); }
  case 48: { auto z = std::to_array<const P *>({s.l, e}); return *z[1]->y; }
  case 49: { std::array<const P *, 2> z; z.fill(e); return *z[1]->y; }
  case 50: { Moved h(std::move(e)); return *h.v->y; }
  case 51: { Assigned h(std::move(e)); return *h.v->y; }
  case 52: { Lent<const P *> h(e); return *h.v->y; }
  case 53: return first(std::span<const P *>(&e, 1));
  case 54: return each(std::span<const P *>(&e, 1));
  case 55: return element(&e);
  }
  return -1;
}

WEAVEC_GUARDED int main() {
  constexpr int cases = 56;
  for (int c = 0; c < cases; ++c)
    for (int n = 1; n < 3; ++n) {
      std::fflush(stdout);
      const pid_t child = fork();
      if (child == 0)
        _exit(run(c, n) != 0 ? 0 : 1);
      int status = 0;
      waitpid(child, &status, 0);
      const bool stopped = WIFSIGNALED(status);
      if (n == 1 && (stopped || WEXITSTATUS(status) != 0))
        std::printf("case %d ran past its element\n", c);
      if (n == 2 && !stopped)
        std::printf("case %d ran past the array\n", c);
    }
  std::printf("%d cases\n", cases);
}
