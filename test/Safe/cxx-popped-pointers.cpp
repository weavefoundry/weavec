// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 107: a pointer that is copied out of a container into a
// pair, an optional or another container points where it did, not into the
// container it comes from.

#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace popped {
struct Edge { int id; };
struct Q { std::deque<Edge *> p_; 
  std::optional<Edge *> a() { std::optional<Edge *> e(p_.front()); p_.pop_front(); return e; }
  std::optional<Edge *> b() { std::optional<Edge *> e = p_.front(); p_.pop_front(); return e; }
  std::optional<Edge *> c() { if (p_.empty()) return std::nullopt; Edge *e = p_.front(); p_.pop_front(); return e; }
  std::optional<Edge *> d() { std::optional<Edge *> e(std::move(p_.front())); p_.pop_front(); return e; }
  std::pair<Edge *, int> f() { std::pair<Edge *, int> e(p_.front(), 1); p_.pop_front(); return e; }
  std::pair<Edge *, int> g() { std::pair<Edge *, int> e{p_.front(), 1}; p_.pop_front(); return e; }
  std::vector<Edge *> h() { std::vector<Edge *> e; e.push_back(p_.front()); p_.pop_front(); return e; }
  std::optional<Edge *> i() { std::optional<Edge *> e; e = p_.front(); p_.pop_front(); return e; }
};
struct T1 { std::vector<Edge> all_; std::vector<Edge *> ptr_; std::map<int, Edge *> m_; Edge *arr_[4];
  Edge *n1() { std::vector<Edge *> e; for (Edge &x : all_) e.push_back(&x); all_.clear(); return e[0]; } // expected-error {{'e' points into 'all_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  int n2() { std::pair<Edge *, int> e(&all_[0], 1); all_.clear(); return e.first->id; } // expected-error {{'e' points into 'all_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  int n3() { std::vector<Edge *> e; e.push_back(&all_[0]); std::pair<Edge *, int> f(e[0], 1); all_.clear(); return f.first->id; } // expected-error {{'f' points into 'all_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  int n4() { std::vector<Edge *> e; e.push_back(&all_[0]); std::pair<Edge *, int> f(*e.begin(), 1); all_.clear(); return f.first->id; } // expected-error {{'f' points into 'all_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  int n5() { std::vector<Edge *> e; e.push_back(&all_[0]); std::optional<Edge *> f; f.emplace(e.back()); all_.clear(); return (*f)->id; } // expected-error {{'f' points into 'all_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  std::vector<Edge *> y1() { std::vector<Edge *> r; for (Edge *e : ptr_) r.push_back(e); for (const auto &[k, e] : m_) r.push_back(e); for (int i = 0; i < 4; ++i) r.push_back(arr_[i]); m_.clear(); ptr_.clear(); return r; }
  std::vector<Edge *> y2() { std::vector<Edge *> r; for (auto it = ptr_.begin(); it != ptr_.end(); ++it) r.push_back(*it); ptr_.clear(); return r; }
  int y3() { std::pair<Edge *, int> t(ptr_[0], 2); ptr_.pop_back(); return t.first->id; }
};
} // namespace popped

namespace assigned {
struct Source { std::string text; };
struct B1 { std::vector<std::variant<std::string_view, int>> value; };
struct B2 { std::variant<std::string_view, int> value; };
struct B3 { std::optional<std::string_view> value; };
struct B4 { std::vector<std::optional<std::string_view>> value; };
template <class B> struct Rule { std::vector<B> bindings; };
template <class B> std::vector<B> block(const Source &s);
template <class B> Rule<B> rule(const Source &s) { Rule<B> r; r.bindings = block<B>(s); return r; }
template <class B> std::vector<B> plain(const Source &s) { std::vector<B> r; r = block<B>(s); return r; }
Rule<B1> r1(const Source &s) { return rule<B1>(s); }
Rule<B2> r2(const Source &s) { return rule<B2>(s); }
Rule<B3> r3(const Source &s) { return rule<B3>(s); }
Rule<B4> r4(const Source &s) { return rule<B4>(s); }
std::vector<B1> p1(const Source &s) { return plain<B1>(s); }
} // namespace assigned
