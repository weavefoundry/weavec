// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// What a function returns of its arguments, by its body: the member of 's' that
// 'name(s)' names, and not the rest of 's'. (RFC 0053, amendment 261.)
#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
struct S {
  std::string n;
  std::vector<std::string> v;
  std::vector<S> kids;
  std::unique_ptr<S> one;
};
std::string &name(S &s) { return s.n; }
std::string &item(S &s, int i) { return s.v[i]; }
S &pick(S &a, S &b, bool c) { return c ? a : b; }
std::string *nameOf(S *s) { return s ? &s->n : nullptr; }
S *kid(S *s) { return s->kids.empty() ? nullptr : &s->kids[0]; }
S &deep(S &s) { return s.one->kids[0]; }
std::string_view text(const S &s WEAVEC_LIFETIMEBOUND) { return s.n; }
std::string &chain(S &s) { return name(deep(s)); }
S &rec(S &s, int n) { return n == 0 ? s : rec(s.kids[0], n - 1); }
S *walk(S *s) {
  while (s->one)
    s = s->one.get();
  return s;
}
int a1(S &s) {
  auto &x = name(s);
  s.v.clear();
  return static_cast<int>(x.size());
}
int b1(S &s) {
  auto &x = item(s, 0);
  s.v.clear();
  // expected-error@+1 {{'x' points into 's.v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int a2(S &s) {
  auto &x = item(s, 0);
  s.kids.clear();
  return static_cast<int>(x.size());
}
int b2(S &s, S &t) {
  auto &x = pick(s, t, true).v[0];
  t.v.clear();
  // expected-error@+1 {{'x' points into 't.v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int a3(S &s) {
  auto *x = nameOf(&s);
  s.v.clear();
  return x ? static_cast<int>(x->size()) : 0;
}
int b3(S &s) {
  auto *x = kid(&s);
  s.kids.clear();
  // expected-error@+1 {{'x' points into 's.kids', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return x ? static_cast<int>(x->n.size()) : 0;
}
int a4(S &s) {
  auto *x = kid(&s);
  s.v.clear();
  return x ? static_cast<int>(x->n.size()) : 0;
}
int b4(S &s) {
  auto &x = deep(s);
  s.one.reset();
  // expected-error@+1 {{'x' points into 's.one', which 'reset' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.n.size());
}
int a5(S &s) {
  auto &x = deep(s);
  s.kids.clear();
  return static_cast<int>(x.n.size());
}
int a6(S &s) {
  auto x = text(s);
  s.v.clear();
  return static_cast<int>(x.size());
}
int b5(S &s) {
  auto x = text(s);
  s.n += "a";
  // expected-error@+1 {{'x' points into 's.n', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int b6(S &s) {
  auto &x = chain(s);
  s.one.reset();
  // expected-error@+1 {{'x' points into 's.one', which 'reset' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int b7(S &s) {
  auto &x = rec(s, 2);
  s.kids.clear();
  // expected-error@+1 {{'x' points into 's.kids', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.n.size());
}
int b8(S &s) {
  auto *x = walk(&s);
  s.one.reset();
  // expected-error@+1 {{'x' points into 's.one', which 'reset' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(x->n.size());
}
int b9(std::vector<S> &v) {
  auto &x = name(v[0]);
  v.clear();
  // expected-error@+1 {{'x' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int b10(std::vector<S> &v) {
  auto &x = item(v[0], 0);
  v.push_back({});
  // expected-error@+1 {{'x' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int b11(std::vector<S> &v) {
  auto &x = item(v[0], 0);
  v[1].v.clear();
  // expected-error@+1 {{'x' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
std::string &b12() {
  S s;
  // expected-error@+1 {{a reference to 's.n' is returned, and it does not outlive the function [weavec-safe:escape]}}
  return name(s);
}
// expected-error@+1 {{a reference to 's.n' is returned, and it does not outlive the function [weavec-safe:escape]}}
std::string &b13(S s) { return *nameOf(&s); }
int b14() {
  auto &x = name(*std::make_unique<S>());
  // expected-error@+1 {{'x' points into a temporary 'std::unique_ptr<S>', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int b15(std::map<int, S> &m) {
  auto &x = name(m[1]);
  m.erase(1);
  // expected-error@+1 {{'x' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(x.size());
}
int a7(std::map<int, S> &m) {
  auto &x = name(m[1]);
  m[2].v.clear();
  return static_cast<int>(x.size());
}
