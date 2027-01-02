// RFC 0053 amendment 94: a callback that a member function of a program only
// calls, passed beside views and references to elements of maps; and one that
// is kept.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <vector>
#include <weavec.h>

struct PB {
  virtual ~PB() = default;
};
template <class T> struct Pl final : PB {
  std::vector<T> d;
  std::vector<unsigned> o;
  T *find(unsigned i) { return i < d.size() ? &d[i] : nullptr; }
};
struct Hp {
  int c = 0;
};
struct Rg2 {
  template <class T> T *get(unsigned e) { return pool<T>().find(e); }
  template <class T, class... R, class Fn> void each(Fn &&fn) {
    const std::vector<unsigned> os = pool<T>().o;
    for (unsigned i : os) {
      T *f = pool<T>().find(i);
      std::tuple<R *...> rest{pool<R>().find(i)...};
      if (f == nullptr ||
          !std::apply([](auto *...p) { return (... && (p != nullptr)); }, rest))
        continue;
      std::apply([&](auto *...p) { fn(i, *f, *p...); }, rest);
    }
  }
  template <class T> Pl<T> &pool() {
    std::unique_ptr<PB> &s = ps[std::type_index(typeid(T))];
    if (!s)
      s = std::make_unique<Pl<T>>();
    return static_cast<Pl<T> &>(*s);
  }
  std::unordered_map<std::type_index, std::unique_ptr<PB>> ps;
};
struct Wp {
  int d = 0;
};
struct Tg {
  unsigned e = 0;
};
struct Ev {
  std::vector<Hp> q;
  void push(Hp h) { q.push_back(h); }
};
template <class... E> struct EQ {
  template <class T> struct Ch {
    std::vector<std::function<void(const T &)>> hs;
    std::vector<T> ps;
  };
  std::tuple<Ch<E>...> cs;
  template <class T> void push(T e) {
    std::get<Ch<T>>(cs).ps.push_back(std::move(e));
  }
};
struct Wd {
  Rg2 r;
  Ev v;
  EQ<Hp, Wp> q;
};
void ok11(Rg2 &r, float dt) {
  r.each<Hp, Wp>([&](unsigned s, Hp &t, Wp &) {
    t.c -= dt;
    Hp *h = r.get<Hp>(s);
  });
}
void ok12(Rg2 &r, float dt) {
  r.each<Hp, Wp, Tg>([&](unsigned s, Hp &t, Wp &, Tg &g) {
    t.c -= dt;
    Hp *h = r.get<Hp>(g.e);
    if (h == nullptr || t.c > 0)
      return;
    h->c -= t.c;
  });
}
void ok13(Wd &w, float dt) {
  Rg2 &r = w.r;
  r.each<Hp, Wp, Tg>([&](unsigned s, Hp &t, Wp &, Tg &g) {
    t.c -= dt;
    Hp *h = r.get<Hp>(g.e);
    w.v.push(Hp{t});
  });
}
void ok14(Wd &w, float dt) {
  Rg2 &r = w.r;
  std::vector<unsigned> dead;
  r.each<Hp, Wp, Tg>([&](unsigned s, Hp &t, Wp &, Tg &g) {
    t.c -= dt;
    Hp *h = r.get<Hp>(g.e);
    if (std::find(dead.begin(), dead.end(), g.e) == dead.end())
      dead.push_back(g.e);
  });
}
void ok15(Wd &w, float dt) {
  Rg2 &r = w.r;
  r.each<Hp, Wp, Tg>([&](unsigned s, Hp &t, Wp &, Tg &g) {
    t.c -= dt;
    Hp *h = r.get<Hp>(g.e);
    w.q.push(Hp{t});
  });
}
struct Kp {
  std::vector<std::function<void()>> v;
  std::string_view s;
  std::vector<std::string_view> n;
  int k = 0;
  template <class F> void keep(F &&f) { v.push_back(std::forward<F>(f)); }
  template <class F> void call(F &&f) {
    f();
    k++;
    n.clear();
  }
  template <class F> void view(F &&f) { s = f(); }
  void both(const std::string &WEAVEC_ESCAPES a, std::string_view b) {
    n.push_back(b);
  }
  void one(std::string_view b) { n.push_back(b); }
};
void no31(Kp &k) {
  int i = 0;
  k.keep([&] { i++; }); // expected-error {{the lambda is kept by what 'keep' keeps and captures 'i' by reference [weavec-safe:escape]}}
}
void ok32(Kp &k) {
  int i = 0;
  k.call([&] { i++; });
}
void no33(Kp &k) {
  std::string s = "a";
  k.view([&]() -> std::string_view { return s; }); // expected-error {{a borrow of 's' is stored in 'k', which outlives it [weavec-safe:escape]}}
}
void no34(Kp &k) {
  std::string s = "a";
  k.one(s); // expected-error {{a borrow of 's' is stored in 'k', which outlives it [weavec-safe:escape]}}
}

