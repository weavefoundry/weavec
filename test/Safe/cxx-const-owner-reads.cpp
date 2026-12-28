// RFC 0053 amendment 50: a 'const' member function reads what a unique_ptr
// member owns by the containers' own functions: an iterator or a reference from
// one that has a 'const' overload, whose uses only read.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <map>
#include <memory>
#include <numeric>
#include <ranges>
#include <string>
#include <vector>
using Map = std::map<std::string, int>;
struct S {
  int n = 0;
  std::string name;
  void set();
  int get() const;
};
void see(const S &s);
void touch(S &s);
struct T {
  std::unique_ptr<Map> m = std::make_unique<Map>();
  std::unique_ptr<std::vector<S>> v = std::make_unique<std::vector<S>>();
  int find(const std::string &k) const {
    auto it = m->find(k);
    return it == m->end() ? 0 : it->second;
  }
  const int *look(const std::string &k) const {
    auto it = m->find(k);
    return it == m->end() ? nullptr : &it->second;
  }
  int sum() const {
    int t = 0;
    for (auto it = v->begin(); it != v->end(); ++it)
      t += it->n;
    return t;
  }
  int sum2() const {
    int t = 0;
    for (auto &s : *v)
      t += s.get();
    return t;
  }
  int sum3() const {
    return std::accumulate(v->begin(), v->end(), 0,
                           [](int a, const S &s) { return a + s.n; });
  }
  bool any() const {
    return std::any_of(v->begin(), v->end(),
                       [](const S &s) { return s.n > 1; });
  }
  const S *first() const {
    auto it =
        std::find_if(v->begin(), v->end(), [](const S &s) { return s.n > 1; });
    if (it != v->end())
      return &*it;
    return nullptr;
  }
  std::vector<S> copy() const { return std::vector<S>(v->begin(), v->end()); }
  std::vector<S> copy2() const {
    std::vector<S> out;
    std::copy(v->begin(), v->end(), std::back_inserter(out));
    return out;
  }
  int alias() const {
    auto &s = *v;
    see(s.front());
    return s.at(0).n + s[1].n;
  }
  std::vector<S>::const_iterator b() const { return v->begin(); }
  int lb() const {
    return static_cast<int>(std::distance(
        v->begin(),
        std::lower_bound(v->begin(), v->end(), 3,
                         [](const S &a, int b) { return a.n < b; })));
  }
  auto w() const {
    auto it = m->lower_bound("a");
    it = m->upper_bound("b");
    return it != m->end();
  }
  auto bad() const { return v->begin(); } // expected-error {{'this->v' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  void bad1() const {
    auto it = m->find("a"); // expected-error {{'this->m' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
    if (it != Map::iterator()) it->second = 1;
  }
  void bad2() const {
    for (auto &s : *v) // expected-error {{'this->v' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
      s.n = 1;
  }
  void bad3() const {
    std::for_each(v->begin(), v->end(), [](S &s) { s.set(); }); // expected-error {{'this->v' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  }
  void bad4() const {
    auto &s = *v; // expected-error {{'this->v' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
    s[0].set(); // expected-error {{'s[0]' is changed in a member function that is 'const' or has a 'const' overload, which only gives access [weavec-safe:owner-path]}}
  }
  void bad5() const {
    auto it = m->begin(); // expected-error {{'this->m' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
    auto j = it;
    ++j;
    (*j).second++;
  }
  void bad6() const {
    std::sort(v->begin(), v->end(), // expected-error {{'this->v' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
              [](const S &a, const S &b) { return a.n < b.n; });
  }
  void bad7() const { std::fill(v->begin(), v->end(), S{}); } // expected-error {{'this->v' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  void bad8() const { v->erase(v->begin()); } // expected-error {{'this->v' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  void bad9() const { std::copy(v->begin(), v->begin() + 1, v->begin() + 1); } // expected-error {{'this->v' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  void bad10() const {
    Map::iterator it;
    it = m->find("a"); // expected-error {{'this->m' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
    if (it != Map::iterator()) it->second = 1;
  }
  void bad11() const { *std::next(v->begin()) = S{}; } // expected-error {{'this->v' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
};
