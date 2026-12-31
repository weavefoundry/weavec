// RFC 0044, amendment 29: `text->clear()` uses the pointer `text`, and resets what
// it points to.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
namespace part0 {
struct Ho {
  std::string a;
  std::string b;
  std::vector<int> v;
  std::unique_ptr<int> p;
  std::map<int, int> m;
  std::optional<std::string> q;
};
void b1(std::vector<Ho> &o) {
  std::string *s = &o[0].a;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->clear();
}
void b2(std::vector<Ho> &o) {
  std::string *s = &o[0].a;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  *s = "x";
}
void b3(std::vector<Ho> &o) {
  std::string *s = &o[0].a;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->assign("x");
}
void b4(std::vector<Ho> &o) {
  std::string *s = &o[0].a;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->push_back('x');
}
void b5(std::vector<Ho> &o) {
  std::string &s = o[0].a;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s.clear();
}
void b6(std::vector<Ho> &o) {
  auto *s = &o[0].p;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->reset();
}
void b7(std::vector<Ho> &o) {
  auto *s = &o[0].p;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  *s = nullptr;
}
void b8(std::vector<Ho> &o) {
  auto *s = &o[0].v;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->assign(3, 1);
}
void b9(std::vector<Ho> &o) {
  auto *s = &o[0].m;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->clear();
}
void c1(std::vector<Ho> &o) {
  auto *s = &o[0].q;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->reset();
}
void c2(std::vector<Ho> &o) {
  auto *s = &o[0].q;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->emplace("x");
}
void c3(std::vector<Ho> &o) {
  auto *s = &o[0].v;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  (*s).clear();
}
void c4(std::vector<Ho> &o) {
  auto &s = o[0].v;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s.clear();
}
void c5(std::vector<Ho> &o) {
  auto it = o.begin();
  o.clear();
  // expected-error@+1 {{'it' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  it->v.clear();
}
void c6(std::vector<std::string> &o) {
  auto it = o.begin();
  o.clear();
  // expected-error@+1 {{'it' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  it->clear();
}
void c7(std::vector<std::string> &o) {
  std::reference_wrapper<std::string> r = o[0];
  o.clear();
  // expected-error@+1 {{'r' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  r.get().clear();
}
void c8(std::vector<std::string> &o) {
  std::string *s = o.data();
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s[0].clear();
}
void c9(std::vector<std::string> &o) {
  std::string *s = o.data();
  o.push_back("x");
  // expected-error@+1 {{'s' points into 'o', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  s->clear();
}
void d1(std::map<int, std::string> &o) {
  auto it = o.begin();
  if (it == o.end())
    return;
  o.erase(it);
  // expected-error@+1 {{'it' points into 'o', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  it->second.clear();
}
void d2(std::unique_ptr<std::string> &o) {
  std::string *s = o.get();
  o.reset();
  // expected-error@+1 {{'s' points into 'o', which 'reset' may have changed [weavec-safe:stale-borrow]}}
  s->clear();
}
void d3(std::vector<Ho> &o) {
  std::string s = std::move(o[0].a);
  s.clear();
  std::string *p = &s;
  p->clear();
}
} // namespace part0
namespace part1 {
void take(std::string s);
struct Ho {
  std::string a;
  std::string *p;
};
std::size_t a1(std::string *p) {
  take(std::move(*p));
  p->clear();
  return p->size();
}
std::size_t a2(std::string *p) {
  take(std::move(*p));
  return p->size();
}
std::size_t a3(std::string &p) {
  take(std::move(p));
  p.clear();
  return p.size();
}
std::size_t a4(Ho *h) {
  take(std::move(h->a));
  h->a.clear();
  return h->a.size();
}
std::size_t a5(std::unique_ptr<Ho> h) {
  take(std::move(h->a));
  h->a.clear();
  return h->a.size();
}
std::size_t a6(std::unique_ptr<std::string> h) {
  take(std::move(*h));
  h->clear();
  return h->size();
}
std::size_t a7(Ho &h) {
  std::string *q = &h.a;
  take(std::move(*q));
  q->clear();
  return h.a.size();
}
std::size_t a8(Ho &h) {
  std::string *q = &h.a;
  take(std::move(h.a));
  // expected-error@+1 {{'q' points into 'h.a', which was moved [weavec-safe:stale-borrow]}}
  q->clear();
  // expected-error@+1 {{'a' is used after it was moved [weavec-safe:owner-moved]}}
  return h.a.size();
}
std::size_t a9(std::vector<std::string> &v) {
  std::size_t n = 0;
  for (std::string &s : v) {
    take(std::move(s));
    s.clear();
    n += s.size();
  }
  return n;
}
std::size_t b1(std::vector<std::string> &v) {
  std::size_t n = 0;
  for (auto it = v.begin(); it != v.end(); ++it) {
    take(std::move(*it));
    it->clear();
    n += it->size();
  }
  return n;
}
struct M {
  std::string t;
  std::string *q() { return &t; }
  std::size_t f() {
    std::string *s = q();
    take(std::move(*s));
    s->clear();
    return s->size();
  }
  void g() {
    std::string *s = &t;
    while (s->size() < 9) {
      s->push_back('x');
      take(std::move(*s));
      s->clear();
    }
  }
};
std::size_t b2(std::optional<std::string> o) {
  if (!o)
    return 0;
  take(std::move(*o));
  o->clear();
  return o->size();
}
} // namespace part1
namespace part2 {
struct Sh {
  virtual ~Sh() = default;
  virtual void f() = 0;
  int q = 0;
};
struct Ci : Sh {
  std::string n;
  void f() override {}
};
using V = std::vector<std::unique_ptr<Sh>>;
void a1(V &o) {
  std::string *s = &dynamic_cast<Ci &>(*o[0]).n;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->clear();
}
void a2(V &o) {
  std::string *s = &static_cast<Ci &>(*o[0]).n;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->clear();
}
void a3(V &o) {
  Ci *s = &dynamic_cast<Ci &>(*o[0]);
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->f();
}
void a4(V &o) {
  int *s = &o[0]->q;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  *s = 1;
}
void a5(V &o) {
  std::string *s = std::addressof(dynamic_cast<Ci &>(*o[0]).n);
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->clear();
}
void a6(V &o) {
  std::string *s = &dynamic_cast<Ci *>(o[0].get())->n;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->clear();
}
void a7(V &o) {
  std::string *s;
  s = &dynamic_cast<Ci &>(*o[0]).n;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->clear();
}
void a8(V &o) {
  std::string *s = &(dynamic_cast<Ci &>(*o[0]).n);
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->clear();
}
void a9(V &o) {
  Sh *s = &static_cast<Sh &>(*o[0]);
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->f();
}
struct Ho {
  std::string a;
  std::string b;
};
void b1(std::vector<Ho> &o) {
  std::string *s = &static_cast<Ho &>(o[0]).a;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  s->clear();
}
void b2(std::vector<Ho> &o) {
  const std::string *s = &static_cast<const Ho &>(o[0]).a;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  if (s->empty())
    return;
}
void b3(std::vector<Ho> &o) {
  const std::string *s = &std::as_const(o[0]).a;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  if (s->empty())
    return;
}
void b4(std::vector<Ho> &o) {
  const std::string *s = &std::as_const(o)[0].a;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  if (s->empty())
    return;
}
void b5(std::vector<Ho> &o) {
  const std::string *s = &(o.empty() ? o[0] : o[1]).a;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  if (s->empty())
    return;
}
void b6(std::vector<Ho> &o) {
  const std::string *s = &(o.size(), o[1]).a;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  if (s->empty())
    return;
}
void b7(std::vector<Ho> &o) {
  const std::string *s = &o.at(0).a;
  o.clear();
  // expected-error@+1 {{'s' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  if (s->empty())
    return;
}
void b8(std::vector<Ho> &o) {
  std::string &r = static_cast<Ho &>(o[0]).a;
  o.clear();
  // expected-error@+1 {{'r' points into 'o', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  r.clear();
}
} // namespace part2
