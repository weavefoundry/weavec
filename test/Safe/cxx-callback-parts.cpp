// RFC 0053 amendment 94: a lambda that uses a captured struct by its members
// changes those members, and what a view among them points to only if it names
// it.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct Nm {
  std::string n;
  std::vector<int> d;
};
struct R {
  std::unordered_map<int, Nm> v;
  Nm &get(int i) { return v[i]; }
  template <class F> void h1(F &&f) {
    Nm &n = v[0];
    f(n);
    n.n = "x";
  }
  template <class F> void h2(F &&f) {
    Nm &n = v[0];
    int &x = n.d[0];
    f(n);
  }
  template <class F> void h3(F &&f) {
    Nm &n = v[0];
    std::string &x = n.n;
    f(n);
    x = "a";
  }
  template <class F> void h4(F &&f) {
    Nm &n = v[0];
    int &x = n.d[0];
    f(n);
    x = 1; // expected-error {{'x' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  }
};
void ok1(R &r) {
  r.h1([&](Nm &n) {
    r.get(1);
    n.n = "x";
  });
}
void ok2(R &r) {
  r.h2([&](Nm &n) {
    r.get(1);
    n.n = "x";
  });
}
void ok3(R &r) {
  r.h3([&](Nm &n) { r.get(1); });
}
void no4(R &r) {
  r.h4([&](Nm &n) { r.get(1); }); // expected-error {{the lambda may change 'r', which is passed with it [weavec-safe:call-alias]}}
}
struct V {
  std::vector<int> e;
  std::vector<std::string> w;
  std::string_view s;
  std::vector<std::string_view> vs;
  std::string *p;
};
int ok5(V &v) {
  int &x = v.e[0];
  auto f = [&] { v.w.clear(); };
  f();
  return x;
}
int no6(V &v) {
  int &x = v.e[0];
  auto f = [&] {
    v.w.clear();
    v.e.clear();
  };
  f();
  return x; // expected-error {{'x' was taken from 'v.e' before the call of 'f', which changes 'v.e' [weavec-safe:stale-borrow]}}
}
int no7() {
  std::string t = "a";
  V v;
  v.p = &t;
  char &c = t[0];
  auto f = [&] { v.p->clear(); }; // expected-error {{'v.p' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
  f();
  return c; // expected-error {{'c' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
}
int no8() {
  V v;
  {
    std::string t = "a";
    auto f = [&] { v.s = t; };
    f();
  }
  return v.s.size(); // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int no9() {
  V v;
  {
    std::string t = "a";
    auto f = [&] { v.vs.push_back(t); };
    f();
  }
  return v.vs.size(); // expected-error {{'v' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int no10(V &v) {
  std::string_view &x = v.vs[0];
  auto f = [&] { v.vs.clear(); };
  f();
  return x.size(); // expected-error {{'x' was taken from 'v.vs' before the call of 'f', which changes 'v.vs' [weavec-safe:stale-borrow]}}
}
int ok11(V &v) {
  std::string_view &x = v.vs[0];
  auto f = [&] { v.w.clear(); };
  f();
  return x.size();
}
int no12() {
  std::string t = "a";
  V v;
  v.vs.push_back(t);
  auto f = [&] {
    v.w.clear();
    t.clear();
  };
  f();
  return v.vs[0].size(); // expected-error {{'v' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
}
struct VP {
  std::string *p;
  std::vector<std::string> w;
  std::string &r;
  void reset() { p->clear(); } // expected-error {{'this->p' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
};
int no21(std::string &t) {
  VP v{&t, {}, t};
  char &c = t[0];
  auto f = [&] { v.r.clear(); };
  f();
  return c; // expected-error {{'c' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
}
int no22(std::string &t) {
  VP v{&t, {}, t};
  char &c = t[0];
  auto f = [&] { *v.p = "a"; }; // expected-error {{'*v.p' is reached through a pointer kept in memory, and 'operator=' may change what it owns [weavec-safe:owner-path]}}
  f();
  return c; // expected-error {{'c' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
}
int no23(std::string &t) {
  VP v{&t, {}, t};
  char &c = t[0];
  auto f = [&] { v.reset(); };
  f();
  return c; // expected-error {{'c' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
}
int no24(std::string &t) {
  VP v{&t, {}, t};
  char &c = t[0];
  auto f = [&] {
    std::string *q = v.p;
    q->clear(); // expected-error {{'q' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
  };
  f();
  return c; // expected-error {{'c' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
}
int no25(std::string &t) {
  VP v{&t, {}, t};
  char &c = t[0];
  auto f = [&] { v.w.clear(); };
  f();
  return c; // expected-error {{'c' was taken from 't' before the call of 'f', which changes 't' [weavec-safe:stale-borrow]}}
}
