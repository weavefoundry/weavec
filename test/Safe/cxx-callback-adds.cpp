// RFC 0053 amendment 94: a callback may add to the maps of the object it is
// passed beside, or change another of its members, if what the callee does
// afterwards still stands.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <memory>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <vector>

struct Ent {
  unsigned i = 0;
  unsigned g = 0;
};
struct PB {
  virtual ~PB() = default;
  virtual void rm(unsigned i) = 0;
};
template <class T> struct Pl final : PB {
  std::vector<T> d;
  std::vector<unsigned> o;
  T *find(unsigned i) { return i < d.size() ? &d[i] : nullptr; }
  void rm(unsigned i) override { d.pop_back(); }
  const std::vector<unsigned> &owners() const { return o; }
};
struct Hp {
  int c = 0;
};
struct Tg {
  Ent e;
};
struct Nm {
  std::string n;
};
class Reg {
public:
  bool alive(Ent e) const;
  void destroy(Ent e);
  template <class T> T *get(Ent e) {
    return alive(e) ? pool<T>().find(e.i) : nullptr;
  }
  template <class T, class Fn> void each(Fn &&fn) {
    const std::vector<unsigned> os = pool<T>().owners();
    for (unsigned i : os)
      if (T *f = pool<T>().find(i))
        fn(Ent{i, 0}, *f);
  }

private:
  template <class T> Pl<T> &pool() {
    std::unique_ptr<PB> &s = ps[std::type_index(typeid(T))];
    if (!s)
      s = std::make_unique<Pl<T>>();
    return static_cast<Pl<T> &>(*s);
  }
  std::vector<unsigned> gs;
  std::unordered_map<std::type_index, std::unique_ptr<PB>> ps;
};
struct Q {
  std::vector<Nm> n;
  void push(Nm m) { n.push_back(std::move(m)); }
};
struct Wd {
  Reg r;
  Q q;
  float t = 0;
};
int ok1(Wd &w, Ent h, std::vector<Ent> &v) {
  Tg *t = w.r.get<Tg>(h);
  auto n =
      std::find_if(v.begin(), v.end(), [&](Ent o) { return w.r.alive(o); });
  if (n != v.end()) t->e = *n;
  return 0;
}
int ok2(Wd &w, Ent h) {
  Tg *t = w.r.get<Tg>(h);
  if (w.r.alive(h))
    t->e = h;
  return 0;
}
void ok3(Wd &w) {
  Reg &r = w.r;
  r.each<Tg>([&](Ent s, Tg &t) {
    Hp *h = r.get<Hp>(t.e);
    if (h != nullptr)
      h->c--;
  });
}
void ok4(Wd &w) {
  Reg &r = w.r;
  r.each<Tg>([&](Ent s, Tg &t) { w.q.push(Nm{"a"}); });
  Nm *n = r.get<Nm>(Ent{});
}
void no5(Wd &w) {
  Reg &r = w.r;
  r.each<Tg>([&](Ent s, Tg &t) { r.destroy(s); }); // expected-error {{the lambda may change 'w.r', which is passed with it [weavec-safe:call-alias]}}
}
void no6(Wd &w) {
  Tg *t = w.r.get<Tg>(Ent{});
  w.r.destroy(Ent{});
  t->e = Ent{}; // expected-error {{'t' points into 'w.r', which 'destroy' may have changed [weavec-safe:stale-borrow]}}
}
void ok7(Wd &w) {
  Reg &r = w.r;
  Tg *t = r.get<Tg>(Ent{});
  Hp *h = r.get<Hp>(Ent{});
  if (t && h)
    h->c = t->e.i;
}
struct R2 {
  std::unordered_map<int, std::unique_ptr<Nm>> m;
  std::unordered_map<int, Nm> v;
  Nm &get(int i) { return v[i]; }
  Nm *find(int i) {
    auto it = v.find(i);
    return it == v.end() ? nullptr : &it->second;
  }
  template <class F> void all(F &&f) {
    for (auto &[k, n] : v)
      f(n);
  }
  template <class F> void keys(F &&f) {
    std::vector<int> ks;
    for (auto &[k, n] : v)
      ks.push_back(k);
    for (int k : ks)
      if (Nm *n = find(k))
        f(*n);
  }
  template <class F> void viaAny(F &&f) {
    std::for_each(v.begin(), v.end(), [&](auto &p) { f(p.second); });
  }
  template <class F> void after(F &&f) {
    auto it = v.find(1);
    if (it == v.end())
      return;
    f(it->second);
    it->second.n = "x";
  }
  template <class F> void ref(F &&f) {
    auto it = v.find(1);
    if (it == v.end())
      return;
    Nm &n = it->second;
    f(n);
    n.n = "x";
  }
  template <class F> void its(F &&f) { f(v.begin()); }
  template <class F> void fwd(F &&f) { keys(std::forward<F>(f)); }
};
void ok31(R2 &r) {
  r.keys([&](Nm &n) { n.n += r.get(3).n; });
}
void no32(R2 &r) {
  r.all([&](Nm &n) { n.n += r.get(3).n; }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
void no33(R2 &r) {
  r.viaAny([&](Nm &n) { n.n += r.get(3).n; }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
void no34(R2 &r) {
  r.after([&](Nm &n) { n.n += r.get(3).n; }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
void ok35(R2 &r) {
  r.ref([&](Nm &n) { n.n += r.get(3).n; });
}
void no36(R2 &r) {
  r.its([&](auto it) { // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
    r.get(3);
    it->second.n = "x";
  });
}
void ok37(R2 &r) {
  r.all([&](Nm &n) {
    if (Nm *o = r.find(3))
      n.n += o->n;
  });
}
void no38(R2 &r) {
  r.keys([&](Nm &n) { r.v.clear(); }); // expected-error {{the lambda may change 'r.v', which is passed with it [weavec-safe:call-alias]}}
}
void no39(R2 &r) {
  r.keys([&](Nm &n) { // expected-error {{the lambda may change 'r.v', which is passed with it [weavec-safe:call-alias]}}
    r.v.erase(3);
    n.n = "x";
  });
}
void no40(R2 &r) {
  Nm &n = r.get(1);
  r.keys([&](Nm &o) { r.get(4).n = o.n; }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
  n.n = "x"; // expected-error {{'n' was taken from 'r' before the call to 'keys', which may call the lambda, which changes 'r' [weavec-safe:stale-borrow]}}
}
void no41(R2 &r) {
  auto it = r.v.find(1); if (it == r.v.end()) return;
  r.keys([&](Nm &o) { r.get(4).n = o.n; }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
  it->second.n = "x"; // expected-error {{'it' was taken from 'r' before the call to 'keys', which may call the lambda, which changes 'r' [weavec-safe:stale-borrow]}}
}
template <class F> void over(R2 &r, F f) {
  for (auto &[k, n] : r.v)
    f(n);
}
template <class F> void over2(R2 &r, F f) {
  Nm &a = r.get(0);
  f(a);
  a.n = "y";
}
void no42(R2 &r) {
  over(r, [&](Nm &n) { r.get(3); }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
void ok43(R2 &r) {
  over2(r, [&](Nm &n) { r.get(3); });
}
struct Lg {
  std::string &o;
};
struct Pr : PB {
  std::string *o;
  void rm(unsigned) override { o->clear(); } // expected-error {{'this->o' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
};
struct Hs {
  std::unique_ptr<PB> p;
  int go() {
    p->rm(1);
    return 1;
  }
  int peek() const { return 1; }
};
int no51() {
  std::string s = "a";
  Hs h;
  auto q = std::make_unique<Pr>();
  q->o = &s;
  h.p = std::move(q);
  char &c = s[0];
  auto f = [&] { h.go(); };
  f();
  return c; // expected-error {{'c' was taken from 's' before the call of 'f', which changes 's' [weavec-safe:stale-borrow]}}
}
struct Pt {
  std::vector<std::string> a, b;
};
int ok61(Pt &p) {
  std::string &s = p.a[0];
  auto f = [&] { p.b.clear(); };
  f();
  return s.size();
}
int no62(Pt &p) {
  std::string &s = p.a[0];
  auto f = [&] {
    p.b.clear();
    p.a.clear();
  };
  f();
  return s.size(); // expected-error {{'s' was taken from 'p.a' before the call of 'f', which changes 'p.a' [weavec-safe:stale-borrow]}}
}
int no63(Pt &p) {
  std::string &s = p.a[0];
  auto f = [&] {
    p.b.clear();
    Pt &q = p;
    q.a.clear();
  };
  f();
  return s.size(); // expected-error {{'s' was taken from 'p' before the call of 'f', which changes 'p' [weavec-safe:stale-borrow]}}
}
int ok64() {
  Pt p;
  p.a.push_back("a");
  std::string &s = p.a[0];
  auto f = [&] { p.b.clear(); };
  f();
  return s.size();
}
int no65() {
  Pt p;
  p.a.push_back("a");
  std::string &s = p.b[0];
  auto f = [&] { p.b.clear(); };
  f();
  return s.size(); // expected-error {{'s' was taken from 'p.b' before the call of 'f', which changes 'p.b' [weavec-safe:stale-borrow]}}
}
struct Qt : Pt {
  std::vector<int> c;
};
int no66(Qt &p) {
  std::string &s = p.a[0];
  auto f = [&] { p.a.clear(); };
  f();
  return s.size(); // expected-error {{'s' was taken from 'p' before the call of 'f', which changes 'p' [weavec-safe:stale-borrow]}}
}
