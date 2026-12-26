// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0046 §6; RFC 0053, amendment 107: a struct of pointers that leaves a lock
// by copy is a value: its pointers are references.

#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace queue {
struct Edge { int id; };
struct Completion { Edge *edge = nullptr; };
struct SV { std::string_view s; };
class Queue {
  std::mutex mutex_;
  std::deque<Completion> items_;
  std::deque<Edge *> ptrs_;
  std::deque<SV> svs_;
  std::deque<std::string> strs_;
public:
  Completion a() { std::lock_guard l(mutex_); Completion c = items_.front(); return c; }
  Completion a2() { std::lock_guard l(mutex_); return items_.front(); }
  std::optional<Completion> b() { std::lock_guard l(mutex_); std::optional<Completion> c(items_.front()); return c; }
  std::optional<Completion> b2() { std::lock_guard l(mutex_); return items_.front(); }
  Edge *c() { std::lock_guard l(mutex_); Edge *e = ptrs_.front(); return e; }
  std::optional<Edge *> d() { std::lock_guard l(mutex_); std::optional<Edge *> e(ptrs_.front()); return e; }
  Edge *e() { std::lock_guard l(mutex_); return items_.front().edge; }
  SV f() { std::lock_guard l(mutex_); return svs_.front(); } // expected-error {{a reference into 'svs_' is returned past the lock that guards it [weavec-safe:escape]}}
  SV f2() { std::lock_guard l(mutex_); SV s = svs_.front(); return s; } // expected-error {{a reference into 'svs_' is returned past the lock that guards it [weavec-safe:escape]}}
  std::optional<SV> f3() { std::lock_guard l(mutex_); std::optional<SV> s(svs_.front()); return s; } // expected-error {{a reference into 'svs_' is returned past the lock that guards it [weavec-safe:escape]}}
  std::string_view g() { std::lock_guard l(mutex_); return strs_.front(); } // expected-error {{a reference into 'strs_' is returned past the lock that guards it [weavec-safe:escape]}}
  Completion *h() { std::lock_guard l(mutex_); return &items_.front(); } // expected-error {{a reference into 'items_' is returned past the lock that guards it [weavec-safe:escape]}}
  std::optional<SV> i() { std::lock_guard l(mutex_); return SV{strs_.front()}; } // expected-error {{a reference into 'strs_' is returned past the lock that guards it [weavec-safe:escape]}}
};
struct Q2 {
  std::mutex mutex_; std::vector<Edge *> v_; std::map<int, Edge *> m_; std::vector<std::vector<Edge>> rows_; std::vector<Completion> done_;
  std::vector<Edge *> all() { std::lock_guard l(mutex_); return v_; }
  std::vector<Edge *> all2() { std::lock_guard l(mutex_); std::vector<Edge *> r = v_; return r; }
  std::map<int, Edge *> all3() { std::lock_guard l(mutex_); return m_; }
  std::vector<Completion> all4() { std::lock_guard l(mutex_); return std::exchange(done_, {}); }
  std::optional<std::reference_wrapper<Edge>> no1() { std::lock_guard l(mutex_); return *v_[0]; }
  std::optional<Edge *> no2() { std::lock_guard l(mutex_); return &rows_[0][0]; } // expected-error {{a reference into 'rows_' is returned past the lock that guards it [weavec-safe:escape]}}
  std::vector<Edge *> no3() { std::lock_guard l(mutex_); std::vector<Edge *> r; r.push_back(&rows_[0][0]); return r; } // expected-error {{a reference into 'rows_' is returned past the lock that guards it [weavec-safe:escape]}}
};
} // namespace queue
