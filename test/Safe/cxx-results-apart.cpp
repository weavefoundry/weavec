// RFC 0053 amendment 93: what a member function of the program returns points
// into what its body shows: into its object, and not into an argument it only
// looked up by. A program that is given a function pointer holds nothing.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <typeindex>
#include <unordered_map>
#include <vector>

template <class K, class V> class Lru {
public:
  using L = std::list<std::pair<const K, V>>;
  V &put(const K &k, V v) {
    if (auto it = ix.find(k); it != ix.end()) {
      it->second->second = std::move(v);
      es.splice(es.begin(), es, it->second);
      return it->second->second;
    }
    es.emplace_front(k, std::move(v));
    ix[k] = es.begin();
    return es.front().second;
  }
  V *get(const K &k) {
    auto it = ix.find(k);
    if (it == ix.end())
      return nullptr;
    es.splice(es.begin(), es, it->second);
    return &it->second->second;
  }
  const V *peek(const K &k) const {
    auto it = ix.find(k);
    return it == ix.end() ? nullptr : &it->second->second;
  }
  const V &at(const K &k) const { return ix.at(k)->second; }
  void clear() {
    ix.clear();
    es.clear();
  }

private:
  L es;
  std::unordered_map<K, typename L::iterator> ix;
};
using C = Lru<std::string, std::string>;
int ok1(C &c) {
  std::string *v = c.get("a");
  return v ? v->size() : 0;
}
int ok2(C &c) {
  if (const std::string *v = c.peek("a"))
    return v->size();
  return 0;
}
int ok3(C &c) {
  const std::string &v = c.at("a");
  return v.size();
}
int ok4(C &c) {
  std::string &v = c.put("a", "b");
  v += "x";
  return v.size();
}
int ok5(C &c, std::string k) {
  std::string *v = c.get(k);
  k += "x";
  return v ? v->size() : 0;
}
int no6(C &c) {
  std::string *v = c.get("a");
  c.clear();
  return v ? v->size() : 0; // expected-error {{'v' points into 'c.ix', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int no7(C &c) {
  std::string *v = c.get("a");
  c.put("b", "c");
  return v ? v->size() : 0; // expected-error {{'v' points into 'c.es', which 'put' may have changed [weavec-safe:stale-borrow]}}
}
class M {
public:
  std::string *get(const std::string &k) {
    auto it = m.find(k);
    return it == m.end() ? nullptr : &it->second;
  }
  const std::string &at(const std::string &k) const {
    auto it = m.find(k);
    if (it == m.end())
      throw 1;
    return it->second;
  }
  std::string &add(const std::string &k) {
    auto [it, made] = m.try_emplace(k);
    return it->second;
  }
  std::string &firstOf(const std::string &k) {
    for (auto &[a, b] : m)
      if (a == k)
        return b;
    throw 1;
  }
  std::map<std::string, std::string> m;
};
int ok8(M &c) {
  std::string *v = c.get("a");
  return v ? v->size() : 0;
}
int ok9(M &c) {
  const std::string &v = c.at("a");
  return v.size();
}
int ok10(M &c) {
  std::string &v = c.add("a");
  return v.size();
}
int ok11(M &c) {
  std::string &v = c.firstOf("a");
  return v.size();
}
std::string &no12(std::string &&s) { return s; } // expected-error {{what is returned points into 's', which its caller gives up [weavec-safe:escape]}}
std::string &&ok13(std::string &&s) { return std::move(s); }
std::string *no14(std::string &&s) { return &s; } // expected-error {{what is returned points into 's', which its caller gives up [weavec-safe:escape]}}
struct Bx {
  std::unique_ptr<std::string> p;
  std::string &no15(Bx &&o) { return *o.p; } // expected-error {{what is returned points into 'o.p', which its caller gives up [weavec-safe:escape]}}
};
struct Vw {
  std::string *p;
  std::string &ok16(Vw &&o) { return *o.p; }
};
struct Sprite {
  char g = 0;
  std::string name;
};
template <class T> struct Slots {
  std::vector<T> d;
  T &set(std::size_t i, T v) { return d[i] = std::move(v); }
  template <class... A> T &put(std::size_t i, A &&...a) {
    return d[i] = T{std::forward<A>(a)...};
  }
};
Sprite &ok1(Slots<Sprite> &s) { return s.put(0, 'c', std::string("a")); }
std::string &ok2(Slots<std::string> &s, const std::string &v) {
  return s.set(0, v);
}
Sprite &ok3(std::vector<Sprite> &v) { return v[0] = Sprite{}; }
Sprite &no4(std::vector<Sprite> &v) {
  Sprite s;
  return s = v[0]; // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
template <class K, class V> class Lru2 {
public:
  using L = std::list<std::pair<const K, V>>;
  template <class U> V &put(const K &k, U &&v) {
    if (auto it = ix.find(k); it != ix.end()) {
      it->second->second = std::forward<U>(v);
      es.splice(es.begin(), es, it->second);
      return it->second->second;
    }
    es.emplace_front(k, std::forward<U>(v));
    ix[k] = es.begin();
    return es.front().second;
  }
  V &ok5(const K &k) { return put(k, V{}); }
  V *get(const K &k) {
    auto it = ix.find(k);
    return it == ix.end() ? nullptr : &it->second->second;
  }
  template <class F> V &ok6(const K &k, F &&f) {
    if (V *v = get(k))
      return *v;
    return put(k, std::forward<F>(f)(k));
  }

private:
  L es;
  std::unordered_map<K, typename L::iterator> ix;
};
std::string &ok7(Lru2<int, std::string> &l) {
  return l.put(1, std::string("a"));
}
std::string &ok8(Lru2<int, std::string> &l) {
  return l.ok6(1, [](int) { return std::string("b"); }) = "c";
}
std::string &no8(Lru2<int, std::string> &l) {
  return l.ok6(1, [](int) { return std::string("b"); }) =
      l.ok5(2); // expected-error {{'l.ok5(2)' points into 'l.es', which 'ok6' may change before it is used [weavec-safe:stale-borrow]}}
}
std::string &no9() {
  Lru2<int, std::string> l;
  return l.put(1, std::string("a")); // expected-error {{what is returned points into 'l', which does not outlive the function [weavec-safe:escape]}}
}
int no10() {
  Lru2<int, std::string> l;
  std::string &r = l.put(1, std::string("a"));
  l = {};
  return r.size(); // expected-error {{'r' points into 'l', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
template <class R, class... A> std::function<R(A...)> ok11(R (*f)(A...)) {
  return std::function<R(A...)>(f);
}
long pw(long, int);
const auto ok12 = ok11(pw)(1, 2);
struct Memo {
  std::function<long(long, int)> f;
  Memo(std::function<long(long, int)> f) : f(std::move(f)) {}
};
Memo ok13(long (*f)(long, int)) { return Memo(f); }
Memo ok14() {
  auto f = pw;
  return Memo(f);
}
Memo ok15() { return Memo(pw); }
Memo no16(std::string s) {
  auto f = [&s](long, int) { return (long)s.size(); };
  return Memo(f); // expected-error {{'f' is kept by what 'Memo' keeps and captures 's' by reference [weavec-safe:escape]}}
}
struct Run {
  std::vector<std::function<int(int)>> fs;
  void add(std::function<int(int)> f) { fs.push_back(std::move(f)); }
};
int tw(int);
void ok17(Run &r, int (*f)(int)) {
  r.add(f);
  r.fs.push_back(f);
  r.fs.emplace_back(f);
  auto g = &tw;
  r.add(g);
  r.fs.push_back(*g);
  std::function<int(int)> h = g;
  r.add(h);
}
void ok18(std::map<std::string, std::function<int(int)>> &m, int (*f)(int)) {
  m["a"] = f;
  m.emplace("b", f);
  m.insert_or_assign("c", f);
  auto g = tw;
  m["d"] = g;
  m.try_emplace("d", g);
}
struct Tab {
  using Fn = int (*)(int);
  std::map<std::string, Fn> m;
  void ok19(std::string n, Fn f) {
    m.emplace(std::move(n), f);
    m["x"] = f;
  }
  Fn ok20(const std::string &n) {
    auto it = m.find(n);
    return it == m.end() ? nullptr : it->second;
  }
};
