// RFC 0052 amendment 23: a lambda that stores a borrow in what its parameter
// refers to, or in an element of what it captured, stores it in what its caller
// gives it: what an algorithm runs it over then holds the borrow.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>
using V = std::vector<std::string_view>;
char l1() {
  V names(2);
  {
    std::string s = "x";
    std::for_each(names.begin(), names.end(),
                  [&](std::string_view &e) { e = s; });
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l2() {
  V names(2);
  {
    std::string s = "x";
    auto f = [&](std::string_view &e) { e = s; };
    f(names[0]);
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l3() {
  V names(2);
  {
    std::string s = "x";
    auto f = [&](V &e) { e.push_back(s); };
    f(names);
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l4() {
  std::string_view v;
  {
    std::string s = "x";
    auto f = [&s](std::string_view &e) { e = s; };
    f(v);
  }
  return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l5() {
  std::vector<const std::string *> names(2);
  {
    std::string s = "x";
    std::for_each(names.begin(), names.end(),
                  [&](const std::string *&e) { e = &s; });
  }
  return (*names[0])[0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l6() {
  V names(2);
  std::string s = "x";
  std::for_each(names.begin(), names.end(),
                [&](std::string_view &e) { e = s; });
  s += "y";
  return names[0][0]; // expected-error {{'names' points into 's', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
}
char l7() {
  V names(2);
  std::string s = "x";
  std::for_each(names.begin(), names.end(),
                [&](std::string_view &e) { e = s; });
  return names[0][0];
}
char l8() {
  V names(2);
  {
    std::string s = "x";
    std::ranges::generate(names, [&] { return std::string_view(s); });
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l9() {
  V names(2);
  {
    std::string s = "x";
    std::ranges::transform(names, names.begin(), [&](std::string_view) {
      return std::string_view(s);
    });
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::string_view l10(const V &names) {
  std::string s = "x";
  return *std::ranges::max_element(
      names, {}, [&](std::string_view e) { return e.size() + s.size(); });
}
char l11() {
  V names(2);
  {
    std::string s = "x";
    auto f = [&] { names[0] = s; };
    f();
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l12() {
  V names(2);
  {
    std::string s = "x";
    auto f = [&] {
      for (auto &n : names)
        n = s;
    };
    f();
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l13() {
  std::string_view v;
  {
    std::string s = "x";
    auto f = [&s](std::string_view *e) { *e = s; };
    f(&v);
  }
  return v[0]; // expected-error {{'v' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct E {
  std::string_view v;
  int n = 0;
};
char l14() {
  std::vector<E> names(2);
  {
    std::string s = "x";
    std::ranges::for_each(names, [&](E &e) { e.v = s; });
  }
  return names[0].v[0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int l15() {
  std::vector<E> names(2);
  {
    int s = 1;
    std::ranges::for_each(names, [&](E &e) { e.n = s; });
  }
  return names[0].n;
}
void l16(std::vector<E> &names) {
  std::string s = "x";
  std::ranges::for_each(names, [&](E &e) { e.v = s; }); // expected-error {{a borrow of 's' is stored in 'names', which outlives it [weavec-safe:escape]}}
}
struct M {
  V names;
  void f(const std::string &s) {
    std::ranges::for_each(names, [&](auto &e) { e = s; }); // expected-error {{'this->names' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
  }
  void g() {
    std::ranges::for_each(names, [](auto &e) { e = e.substr(1); });
  }
  void h(std::string_view s) {
    std::ranges::for_each(names, [&](auto &e) { e = s; });
  }
};
char l17() {
  std::map<int, std::string_view> m{{1, "a"}};
  {
    std::string s = "x";
    std::ranges::for_each(m, [&](auto &e) { e.second = s; });
  }
  return m[1][0]; // expected-error {{'m' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l18(M &m) {
  std::string s = "x";
  auto f = [&](M &o) { o.names.push_back(s); };
  f(m); // expected-error {{a borrow of 's' is stored in 'm', which outlives it [weavec-safe:escape]}}
  return 'a';
}
struct M2 {
  V names;
  void f(const std::string &s) {
    for (auto &e : names)
      e = s; // expected-error {{'e' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
  }
};
void l19(V &names, const std::string &s) {
  for (auto &e : names)
    e = s; // expected-error {{'e' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
}
void l20(V &names, const std::string &s) {
  std::ranges::for_each(names, [&](auto &e) { e = s; }); // expected-error {{'names' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
}
char l21() {
  V names(2);
  {
    std::string s = "x";
    auto f = [&] {
      auto it = names.begin();
      *it = s;
    };
    f();
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l22() {
  V names(2);
  {
    std::string s = "x";
    std::string_view w = s;
    std::string_view last;
    auto f = [&] {
      last = w;
      names[1] = last;
    };
    f();
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l23() {
  V names(2);
  std::string s = "x";
  {
    std::string_view w = s;
    auto f = [&] { names[1] = w; };
    f();
  }
  return names[0][0];
}
char l24() {
  V names(2);
  std::string s = "x";
  {
    std::string_view w = s;
    std::ranges::for_each(names, [&](auto &e) { e = w; });
  }
  return names[0][0];
}
char l25() {
  V names(2);
  {
    std::string s = "x";
    auto f = [&] {
      std::ranges::for_each(names, [&](auto &e) { e = s; });
    };
    f();
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
