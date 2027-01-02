// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 210: a lambda that is given beside an object which holds
// views (the next handler of a chain) hands out nothing of what it captured, if
// it returns a value that owns its data and stores nothing in what it is given.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <weavec.h>
namespace w76 {
struct Q { std::string p; };
struct Cx { const Q &q; std::vector<std::string_view> caps; };
using Next = std::function<int(Cx &)>;
using H = std::function<int(Cx &)>;
using Mw = std::function<int(Cx &, const Next &)>;
struct R {
  std::vector<Mw> chain;
  int step(std::size_t i, Cx &c, const H &h) const WEAVEC_ESCAPES {
    if (i == chain.size()) return h(c);
    return chain[i](c, [&](Cx &in) { return step(i + 1, in, h); });
  }
  int step2(std::string i, Cx &c, const H &h) const WEAVEC_ESCAPES {
    return chain[0](c, [&](Cx &in) { return step2(i + "1", in, h); });
  }
  std::string_view (*pick)(int);
  int step3(std::string i, std::vector<std::string_view> &c, const std::function<int(std::vector<std::string_view> &, const std::function<std::string_view()> &)> &h) const {
    return h(c, [&] { return std::string_view(i); }); // expected-error {{a borrow of 'i' is stored in 'c', which outlives it [weavec-safe:escape]}}
  }
};
} // namespace w76
namespace w80 {
struct Q { std::string_view p; };
struct Se { std::map<int, std::string> m; };
struct Cx { const Q &q; Se &s; std::vector<std::string_view> caps; };
struct Cy { const Q &q; Se &s; std::vector<std::pair<std::string_view, std::string_view>> caps; };
struct Cz { std::vector<std::pair<std::string_view, std::string_view>> caps; };
struct Cw { std::vector<std::string_view> caps; };
template <class C> struct R {
  using Next = std::function<std::string(C &)>;
  using Mw = std::function<std::string(C &, const Next &)>;
  std::vector<Mw> chain;
  std::string step(std::size_t i, C &c, const Next &h) const WEAVEC_ESCAPES {
    if (i == chain.size()) return h(c);
    return chain[i](c, [&](C &in) { return step(i + 1, in, h); });
  }
};
std::string useit(R<Cx> &r, Cx &c) { return r.step(0, c, [](Cx &) { return std::string("a"); }); } // expected-error {{the address of 'r' is kept by 'step', and 'useit' only borrows it [weavec-safe:escape]}}
} // namespace w80
namespace w81 {
struct C { std::vector<std::string_view> caps; };
struct Res { int status; std::string body; std::map<std::string, std::string> h; };
struct V { std::string_view t; };
struct Base { virtual ~Base() = default; virtual int f() = 0; };
struct Kept : Base { std::string_view t; Kept(std::string_view v) : t(v) {} int f() override { return t.size(); } };
void a(const std::function<Res(C &, const std::function<Res(C &)> &)> &h, C &c, std::size_t i) { h(c, [&](C &) { return Res{int(i), "a", {}}; }); }
void b(const std::function<Res(C &, const std::function<std::string(C &)> &)> &h, C &c, std::string s) { h(c, [&](C &) { return s; }); }
void d(const std::function<Res(C &, const std::function<std::string_view(C &)> &)> &h, C &c, std::string s) { h(c, [&](C &) { return std::string_view(s); }); } // expected-error {{a borrow of 's' is stored in 'c', which outlives it [weavec-safe:escape]}}
void e(const std::function<Res(C &, const std::function<V(C &)> &)> &h, C &c, std::string s) { h(c, [&](C &) { return V{s}; }); } // expected-error {{a borrow of 's' is stored in 'c', which outlives it [weavec-safe:escape]}}
void f(const std::function<Res(C &, const std::function<std::string &(C &)> &)> &h, C &c, std::string s) { h(c, [&](C &) -> std::string & { return s; }); } // expected-error {{a borrow of 's' is stored in 'c', which outlives it [weavec-safe:escape]}}
void g(const std::function<Res(C &, const std::function<std::vector<V>(C &)> &)> &h, C &c, std::string s) { h(c, [&](C &) { return std::vector<V>{V{s}}; }); } // expected-error {{a borrow of 's' is stored in 'c', which outlives it [weavec-safe:escape]}}
void i(const std::function<Res(C &, const std::function<std::string(C &)> &)> &h, C &c, std::string s) { h(c, [&](C &x) { x.caps.push_back(s); return s; }); } // expected-error {{a borrow of 's' is stored in 'c', which outlives it [weavec-safe:escape]}}
void j(const std::function<Res(C &, const std::function<std::string(std::string_view &)> &)> &h, C &c, std::string s) { h(c, [&](std::string_view &x) { x = s; return s; }); } // expected-error {{a borrow of 's' is stored in 'c', which outlives it [weavec-safe:escape]}}
void k(const std::function<Res(C &, const std::function<std::unique_ptr<Base>(C &)> &)> &h, C &c, std::string s) { h(c, [&](C &x) -> std::unique_ptr<Base> { return std::make_unique<Kept>(s); }); } // expected-error {{a borrow of 's' is stored in 'c', which outlives it [weavec-safe:escape]}}
} // namespace w81
namespace w82 {
struct C { int n; };
using Next = std::function<int(C &)>;
using Mw = std::function<int(C &, const Next &)>;
void each(const std::function<void(int)> &f);
struct R {
  std::vector<Mw> chain; Mw one; int n = 0;
  void a() { each([this](int i) { n += i; }); }
  int b(C &c) { return one(c, [this](C &d) { return n + d.n; }); }
  int d(C &c) const { return one(c, [&](C &d) { return n + d.n; }); }
  int e(C &c) const { return chain[0](c, [&](C &d) { return n + d.n; }); }
  int f(C &c) const { return one(c, [&](C &d) { return f(d); }); }
  int g(C &c) const { return one(c, Next([&](C &d) { return f(d); })); }
  int h(C &c) const { const Next next = [&](C &d) { return f(d); }; return one(c, next); }
  int i(C &c, const Mw &m) const { return m(c, [&](C &d) { return n + d.n; }); }
  int j(C &c, int (*m)(C &, const Next &)) const { return m(c, [&](C &d) { return n + d.n; }); }
};
} // namespace w82
