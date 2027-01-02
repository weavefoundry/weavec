// RFC 0053 amendment 127: the views in a container that a range of owners fills
// are of what each owner owns: a change of one of those ends them.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

using S = std::string;
using V = std::string_view;
char c1() {
  std::vector<S> v{"a"};
  std::vector<V> w(v.begin(), v.end());
  v[0] = "zzzz";
  return w[0][0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char c2() {
  std::vector<S> v{"a"};
  std::vector<V> w{v[0]};
  v[0] = "zzzz";
  return w[0][0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char c3() {
  std::vector<S> v{"a"};
  V w = v[0];
  v[0] = "zzzz";
  return w[0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char c4() {
  std::vector<S> v{"a"};
  auto it = v.begin();
  V w = *it;
  v[0] = "zzzz";
  return w[0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char c5() {
  std::vector<S> v{"a"};
  std::set<V> w(v.begin(), v.end());
  v.clear();
  return (*w.begin())[0]; // expected-error {{'w' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
char c6() {
  std::vector<S> v{"a"};
  std::set<V> w(v.begin(), v.end());
  v[0].clear();
  return (*w.begin())[0]; // expected-error {{'w' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
char c7() {
  std::vector<S> v{"a"};
  std::vector<V> w;
  w.assign(v.begin(), v.end());
  v[0] = "zzzz";
  return w[0][0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char c8() {
  std::vector<S> v{"a"};
  std::vector<V> w;
  std::copy(v.begin(), v.end(), std::back_inserter(w));
  v[0] = "zzzz";
  return w[0][0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char c9() {
  std::vector<S> v{"a"};
  std::vector<V> w;
  for (const S &s : v)
    w.push_back(s);
  v[0] = "zzzz";
  return w[0][0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char c10() {
  std::vector<S> v{"a"};
  std::vector<V> w;
  w.insert(w.end(), v.begin(), v.end());
  for (S &s : v)
    s = "qqqqq";
  return w[0][0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char c11() {
  std::vector<S> v{"a"};
  std::vector<V> w;
  std::ranges::copy(v, std::back_inserter(w));
  v.front() = "zzzz";
  return w[0][0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char c12() {
  std::vector<S> v{"a"};
  std::vector<V> w(1);
  std::ranges::copy(v, w.begin());
  v.front() = "zzzz";
  return w[0][0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char c13() {
  std::map<S, S> v{{"a", "b"}};
  std::map<V, V> w(v.begin(), v.end());
  v["a"] = "ccccc";
  return w["a"][0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char c14() {
  std::vector<S> v{"a"};
  std::vector<V> w(v.size());
  std::ranges::transform(v, w.begin(), [](const S &s) -> V { return s; });
  v.back() = "zzzz";
  return w[0][0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
int h1() {
  std::vector<S> v{"a"};
  std::vector<S> w(v.begin(), v.end());
  v[0] = "zzzz";
  return w[0][0];
}
int h2() {
  std::vector<S> v{"a"};
  std::vector<S>::iterator it = v.begin();
  v[0] = "zzzz";
  return (*it)[0];
}
int h3() {
  std::vector<S> v{"a"};
  std::vector<const S *> w{&v[0]};
  v[0] = "zzzz";
  return (*w[0])[0];
}
int h4() {
  std::vector<S> v{"a"};
  std::vector<std::vector<S>::iterator> w{v.begin()};
  v[0] = "zzzz";
  return (*w[0])[0];
}
struct Node {
  S name;
  std::vector<std::unique_ptr<Node>> kids;
  std::vector<S> tags;
};
char d3() {
  std::map<S, S> v{{"a", "b"}};
  std::map<V, V> w(v.begin(), v.end());
  v["a"] = "ccccc";
  return w["a"][0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char d4() {
  std::vector<Node> v(1);
  std::vector<std::span<const S>> w;
  for (const Node &n : v)
    w.push_back(n.tags);
  v[0].tags.clear();
  return w[0][0][0]; // expected-error {{'w' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
char d5() {
  std::vector<std::vector<S>> v(1);
  std::vector<std::span<const S>> w(v.begin(), v.end());
  v[0].clear();
  return w[0][0][0]; // expected-error {{'w' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
char d6() {
  std::vector<std::unique_ptr<S>> v;
  std::vector<S *> w;
  std::ranges::transform(v, std::back_inserter(w), &std::unique_ptr<S>::get);
  v[0].reset();
  return (*w[0])[0]; // expected-error {{'w' points into 'v', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
char d7() {
  std::vector<std::unique_ptr<S>> v;
  std::vector<S *> w;
  for (auto &p : v)
    w.push_back(p.get());
  v[0].reset();
  return (*w[0])[0]; // expected-error {{'w' points into 'v', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
char d8() {
  S a[2] = {"a", "b"};
  std::vector<V> w(std::begin(a), std::end(a));
  a[0] = "zzzz";
  return w[0][0]; // expected-error {{'w' points into 'a', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char d9() {
  S a[2] = {"a", "b"};
  std::vector<V> w(a, a + 2);
  a[0] = "zzzz";
  return w[0][0]; // expected-error {{'w' points into 'a', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char d10() {
  std::vector<S> v{"a"};
  std::set<V> w;
  w.insert(v.begin(), v.end());
  v[0] = "zzzz";
  return (*w.begin())[0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char d11() {
  std::vector<S> v{"a"};
  std::set<V> w;
  for (auto it = v.begin(); it != v.end(); ++it)
    w.insert(*it);
  v[0] = "zzzz";
  return (*w.begin())[0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char d12() {
  std::vector<S> v{"a"};
  std::map<V, int> w;
  std::ranges::for_each(v, [&](const S &s) { ++w[s]; });
  v[0] = "zzzz";
  return w.begin()->first[0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char d13() {
  std::vector<S> v{"a"};
  std::list<V> w;
  w.assign(v.rbegin(), v.rend());
  v[0] = "zzzz";
  return w.front()[0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
int g1() {
  std::vector<S> v{"b", "a"};
  std::vector<const S *> w;
  for (const S &s : v)
    w.push_back(&s);
  std::ranges::sort(w, {}, [](const S *s) { return *s; });
  return static_cast<int>(w[0]->size());
}
int g2(std::vector<S> &v) {
  std::vector<V> w(v.begin(), v.end());
  std::ranges::sort(w);
  std::vector<S> u(w.begin(), w.end());
  v = std::move(u);
  return static_cast<int>(v.size());
}
int g3(const std::vector<S> &v) {
  std::set<V> w(v.begin(), v.end());
  S out;
  for (V x : w)
    out += x;
  return static_cast<int>(out.size());
}
int g4() {
  std::vector<Node> v(1);
  std::vector<const Node *> w;
  for (auto &n : v)
    w.push_back(&n);
  v[0].tags.push_back("x");
  return static_cast<int>(w[0]->tags.size());
}
int g5() {
  std::vector<S> v{"a"};
  std::vector<S> o;
  std::vector<V> w(v.begin(), v.end());
  o.push_back("x");
  o[0] = "zz";
  return w[0][0];
}
int g6() {
  std::vector<std::vector<int>> v(1);
  std::vector<std::span<int>> w(v.begin(), v.end());
  w[0][0] = 3;
  v[0][0] = 4;
  return w[0][0];
}
char e1() {
  std::vector<Node> v(1);
  std::vector<V> w;
  auto f = [&](const Node &n) { w.push_back(n.tags[0]); };
  f(v[0]);
  v[0].tags[0] = "xx";
  return w[0][0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char e2() {
  std::vector<Node> v(1);
  std::vector<V> w;
  std::ranges::for_each(v, [&](const Node &n) {
    for (const S &t : n.tags)
      w.push_back(t);
  });
  v[0].tags[0] = "xx";
  return w[0][0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
char e3() {
  std::vector<S> v{"a"};
  std::unordered_map<V, int> w;
  std::for_each(v.begin(), v.end(), [&](const S &s) { w.emplace(s, 1); });
  v[0] = "xx";
  return w.begin()->first[0]; // expected-error {{'w' points into 'v', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
int g9() {
  std::vector<S> v{"a"};
  std::unordered_map<V, int> w;
  std::for_each(v.begin(), v.end(), [&](const S &s) { w.emplace(s, 1); });
  int n = 0;
  for (const auto &[k, c] : w)
    n += c + static_cast<int>(k.size());
  v[0] = "xx";
  return n;
}
int g10() {
  std::vector<S> v{"a"};
  std::vector<int> n;
  auto f = [&](const S &s) { n.push_back(static_cast<int>(s.size())); };
  f(v[0]);
  v[0] = "xx";
  return n[0];
}
int g11() {
  std::vector<S> v{"a"};
  std::vector<S> o;
  V last;
  auto f = [&](const S &s) { last = s; };
  for (const S &s : v) {
    f(s);
    o.push_back(S(last));
    o[0] = "x";
  }
  return static_cast<int>(last.size());
}
