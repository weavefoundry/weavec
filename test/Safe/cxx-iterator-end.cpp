// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0074 §1, §2: `iterator-end`. The result of a search, or the end, is read
// through before it was compared with the end, or where the comparison said
// that it is the end. The functions b* are wrong, and the functions k* right.
#include <algorithm>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
struct P { long x, y; };
using M = std::map<std::string, P>;
long b1(const M &m) { return m.find("a")->second.x; } // expected-error {{'m.find("a")' may be 'm.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}}
long b2(const M &m) { auto it = m.find("a"); return it->second.x; } // expected-error {{'it' may be 'm.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}}
long b3(const M &m) { auto it = m.find("a"); if (it == m.end()) return it->second.x; return 0; } // expected-error {{'it' is 'm.end()' here, which is at no element, and is read through [weavec-safe:iterator-end]}}
long b4(const std::vector<P> &v) { return v.end()->x; } // expected-error {{'v.end()' is at no element, and is read through [weavec-safe:iterator-end]}}
long b5(const std::vector<int> &v) { return *std::find(v.begin(), v.end(), 3); } // expected-error {{'std::find(v.begin(), v.end(), 3)' may be 'v.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}}
long b6(const std::vector<int> &v) { return *std::ranges::find(v, 3); } // expected-error {{'std::ranges::find(v, 3)' may be 'v.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}}
long b6a(const std::vector<int> &numbers, int from) { return *std::ranges::find_if(numbers, [from](int n) { return n > from * 2 + 1; }); } // expected-error {{'std::ranges::find_if(...)' may be 'numbers.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}}
long b7(std::vector<int> &v) { auto it = v.begin(); it = v.erase(it); return *it; } // expected-error {{'it' may be 'v.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}}
void b8(M &m) { m.erase(m.find("a")); } // expected-error {{'m.find("a")' may be 'm.end()', and is given to 'erase' before it is compared with it [weavec-safe:iterator-end]}}
long b9(const std::vector<int> &v) { auto it = std::lower_bound(v.begin(), v.end(), 3); if (*it == 3) return 1; return 0; } // expected-error {{'it' may be 'v.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}}
long b10(const M &m, bool c) { auto it = m.begin(); if (c) it = m.find("a"); else it = m.find("b"); return it->second.x; } // expected-error {{'it' may be 'm.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}}
long b11(const M &m) { auto it = m.lower_bound("a"); if (it != m.end()) return 0; return it->second.x; } // expected-error {{'it' is 'm.end()' here, which is at no element, and is read through [weavec-safe:iterator-end]}}
long b12(const M &m) { auto f = [&](const std::string &k) { return m.find(k)->second.x; }; return f("a"); } // expected-error {{'m.find(k)' may be 'm.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}}
long b13(const std::unordered_map<int, P> &m) { return (*m.find(3)).second.x; } // expected-error {{'m.find(3)' may be 'm.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}}
long b14(const std::vector<int> &v) { return *std::rbegin(v) + *v.rend(); } // expected-error {{'v.rend()' is at no element, and is read through [weavec-safe:iterator-end]}}

long k1(const M &m) { auto it = m.find("a"); if (it == m.end()) return 0; return it->second.x; }
long k2(const M &m) { if (auto it = m.find("a"); it != m.end()) return it->second.x; return 0; }
long k3(const M &m) { auto it = m.find("a"); return it != m.end() ? it->second.x : 0; }
long k4(const M &m) { auto it = m.find("a"); auto end = m.end(); if (it != end && it->second.x) return it->second.x; return 0; }
long k5(const M &m) { auto it = m.find("a"); const bool found = it != m.end(); long s = 1; if (!found) return s; return it->second.x; }
long k6(std::vector<int> &v) { long s = 0; for (auto it = v.begin(); it != v.end();) { if (*it % 2) it = v.erase(it); else { s += *it; ++it; } } return s; }
long k7(M &m) { auto [it, fresh] = m.try_emplace("a", P{1, 2}); return it->second.x; }
long k8(M &m) { return m.emplace("a", P{1, 2}).first->second.x; }
long k9(M &m) { auto it = m.find("a"); if (it == m.end()) it = m.emplace("a", P{1, 2}).first; return it->second.x; }
long k10(const std::vector<int> &v) { auto last = v.end(); auto it = std::find(v.begin(), last, 3); if (it == last) return 0; return *it; }
long k11(const std::vector<int> &v) { if (v.empty()) return 0; return *v.begin() + *std::prev(v.end()) + *std::max_element(v.begin(), v.end()); }
struct C { M m; std::vector<std::unique_ptr<P>> kids; long at(const std::string &k) const { const auto it = m.find(k); if (it == m.cend()) return 0; return it->second.x; }
  P *kid(long x) { auto it = std::find_if(kids.begin(), kids.end(), [&](const auto &k) { return k->x == x; }); return it == kids.end() ? nullptr : it->get(); } };
