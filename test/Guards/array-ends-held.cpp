// RFC 0056 amendment 74: correct programs that hold the end of an array of
// structs in the places that may hold one (two ends given to a container or an
// algorithm, a pair, an optional, a tuple, what a lambda captured, a parameter
// that is a reference), that keep pointers to objects or null in containers, or
// that copy a pointer to an object that is gone, run as they do without
// WeaveC.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t.2
// RUN: %t.2 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O1 -fweavec-safe %s -o %t.1
// RUN: %t.1 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe %s -o %t.0
// RUN: %t.0 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.full | FileCheck %s
#include <weavec.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
struct P { long x = 1; const char *y = "a"; };
struct S { P l[2]; long k[4] = {}; std::array<P, 3> a; };
struct WEAVEC_ALIASED Node { long v = 0; Node *next = nullptr; std::vector<Node *> kids; };
template <class F> [[gnu::noinline]] long call(F &&f) { return f(); }
[[gnu::noinline]] long upto(const P *b, const P *const &e) { return b != nullptr && e != nullptr; }
[[gnu::noinline]] std::pair<const P *, const P *> range(const S &s WEAVEC_LIFETIMEBOUND) { return {std::begin(s.l), std::end(s.l)}; }
struct Tree {
  std::vector<std::unique_ptr<Node>> all;
  Node *root = nullptr; std::vector<Node *> top;
  std::map<int, Node *> by;
  Node *add(long v) WEAVEC_ESCAPES { all.push_back(std::make_unique<Node>()); Node *n = all.back().get(); n->v = v; if (root == nullptr) root = n; else root->kids.push_back(n); by[static_cast<int>(v)] = n; return n; }
};
[[gnu::noinline]] long walk(const Node *n) { long t = n->v; for (const Node *k : n->kids) t += walk(k); return t; }
[[gnu::noinline]] long run() {
  long t = 0; const S s; std::vector<P> v(5);
  const P *e = std::end(s.l);
  t += call([&] { long c = 0; for (const P *p = std::begin(s.l); p != e; ++p) c += p->x; return c; });
  t += upto(s.l, e);
  std::vector<P> copy(std::begin(s.l), std::end(s.l)); t += static_cast<long>(copy.size());
  copy.assign(std::begin(s.l), e); t += static_cast<long>(copy.size());
  std::vector<std::vector<P>> many; many.emplace_back(std::begin(s.l), std::end(s.l)); t += static_cast<long>(many[0].size());
  auto own = std::make_unique<std::vector<P>>(std::begin(s.l), e); t += static_cast<long>(own->size());
  auto [b, f] = range(s); t += f - b;
  auto pr = std::make_pair(s.a.begin(), s.a.end()); t += static_cast<long>(pr.second - pr.first);
  auto er = std::equal_range(s.a.begin(), s.a.end(), 2, [](const auto &, const auto &) { return false; }); t += static_cast<long>(er.second - er.first);
  std::optional<const P *> none; none = s.a.data() + 3; t += *none == s.a.data() + 3;
  t += std::accumulate(std::begin(s.l), e, 0L, [](long c, const P &p) { return c + p.x; });
  auto it = std::find_if(s.a.begin(), s.a.end(), [](const P &p) { return p.x == 9; }); t += call([&] { return it == s.a.end() ? 1L : it->x; });
  std::function<bool(long)> has = [it2 = it, end = s.a.end()](long) { return it2 == end; }; t += has(1);
  Tree tr; for (long i = 1; i < 6; ++i) tr.add(i);
  t += walk(tr.root); std::vector<Node *> stack{tr.root}; while (!stack.empty()) { Node *n = stack.back(); stack.pop_back(); t += n->v; for (Node *k : n->kids) stack.push_back(k); }
  std::ranges::sort(tr.root->kids, std::greater{}, &Node::v); t += tr.root->kids.front()->v;
  auto big = std::ranges::max_element(tr.root->kids, {}, &Node::v); if (big != tr.root->kids.end()) t += (*big)->v;
  std::set<Node *> seen; seen.insert(tr.root); seen.insert(nullptr); t += seen.contains(nullptr);
  std::vector<Node *> slots(3); slots[1] = tr.root; std::fill(slots.begin(), slots.end(), nullptr); t += slots[1] == nullptr; std::replace(slots.begin(), slots.end(), static_cast<Node *>(nullptr), tr.root); t += slots[2]->v;
  Node *cur = tr.root; Node *old = std::exchange(cur, nullptr); t += old->v; std::swap(cur, old); t += cur->v;
  Node head; head.next = tr.root; Node *w = std::exchange(head.next, nullptr); t += w->v; std::swap(head.next, w); t += head.next->v;
  std::unique_ptr<Node> own2 = std::make_unique<Node>(); own2.reset(); own2 = nullptr;
  if (auto k = tr.by.find(3); k != tr.by.end()) t += k->second->v; for (auto &[key, n] : tr.by) t += key + n->v;
  std::span<const P> sp(s.a.begin(), s.a.end()); t += static_cast<long>(sp.size());
  std::vector<std::pair<const P *, const P *>> parts; parts.emplace_back(s.a.data(), s.a.data() + 3); for (auto [x, y] : parts) t += std::distance(x, y);
  std::vector<P> moved; moved.insert(moved.end(), std::begin(s.l), e); t += static_cast<long>(moved.size()); (void)v;
  return t;
}
// (Copies of pointers to objects that are gone, which nothing reads through.)
struct Pool {
  std::vector<std::unique_ptr<Node>> all;
  std::vector<Node *> live;
  void fill() {
    for (long i = 0; i < 4; ++i) {
      all.push_back(std::make_unique<Node>());
      all.back()->v = i;
      live.push_back(all.back().get());
    }
  }
  void drop(std::size_t i) { all[i].reset(); }
  void close(std::size_t i) {
    std::swap(live[i], live[live.size() - 1]);
    live.pop_back();
  }
  void leave(std::size_t i) {
    live[i] = live.back();
    live.pop_back();
  }
  long rest() const {
    std::vector<Node *> copy(3);
    std::fill(copy.begin(), copy.end(), live[0]);
    copy[2] = live[1];
    return copy[2]->v * 10 + static_cast<long>(copy.size());
  }
};
[[gnu::noinline]] long gone() {
  Pool pool;
  pool.fill();
  pool.drop(3);
  pool.drop(1);
  pool.close(1);
  pool.leave(1);
  return pool.rest();
}
int main() {
  // CHECK: 112 23
  std::printf("%ld %ld\n", run(), gone());
}
