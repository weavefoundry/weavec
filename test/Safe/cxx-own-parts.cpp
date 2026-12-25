// RFC 0053 amendment 42: a view is not stored in the object it points into,
// which leaves the view behind when it is moved or returned; an iterator of a
// list or a tree of the same object is, as its element moves with it.
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <array>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
void use(const auto &...);

namespace members {
struct S { int a = 1; std::string s; };
struct C { std::list<S> l; std::list<S>::iterator it; std::string s; std::string_view v; std::vector<int> w; std::vector<int>::iterator wi; std::array<long, 8> a; std::span<long> sp; std::map<int, S> m; std::vector<std::string_view> words; };
struct D { std::string s; };
void ok1(C &c) { c.it = c.l.begin(); }
void no2(C &c) { c.v = c.s; } // expected-error {{'c.v' would point into 'c.s', a part of the same object [weavec-safe:escape]}}
void no3(C &c) { c.wi = c.w.begin(); } // expected-error {{'c.wi' would point into 'c.w', a part of the same object [weavec-safe:escape]}}
void no4(C &c) { c.sp = c.a; } // expected-error {{'c.sp' would point into 'c.a', a part of the same object [weavec-safe:escape]}}
void no5(C &c, C &d) { c.v = d.s; } // expected-error {{'c.v' would keep a borrow of the parameter 'd.s', which is lent for the call only [weavec-safe:escape]}}
void no6(C &c, D &d) { c.v = d.s; } // expected-error {{'c.v' would keep a borrow of the parameter 'd.s', which is lent for the call only [weavec-safe:escape]}}
C no7() { C c; c.s = "abc"; c.v = c.s; return c; } // expected-error {{what is returned points into 'c.s', which does not outlive the function [weavec-safe:escape]}}
void no8(C &c) { c.words.push_back(c.s); } // expected-error {{'c.words' would point into 'c.s', a part of the same object [weavec-safe:escape]}}
void no9(C &c) { c.v = c.l.front().s; } // expected-error {{'c.v' would point into 'c.l', a part of the same object [weavec-safe:escape]}}
void ok10(C &c) { c.v = c.v.substr(1); c.words.push_back(c.v); c.v = c.words[0]; }
void ok11(C &c, C &d) { c.v = d.v; }
C ok12() { C c; c.l.emplace_front(); c.it = c.l.begin(); return c; } // expected-error {{what is returned points into 'c.l', which does not outlive the function [weavec-safe:escape]}}
class Lru1 { public:
  void ok13(int k, std::string v) { if (auto f = m_.find(k); f != m_.end()) { l_.erase(f->second.pos); m_.erase(f); } l_.push_front(k); m_[k] = E{std::move(v), l_.begin()}; if (m_.size() > cap_) { m_.erase(l_.back()); l_.pop_back(); } }
  const std::string *ok14(int k) { auto f = m_.find(k); if (f == m_.end()) return nullptr; l_.splice(l_.begin(), l_, f->second.pos); return &f->second.v; }
  void ok15(int k, std::string v) { l_.push_front(k); m_.emplace(k, E{std::move(v), l_.begin()}); m_.insert({k, E{"", l_.begin()}}); m_.insert_or_assign(k, E{"", std::prev(l_.end())}); m_.try_emplace(k, E{"", l_.insert(l_.end(), k)}); }
 private: struct E { std::string v; std::list<int>::iterator pos; }; std::size_t cap_ = 2; std::list<int> l_; std::unordered_map<int, E> m_; };
class Lfu { public:
  void no16(int k) { names_.push_front("x"); m_[k] = F{names_.front(), names_.begin()}; } // expected-error {{'this->m_[k]' would point into 'names_', a part of the same object [weavec-safe:escape]}}
  void no17(int k) { v_.push_back(k); vi_[k] = v_.begin(); } // expected-error {{'this->vi_[k]' would point into 'v_', a part of the same object [weavec-safe:escape]}}
  void ok18(int k) { auto [i, _] = s_.insert(k); si_[k] = i; }
  void ok19(int k) { names_.push_front("x"); w_.push_back(names_.begin()); w2_ = names_.cbegin(); }
 private: struct F { std::string_view n; std::list<std::string>::iterator p; }; std::list<std::string> names_; std::map<int, F> m_; std::vector<int> v_; std::map<int, std::vector<int>::iterator> vi_; std::set<int> s_; std::map<int, std::set<int>::iterator> si_; std::vector<std::list<std::string>::iterator> w_; std::list<std::string>::const_iterator w2_; };
struct Lexer { std::string text; std::string_view rest; explicit Lexer(std::string t) : text(std::move(t)), rest(text) {} }; // no20 // expected-error {{'rest' would point into 'text', a part of the same object [weavec-safe:escape]}}
} // namespace members

