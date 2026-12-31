// RFC 0053, amendment 265: what changes below the root of a borrow ends only what
// an object of its type can own.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>
namespace part0 {
struct N {
  std::string v;
  std::unique_ptr<N> l, r;
};
void a1(std::unique_ptr<N> &root) {
  std::unique_ptr<N> *at = &root;
  if (!*at || !(*at)->r)
    return;
  std::unique_ptr<N> *min = &(*at)->r;
  while ((*min)->l)
    min = &(*min)->l;
  (*at)->v = std::move((*min)->v);
  *min = std::move((*min)->r);
}
void a2(std::unique_ptr<N> &root) {
  if (!root || !root->r)
    return;
  std::unique_ptr<N> *min = &root->r;
  while ((*min)->l)
    min = &(*min)->l;
  root->v = std::move((*min)->v);
  *min = std::move((*min)->r);
}
void a3(std::unique_ptr<N> &root) {
  if (!root || !root->r)
    return;
  std::unique_ptr<N> *min = &root->r;
  while ((*min)->l)
    min = &(*min)->l;
  std::string t = std::move((*min)->v);
  *min = std::move((*min)->r);
  root->v = std::move(t);
}
class T {
  std::unique_ptr<N> root_;
  void a4() {
    std::unique_ptr<N> *at = &root_;
    while (*at && (*at)->v != "x")
      at = &(*at)->l;
    if (!*at || !(*at)->r)
      return;
    std::unique_ptr<N> *min = &(*at)->r;
    while ((*min)->l)
      min = &(*min)->l;
    (*at)->v = std::move((*min)->v);
    *min = std::move((*min)->r);
  }
  void a5() {
    std::unique_ptr<N> *at = &root_;
    if (!*at || !(*at)->r)
      return;
    std::unique_ptr<N> *min = &(*at)->r;
    (*at)->v = std::move((*min)->v);
    *min = std::move((*min)->r);
  }
  void a6() {
    N *n = root_.get();
    if (!n || !n->r)
      return;
    std::unique_ptr<N> *min = &n->r;
    while ((*min)->l)
      min = &(*min)->l;
    n->v = std::move((*min)->v);
    *min = std::move((*min)->r);
  }
  void a7() {
    if (!root_ || !root_->r)
      return;
    std::unique_ptr<N> *min = &root_->r;
    std::swap(root_->v, (*min)->v);
    *min = std::move((*min)->r);
  }
};
template <class V> class Tm {
  struct N {
    V v;
    std::unique_ptr<N> l, r;
  };
  std::unique_ptr<N> root_;

public:
  void a8() {
    std::unique_ptr<N> *at = &root_;
    if (!*at || !(*at)->r)
      return;
    std::unique_ptr<N> *min = &(*at)->r;
    (*at)->v = std::move((*min)->v);
    *min = std::move((*min)->r);
  }
};
void go() {
  Tm<std::string> t;
  t.a8();
  Tm<int> u;
  u.a8();
}
} // namespace part0
namespace part1 {
struct N {
  std::string v;
  std::unique_ptr<N> l, r;
  std::vector<N> kids;
  std::vector<std::string> notes;
};
using P = std::unique_ptr<N>;
void b1(P &root) {
  P *at = &root;
  while (*at && (*at)->l)
    at = &(*at)->l;
  if (!*at || !(*at)->r)
    return;
  std::string *s = &(*at)->v;
  while ((*at)->r) {
    at = &(*at)->r;
    s = &(*at)->v;
  }
  (*at)->v = "x";
  s->clear();
}
void b2(P &root) {
  P *at = &root;
  if (!*at)
    return;
  std::string_view s = (*at)->v;
  while ((*at)->r) {
    at = &(*at)->r;
    s = (*at)->v;
  }
  (*at)->v = "x";
  // expected-error@+1 {{'s' points into 'root', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  if (s.empty())
    return;
}
void b3(P &root) {
  P *at = &root;
  if (!*at)
    return;
  const char *s = (*at)->v.data();
  while ((*at)->r) {
    at = &(*at)->r;
    s = (*at)->v.data();
  }
  (*at)->v = "x";
  // expected-error@+1 {{'s' points into 'root', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  if (*s)
    return;
}
void b4(P &root) {
  P *at = &root;
  if (!*at)
    return;
  const std::string *s = nullptr;
  while ((*at)->r) {
    at = &(*at)->r;
    for (auto &n : (*at)->notes)
      s = &n;
  }
  (*at)->notes.clear();
  // expected-error@+1 {{'s' points into 'root', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  if (s && s->empty())
    return;
}
void b5(P &root) {
  P *at = &root;
  if (!*at)
    return;
  const std::string *s = nullptr;
  while ((*at)->r) {
    at = &(*at)->r;
    for (auto &n : (*at)->notes)
      s = &n;
  }
  (*at)->kids.clear();
  // expected-error@+1 {{'s' points into 'root', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  if (s && s->empty())
    return;
}
void b6(P &root) {
  P *at = &root;
  if (!*at)
    return;
  const N *s = nullptr;
  while ((*at)->r) {
    at = &(*at)->r;
    for (auto &n : (*at)->kids)
      s = &n;
  }
  (*at)->kids.clear();
  // expected-error@+1 {{'s' points into 'root', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  if (s && s->v.empty())
    return;
}
void b7(P &root) {
  P *at = &root;
  if (!*at)
    return;
  const N *s = nullptr;
  while ((*at)->r) {
    at = &(*at)->r;
    for (auto &n : (*at)->kids)
      s = &n;
  }
  (*at)->notes.clear();
  if (s && s->v.empty())
    return;
}
void b8(P &root) {
  P *at = &root;
  P *m = at;
  if (!*at)
    return;
  while ((*m)->l)
    m = &(*m)->l;
  at->reset();
  // expected-error@+1 {{'m' points into 'root', which 'reset' may have changed [weavec-safe:stale-borrow]}}
  if (*m)
    return;
}
void b9(P &root) {
  P *at = &root;
  if (!*at)
    return;
  auto f = [at](int) { return (*at)->v.size(); };
  while ((*at)->l)
    at = &(*at)->l;
  std::function<std::size_t(int)> g = f;
  *at = nullptr;
  g(1);
}
void c1(P &root) {
  P *at = &root;
  if (!*at)
    return;
  std::vector<std::string_view> vs;
  while ((*at)->l) {
    at = &(*at)->l;
    vs.push_back((*at)->v);
  }
  (*at)->v = "k";
  // expected-error@+1 {{'vs' points into 'root', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  if (vs.empty())
    return;
}
void c2(P &root) {
  P *at = &root;
  if (!*at)
    return;
  std::vector<const P *> vs;
  while ((*at)->l) {
    at = &(*at)->l;
    vs.push_back(at);
  }
  (*at)->v = "k";
  if (vs.empty())
    return;
}
void c3(P &root) {
  P *at = &root;
  if (!*at)
    return;
  const void *p = nullptr;
  while ((*at)->l) {
    at = &(*at)->l;
    p = (*at)->v.data();
  }
  (*at)->v = "k";
  // expected-error@+1 {{'p' points into 'root', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  if (p == nullptr)
    return;
}
struct Cur {
  const char *p;
};
struct Any {
  std::vector<std::string> v;
};
void d1(std::vector<Any> &x) {
  Cur c{x[0].v[0].data()};
  x[0].v[0] = "y";
  // expected-error@+1 {{'c' points into 'x', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  if (*c.p)
    return;
}
void d2(std::vector<Any> &x) {
  auto f = [&s = x[0].v[0]] { return s.size(); };
  x[0].v.clear();
  // expected-error@+1 {{'f' points into 'x', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  f();
}
void d3(std::vector<Any> &x) {
  std::function<std::size_t()> f = [&s = x[0].v[0]] { return s.size(); };
  x[0].v.clear();
  // expected-error@+1 {{'f' points into 'x', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  f();
}
void d4(std::vector<Any> &x) {
  auto it = x[0].v.begin();
  x[0].v.push_back("y");
  // expected-error@+1 {{'it' points into 'x', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  if (it == x[0].v.end())
    return;
}
void d5(std::vector<Any> &x) {
  auto r = std::pair(x[0].v.data(), 1);
  x[0].v.push_back("y");
  // expected-error@+1 {{'r' points into 'x', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  r.first->clear();
}
void d6(std::vector<Any> &x) {
  const void *p = x[0].v[0].data();
  x[0].v[0] = "y";
  // expected-error@+1 {{'p' points into 'x', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  if (p)
    return;
}
struct Sh {
  virtual ~Sh() = default;
  virtual void f() = 0;
};
struct Ci : Sh {
  std::string n;
  void f() override {}
};
struct Ow {
  std::unique_ptr<Sh> s;
  std::vector<std::unique_ptr<Sh>> k;
  std::string t;
};
void d7(std::vector<Ow> &x) {
  Sh &s = *x[0].s;
  x[0].s = nullptr;
  // expected-error@+1 {{'s' points into 'x', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  s.f();
}
void d8(std::vector<Ow> &x) {
  Ci *s = dynamic_cast<Ci *>(x[0].k[0].get());
  x[0].k.clear();
  // expected-error@+1 {{'s' points into 'x', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  if (s)
    s->f();
}
void d9(std::vector<Ow> &x) {
  std::string *s = &dynamic_cast<Ci &>(*x[0].k[0]).n;
  x[0].k.clear();
  // expected-error@+1 {{'s' points into 'x', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->clear();
}
void e1(std::vector<Ow> &x) {
  std::string *s = &dynamic_cast<Ci &>(*x[0].k[0]).n;
  x[0].t.clear();
  s->clear();
}
} // namespace part1
namespace part2 {
struct N {
  std::string v;
  std::unique_ptr<N> l, r;
  std::vector<std::string> notes;
};
using P = std::unique_ptr<N>;
void a1(P &root) {
  if (!root || !root->r)
    return;
  P *m = &root->r->l;
  root->v = "x";
  if (*m)
    return;
}
void a2(P &root) {
  if (!root || !root->r)
    return;
  std::string *m = &root->r->v;
  root->v = "x";
  m->clear();
}
void a3(P &root) {
  if (!root || !root->r)
    return;
  std::string_view m = root->r->v;
  root->v = "x";
  if (m.empty())
    return;
}
void a4(P &root) {
  if (!root || !root->r)
    return;
  std::string_view m = root->r->v;
  root->notes.clear();
  if (m.empty())
    return;
}
void a5(P &root) {
  if (!root || !root->r)
    return;
  P *m = &root->r->l;
  root->notes.clear();
  if (*m)
    return;
}
struct Doc {
  std::string title;
  std::map<std::string, std::vector<std::string>> parts;
};
void a6(std::vector<Doc> &d) {
  std::vector<std::string> &p = d[0].parts["a"];
  d[0].title = "x";
  p.push_back("y");
}
void a7(std::vector<Doc> &d) {
  for (auto &[k, p] : d[0].parts) {
    d[0].title += k;
    p.push_back("y");
  }
}
void a8(std::vector<Doc> &d) {
  std::string_view p = d[0].parts["a"][0];
  d[0].title = "x";
  if (p.empty())
    return;
}
} // namespace part2
namespace part3 {
struct Sh {
  virtual ~Sh() = default;
  virtual void f() = 0;
};
struct Ci : Sh {
  std::string n;
  void f() override {}
};
struct Ow {
  std::vector<std::unique_ptr<Sh>> k;
  std::string t;
};
void a1(Ow &o) {
  std::string &s = dynamic_cast<Ci &>(*o.k[0]).n;
  o.k.clear();
  // expected-error@+1 {{'s' points into 'o.k', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s.clear();
}
void a2(std::vector<Ow> &o) {
  std::string &s = dynamic_cast<Ci &>(*o[0].k[0]).n;
  o[0].k.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s.clear();
}
void a3(std::vector<Ow> &o) {
  Ci &c = dynamic_cast<Ci &>(*o[0].k[0]);
  std::string &s = c.n;
  o[0].k.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s.clear();
}
void a4(std::vector<Ow> &o) {
  Ci *c = dynamic_cast<Ci *>(o[0].k[0].get());
  if (!c)
    return;
  std::string &s = c->n;
  o[0].k.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s.clear();
}
void a5(std::vector<Ow> &o) {
  std::string &s = static_cast<Ci &>(*o[0].k[0]).n;
  o[0].k.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s.clear();
}
void a6(std::vector<Ow> &o) {
  std::string *s = &dynamic_cast<Ci &>(*o[0].k[0]).n;
  o[0].k.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->clear();
}
void a7(std::vector<Ow> &o) {
  std::string *s = nullptr;
  for (auto &k : o[0].k)
    if (auto *c = dynamic_cast<Ci *>(k.get()))
      s = &c->n;
  o[0].k.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  if (s)
    s->clear();
}
} // namespace part3
namespace part4 {
struct W {
  virtual ~W() = default;
  virtual void clear() = 0;
  virtual W &pick() WEAVEC_LIFETIMEBOUND = 0;
  int n = 0;
  std::string tag;
};
struct F final : W {
  std::string t;
  void clear() override { t.clear(); }
  W &pick() WEAVEC_LIFETIMEBOUND override { return *this; }
};
W &pick(W &w WEAVEC_LIFETIMEBOUND);
using Kids = std::vector<std::unique_ptr<W>>;
void a1(Kids &k) {
  W &c = pick(*k[0]);
  k[0]->clear();
  // expected-error@+1 {{'c' points into 'k', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  c.n = 1;
}
void a2(W &k) {
  W &c = pick(k);
  k.clear();
  // expected-error@+1 {{'c' points into 'k', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  c.n = 1;
}
void a3(W &k) {
  W &c = k.pick();
  k.clear();
  // expected-error@+1 {{'c' points into 'k', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  c.n = 1;
}
void a4(Kids &k) {
  W *c = nullptr;
  for (auto &e : k) {
    c = &e->pick();
    e->clear();
  }
  // expected-error@+1 {{'c' points into 'k', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  if (c)
    c->n = 1;
}
void a5(Kids &k) {
  std::string &c = pick(*k[0]).tag;
  k[0]->clear();
  // expected-error@+1 {{'c' points into 'k', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  c.clear();
}
void a6(W &k) {
  std::string_view c = pick(k).tag;
  k.clear();
  // expected-error@+1 {{'c' points into 'k', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  if (c.empty())
    return;
}
template <class D> struct B {
  D &self() { return static_cast<D &>(*this); }
  void drop() { self().kids.clear(); }
};
struct Dn : B<Dn> {
  std::vector<Dn> kids;
  int n = 0;
};
void b1(Dn &d) {
  Dn *c = &d;
  while (!c->kids.empty())
    c = &c->kids[0];
  Dn *p = &d;
  while (p->n)
    p = &p->kids[0];
  static_cast<B<Dn> &>(*p).drop();
  // expected-error@+1 {{'c' points into 'd.kids', which 'drop' may have changed [weavec-safe:stale-borrow]}}
  c->n = 1;
}
void b2(std::vector<Dn> &v) {
  Dn *c = &v[0].kids[0];
  B<Dn> &b = v[0];
  b.drop();
  // expected-error@+1 {{'c' points into 'v', which 'drop' may have changed [weavec-safe:stale-borrow]}}
  c->n = 1;
}
} // namespace part4