long k12(const C &c) { auto it = c.m.find("a"); if (!(it == c.m.end())) return it->second.x; return 0; }
long k13(const std::unique_ptr<C> &c) { auto it = c->m.find("a"); if (it != c->m.end()) return it->second.x; return 0; }
long k14(const M &m) { auto it = m.upper_bound("a"); if (it == m.begin()) return 0; --it; return it->second.x; }
long k15(std::string_view s) { long n = 0; auto p = s.begin(); while (p != s.end() && *p == ' ') ++p; for (; p != s.end(); p++) n += *p; return n; }
long k16(const M &m) { auto lo = m.lower_bound("a"), hi = m.upper_bound("b"); long s = 0; for (; lo != hi; ++lo) s += lo->second.x; return s; }
long k17(const std::vector<int> &v) { auto it = std::adjacent_find(v.begin(), v.end()); while (it != v.end()) { auto next = std::adjacent_find(it + 1, v.end()); if (next == v.end()) return *it; it = next; } return 0; }
long k18(const M &m) { auto it = m.find("a"); if (it == m.end()) { it = m.find("b"); if (it == m.end()) return 0; } return it->second.x; }
long k19(const M &a, const M &b) { auto it = a.find("k"); if (it == a.end()) { it = b.find("k"); if (it == b.end()) return 0; } return it->second.x; }
std::optional<long> k20(const M &m) { if (const auto i = m.find("a"); m.end() != i) return i->second.x; return std::nullopt; }
void k21(std::list<P> &l) { std::erase_if(l, [](const P &p) { return p.x == 0; }); auto it = l.insert(l.begin(), P{1, 2}); it->x = 3; l.erase(it); }
void k22(M &m) { for (auto it = m.begin(); it != m.end();) it = it->second.x ? m.erase(it) : std::next(it); }
void k23(std::vector<int> &v) { std::sort(v.begin(), v.end()); v.erase(std::unique(v.begin(), v.end()), v.end()); if (auto it = std::ranges::find(v, 4); it != v.end()) v.erase(it); }
long k24(const std::vector<int> &v) { for (auto it = v.rbegin(); it != v.rend(); ++it) if (*it == 2) return *it; return 0; }
void need(bool);
long k25(const M &m) { auto it = m.find("a"); need(it != m.end()); return it->second.x; }
long k26(const M &m) { auto it = m.find("a"); if (it == m.end() || it->second.x == 0) return 0; return it->second.x; }
long k27(const std::vector<int> &v) { std::size_t n = 0; auto it = v.begin(); while (true) { it = std::find(it, v.end(), 3); if (it == v.end()) break; n += *it; ++it; } return n; }
long k28(M &m) { auto it = m.find("a"); if (it != m.end()) { auto &p = it->second; p.x = 1; m.erase(it); return 1; } return 0; }
long k29(C &c) { auto &m = c.m; auto it = m.find("a"); if (it == c.m.end()) return 0; return it->second.x; }
long k31(const std::vector<int> &v) { auto it = std::find_if(std::begin(v), std::end(v), [](int x) { return x > 3; }); if (it == v.cend()) return 0; return *it; }
long k32(const std::vector<int> &v) { auto r = v | std::views::reverse; auto it = std::ranges::find(r, 3); if (it == r.end()) return 0; return *it; }
long k33(const std::vector<P> &v) { auto it = std::ranges::find(v, 3, &P::x); return it != std::ranges::end(v) ? it->y : 0; }
long k34(const std::map<int, std::vector<int>> &m) { long s = 0; for (int k = 0; k < 9; ++k) { auto i = m.find(k); if (i == m.end()) continue; auto j = std::find(i->second.begin(), i->second.end(), 1); if (j != i->second.end()) s += *j; } return s; }
long b15(const std::map<int, std::vector<int>> &m) { auto i = m.find(1); if (i == m.end()) return 0; auto j = std::find(i->second.begin(), i->second.end(), 1); return *j; } // expected-error {{'j' may be 'i->second.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}}
long k35(M &m) { M::iterator it; it = m.find("a"); if (it == m.end()) { m["a"] = {1, 2}; it = m.find("a"); if (it == m.end()) return 1; } return it->second.x; }
long k36(M &m) { M::iterator it; if ((it = m.find("a")) == m.end()) return 0; return it->second.x; }
long k37(const M &m) { auto it = m.find("a"); try { if (it == m.end()) throw 1; return it->second.x; } catch (int) { return 0; } }
