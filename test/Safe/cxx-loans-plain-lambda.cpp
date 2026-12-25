// RFC 0053 amendment 58: a lambda whose captures can hold no borrow holds none
// after a call it was given to.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
struct Page {
  int id = 0;
  std::string body;
};
struct Cache {
  std::list<int> entries;
  std::list<int>::iterator last;
  template <class F>
  Page get(const std::string &key, F &&f) {
    Page p = f(key);
    entries.push_back(p.id);
    return p;
  }
  template <class F>
  Page get2(const std::string &key, const F &f) {
    Page p = f(key);
    entries.push_back(p.id);
    return p;
  }
  void add(const std::string &key) { entries.push_back((int)key.size()); }
};
int a1(Cache &cache) {
  int n = 0;
  auto load = [&n](const std::string &k) {
    ++n;
    return Page{n, k};
  };
  Page p = cache.get("a", load);
  return p.id + n;
}
int a2(Cache &cache) {
  int n = 0;
  auto load = [&n](const std::string &k) {
    ++n;
    return Page{n, k};
  };
  int t = 0;
  for (const char *u : {"/a", "/b"}) {
    Page p = cache.get(u, load);
    t += p.id;
  }
  return t;
}
int a3(Cache &cache) {
  int n = 0;
  auto load = [&n](const std::string &k) {
    ++n;
    return Page{n, k};
  };
  int t = 0;
  for (const char *u : {"/a", "/b"}) {
    Page p = cache.get2(u, load);
    t += p.id;
  }
  return t;
}
int a4(Cache &cache) {
  int t = 0;
  for (const char *u : {"/a", "/b"}) {
    cache.add(u);
    t++;
  }
  return t;
}
int a5(Cache &cache) {
  std::string s;
  auto load = [&s](const std::string &k) {
    s += k;
    return Page{1, k};
  };
  int t = 0;
  for (int i = 0; i < 3; ++i)
    t += cache.get("a", load).id;
  return t;
}
struct Index {
  std::map<std::string, std::string_view> names;
  std::string text;
  template <class F>
  void each(F &&f) {
    for (auto &[k, v] : names)
      f(k);
    names.clear();
  }
};
int a6(Index &x) {
  int n = 0;
  auto count = [&n](const std::string &k) { n += k.size(); };
  for (int i = 0; i < 2; ++i)
    x.each(count);
  return n;
}
int a7(Index &x) {
  std::string_view n;
  auto keep = [&n](const std::string &k) { n = k; };
  x.each(keep); // expected-error {{the lambda keeps what 'each' gives it in 'n', and 'each' may end it before it returns [weavec-safe:escape]}} expected-error {{a borrow of 'n' is stored in 'x', which outlives it [weavec-safe:escape]}}
  return n.size();
}
