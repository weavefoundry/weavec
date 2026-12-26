// RFC 0053 amendment 93: a const function that gives access to what its object
// points to (std::unique_ptr's, std::shared_ptr's) reads nothing alone: what is
// done with the result counts.
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <memory>
#include <string>
#include <thread>
#include <vector>

struct W {
  std::unique_ptr<std::vector<int>> v;
};
int no1(W &w) {
  int &r = (*w.v)[0];
  auto f = [&] { w.v->clear(); };
  f();
  return r; // expected-error {{'r' was taken from 'w.v' before the call of 'f', which changes 'w.v' [weavec-safe:stale-borrow]}}
}
int no2(W &w) {
  int &r = (*w.v)[0];
  auto f = [&] {
    std::vector<int> *p = w.v.get();
    p->clear();
  };
  f();
  return r; // expected-error {{'r' was taken from 'w.v' before the call of 'f', which changes 'w.v' [weavec-safe:stale-borrow]}}
}
struct B {
  virtual ~B() = default;
  virtual void go() = 0;
  std::vector<int> d;
};
struct P {
  std::unique_ptr<B> b;
  std::vector<std::unique_ptr<B>> all;
};
int no3(P &w) {
  int &r = w.b->d[0];
  auto f = [&] { w.b->go(); };
  f();
  return r; // expected-error {{'r' was taken from 'w.b' before the call of 'f', which changes 'w.b' [weavec-safe:stale-borrow]}}
}
int no4(P &w) {
  int &r = w.b->d[0];
  auto f = [&] { w.b->d.clear(); };
  f();
  return r; // expected-error {{'r' was taken from 'w.b' before the call of 'f', which changes 'w.b' [weavec-safe:stale-borrow]}}
}
int no5(P &w) {
  int &r = w.all[0]->d[0];
  auto f = [&] {
    for (auto &b : w.all)
      b->go();
  };
  f();
  return r; // expected-error {{'r' was taken from 'w.all' before the call of 'f', which changes 'w.all' [weavec-safe:stale-borrow]}}
}
int no6(P &w) {
  int &r = w.all[0]->d[0];
  auto f = [&] { w.all.front()->d.push_back(1); };
  f();
  return r; // expected-error {{'r' was taken from 'w.all' before the call of 'f', which changes 'w.all' [weavec-safe:stale-borrow]}}
}
struct W2 {
  std::unique_ptr<std::vector<int>> v;
  std::unique_ptr<std::string> s;
  std::string t;
  std::unique_ptr<std::vector<std::string>> z;
};
int no11(W2 &w) {
  int &r = (*w.v)[0];
  auto f = [&] { w.v->clear(); };
  f();
  return r; // expected-error {{'r' was taken from 'w.v' before the call of 'f', which changes 'w.v' [weavec-safe:stale-borrow]}}
}
int no12(W2 &w) {
  int &r = (*w.v)[0];
  w.v->clear();
  return r; // expected-error {{'r' points into 'w.v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int no13(W2 &w) {
  int &r = w.v->at(0);
  w.v->clear();
  return r; // expected-error {{'r' points into 'w.v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int no14(W2 &w) {
  char &r = w.t[0];
  auto f = [&] { w.t.clear(); };
  f();
  return r; // expected-error {{'r' was taken from 'w.t' before the call of 'f', which changes 'w.t' [weavec-safe:stale-borrow]}}
}
int no15(W2 &w) {
  std::string &r = (*w.z)[0];
  auto f = [&] { w.z->clear(); };
  f();
  return r.size(); // expected-error {{'r' was taken from 'w.z' before the call of 'f', which changes 'w.z' [weavec-safe:stale-borrow]}}
}
int ok16(W2 &w) {
  std::string &r = (*w.z)[0];
  auto f = [&] { w.v->clear(); };
  f();
  return r.size();
}
int no17() {
  auto v = std::make_unique<std::vector<int>>(3);
  int &r = (*v)[0];
  auto f = [&] { v->clear(); };
  f();
  return r; // expected-error {{'r' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}
void no21(W &w) {
  std::jthread t([&] { w.v->clear(); }); // expected-error {{'w' is shared with a thread, and 'W' is not safe to share [weavec-safe:thread-share]}}
  (void)w.v->size();
}
struct R {
  std::unique_ptr<std::vector<int>> v;
  int at(int i) const { return (*v)[i]; }
  std::size_t size() const { return v->size(); }
};
int ok22(R &w) {
  int &r = (*w.v)[0];
  auto f = [&] { return w.at(1) + w.v->size() + w.size(); };
  f();
  return r;
}
