// RFC 0053 amendment 94: the body of the callee is read again with what a
// callback may end: an iterator held across the call, in a library function or
// a struct too.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

struct Nm {
  std::string n;
  std::vector<int> d;
};
struct R {
  std::unordered_map<int, Nm> v;
  std::vector<Nm> w;
  std::map<int, Nm> o;
  Nm &get(int i) { return v[i]; }
  Nm &add(int i) {
    w.push_back({});
    return w.back();
  }
  template <class F> void lib(F &&f) {
    std::find_if(v.begin(), v.end(), [&](auto &p) {
      f(p.second);
      return true;
    });
  }
  template <class F> void nest(F &&f) {
    auto it = v.begin();
    auto g = [&] {
      f(it->second);
      return it->first;
    };
    g();
    g();
  }
  template <class F> void rng(F &&f) {
    for (auto &[k, n] : o)
      f(n);
  }
  template <class F> void tup(F &&f) {
    std::tuple t{v.begin(), 1};
    f(std::get<0>(t)->second);
    std::get<0>(t)->second.n = "a";
  }
  template <class F> void rec(F &&f, int d) {
    auto it = v.begin();
    f(it->second);
    if (d)
      rec(f, d - 1);
  }
  template <class F> void rec2(F &&f, int d) {
    auto it = v.begin();
    if (d)
      rec2(f, d - 1);
    f(it->second);
  }
  template <class F> void two(F &&f, Nm &a) {
    f(a);
    a.n = "x";
  }
  template <class F> void vecs(F &&f) {
    for (auto &n : w)
      f(n);
  }
  template <class F> void idx(F &&f) {
    for (std::size_t i = 0; i < w.size(); i++)
      f(w[i]);
  }
  template <class F> void hold(F &&f) {
    Nm &n = v[0];
    int &x = n.d[0];
    f(n);
    x = 1; // expected-error {{'x' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  }
  template <class F> void holdit(F &&f) {
    struct H {
      std::unordered_map<int, Nm>::iterator i;
    } h{v.begin()};
    f(h.i->second);
    h.i->second.n = "a";
  }
};
void no1(R &r) {
  r.lib([&](Nm &) { r.get(1); }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
void no2(R &r) {
  r.nest([&](Nm &) { r.get(1); }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
void no3(R &r) {
  r.rng([&](Nm &n) { n.n = r.get(1).n; }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
void no4(R &r) {
  r.rng([&](Nm &n) { r.o.try_emplace(3); }); // expected-error {{the lambda may change 'r.o', which is passed with it [weavec-safe:call-alias]}}
}
void no5(R &r) {
  r.tup([&](Nm &) { r.get(1); }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
void no6(R &r) {
  r.rec([&](Nm &) { r.get(1); }, 2); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
void no7(R &r) {
  r.rec2([&](Nm &) { r.get(1); }, 2); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
void ok8(R &r) {
  r.two([&](Nm &) { r.get(1); }, r.o[1]);
}
void no9(R &r) {
  r.vecs([&](Nm &) { r.add(1); }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
void no10(R &r) {
  r.idx([&](Nm &n) { // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
    r.add(1);
    n.n = "x";
  });
}
void no11(R &r) {
  r.hold([&](Nm &n) { // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
    r.get(1);
    n.n = "x";
  });
}
void no12(R &r) {
  r.hold([&](Nm &n) { // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
    r.get(1);
    n.d.clear();
  });
}
void no13(R &r) {
  r.holdit([&](Nm &n) { r.get(1); }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
void no14(R &r) {
  r.vecs([&](Nm &) { r.w.clear(); }); // expected-error {{the lambda may change 'r.w', which is passed with it [weavec-safe:call-alias]}}
}
void no15(R &r) {
  r.rng([&](Nm &) { r.o.erase(1); }); // expected-error {{the lambda may change 'r.o', which is passed with it [weavec-safe:call-alias]}}
}
void no16(R &r) {
  r.rng([&](Nm &n) { r.o[2].d.clear(); }); // expected-error {{the lambda may change 'r.o', which is passed with it [weavec-safe:call-alias]}}
  r.hold([&](Nm &n) { r.v[0].d.clear(); }); // expected-error {{the lambda may change 'r.v', which is passed with it [weavec-safe:call-alias]}}
}
void no17(R &r) {
  r.hold([&](Nm &n) { r.v[0].d.push_back(1); }); // expected-error {{the lambda may change 'r.v', which is passed with it [weavec-safe:call-alias]}}
}
void no18(R &r) {
  r.hold([&](Nm &n) { r.get(0).d.push_back(1); }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
struct V {
  R r;
  std::vector<int> e;
  int *cur = nullptr;
  void no19() {
    int &x = e[0];
    r.rng([&](Nm &) { e.push_back(1); });
    x = 1; // expected-error {{'x' was taken from 'e' before the call to 'rng', which may call the lambda, which changes 'e' [weavec-safe:stale-borrow]}}
  }
  void ok20() {
    r.rng([&](Nm &) { e.push_back(1); });
  }
};
void no21(V &v) {
  int &x = v.e[0];
  v.r.rng([&](Nm &) { v.e.push_back(1); });
  x = 1; // expected-error {{'x' was taken from 'v.e' before the call to 'rng', which may call the lambda, which changes 'v.e' [weavec-safe:stale-borrow]}}
}
void ok22(V &v) {
  v.r.rng([&](Nm &) { v.e.push_back(1); });
}
void no23(V &v) {
  v.r.vecs([&](Nm &) { // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
    auto &q = v;
    q.r.w.clear();
  });
}
void no24(V &v) {
  v.r.vecs([&v](Nm &) { std::exchange(v.r.w, {}); }); // expected-error {{no member named 'exchange' in namespace 'std'; did you mean 'std::__atomic_impl::exchange'?}} expected-error {{no matching function for call to 'exchange'}} expected-error {{the lambda may change 'v.r', which is passed with it [weavec-safe:call-alias]}}
}
void no25(V &v) {
  v.r.vecs([p = &v](Nm &) { p->r.w.clear(); }); // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
}
void no26(V &v) {
  v.r.vecs([&](Nm &) { v = V{}; }); // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
}
void no27(V &v) {
  v.r.vecs([&](Nm &) { // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
    auto in = [&] { v.r.w.clear(); };
    in();
  });
}