namespace places {
struct D { std::string s; };
struct C { std::string s; std::string_view v; std::unique_ptr<D> d; std::vector<D> ds; };
void ok1(C &c, D *d) { c.v = d->s; }
void ok2(C *c, D *d) { c->v = d->s; }
void no3(C *c) { c->v = c->s; } // expected-error {{'c->v' would point into 'c.s', a part of the same object [weavec-safe:escape]}}
void no4(C &c) { std::exchange(c.v, std::string_view(c.s)); } // expected-error {{'c.v' would point into 'c.s', a part of the same object [weavec-safe:escape]}}
void no5(C &c) { c.v = std::string_view(c.s).substr(1); } // expected-error {{'c.v' would point into 'c.s', a part of the same object [weavec-safe:escape]}}
void ok6(C &c) { c.v = c.v.substr(1); }
void no7(std::vector<C> &cs) { cs[0].v = cs[0].s; } // expected-error {{'cs[0].v' would point into 'cs', a part of the same object [weavec-safe:escape]}}
void no8(std::vector<C> &cs) { for (auto &c : cs) c.v = c.s; } // expected-error {{'c.v' would point into 'cs', a part of the same object [weavec-safe:escape]}}
void no9(C &c) { c.v = c.d->s; } // expected-error {{'c.v' would point into 'c.d', a part of the same object [weavec-safe:escape]}}
C no10() { C c; std::string_view w = c.s; c.v = w; return c; } // expected-error {{what is returned points into 'c.s', which does not outlive the function [weavec-safe:escape]}}
void put(std::string_view &out, std::string_view in) { out = in; }
void no11(C &c) { put(c.v, c.s); } // expected-error {{'c.v' would point into 'c.s', a part of the same object [weavec-safe:escape]}}
void no12(std::unique_ptr<C> &c) { c->v = c->s; } // expected-error {{'c->v' would point into 'c', a part of the same object [weavec-safe:escape]}}
C no13(C c) { c.v = c.s; return c; } // expected-error {{'c.v' would point into 'c.s', a part of the same object [weavec-safe:escape]}}
class K { public: void no14() { v_ = d_->s; } void no15() { put(v_, s_); } private: std::unique_ptr<D> d_; std::string_view v_; std::string s_; }; // expected-error {{'this->v_' would point into 'd_', a part of the same object [weavec-safe:escape]}} expected-error {{'this->v_' would point into 's_', a part of the same object [weavec-safe:escape]}}
void no16(std::vector<std::string> &ss, std::vector<std::string_view> &vs) { vs.push_back(ss[0]); } // expected-error {{'vs' would keep a borrow of the parameter 'ss', which is lent for the call only [weavec-safe:escape]}}
struct P { std::string s; std::string_view v; P(const P &) = default; explicit P(std::string t) : s(std::move(t)) { v = s; } }; // no17 // expected-error {{'this->v' would point into 's', a part of the same object [weavec-safe:escape]}}
void no18(std::pair<std::string, std::string_view> &p) { p.second = p.first; } // expected-error {{'p.second' would point into 'p.first', a part of the same object [weavec-safe:escape]}}
} // namespace places

namespace kept {
class Holder { public: void set(std::string_view WEAVEC_ESCAPES s) { v_ = s; } void set3(std::string_view s) { v_ = s; } private: std::string_view v_; };
struct C { std::string s; Holder h; };
void no1(C &c) { c.h.set(c.s); } // expected-error {{'c.h' would point into 'c.s', a part of the same object [weavec-safe:escape]}}
void no3(C &c) { c.h.set3(c.s); } // expected-error {{'c.h' would point into 'c.s', a part of the same object [weavec-safe:escape]}}
C no4(C c) { c.h.set(c.s); return c; } // expected-error {{'c.h' would point into 'c.s', a part of the same object [weavec-safe:escape]}}
class K { public: void no5() { h_.set(s_); } void no6() { h_.set3(s_); } void ok7(std::string_view v) { h_.set(v); } private: std::string s_; Holder h_; }; // expected-error {{'this->h_' would point into 's_', a part of the same object [weavec-safe:escape]}} expected-error {{'this->h_' would point into 's_', a part of the same object [weavec-safe:escape]}}
struct T { std::string text; std::vector<std::string_view> words; std::map<std::string_view, int> counts; };
void no8(T &t) { t.words.emplace_back(t.text); } // expected-error {{'t.words' would point into 't.text', a part of the same object [weavec-safe:escape]}}
void no9(T &t) { t.counts[t.text] = 1; } // expected-error {{'t.counts' would point into 't.text', a part of the same object [weavec-safe:escape]}}
void no10(T &t) { t.counts.emplace(t.text, 1); } // expected-error {{'t.counts' would point into 't.text', a part of the same object [weavec-safe:escape]}}
void no11(T &t) { t.words = {t.text}; } // expected-error {{'t.words' would point into 't.text', a part of the same object [weavec-safe:escape]}}
void no12(T &t) { for (std::size_t i = 0; i < t.text.size(); ++i) t.words.push_back(std::string_view(t.text).substr(i, 1)); } // expected-error {{'t.words' would point into 't.text', a part of the same object [weavec-safe:escape]}}
T no13(std::string s) { T t; t.text = std::move(s); t.words.push_back(t.text); return t; } // expected-error {{what is returned points into 't.text', which does not outlive the function [weavec-safe:escape]}}
std::vector<std::string_view> ok14(const T &t) { std::vector<std::string_view> w; w.push_back(t.text); return w; }
void ok15(T &t) { std::vector<std::string_view> w; w.push_back(t.text); use(w); t.text = std::string(w[0]); }
void ok16(T &t) { std::string_view v = t.text; use(v); t.words.push_back("a"); }
struct Cb { int n = 0; std::function<int()> f; };
void no17(Cb &c) { c.f = [&c] { return c.n; }; } // expected-error {{the lambda is kept by 'c.f' and captures 'c' by reference [weavec-safe:escape]}}
void no18(Cb &c) { c.f = [&n = c.n] { return n; }; } // expected-error {{the lambda is kept by 'c.f' and captures 'n' by reference [weavec-safe:escape]}}
// (A plain pointer kept in a member is a reference: RFC 0058.)
struct Seen { std::unique_ptr<int> current; const int *last = nullptr; void ok19() { (void)std::exchange(last, current.get()); } };
} // namespace kept
