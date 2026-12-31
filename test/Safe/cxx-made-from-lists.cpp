// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// Polymorphic objects made from the elements of a list in braces, which ends
// with its statement (RFC 0053, amendment 254): the function that makes them
// says by its body whether one keeps a view of the list.
#include <weavec.h>
#include <array>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace n1 {class C { public: virtual ~C() = default; virtual bool ok(int) const = 0; };
class An : public C { public: bool ok(int) const override { return true; } };
std::unique_ptr<C> mk(const char *b) { return b[0] == '*' ? std::make_unique<An>() : nullptr; }
class Q { public: void add(std::initializer_list<const char *> l) { for (const auto &b : l) v.push_back(mk(b)); } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; };
class Q1 { public: void add(const std::vector<const char *> &l) { for (const auto &b : l) v.push_back(mk(b)); } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; };
class Q2 { public: void add(std::initializer_list<const char *> l) { for (const char *b : l) v.push_back(mk(b)); } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; };
class Q3 { public: void add(std::initializer_list<const char *> l) { for (const char *b : l) { auto p = mk(b); v.push_back(std::move(p)); } } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; };
class Q4 { public: void add(std::initializer_list<const char *> l); std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; };
class Q5 { public: void add(std::initializer_list<const char *> l) { n += l.size(); } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; std::size_t n = 0; };
std::size_t a0() { Q q; q.add({"x", "y"}); return q.size(); }
std::size_t a1() { Q1 q; q.add({"x", "y"}); return q.size(); }
std::size_t a2() { Q2 q; q.add({"x", "y"}); return q.size(); }
std::size_t a3() { Q3 q; q.add({"x", "y"}); return q.size(); }
std::size_t a4() { Q4 q; q.add({"x", "y"}); return q.size(); }
std::size_t a5() { Q5 q; q.add({"x", "y"}); return q.size(); }
}
namespace n2 {class C { public: virtual ~C() = default; virtual bool ok(int) const = 0; };
class Q5 { public: void add(std::initializer_list<const char *> l) { n += l.size(); } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; std::size_t n = 0; };
class Q6 { public: void add(std::span<const char *const> l) { n += l.size(); } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; std::size_t n = 0; };
class Q7 { public: void add(std::initializer_list<int> l) { n += l.size(); } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; std::size_t n = 0; };
std::size_t a5() { Q5 q; q.add({"x", "y"}); return q.size(); }
std::size_t a6() { Q6 q; q.add(std::array<const char *, 2>{"x", "y"}); return q.size(); }
std::size_t a7() { Q7 q; q.add({1, 2}); return q.size(); }
std::size_t a8() { Q5 q; std::initializer_list<const char *> l{"x", "y"}; q.add(l); return q.size(); }
}
namespace n3 {class C { public: virtual ~C() = default; virtual int ok(int) const = 0; };
class D : public C { public: explicit D(std::initializer_list<int> l) : l_(l) {} int ok(int) const override { return static_cast<int>(l_.size()); } private: std::initializer_list<int> l_; };
class E : public C { public: explicit E(std::initializer_list<int> l) : l_(l) {} int ok(int) const override { return l_[0]; } private: std::vector<int> l_; };
class G : public C { public: explicit G(const int &l) : l_(l) {} int ok(int) const override { return l_; } private: const int &l_; };
class S : public C { public: explicit S(std::span<const int> l) : l_(l) {} int ok(int) const override { return l_[0]; } private: std::span<const int> l_; };
class Q { public:
  void a(std::initializer_list<int> l) { v.push_back(std::make_unique<D>(l)); }
  void b(std::initializer_list<int> l) { v.push_back(std::make_unique<E>(l)); }
  void c(std::initializer_list<int> l) { for (const int &x : l) v.push_back(std::make_unique<G>(x)); } // expected-error {{a borrow of 'l' is stored in 'this->v', which outlives it [weavec-safe:escape]}}
  void d(std::span<const int> l) { v.push_back(std::make_unique<S>(l)); } // expected-error {{'this->v' would keep a borrow of the parameter 'l', which its type does not show [weavec-safe:escape]}}
  void e(std::initializer_list<int> l) { v.push_back(std::make_unique<G>(*l.begin())); } // expected-error {{a borrow of 'l' is stored in 'this->v', which outlives it [weavec-safe:escape]}}
  void f(std::initializer_list<int> l) { auto p = std::make_unique<D>(l); v.push_back(std::move(p)); }
  void g(std::initializer_list<int> l);
  void h(std::initializer_list<int> l) { p_ = l.begin(); } // expected-error {{a borrow of 'l' is stored in 'this->p_', which outlives it [weavec-safe:escape]}}
  void i(std::initializer_list<int> l) { l_ = l; }
  int size() const { return v[0]->ok(1); } private: std::vector<std::unique_ptr<C>> v; const int *p_ = nullptr; std::initializer_list<int> l_; };
int t1() { Q q; q.a({1, 2}); return q.size(); } // expected-error {{'q' points into a temporary 'const int[2]', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
int t2() { Q q; q.b({1, 2}); return q.size(); }
int t3() { Q q; q.c({1, 2}); return q.size(); } // expected-error {{'q' points into a temporary 'const int[2]', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
int t4() { Q q; q.d(std::array<int, 2>{1, 2}); return q.size(); } // expected-error {{'q' points into a temporary 'std::array<int, 2>', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
int t5() { Q q; q.e({1, 2}); return q.size(); } // expected-error {{'q' points into a temporary 'const int[2]', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
int t6() { Q q; q.f({1, 2}); return q.size(); } // expected-error {{'q' points into a temporary 'const int[2]', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
int t7() { Q q; q.g({1, 2}); return q.size(); } // expected-error {{'q' points into a temporary 'const int[2]', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
int t8() { Q q; q.h({1, 2}); return q.size(); } // expected-error {{'q' points into a temporary 'const int[2]', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
int t9() { Q q; q.i({1, 2}); return q.size(); } // expected-error {{'q' points into a temporary 'const int[2]', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
namespace n4 {class C { public: virtual ~C() = default; virtual int ok(int) const = 0; };
std::unique_ptr<C> parse(std::string_view s);
using L = std::initializer_list<std::pair<const char *, const char *>>;
class A { public: void add(L l) { for (const auto &[a, b] : l) v.push_back(parse(b)); } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; };
class B { public: void add(L l) { for (const auto &[a, b] : l) v.emplace_back(a, nullptr); } std::size_t size() const { return v.size(); } private: std::vector<std::pair<std::string, std::unique_ptr<C>>> v; };
class B2 { public: void add(L l) { for (const auto &p : l) v.emplace_back(p.first, nullptr); } std::size_t size() const { return v.size(); } private: std::vector<std::pair<std::string, std::unique_ptr<C>>> v; };
class B3 { public: void add(L l) { for (const auto &p : l) v.push_back(parse(p.second)); } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; };
class B4 { public: void add(std::initializer_list<const char *> l) { for (const auto &p : l) v.emplace_back(p, nullptr); } std::size_t size() const { return v.size(); } private: std::vector<std::pair<std::string, std::unique_ptr<C>>> v; };
class B5 { public: void add(std::initializer_list<const char *> l) { for (const auto &p : l) v.emplace_back(std::string(p), parse(p)); } std::size_t size() const { return v.size(); } private: std::vector<std::pair<std::string, std::unique_ptr<C>>> v; };
std::size_t a1() { A q; q.add({{"x", "y"}}); return q.size(); }
std::size_t a2() { B q; q.add({{"x", "y"}}); return q.size(); }
std::size_t a3() { B2 q; q.add({{"x", "y"}}); return q.size(); }
std::size_t a4() { B3 q; q.add({{"x", "y"}}); return q.size(); }
std::size_t a5() { B4 q; q.add({"x", "y"}); return q.size(); }
std::size_t a6() { B5 q; q.add({"x", "y"}); return q.size(); }
}
namespace n5 {class C { public: virtual ~C() = default; virtual bool ok(int) const = 0; };
class An : public C { public: bool ok(int) const override { return true; } };
class Rx : public C { public: Rx(std::initializer_list<std::pair<const char *, std::string>> l) { for (const auto &[a, b] : l) t.emplace_back(a, b); } bool ok(int) const override { return t.empty(); } private: std::vector<std::pair<std::string, std::string>> t; };
class Ry : public C { public: Ry(std::initializer_list<const char *> l) { for (const auto &a : l) t.emplace_back(a); } bool ok(int) const override { return t.empty(); } private: std::vector<std::string> t; };
class Rz : public C { public: Rz(std::initializer_list<std::string> l) { for (const auto &a : l) t.emplace_back(a); } bool ok(int) const override { return t.empty(); } private: std::vector<std::string> t; };
struct E { const char *a; int b; };
class Rw : public C { public: Rw(std::initializer_list<E> l) { for (const auto &a : l) t.emplace_back(a.a); } bool ok(int) const override { return t.empty(); } private: std::vector<std::string> t; };
bool a() { auto p = std::make_unique<Rx>(std::initializer_list<std::pair<const char *, std::string>>{{"a", "b"}}); return p->ok(1); }
bool b() { auto p = std::make_unique<Ry>(std::initializer_list<const char *>{"a", "b"}); return p->ok(1); }
bool c() { auto p = std::make_unique<Rz>(std::initializer_list<std::string>{"a", "b"}); return p->ok(1); }
bool d() { auto p = std::make_unique<Rw>(std::initializer_list<E>{{"a", 1}, {"b", 2}}); return p->ok(1); }
bool e() { Rx p({{"a", "b"}}); return p.ok(1); }
bool f() { Rw p({{"a", 1}}); return p.ok(1); }
std::unique_ptr<C> mk(const char *b) { return b[0] == '*' ? std::make_unique<An>() : nullptr; }
class Q { public: void add(std::initializer_list<const char *> l) { for (const auto &b : l) v.push_back(mk(b)); } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; };
class Q2 { public: void add(std::initializer_list<std::pair<const char *, int>> l) { for (const auto &[b, i] : l) v.push_back(mk(b)); } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; };
class Q3 { public: void add(const char *l) { v.push_back(mk(l)); } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; };
class Q4 { public: void add(const E &l) { v.push_back(mk(l.a)); } std::size_t size() const { return v.size(); } private: std::vector<std::unique_ptr<C>> v; };
std::size_t g() { Q q; q.add({"x", "y"}); return q.size(); }
std::size_t h() { Q2 q; q.add({{"x", 1}}); return q.size(); }
std::size_t i() { Q3 q; q.add(std::string("a").c_str()); return q.size(); }
std::size_t j() { Q4 q; q.add({"x", 1}); return q.size(); }
}
