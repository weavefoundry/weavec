// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// A member function that is called on the same object may run the callables that
// its members hold: that changes what those refer to, and not what another
// member does (RFC 0053, amendment 253).
#include <weavec.h>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
struct P { std::string name; int k = 0; };
class Reg { public: const std::vector<P> &versions(const std::string &n) const { static const std::vector<P> none; auto it = by.find(n); return it == by.end() ? none : it->second; } void add(const std::string &n) { by[n].push_back({n}); }
 private: std::map<std::string, std::vector<P>> by; };
class R1 {
public:
  explicit R1(const Reg &r, std::function<void(const P &)> t) : reg(r), trace(std::move(t)) {}
  int a(int d) { int n = 0; for (const auto &c : reg.versions("x")) { trace(c); n += c.k; } return n; }
  int b(int d) { int n = 0; for (const auto &c : reg.versions("x")) { if (d) n += b(d - 1); n += c.k; } return n; }
  int c(int d) { int n = 0; for (const auto &c : reg.versions("x")) { a(d); n += c.k; } return n; }
  int e(int d) { int n = 0; for (const auto &c : reg.versions("x")) { trace(c); if (d) n += e(d - 1); n += c.k; } return n; }
  int f(int d) { int n = 0; for (const auto &c : reg.versions("x")) { count++; if (d) n += f(d - 1); n += c.k; } return n; }
  int g(int d) { int n = 0; for (const auto &c : seen) { trace(c); n += c.k; } return n; }
  int h(int d) { int n = 0; for (const auto &c : seen) { a(d); n += c.k; } return n; }
  int i(int d) { int n = 0; for (const auto &c : seen) { trace(c); if (d) n += i(d - 1); n += c.k; } return n; }
  int j(int d) { int n = 0; for (const auto &c : seen) { trace(c); if (d) n += j(d - 1); n += c.k; } seen.clear(); return n; } // expected-error {{the loop over 'this->seen' continues after 'j' may have changed 'seen' [weavec-safe:stale-borrow]}} // expected-error {{'c' points into 'seen', which 'j' may have changed [weavec-safe:stale-borrow]}}
private: const Reg &reg; std::function<void(const P &)> trace; std::vector<P> seen; int count = 0;
};
int m1() { Reg r; r.add("x"); int n = 0; R1 a(r, [&n](const P &p) { n += p.k; }); return a.a(1); }
int m2() { Reg r; r.add("x"); R1 a(r, [&r](const P &p) { r.add(p.name); }); return a.a(1); } // expected-error {{the lambda may change 'r.by', which is passed with it [weavec-safe:call-alias]}}
