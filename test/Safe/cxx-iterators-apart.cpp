// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 192: `m.erase(it++)` leaves `it`, and `erase(it)` leaves
// `next = std::next(it)`, in a list, a map or a set.
#include <iterator>
#include <list>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>
void take(std::string s);
using M = std::map<std::string, std::optional<std::string>, std::less<>>;
int c(M &m) { for (auto n = m.begin(); n != m.end();) { auto t = m.extract(n++); take(std::move(t.key())); } return 0; }
int e(M &m) { for (auto n = m.begin(); n != m.end();) { if (n->first.empty()) m.erase(n++); else ++n; } return 0; }
int e2(M &m) { while (!m.empty()) { auto t = m.extract(m.begin()); take(std::move(t.key())); } return 0; }
using L = std::list<std::string>;
int l1(L &m) { for (auto it = m.begin(); it != m.end();) { auto next = std::next(it); if (it->empty()) m.erase(it); it = next; } return 0; }
int l2(L &m) { for (auto it = m.begin(); it != m.end();) { auto gone = it++; if (gone->empty()) m.erase(gone); } return 0; }
int l3(L &m) { for (auto it = m.begin(); it != m.end();) { auto gone = it++; if (gone->empty()) m.erase(it); else continue; if (it == m.end()) break; } return 0; } // expected-error {{'it' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
int l4(L &m) { for (auto it = m.begin(); it != m.end();) { auto next = std::next(it); it = next; m.erase(it); if (next == m.end()) break; } return 0; } // expected-error {{'it' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}} // expected-error {{'next' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
int l5(L &m) { auto it = m.begin(); if (it == m.end()) return 0; auto &same = it; auto next = std::next(it); ++same; m.erase(it); return next == m.end(); } // expected-error {{'next' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
int l6(L &m) { auto it = m.begin(); if (it == m.end()) return 0; auto next = std::next(it); auto go = [&] { ++it; }; go(); m.erase(it); return next == m.end(); } // expected-error {{'next' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
int l7(L &m, bool b) { auto it = m.begin(); if (it == m.end()) return 0; auto next = std::next(it); if (b) next = it; m.erase(it); return next == m.end(); } // expected-error {{'next' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
int l8(L &m) { auto it = m.begin(); if (it == m.end()) return 0; auto next = std::next(it, 0); m.erase(it); return next == m.end(); } // expected-error {{'next' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
int l9(std::vector<int> &m) { for (auto it = m.begin(); it != m.end();) { auto next = std::next(it); m.erase(it); it = next; } return 0; } // expected-error {{'next' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
int m1(std::vector<int> &m) { for (auto it = m.begin(); it != m.end();) { m.erase(it++); } return 0; } // expected-error {{'it' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
int m2(L &m) { auto it = m.begin(); if (it == m.end()) return 0; auto next = std::next(it); m.clear(); return next == m.end(); } // expected-error {{'next' points into 'm', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int m3(L &m) { auto it = m.begin(); if (it == m.end()) return 0; auto next = std::next(it); m.erase(it); m.erase(next); return next == m.end(); } // expected-error {{'next' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
int m4(std::unordered_map<int, int> &m) { for (auto it = m.begin(); it != m.end();) if (it->second == 0) m.erase(it++); else ++it; return 0; }
int m5(std::set<int> &m) { for (auto it = m.cbegin(); it != m.cend();) { const auto next = std::next(it); if (*it == 0) m.erase(it); it = next; } return 0; }
void step(L::iterator &i);
int m6(L &m) { auto it = m.begin(); if (it == m.end()) return 0; auto next = std::next(it); step(it); m.erase(it); return next == m.end(); } // expected-error {{'next' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
int m7(L &m) { auto it = m.begin(); if (it == m.end()) return 0; const std::string &s = *it; m.erase(it++); return int(s.size()); } // expected-error {{'s' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
int m8(L &m) { auto it = m.begin(); if (it == m.end()) return 0; auto prev = it; m.erase(it++); return prev == m.end(); } // expected-error {{'prev' points into 'm', which 'erase' may have changed [weavec-safe:stale-borrow]}}
struct Lru { std::list<std::pair<int, int>> order; std::unordered_map<int, std::list<std::pair<int, int>>::iterator> at;
  void prune(int max) { for (auto it = order.begin(); it != order.end();) { auto gone = it++; if (gone->second > max) { at.erase(gone->first); order.erase(gone); } } } };