struct Mp {
  std::unordered_map<int, std::string> m;
  std::string &get(int i) { return m[i]; }
};
int ok41(Mp &p) {
  std::pair<std::string *, int> a{&p.get(1), 2};
  p.get(2);
  return a.first->size();
}
int ok42(Mp &p) {
  std::tuple<std::string *, std::string *> a{&p.get(1), &p.get(3)};
  p.get(2);
  return std::get<0>(a)->size();
}
int ok43(Mp &p) {
  std::optional<std::string *> a = &p.get(1);
  p.get(2);
  return (*a)->size();
}
int ok44(Mp &p) {
  std::vector<std::string *> a{&p.get(1)};
  p.get(2);
  return a[0]->size();
}
int no45(Mp &p) {
  auto a = std::pair{p.m.begin(), 1};
  p.get(2);
  return a.first->first; // expected-error {{'a' points into 'p.m', which 'get' may have changed [weavec-safe:stale-borrow]}}
}
int no46(Mp &p) {
  auto a = std::optional{p.m.begin()};
  p.get(2);
  return (*a)->first; // expected-error {{'a' points into 'p.m', which 'get' may have changed [weavec-safe:stale-borrow]}}
}
struct S2 {
  std::string *s;
  int n;
};
int ok47(Mp &p) {
  S2 a{&p.get(1), 2};
  p.get(2);
  return a.s->size();
}
struct S3 {
  std::unordered_map<int, std::string>::iterator s;
  int n;
};
int no48(Mp &p) {
  S3 a{p.m.begin(), 2};
  p.get(2);
  return a.s->first; // expected-error {{'a' points into 'p.m', which 'get' may have changed [weavec-safe:stale-borrow]}}
}
struct PD {
  virtual ~PD() = default;
  std::vector<int> d;
};
struct Reg {
  std::vector<std::unique_ptr<PD>> ps;
  template <class F> void each(F &&f) {
    for (std::size_t i = 0; i < ps.size(); i++)
      f(*ps[i]);
  }
};
struct Nn {
  std::string n;
};
struct Q2 {
  std::vector<Nn> n;
  void push(Nn m) { n.push_back(std::move(m)); }
};
struct W1 {
  Reg r;
  std::vector<Nn> v;
};
struct W2 {
  Reg r;
  Q2 q;
};
void ok51(W1 &w) {
  w.r.each([&](PD &) { w.v.push_back(Nn{"a"}); });
}
void ok52(W2 &w) {
  w.r.each([&](PD &) { w.q.push(Nn{"a"}); });
}
void ok53(W2 &w) {
  Reg &r = w.r;
  r.each([&](PD &) { w.q.push(Nn{"a"}); });
}
void ok54(W2 &w) {
  PD &r = *w.r.ps[0];
  auto f = [&] { w.q.push(Nn{"a"}); };
  f();
  r.d.clear();
}
