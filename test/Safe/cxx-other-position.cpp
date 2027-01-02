// RFC 0053 amendment 87: a container is given positions in itself, not in
// another one.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <deque>
#include <list>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

void no1(std::vector<int> &a, std::vector<int> &b) { a.erase(b.begin()); } // expected-error {{'b.begin()' is a position in 'b', and 'erase' takes one in 'a' [weavec-safe:call-args]}}
void no2() {
  std::vector<int> a{1}, b{2};
  a.erase(b.begin()); // expected-error {{'b.begin()' is a position in 'b', and 'erase' takes one in 'a' [weavec-safe:call-args]}}
}
void no3() {
  std::vector<int> a{1}, b{2};
  a.insert(b.end(), 3); // expected-error {{'b.end()' is a position in 'b', and 'insert' takes one in 'a' [weavec-safe:call-args]}}
}
void no4() {
  std::vector<int> a{1}, b{2};
  auto it = b.begin();
  a.erase(it); // expected-error {{'it' is a position in 'b', and 'erase' takes one in 'a' [weavec-safe:call-args]}}
}
void no5() {
  std::vector<int> a{1}, b{2};
  a.erase(a.begin(), b.end()); // expected-error {{'b.end()' is a position in 'b', and 'erase' takes one in 'a' [weavec-safe:call-args]}}
}
void no6(std::map<int, int> &a, std::map<int, int> &b) {
  auto it = b.find(1);
  if (it != b.end())
    a.erase(it); // expected-error {{'it' is a position in 'b', and 'erase' takes one in 'a' [weavec-safe:call-args]}}
}
void no7(std::list<int> &a, std::list<int> &b) {
  a.splice(a.begin(), a, b.begin()); // expected-error {{'b.begin()' is a position in 'b', and 'splice' takes one in 'a' [weavec-safe:call-args]}}
}
void no8(std::list<int> &a, std::list<int> &b) { a.splice(b.begin(), b); } // expected-error {{'b.begin()' is a position in 'b', and 'splice' takes one in 'a' [weavec-safe:call-args]}}
struct S {
  std::vector<int> a, b;
  void no10() { a.erase(b.begin()); } // expected-error {{'this->b.begin()' is a position in 'b', and 'erase' takes one in 'this->a' [weavec-safe:call-args]}}
  void ok1() { a.erase(a.begin()); }
};
void ok2(std::vector<int> &a, std::vector<int> &b) {
  a.insert(a.end(), b.begin(), b.end());
}
void ok3(std::list<int> &a, std::list<int> &b) {
  a.splice(a.begin(), b, b.begin());
  a.splice(a.end(), b);
  a.splice(a.end(), b, b.begin(), b.end());
}
void ok4(std::vector<int> &a) {
  auto it = a.begin();
  it = a.erase(it);
  a.erase(it, a.end());
}
void ok5(std::vector<int> &a, bool c, std::vector<int> &b) {
  auto &x = c ? a : b;
  x.erase(x.begin());
}
void ok6(std::vector<int> &a, std::vector<int>::iterator it) { a.erase(it); }
void ok7(std::vector<std::vector<int>> &v, int i) {
  v[i].erase(v[i].begin());
  auto &r = v[i];
  r.erase(v[i].begin());
}
void ok8(std::map<int, std::vector<int>> &m) {
  auto it = m.find(1);
  if (it == m.end())
    return;
  it->second.erase(it->second.begin());
  m.erase(it);
}
void ok9(std::vector<int> &a) {
  for (auto it = a.begin(); it != a.end();) {
    if (*it == 1)
      it = a.erase(it);
    else
      ++it;
  }
}
void ok11(std::list<int> &a, std::list<int> &b) {
  auto it = b.begin();
  a.splice(a.begin(), b, it);
  a.erase(it); // expected-error {{'it' was taken from 'b' before the call to 'splice', which may change what 'b' owns [weavec-safe:stale-borrow]}}
}
void ok12(std::vector<int> &a, std::vector<int> &b) {
  auto it = b.begin();
  a.swap(b);
  a.erase(it); // expected-error {{'it' was taken from 'b' before the call to 'swap', which may change what 'b' owns [weavec-safe:stale-borrow]}}
}
struct L {
  std::list<int> l;
  std::unordered_map<int, std::list<int>::iterator> w;
  void ok13(int k) {
    auto f = w.find(k);
    if (f == w.end())
      return;
    l.erase(f->second);
    w.erase(f);
  }
  void ok14(int k) { l.erase(w[k]); }
  void ok15(int k) { l.splice(l.begin(), l, w.at(k)); }
};
void ok16(std::deque<int> &d) { d.insert(d.begin(), 3, 1); }
void ok17(std::string &s, std::string &t) {
  s.insert(s.end(), t.begin(), t.end());
  s.append(t.begin(), t.end());
  s.assign(t.begin(), t.end());
}
void no18(std::string &s, std::string &t) { s.erase(t.begin()); } // expected-error {{'t.begin()' is a position in 't', and 'erase' takes one in 's' [weavec-safe:call-args]}}
void ok19(std::set<int> &s, std::set<int> &t) {
  for (auto it = t.begin(); it != t.end(); ++it)
    s.insert(*it);
  if (auto it = s.find(1); it != s.end()) s.erase(it);
}
void ok20(std::vector<int> &s, std::vector<int> &t) {
  std::vector<int> u;
  u.insert(u.end(), std::make_move_iterator(s.begin()),
           std::make_move_iterator(s.end()));
  t.insert(t.begin() + 1, u.begin(), u.end());
}
