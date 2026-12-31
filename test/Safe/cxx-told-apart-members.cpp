// Two places that a call is given are two objects where a test told their
// indexes or keys apart that are members (`edge.from != edge.to`), elements,
// or the names of a structured binding (RFC 0053, amendment 263).
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include <weavec.h>
struct Set {
  std::vector<std::string> names;
};
void merge(Set &into, const Set &from) {
  for (const std::string &s : from.names)
    into.names.push_back(s);
}
struct Edge {
  int from, to;
  double w;
  bool operator<(const Edge &o) const { return w < o.w; }
};
struct Pair {
  Edge e;
  std::string a, b;
};
void other();
void look(const Edge &e);
void change(Edge &e);
using V = std::vector<Set>;
void a1(V &v, const Edge &e) {
  if (e.from != e.to)
    merge(v[e.from], v[e.to]);
}
void a2(V &v, const Edge *e) {
  if (e->from != e->to)
    merge(v[e->from], v[e->to]);
}
void a3(V &v, Edge e) {
  if (e.from == e.to)
    return;
  other();
  merge(v[e.from], v[e.to]);
}
void a4(V &v, Edge e) {
  if (e.from == e.to)
    return;
  look(e);
  merge(v[e.from], v[e.to]);
}
void a5(V &v, const Pair &p) {
  if (p.e.from != p.e.to)
    merge(v[p.e.from], v[p.e.to]);
}
void a6(std::map<std::string, Set> &m, const Pair &p) {
  if (p.a != p.b)
    merge(m[p.a], m[p.b]);
}
void a7(std::map<std::string, Set> &m, const std::vector<Pair> &ps) {
  for (const auto &p : ps) {
    if (p.a == p.b)
      continue;
    merge(m.at(p.a), m.at(p.b));
  }
}
void a8(V &v, const std::vector<std::tuple<int, int, double>> &es) {
  for (const auto &[a, b, w] : es)
    if (a != b)
      merge(v[a], v[b]);
}
void a9(V &v, std::vector<Edge> es) {
  std::sort(es.begin(), es.end());
  for (const auto &[a, b, w] : es) {
    if (a == b)
      continue;
    merge(v[a], v[b]);
  }
}
void b1(V &v, const Edge &e) {
  if (e.from != e.to) {
    other();
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void b2(V &v, const Edge &e, Edge &f) {
  if (e.from != e.to) {
    f.from = f.to;
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void b3(V &v, const Edge &e, Edge &f) {
  if (e.from != e.to) {
    f = {1, 1, 0};
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void b4(V &v, const Edge &e, int &r) {
  if (e.from != e.to) {
    r = 3;
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void b5(V &v, const Edge &e, int *r) {
  if (e.from != e.to) {
    ++*r;
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void b6(V &v, Edge e) {
  int &r = e.from;
  if (e.from != e.to) {
    r = e.to;
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void b7(V &v, Edge e) {
  if (e.from != e.to) {
    change(e);
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void b8(V &v, Edge e) {
  if (e.from != e.to) {
    auto f = [&] { e.from = e.to; };
    f();
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void b9(V &v, std::vector<Edge> &es) {
  Edge &e = es[0];
  if (e.from != e.to) {
    es[0] = {1, 1, 0};
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void c1(V &v, std::vector<Edge> &es) {
  Edge &e = es[0];
  if (e.from != e.to) {
    std::fill(es.begin(), es.end(), Edge{1, 1, 0});
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void c2(V &v, Edge e) {
  if (e.from != e.to) {
    std::swap(e.from, e.to);
    merge(v[e.from], v[e.to]);
  }
}
void c3(V &v, const Edge &e, Edge &f) {
  if (e.from != e.to) {
    std::swap(f.from, f.to);
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void c4(V &v, const Edge *e, const Edge *f) {
  if (e->from != e->to) {
    e = f;
    // expected-error@+1 {{'v[e->from]', which 'merge' may change, may be 'v[e->to]' [weavec-safe:call-alias]}}
    merge(v[e->from], v[e->to]);
  }
}
void c5(V &v, const Edge &e, const Edge &f) {
  if (e.from != f.to)
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
}
void c6(V &v, const Edge &e, const Edge &f) {
  if (e.from != f.to)
    merge(v[e.from], v[f.to]);
}
struct Guard {
  Guard();
  ~Guard();
};
void c7(V &v, const Edge &e) {
  if (e.from != e.to) {
    {
      Guard g;
    }
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void c8(V &v, std::vector<std::pair<int, int>> &es) {
  for (auto &[a, b] : es)
    if (a != b) {
      es[0].first = es[0].second;
      // expected-error@+1 {{'v[a]', which 'merge' may change, may be 'v[b]' [weavec-safe:call-alias]}}
      merge(v[a], v[b]);
    }
}
void c9(V &v, std::vector<std::pair<int, int>> &es) {
  for (auto &[a, b] : es)
    if (a != b) {
      a = b;
      // expected-error@+1 {{'v[a]', which 'merge' may change, may be 'v[b]' [weavec-safe:call-alias]}}
      merge(v[a], v[b]);
    }
}
void d1(V &v, int x, int y) {
  auto t = std::tie(x, y);
  auto [a, b] = t;
  if (a != b) {
    x = y;
    // expected-error@+1 {{'v[a]', which 'merge' may change, may be 'v[b]' [weavec-safe:call-alias]}}
    merge(v[a], v[b]);
  }
}
void d2(V &v, std::pair<int, int> p) {
  auto [a, b] = p;
  if (a != b) {
    p.first = p.second;
    other();
    merge(v[a], v[b]);
  }
}
void d3(std::map<std::string, Set> &m, Pair &p) {
  if (p.a != p.b) {
    p.a.clear();
    p.b.clear();
    // expected-error@+1 {{'m[p.a]', which 'merge' may change, may be 'm[p.b]' [weavec-safe:call-alias]}}
    merge(m[p.a], m[p.b]);
  }
}
void d4(std::map<std::string, Set> &m, Pair &p) {
  if (p.a != p.b) {
    p.a = p.b;
    // expected-error@+1 {{'m[p.a]', which 'merge' may change, may be 'm[p.b]' [weavec-safe:call-alias]}}
    merge(m[p.a], m[p.b]);
  }
}
void d5(std::map<std::string, Set> &m, Pair &p, Pair &q) {
  if (p.a != p.b) {
    q = Pair{};
    // expected-error@+1 {{'m[p.a]', which 'merge' may change, may be 'm[p.b]' [weavec-safe:call-alias]}}
    merge(m[p.a], m[p.b]);
  }
}
void d6(std::map<std::string, Set> &m, Pair &p) {
  if (p.a != p.b) {
    for (char &c : p.a)
      c = 'x';
    // expected-error@+1 {{'m[p.a]', which 'merge' may change, may be 'm[p.b]' [weavec-safe:call-alias]}}
    merge(m[p.a], m[p.b]);
  }
}
struct Ref {
  int &from;
  int &to;
};
void d7(V &v, Ref r, int &x) {
  if (r.from != r.to) {
    x = 1;
    // expected-error@+1 {{'v[r.from]', which 'merge' may change, may be 'v[r.to]' [weavec-safe:call-alias]}}
    merge(v[r.from], v[r.to]);
  }
}
void d8(V &v, const Edge &e) {
  while (e.from != e.to) {
    merge(v[e.from], v[e.to]);
    other();
  }
}
void e1(V &v, Edge e) {
  const Edge &f = e;
  if (f.from != f.to) {
    e = Edge{1, 1, 0};
    // expected-error@+1 {{'v[f.from]', which 'merge' may change, may be 'v[f.to]' [weavec-safe:call-alias]}}
    merge(v[f.from], v[f.to]);
  }
}
void e2(V &v, const Edge &e) {
  int n = 0;
  if (e.from != e.to) {
    ++n;
    n = 3;
    merge(v[e.from], v[e.to]);
  }
}
void e3(V &v, std::vector<Edge> &es) {
  auto it = es.begin();
  const Edge &e = es[1];
  if (e.from != e.to) {
    ++it;
    merge(v[e.from], v[e.to]);
  }
}
void e4(V &v, std::vector<Edge> &es) {
  auto it = es.begin();
  const Edge &e = *it;
  if (e.from != e.to) {
    it->from = it->to;
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void e5(V &v, std::vector<Edge> &es) {
  auto it = es.begin();
  const Edge &e = *it;
  if (e.from != e.to) {
    *it = es[0];
    // expected-error@+1 {{'v[e.from]', which 'merge' may change, may be 'v[e.to]' [weavec-safe:call-alias]}}
    merge(v[e.from], v[e.to]);
  }
}
void e6(V &v, std::vector<Edge> &es) {
  for (auto it = es.begin(); it != es.end(); ++it)
    if (it->from != it->to)
      merge(v[it->from], v[it->to]);
}
void e7(V &v, std::vector<Edge> &es) {
  for (auto it = es.begin(); it != es.end(); ++it)
    if (it->from != it->to) {
      ++it;
      // expected-error@+1 {{'v[it->from]', which 'merge' may change, may be 'v[it->to]' [weavec-safe:call-alias]}}
      merge(v[it->from], v[it->to]);
    }
}
void e8(V &v, std::vector<Edge> &es) {
  for (auto it = es.begin(); it != es.end(); ++it)
    if ((*it).from != (*it).to) {
      merge(v[(*it).from], v[(*it).to]);
    }
}
void e9(V &v, std::vector<Edge> &es) {
  for (auto it = es.begin(); it != es.end(); ++it)
    if ((*it).from != (*it).to) {
      *it = es.back();
      // expected-error@+1 {{'v[(*it).from]', which 'merge' may change, may be 'v[(*it).to]' [weavec-safe:call-alias]}}
      merge(v[(*it).from], v[(*it).to]);
    }
}
struct Own {
  Edge *e;
};
void f1(V &v, Own &o) {
  if (o.e->from != o.e->to)
    merge(v[o.e->from], v[o.e->to]);
}
void f2(V &v, Own &o, Own &p, Edge *e) {
  if (o.e->from != o.e->to) {
    // expected-error@+1 {{the address of 'e' is kept by 'p.e', and 'f2' only borrows it [weavec-safe:escape]}}
    p.e = e;
    // expected-error@+1 {{'v[o.e->from]', which 'merge' may change, may be 'v[o.e->to]' [weavec-safe:call-alias]}}
    merge(v[o.e->from], v[o.e->to]);
  }
}
void f3(V &v, std::vector<Edge> &es, std::size_t i) {
  if (es[i].from != es[i].to)
    merge(v[es[i].from], v[es[i].to]);
}
void f4(V &v, std::vector<Edge> &es, std::size_t i) {
  if (es[i].from != es[i].to) {
    ++i;
    // expected-error@+1 {{'v[es[i].from]', which 'merge' may change, may be 'v[es[i].to]' [weavec-safe:call-alias]}}
    merge(v[es[i].from], v[es[i].to]);
  }
}
void f5(V &v, std::vector<Edge> &es, std::size_t i) {
  if (es[i].from != es[i].to) {
    es[i] = es[0];
    // expected-error@+1 {{'v[es[i].from]', which 'merge' may change, may be 'v[es[i].to]' [weavec-safe:call-alias]}}
    merge(v[es[i].from], v[es[i].to]);
  }
}
void f6(V &v, std::vector<Edge> &es, std::size_t i, std::size_t j) {
  if (es[i].from != es[i].to) {
    // expected-error@+1 {{'v[es[j].from]', which 'merge' may change, may be 'v[es[j].to]' [weavec-safe:call-alias]}}
    merge(v[es[j].from], v[es[j].to]);
  }
}
void f7(V &v, std::vector<Edge> &es, std::size_t i) {
  if (es[i].from != es[i].to) {
    es.erase(es.begin());
    // expected-error@+1 {{'v[es[i].from]', which 'merge' may change, may be 'v[es[i].to]' [weavec-safe:call-alias]}}
    merge(v[es[i].from], v[es[i].to]);
  }
}
void f8(V &v, std::vector<int> &at, std::size_t i, std::size_t j) {
  if (at[i] != at[j])
    merge(v[at[i]], v[at[j]]);
}
void f9(V &v, std::vector<int> &at, std::size_t i, std::size_t j) {
  if (at[i] != at[j]) {
    at[i] = 0;
    // expected-error@+1 {{'v[at[i]]', which 'merge' may change, may be 'v[at[j]]' [weavec-safe:call-alias]}}
    merge(v[at[i]], v[at[j]]);
  }
}
void g1(V &v, std::vector<int> &at, std::size_t i, std::size_t j) {
  if (at[i] != at[j]) {
    for (int &x : at)
      x = 0;
    // expected-error@+1 {{'v[at[i]]', which 'merge' may change, may be 'v[at[j]]' [weavec-safe:call-alias]}}
    merge(v[at[i]], v[at[j]]);
  }
}
void g2(V &v, std::vector<int> &at, std::size_t i, std::size_t j) {
  if (at[i] != at[j]) {
    int *p = at.data();
    p[i] = 0;
    // expected-error@+1 {{'v[at[i]]', which 'merge' may change, may be 'v[at[j]]' [weavec-safe:call-alias]}}
    merge(v[at[i]], v[at[j]]);
  }
}
void g3(V &v, int (&at)[8], std::size_t i, std::size_t j) {
  if (at[i] != at[j])
    merge(v[at[i]], v[at[j]]);
}
void g4(V &v, const std::vector<int> &at) {
  for (std::size_t i = 0; i + 1 < at.size(); ++i)
    if (at[i] != at[0])
      merge(v[at[i]], v[at[0]]);
}
