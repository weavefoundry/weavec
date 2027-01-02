// An element added to a node container moves no other, so that references and
// iterators into it stay valid; an unordered one and a deque keep references
// only (RFC 0044, amendment 21).
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <deque>
#include <list>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

void use(const auto &...);
using Map = std::map<std::string, std::vector<int>>;
using Table = std::unordered_map<std::string, std::vector<int>>;

void two(Map &m) { auto &a = m["a"]; auto &b = m["b"]; a.push_back(1); b.push_back(2); }
void three(Table &m) { auto &a = m["a"]; auto &b = m["b"]; m.try_emplace("c"); a.push_back(1); b.push_back(2); }
void iterator(Map &m) { auto it = m.find("a"); m.emplace("x", std::vector<int>{}); if (it != m.end()) use(it->second); }
void list(std::list<int> &l) { int &f = l.front(); l.push_back(f + 1); f = 2; }
void view(std::set<std::string> &s, std::string_view t) { std::string_view v = *s.begin(); s.insert(std::string(t)); use(v); }
void deque(std::deque<std::string> &d) { std::string &f = d.front(); d.push_back("x"); f += "y"; }
void span(Table &m) { std::span<int> s = m["a"]; m["b"]; use(s[0]); }

// Iterators of a table that may be rehashed, wherever they are held.
void rehashed(Table &m) { auto it = m.find("a"); if (it == m.end()) return; m["b"]; use(it->second); } // expected-error {{'it' points into 'm', which 'operator[]' may have changed [weavec-safe:stale-borrow]}}
void looping(Table &m) { for (auto &[k, v] : m) m[k + "x"] = v; } // expected-error {{the loop over 'm' continues after 'operator[]' may have changed 'm' [weavec-safe:stale-borrow]}}
void held(Table &m) { struct P { Table::iterator i; }; P p{m.begin()}; m["b"]; use(p.i->second); } // expected-error {{'p' points into 'm', which 'operator[]' may have changed [weavec-safe:stale-borrow]}}
void several(Table &m) { std::vector<Table::iterator> p{m.begin()}; m["b"]; use(p[0]->second); } // expected-error {{'p' points into 'm', which 'operator[]' may have changed [weavec-safe:stale-borrow]}}
void ends(std::deque<int> &d) { auto it = d.begin(); d.push_back(1); use(*it); } // expected-error {{'it' points into 'd', which 'push_back' may have changed [weavec-safe:stale-borrow]}}

// What removes, replaces or moves elements still ends every borrow.
void erased(Map &m) { auto &a = m["a"]; m.erase("a"); use(a); } // expected-error {{'a' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
void replaced(Map &m) { int &a = m["a"][0]; m.insert_or_assign("a", std::vector<int>{}); use(a); } // expected-error {{'a' points into 'm', which 'insert_or_assign' may have changed [weavec-safe:stale-borrow]}}
void assigned(Map &m) { int &a = m["a"][0]; m["a"] = {}; use(a); } // expected-error {{'a' points into 'm', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
void grown(Map &m) { int &a = m["a"][0]; m["a"].push_back(1); use(a); } // expected-error {{'a' points into 'm', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
void middle(std::deque<int> &d) { int &a = d[0]; d.insert(d.begin(), 1); use(a); } // expected-error {{'a' points into 'd', which 'insert' may have changed [weavec-safe:stale-borrow]}}
void outer(std::vector<std::map<int, int>> &v) { int &a = v[0][1]; v.push_back({}); use(a); } // expected-error {{'a' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
