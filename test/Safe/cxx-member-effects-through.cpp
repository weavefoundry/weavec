// RFC 0053 amendment 51: what a member function's body changes by another name, a
// callable, a parameter or another member function, its call changes.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <memory>
#include <string>
#include <vector>
struct Log {
  std::vector<std::string> lines;
};
class C {
public:
  template <class F>
  void each(F f) {
    for (auto &x : v_)
      f(x);
  }
  void add(int n) { v_.push_back(n); }
  void addTo(std::vector<int> &o) { o.push_back(1); }
  void hook() {
    if (on_)
      on_();
  }
  int &front() { return v_.front(); }
  int &pick(std::vector<int> &o) { return o.front(); }
  int &either(std::vector<int> &o, bool b) {
    return b ? o.front() : v_.front();
  }
  std::vector<int> *raw() { return &v_; }
  void viaRaw() { raw()->clear(); }
  void viaRef() {
    auto &r = v_;
    r.clear();
  }
  void viaLambda() {
    auto f = [this] { v_.clear(); };
    f();
  }
  void viaStd() {
    std::function<void()> f = [this] { v_.clear(); };
    f();
  }
  void viaOther() { other(*this); }
  static void other(C &c) { c.v_.clear(); }
  void assignAll() { *this = C(); }
  void swapAll(C &o) { std::swap(*this, o); }
  void nested() { inner_.v.clear(); }
  int &innerFront() { return inner_.v.front(); }
  void both() { nested(); }
  void ptrTo() {
    auto *p = &inner_;
    p->v.clear();
  }
  int &cached() {
    if (inner_.v.empty())
      inner_.v.push_back(1);
    return inner_.v.front();
  }
  void loop() {
    for (int i = 0; i < 2; ++i) {
      if (i == 1)
        inner_.v.clear();
    }
  }
  void dead() { return; }
  void moved(std::vector<int> o) { v_ = std::move(o); }

private:
  std::vector<int> v_;
  std::function<void()> on_;
  struct In {
    std::vector<int> v;
  } inner_;
};
int a1(C &c) {
  int &x = c.front();
  c.each([&](int) { c.add(1); }); // expected-error {{the lambda may change 'c', which is passed with it [weavec-safe:call-alias]}}
  return x; // expected-error {{'x' was taken from 'c' before the call to 'each', which may call the lambda, which changes 'c' [weavec-safe:stale-borrow]}}
}
int a2(C &c) {
  std::vector<int> o{1};
  int &x = o[0];
  c.addTo(o);
  return x; // expected-error {{'x' was taken from 'o' before the call to 'addTo', which may change what 'o' owns [weavec-safe:stale-borrow]}}
}
int a5(C &c) {
  std::vector<int> o{1};
  int &x = c.pick(o);
  o.push_back(1);
  return x; // expected-error {{'x' points into 'o', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int a6(C &c) {
  std::vector<int> o{1};
  int &x = c.either(o, true);
  o.push_back(1);
  return x; // expected-error {{'x' points into 'o', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int a7(C &c) {
  std::vector<int> o{1};
  int &x = c.either(o, true);
  c.add(1);
  return x; // expected-error {{'x' points into 'c.v_', which 'add' may have changed [weavec-safe:stale-borrow]}}
}
int a8(C &c) {
  int &x = c.front();
  c.viaRaw();
  return x; // expected-error {{'x' points into 'c.v_', which 'viaRaw' may have changed [weavec-safe:stale-borrow]}}
}
int a9(C &c) {
  int &x = c.front();
  c.viaRef();
  return x; // expected-error {{'x' points into 'c.v_', which 'viaRef' may have changed [weavec-safe:stale-borrow]}}
}
int a10(C &c) {
  int &x = c.front();
  c.viaLambda();
  return x; // expected-error {{'x' points into 'c.v_', which 'viaLambda' may have changed [weavec-safe:stale-borrow]}}
}
int a11(C &c) {
  int &x = c.front();
  c.viaStd();
  return x; // expected-error {{'x' points into 'c.v_', which 'viaStd' may have changed [weavec-safe:stale-borrow]}}
}
int a12(C &c) {
  int &x = c.front();
  c.viaOther();
  return x; // expected-error {{'x' points into 'c', which 'viaOther' may have changed [weavec-safe:stale-borrow]}}
}
int a13(C &c) {
  int &x = c.front();
  c.assignAll();
  return x; // expected-error {{'x' points into 'c', which 'assignAll' may have changed [weavec-safe:stale-borrow]}}
}
int a14(C &c, C &d) {
  int &x = c.front();
  c.swapAll(d);
  return x; // expected-error {{'x' points into 'c', which 'swapAll' may have changed [weavec-safe:stale-borrow]}}
}
int a15(C &c, C &d) {
  int &x = d.front();
  c.swapAll(d);
  return x; // expected-error {{'x' was taken from 'd' before the call to 'swapAll', which may change what 'd' owns [weavec-safe:stale-borrow]}}
}
int a16(C &c) {
  int &x = c.innerFront();
  c.both();
  return x; // expected-error {{'x' points into 'c.inner_', which 'both' may have changed [weavec-safe:stale-borrow]}}
}
int a17(C &c) {
  int &x = c.innerFront();
  c.ptrTo();
  return x; // expected-error {{'x' points into 'c.inner_', which 'ptrTo' may have changed [weavec-safe:stale-borrow]}}
}
int a18(C &c) {
  int &x = c.innerFront();
  int &y = c.cached();
  return x + y; // expected-error {{'x' points into 'c.inner_', which 'cached' may have changed [weavec-safe:stale-borrow]}}
}
int a19(C &c) {
  int &x = c.innerFront();
  c.loop();
  return x; // expected-error {{'x' points into 'c.inner_', which 'loop' may have changed [weavec-safe:stale-borrow]}}
}
int a20(C &c) {
  int &x = c.front();
  c.moved({1});
  return x; // expected-error {{'x' points into 'c.v_', which 'moved' may have changed [weavec-safe:stale-borrow]}}
}
int a22(C &c) {
  int &x = (*c.raw())[0];
  c.viaRaw();
  return x; // expected-error {{'x' points into 'c.v_', which 'viaRaw' may have changed [weavec-safe:stale-borrow]}}
}
int a23(C &c) {
  int &x = c.front();
  c.addTo(*c.raw());
  return x; // expected-error {{'x' was taken from 'c.v_' before the call to 'addTo', which may change what 'c.v_' owns [weavec-safe:stale-borrow]}}
}

int a24(C &c) {
  int &x = c.front();
  c.nested();
  c.dead();
  return x;
}
