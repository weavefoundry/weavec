// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 197: a function may be given a borrow into what it
// changes (an iterator into its object's map, which it erases) if its body
// has no error for one: here most uses of what is given come before the change.
#include <map>
#include <string>
#include <string_view>
#include <vector>
#include <memory>
#include <set>
struct Item { std::string name; std::set<std::string> tags; int n = 0; };
void log(const std::string &);
class Store {
public:
  using It = std::map<std::string, Item>::iterator;
  void a1(const std::string &k) { auto it = items_.find(k); if (it != items_.end()) drop(it); }
  void a2(const std::string &k) { auto it = items_.find(k); if (it != items_.end()) late(it); } // expected-error {{'it' points into 'this object', which 'late' may change through 'this' [weavec-safe:call-alias]}}
  void a3(const std::string &k) { auto it = items_.find(k); if (it != items_.end()) { drop(it); log(it->first); } } // expected-error {{'it' points into 'items_', which 'drop' may have changed [weavec-safe:stale-borrow]}}
  void a4() { if (!items_.empty()) erase(items_.begin()->first); }
  void a5() { if (!items_.empty()) eraseLog(items_.begin()->first); } // expected-error {{'this->items_.begin()->first' points into 'this object', which 'eraseLog' may change through 'this' [weavec-safe:call-alias]}}
  void a6() { for (auto &[k, v] : items_) touch(v); }
  void a7() { for (auto &[k, v] : items_) if (v.n) gone(v); } // expected-error {{the loop over 'this->items_' continues after 'gone' may have changed 'items_' [weavec-safe:stale-borrow]}}
  void a8() { for (auto &[k, v] : items_) if (v.n) { gone(v); break; } }
  void a9() { if (!items_.empty()) twice(items_.begin()->first); } // expected-error {{'this->items_.begin()->first' points into 'this object', which 'twice' may change through 'this' [weavec-safe:call-alias]}}
  void b1() { if (!items_.empty()) keep(items_.begin()->first); }
  void b2() { if (!items_.empty()) through(items_.begin()); } // expected-error {{'this->items_.begin()' points into 'this object', which 'through' may change through 'this' [weavec-safe:call-alias]}}
  void b3() { if (!items_.empty()) nested(items_.begin()); }
  void b4() { if (!items_.empty()) nestedLate(items_.begin()); } // expected-error {{'this->items_.begin()' points into 'this object', which 'nestedLate' may change through 'this' [weavec-safe:call-alias]}}
  void b5() { if (!items_.empty()) view(items_.begin()->first); } // expected-error {{'this->items_.begin()->first' points into 'this object', which 'view' may change through 'this' [weavec-safe:call-alias]}}
  void b6() { if (!items_.empty()) rec(items_.begin(), 3); } // expected-error {{'this->items_.begin()' points into 'this object', which 'rec' may change through 'this' [weavec-safe:call-alias]}}
private:
  void drop(It it) { for (const auto &t : it->second.tags) byTag_.erase(t); items_.erase(it); }
  void late(It it) { items_.erase(it); log(it->first); }
  void erase(const std::string &k) { items_.erase(k); }
  void eraseLog(const std::string &k) { items_.erase(k); log(k); }
  void touch(Item &i) { i.n++; total_ += i.n; }
  void gone(Item &i) { const std::string name = i.name; items_.erase(name); }
  void twice(const std::string &k) { erase(k); erase(k); }
  void keep(const std::string &k) { std::string copy = k; items_.clear(); log(copy); }
  void through(It it) { auto &first = items_.begin()->second.name; const char &c = first[0]; it->second.name.clear(); if (c) total_++; items_.erase(it); }
  void nested(It it) { total_++; drop(it); }
  void nestedLate(It it) { drop(it); total_ += it->second.n; }
  void view(std::string_view v) { items_.clear(); total_ += (int)v.size(); if (!v.empty()) total_ += v[0]; }
  void rec(It it, int n) { if (n) rec(it, n - 1); else items_.erase(it); }
  std::map<std::string, Item> items_;
  std::map<std::string, int> byTag_;
  int total_ = 0;
};
static void drop(std::map<std::string, Item> &m, std::map<std::string, Item>::iterator it) { m.erase(it); }
static void dropLog(std::map<std::string, Item> &m, std::map<std::string, Item>::iterator it) { m.erase(it); log(it->first); }
static void add(std::vector<std::string> &v, const std::string &s) { v.push_back(s + "x"); }
static void add2(std::vector<std::string> &v, const std::string &s) { v.push_back("x"); v.push_back(s); }
static void replace(std::vector<std::string> &v, std::string_view s) { std::string t(s); v.clear(); v.push_back(std::move(t)); }
void c1(std::map<std::string, Item> &m) { drop(m, m.begin()); }
void c2(std::map<std::string, Item> &m) { dropLog(m, m.begin()); } // expected-error {{'m.begin()' points into 'm', which 'dropLog' may change [weavec-safe:call-alias]}}
void c3(std::vector<std::string> &v) { if (!v.empty()) add(v, v[0]); }
void c4(std::vector<std::string> &v) { if (!v.empty()) add2(v, v[0]); } // expected-error {{'v[0]' points into 'v', which 'add2' may change [weavec-safe:call-alias]}}
void c5(std::vector<std::string> &v) { if (!v.empty()) replace(v, v[0]); }
void c6(std::vector<std::vector<std::string>> &v) { if (!v.empty() && !v[0].empty()) add(v[0], v[0][0]); }
void c7(std::vector<std::vector<std::string>> &v) { if (!v.empty() && !v[0].empty()) add2(v[0], v[0][0]); } // expected-error {{'v[0][0]' points into 'v', which 'add2' may change through 'v[0]' [weavec-safe:call-alias]}}
void c8(std::vector<std::vector<std::string>> &v, std::size_t i) { if (i < v.size() && !v[0].empty()) add2(v[i], v[0][0]); } // expected-error {{'v[0][0]' points into 'v', which 'add2' may change through 'v[i]' [weavec-safe:call-alias]}}
