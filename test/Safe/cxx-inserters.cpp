// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// REQUIRES: cxx-format
//
// RFC 0053, amendment 266: a library function that adds to a container may not
// read the same one while it does.

#include <algorithm>
#include <format>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include <weavec.h>
namespace copies {
class WEAVEC_ALIASED Node {
public:
  std::vector<std::string> names;
  std::vector<std::string> more;
  std::vector<std::unique_ptr<Node>> kids;
  // expected-error@+1 {{'this->names.begin()' is read while 'copy' adds to the container that it is in [weavec-safe:call-alias]}}
  void a() { std::copy(names.begin(), names.end(), std::back_inserter(names)); }
  // expected-error@+1 {{'this->names' is read while 'operator()' adds to the container that it is in [weavec-safe:call-alias]}}
  void b() { std::ranges::copy(names, std::back_inserter(names)); }
  void c(const Node &o) {
    // expected-error@+1 {{'o.names.begin()' is read while 'copy' adds to a container that may be the one it is in [weavec-safe:call-alias]}}
    std::copy(o.names.begin(), o.names.end(), std::back_inserter(names));
  }
  void d(const Node &o) {
    // expected-error@+1 {{'o.names' is read while 'operator()' adds to a container that may be the one it is in [weavec-safe:call-alias]}}
    std::ranges::copy(o.names, std::back_inserter(names));
  }
  void e(const Node &o) {
    std::ranges::copy(o.names, std::back_inserter(more));
  }
  void f(const Node &o) {
    // expected-error@+1 {{'o.names.begin()' is read while 'transform' adds to a container that may be the one it is in [weavec-safe:call-alias]}}
    std::transform(o.names.begin(), o.names.end(), std::back_inserter(names),
                   [](const std::string &s) { return s + "x"; });
  }
  void g(const Node &o) {
    // expected-error@+1 {{the lambda may change what 'o.names.begin()' points into, through another pointer to the object that owns it [weavec-safe:call-alias]}}
    std::for_each(o.names.begin(), o.names.end(),
                  [&](const std::string &s) { names.push_back(s); });
  }
  void h(const Node &o) {
    // expected-error@+1 {{the loop over 'o.names' continues after 'push_back', which may change it through another pointer [weavec-safe:stale-borrow]}}
    for (const auto &s : o.names)
      names.push_back(s);
  }
  void i(Node &o) {
    // expected-error@+1 {{the lambda may change what 'this->names' points into, through another pointer to the object that owns it [weavec-safe:call-alias]}}
    std::erase_if(names, [&](const std::string &s) {
      o.names.push_back(s);
      return true;
    });
  }
  void j(const Node &o) {
    auto it = std::back_inserter(names);
    // expected-error@+1 {{the loop over 'o.names' continues after 'operator=', which may change it through another pointer [weavec-safe:stale-borrow]}}
    for (const auto &s : o.names)
      // expected-error@+1 {{'s' is read while 'operator=' adds to a container that may be the one it is in [weavec-safe:call-alias]}}
      *it++ = s;
  }
};
struct Plain {
  std::vector<std::string> names;
  void a(const Plain &o) {
    std::copy(o.names.begin(), o.names.end(), std::back_inserter(names));
  }
};
void p(Node &a, Node &b) {
  // expected-error@+1 {{'a.names.begin()' is read while 'copy' adds to a container that may be the one it is in [weavec-safe:call-alias]}}
  std::copy(a.names.begin(), a.names.end(), std::back_inserter(b.names));
}
void q(Node &a, Node &b) {
  // expected-error@+1 {{'a.names' is read while 'operator()' adds to a container that may be the one it is in [weavec-safe:call-alias]}}
  std::ranges::copy(a.names, std::back_inserter(b.names));
}
} // namespace copies
namespace found {
void a(std::vector<std::string> &v) {
  // expected-error@+1 {{'v.begin()' is read while 'copy' adds to the container that it is in [weavec-safe:call-alias]}}
  std::copy(v.begin(), v.end(), std::back_inserter(v));
}
void b(std::vector<std::string> &v) {
  // expected-error@+1 {{'v' is read while 'operator()' adds to the container that it is in [weavec-safe:call-alias]}}
  std::ranges::copy(v, std::back_inserter(v));
}
void c() {
  std::vector<std::string> v{"a"};
  // expected-error@+1 {{'v.begin()' is read while 'copy' adds to the container that it is in [weavec-safe:call-alias]}}
  std::copy(v.begin(), v.end(), std::back_inserter(v));
}
void d(std::vector<int> &v) {
  // expected-error@+1 {{'v.begin()' is read while 'transform' adds to the container that it is in [weavec-safe:call-alias]}}
  std::transform(v.begin(), v.end(), std::back_inserter(v),
                 [](int i) { return i; });
}
void e(std::vector<std::string> &v) {
  // expected-error@+1 {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
  std::for_each(v.begin(), v.end(),
                [&](const std::string &s) { v.push_back(s); });
}
struct P {
  std::vector<std::string> v;
  // expected-error@+1 {{'this->v.begin()' is read while 'copy' adds to the container that it is in [weavec-safe:call-alias]}}
  void a() { std::copy(v.begin(), v.end(), std::back_inserter(v)); }
};
void f(std::vector<std::string> &v) {
  // expected-error@+1 {{'v.begin()' is read while 'copy_n' adds to the container that it is in [weavec-safe:call-alias]}}
  std::copy_n(v.begin(), v.size(), std::inserter(v, v.begin()));
}
void g(std::vector<std::string> &v, std::vector<std::string> &w) {
  std::copy(v.begin(), v.end(), std::back_inserter(w));
}
struct WEAVEC_ALIASED N {
  std::vector<std::string> v;
  // expected-error@+1 {{'this->v.begin()' is read while 'copy' adds to the container that it is in [weavec-safe:call-alias]}}
  void a() { std::copy(v.begin(), v.end(), std::back_inserter(v)); }
};
} // namespace found
namespace formats {
using S = std::string;
using V = std::vector<S>;
// expected-error@+1 {{'v.begin()' is read while 'copy' adds to the container that it is in [weavec-safe:call-alias]}}
void a(V &v) { std::copy(v.begin(), v.end(), std::inserter(v, v.begin())); }
// expected-error@+1 {{'v.begin()' is read while 'copy_n' adds to the container that it is in [weavec-safe:call-alias]}}
void b(V &v) { std::copy_n(v.begin(), 2, std::back_inserter(v)); }
// expected-error@+1 {{'v.begin()' is read while 'copy_n' adds to the container that it is in [weavec-safe:call-alias]}}
void c(V &v) { std::copy_n(v.begin(), 2, std::inserter(v, v.end())); }
void d(std::vector<V> &rows, std::size_t i, std::size_t j) {
  // expected-error@+1 {{'rows[i].begin()' is read while 'copy' adds to the container that it is in [weavec-safe:call-alias]}}
  std::copy(rows[i].begin(), rows[i].end(), std::back_inserter(rows[j]));
}
void e(std::vector<V> &rows, std::size_t i, std::size_t j) {
  if (i != j)
    std::copy(rows[i].begin(), rows[i].end(), std::back_inserter(rows[j]));
}
void f(std::vector<V> &rows) {
  std::copy(rows[0].begin(), rows[0].end(), std::back_inserter(rows[1]));
}
void g(std::vector<V> &rows) {
  for (std::size_t i = 1; i < rows.size(); ++i)
    std::ranges::copy(rows[i], std::back_inserter(rows[0]));
}
void h(std::vector<V> &rows) {
  V all;
  for (const auto &row : rows)
    std::copy(row.begin(), row.end(), std::back_inserter(all));
  rows.push_back(all);
}
void i(S &out, const S &x) { std::format_to(std::back_inserter(out), "{}", x); }
void j(S &out) {
  std::format_to(std::back_inserter(out), "{} {}", out.size(), 3);
}
// expected-error@+1 {{'out' is read while 'format_to' adds to the container that it is in [weavec-safe:call-alias]}}
void k(S &out) { std::format_to(std::back_inserter(out), "{}", out); }
struct P {
  S out;
  S name;
  V all;
  V some;
  std::map<S, V> m;
  void a() { std::format_to(std::back_inserter(out), "{}", name); }
  void b() { std::copy(all.begin(), all.end(), std::back_inserter(some)); }
  void c() {
    std::copy_if(all.begin(), all.end(), std::back_inserter(some),
                 [&](const S &s) {
                   return std::find(some.begin(), some.end(), s) == some.end();
                 });
  }
  void d() {
    for (const auto &[k, v] : m)
      std::ranges::copy(v, std::back_inserter(all));
  }
  void e() { std::ranges::copy(m.at("a"), std::back_inserter(m.at("b"))); }
  void f() { std::ranges::copy(m["a"], std::back_inserter(m["b"])); }
};
void l(V &v) {
  V copy = v;
  std::copy(copy.begin(), copy.end(), std::back_inserter(v));
}
void m(V &v, V &w) {
  std::move(w.begin(), w.end(), std::back_inserter(v));
  w.clear();
}
void n(std::set<int> &a, const std::set<int> &b) {
  // expected-error@+1 {{'a.begin()' is read while 'set_union' adds to the container that it is in [weavec-safe:call-alias]}}
  std::set_union(a.begin(), a.end(), b.begin(), b.end(),
                 std::inserter(a, a.begin()));
}
// expected-error@+2 {{'v[0]' points into 'v', which 'fill_n' changes while it reads 'v[0]' [weavec-safe:call-alias]}}
// expected-error@+1 {{'v[0]' is read while 'fill_n' adds to the container that it is in [weavec-safe:call-alias]}}
void o(V &v) { std::fill_n(std::back_inserter(v), 3, v[0]); }
void p(V &v) { std::fill_n(std::back_inserter(v), 3, S(v[0])); }
void q(V &v) {
  std::generate_n(std::back_inserter(v), 3, [&] { return S("a"); });
}
void r(V &v) {
  std::generate_n(std::back_inserter(v), 3, [&] { return v.back(); });
}
struct WEAVEC_ALIASED N {
  V names;
  V more;
  std::vector<N *> kids;
  S text;
  S tag;
  void all(V &out) const {
    out.push_back(text);
    for (N *k : kids)
      k->all(out);
  }
  void a(N &o) { std::ranges::copy(o.names, std::back_inserter(more)); }
  void b(N &o) {
    V mine = o.names;
    std::ranges::copy(mine, std::back_inserter(names));
  }
  void c(V &out) { std::ranges::copy(names, std::back_inserter(out)); }
  void d(N &o) {
    std::ranges::transform(kids, std::back_inserter(names),
                           [](N *n) { return n->text; });
  }
  void e(N &o) { std::format_to(std::back_inserter(text), "{}", o.tag); }
  // expected-error@+1 {{'o.text' is read while 'format_to' adds to a container that may be the one it is in [weavec-safe:call-alias]}}
  void f(N &o) { std::format_to(std::back_inserter(text), "{}", o.text); }
};
} // namespace formats
namespace elements {
using S = std::string;
using V = std::vector<S>;
using M = std::map<S, V>;
void rest(const V &a, V &b);
void a(M &m, const S &x, const S &y) {
  // expected-error@+1 {{'m[x]' is read while 'operator()' adds to the container that it is in [weavec-safe:call-alias]}}
  std::ranges::copy(m[x], std::back_inserter(m[y]));
}
// expected-error@+1 {{'m[y]', which 'rest' may change, may be 'm[x]' [weavec-safe:call-alias]}}
void b(M &m, const S &x, const S &y) { rest(m[x], m[y]); }
void c(M &m) { rest(m["a"], m["b"]); }
// expected-error@+1 {{'m["a"]', which 'rest' may change, may be 'm["a"]' [weavec-safe:call-alias]}}
void d(M &m) { rest(m["a"], m["a"]); }
// expected-error@+1 {{'m["a"]' is read while 'operator()' adds to the container that it is in [weavec-safe:call-alias]}}
void e(M &m) { std::ranges::copy(m["a"], std::back_inserter(m["a"])); }
void f(M &m, const S &x, const S &y) {
  auto in = std::back_inserter(m[y]);
  // expected-error@+1 {{'m[x]' is read while 'operator()' adds to the container that it is in [weavec-safe:call-alias]}}
  std::ranges::copy(m[x], in);
}
void g(M &m, const S &x, const S &y) {
  V &from = m[x];
  V &to = m[y];
  // expected-error@+1 {{'from' is read while 'operator()' adds to the container that it is in [weavec-safe:call-alias]}}
  std::ranges::copy(from, std::back_inserter(to));
}
void h(M &m, const S &x, const S &y) {
  const V &from = m.at(x);
  V &to = m.at(y);
  if (&from != &to)
    std::ranges::copy(from, std::back_inserter(to));
}
void i(M &m, const S &x, const S &y) {
  if (x != y)
    std::ranges::copy(m.at(x), std::back_inserter(m.at(y)));
}
void j(std::vector<V> &rows, V &sum) {
  for (V &row : rows)
    std::ranges::copy(row, std::back_inserter(sum));
}
struct T {
  V names;
  std::vector<T> kids;
  void k(V &out) {
    std::ranges::copy(names, std::back_inserter(out));
    for (T &t : kids)
      t.k(out);
  }
  void up() {
    for (T &t : kids)
      std::ranges::copy(t.names, std::back_inserter(names));
  }
};
void l(T &a, T &b) { std::ranges::copy(a.names, std::back_inserter(b.names)); }
void n(T &a) { std::ranges::copy(a.kids, std::back_inserter(a.kids[0].kids)); }
V o(V v) {
  std::sort(v.begin(), v.end());
  V r;
  std::unique_copy(v.begin(), v.end(), std::back_inserter(r));
  return r;
}
} // namespace elements
