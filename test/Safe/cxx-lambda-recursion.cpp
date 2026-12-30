// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendments 212 and 213: a lambda that calls itself, by the
// `std::function` that holds it or by a parameter, ends what its body ends; and
// a call of a local `std::function` that is given one lambda is a call of that.
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>
namespace w86 {
struct Cell { std::string s; std::set<int> deps; std::vector<int> uses; };
struct S {
  std::map<int, Cell> cells_; std::vector<Cell> v_; int n = 0;
  void a(int p) { std::function<void(int)> f = [&](int x) { for (int d : v_[x].deps) f(d); if (x > 9) v_.clear(); }; f(p); } // expected-error {{the loop over 'this->v_[x].deps' continues after the call of 'f', which changes 'v_' [weavec-safe:stale-borrow]}}
  void b(int p) { std::function<void(int)> f = [&](int x) { int &r = v_[x].uses[0]; if (x) f(x - 1); else v_.pop_back(); r = 1; }; f(p); } // expected-error {{'r' points into 'v_', which 'pop_back' may have changed [weavec-safe:stale-borrow]}}
  void c(int p) { std::function<void(int)> f = [&](int x) { int &r = v_[x].uses[0]; if (x) f(x - 1); r = 1; }; f(p); }
  void d(int p) { std::function<void(int)> f, g; f = [&](int x) { int &r = v_[x].uses[0]; if (x) g(x - 1); r = 1; }; g = [&](int x) { v_.clear(); f(x); }; f(p); } // expected-error {{'r' was taken from 'v_' before the call of 'g', which changes 'v_' [weavec-safe:stale-borrow]}}
  void e(int p) { auto f = [&](auto &self, int x) -> void { int &r = v_[x].uses[0]; if (x) self(self, x - 1); else v_.pop_back(); r = 1; }; f(f, p); } // expected-error {{'r' points into 'v_', which 'pop_back' may have changed [weavec-safe:stale-borrow]}}
  void f(int p) { auto f = [&](auto &self, int x) -> void { int &r = v_[x].uses[0]; if (x) self(self, x - 1); r = 1; }; f(f, p); }
  void g(int p) { std::vector<int> out; std::function<void(int)> f = [&](int x) { for (int d : v_[x].deps) { out.push_back(d); f(d); } }; f(p); }
  void h(int p) { std::vector<int> out; std::function<void(int)> f = [&](int x) { for (int o : out) f(o); out.push_back(x); }; f(p); } // expected-error {{the loop over 'out' continues after the call of 'f', which changes 'out' [weavec-safe:stale-borrow]}}
  void i(int p) { std::vector<int> out{1}; int &r = out[0]; std::function<void(int)> f = [&](int x) { if (x) f(x - 1); else out.push_back(1); }; f(p); r = 2; } // expected-error {{'r' was taken from 'out' before the call of 'f', which changes 'out' [weavec-safe:stale-borrow]}}
  void j(int p) { std::vector<int> out{1}; int &r = out[0]; std::function<void(int)> f = [&](int x) { if (x) f(x - 1); else n += r; }; f(p); r = 2; }
  void k(std::vector<int> &w) { std::function<void(std::vector<int> &, int)> f = [&](std::vector<int> &y, int x) { int &r = y[0]; if (x) f(y, x - 1); else y.clear(); r = 1; }; f(w, 3); } // expected-error {{'r' points into 'y', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  void l(std::vector<int> &w) { std::function<void(std::vector<int> &, int)> f = [&](std::vector<int> &y, int x) { int &r = y[0]; if (x) f(y, x - 1); r = 1; }; f(w, 3); }
  void m(std::vector<int> &w) { auto f = [&](auto &self, std::vector<int> &y, int x) -> void { int &r = y[0]; if (x) self(self, y, x - 1); else y.clear(); r = 1; }; f(f, w, 3); } // expected-error {{'r' points into 'y', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  void o(std::vector<int> &w) { auto f = [&](auto &self, std::vector<int> &y, std::vector<int> &z, int x) -> void { int &r = z[0]; if (x) self(self, z, y, x - 1); else y.clear(); r = 1; }; std::vector<int> t{1}; f(f, w, t, 3); } // expected-error {{'r' was taken from 'z' before the call to the lambda, which may change what 'z' owns [weavec-safe:stale-borrow]}}
  void q(int p) { std::function<int &(int)> f = [&](int x) -> int & { return x ? f(x - 1) : v_[0].uses[0]; }; int &r = f(p); v_.clear(); r = 1; } // expected-error {{'r' points into 'v_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  void s(int p) { std::function<void(int)> f = [&](int x) { cells_[x]; if (x) f(x - 1); }; int &r = cells_[p].uses[0]; f(p); r = 1; }
  void t(int p) { std::function<void(int)> f = [&](int x) { cells_.erase(x); if (x) f(x - 1); }; int &r = cells_[p].uses[0]; f(p); r = 1; } // expected-error {{'r' was taken from 'cells_' before the call of 'f', which changes 'cells_' [weavec-safe:stale-borrow]}}
  void u(int p) { std::function<void(int)> f = [&](int x) { for (auto &[k, c] : cells_) { for (int d : c.deps) f(d); } }; f(p); }
  void w(int p) { std::function<void(int)> f = [&](int x) { for (auto &[k, c] : cells_) { for (int d : c.deps) f(d); c.deps.clear(); } }; f(p); } // expected-error {{the loop over 'c.deps' continues after the call of 'f', which changes 'cells_' [weavec-safe:stale-borrow]}}
  void x(int p) { std::function<void(int)> f = [&](int x) { for (int d : cells_[x].deps) f(d); cells_[x].uses.push_back(1); }; f(p); }
  void y(int p) { std::function<void(int)> f = [&](int x) { for (int d : cells_[x].deps) f(d); f = nullptr; }; f(p); } // expected-error {{what 'f' holds may change 'f' while it runs [weavec-safe:call-alias]}} // expected-error {{the loop over 'this->cells_[x].deps' continues after the call of 'f', which may change what 'f' holds, 'this object' [weavec-safe:stale-borrow]}}
};
void f1(std::vector<int> &w) { std::function<void(int)> f = [&](int x) { int &r = w[0]; if (x) f(x - 1); else w.clear(); r = 1; }; f(3); } // expected-error {{'r' points into 'w', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void f2(std::vector<int> &w) { std::function<void(int)> f = [&w, &f](int x) { int &r = w[0]; if (x) f(x - 1); r = 1; }; f(3); }
void f3(std::vector<int> w) { std::function<void(int)> f = [w, &f](int x) mutable { int &r = w[0]; if (x) f(x - 1); else w.clear(); r = 1; }; f(3); } // expected-error {{what 'f' holds may change 'f' while it runs [weavec-safe:call-alias]}} // expected-error {{'r' points into 'w', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void f4(std::map<int, std::vector<int>> &g) { std::set<int> seen; std::function<void(int)> f = [&](int n) { if (!seen.insert(n).second) return; for (int m : g[n]) f(m); }; f(3); }
void f5(std::map<int, std::vector<int>> &g) { std::set<int> seen; std::function<void(int)> f = [&](int n) { auto it = seen.insert(n).first; for (int m : g[n]) f(m); seen.erase(it); }; f(3); } // expected-error {{'it' was taken from 'seen' before the call of 'f', which changes 'seen' [weavec-safe:stale-borrow]}}
void f6(std::map<int, std::vector<int>> &g) { std::vector<int> path; std::function<void(int)> f = [&](int n) { path.push_back(n); const int &top = path.back(); for (int m : g[n]) f(m); path.erase(path.begin() + top); }; f(3); } // expected-error {{'top' was taken from 'path' before the call of 'f', which changes 'path' [weavec-safe:stale-borrow]}}
} // namespace w86
namespace w87 {
struct S { std::map<int, std::vector<int>> cells_; int n = 0;
  void a(std::vector<int> &w) { std::function<void(std::vector<int> &)> g = [&](std::vector<int> &y) { n += y[0]; }; int &r = w[0]; g(w); r = 1; }
  void b(std::vector<int> &w) { auto g = [&](std::vector<int> &y) { n += y[0]; }; int &r = w[0]; g(w); r = 1; }
  void c(int p) { std::function<void(int)> f = [&](int x) { cells_[x]; }; int &r = cells_[p][0]; f(p); r = 1; }
  void d(int p) { auto f = [&](int x) { cells_[x]; }; int &r = cells_[p][0]; f(p); r = 1; }
  void e(int p) { std::function<void(int)> f = [&](int x) { cells_[x]; if (x) f(x - 1); }; int &r = cells_[p][0]; f(p); r = 1; }
};
} // namespace w87
namespace w89 {
struct Node { std::string name; int value = 0; std::vector<std::unique_ptr<Node>> kids; };
void w(Node &n, const std::string &s) { n.value += static_cast<int>(s.size() + n.name.size()); for (auto &k : n.kids) w(*k, k->name); }
void w2(Node &n, const std::string &s) { n.value += static_cast<int>(s.size() + n.name.size()); for (auto &k : n.kids) w2(*k, k->name); n.name += s; } // expected-error {{'*k', which 'w2' may change, may be 'k->name' [weavec-safe:call-alias]}}
void a(Node &r) { auto w = [&](auto &self, Node &n, const std::string &s) -> void { n.value += static_cast<int>(s.size() + n.name.size()); for (auto &k : n.kids) self(self, *k, k->name); }; w(w, r, r.name); }
void b(Node &r) { auto w = [](Node &n, const std::string &s) { n.value += static_cast<int>(s.size() + n.name.size()); }; w(r, r.name); }
void c(Node &r) { std::function<void(Node &, const std::string &)> w = [](Node &n, const std::string &s) { n.value += static_cast<int>(s.size() + n.name.size()); }; w(r, r.name); }
void d(Node &r) { std::function<void(Node &, const std::string &)> w = [&](Node &n, const std::string &s) { n.value += static_cast<int>(s.size() + n.name.size()); for (auto &k : n.kids) w(*k, k->name); }; w(r, r.name); }
void e(Node &r) { std::function<void(Node &, const std::string &)> w = [&](Node &n, const std::string &s) { n.value += static_cast<int>(s.size() + n.name.size()); for (auto &k : n.kids) w(*k, k->name); n.name += s; }; w(r, "x"); } // expected-error {{'*k', which the lambda may change, may be 'k->name' [weavec-safe:call-alias]}}
} // namespace w89
namespace w90 {
struct S { std::map<int, std::vector<int>> cells_; std::set<int> seen; int n = 0;
  void touch(int x) { cells_[x]; }
  void drop(int x) { cells_.erase(x); }
  void add(int x) { seen.insert(x); }
  void a(int p) { int &r = cells_[p][0]; touch(p); r = 1; }
  void b(int p) { int &r = cells_[p][0]; drop(p); r = 1; } // expected-error {{'r' points into 'cells_', which 'drop' may have changed [weavec-safe:stale-borrow]}}
  void c(int p) { auto it = seen.insert(p).first; add(p); seen.erase(it); }
  void d(int p) { int &r = cells_[p][0]; auto f = [&] { cells_[2]; }; f(); r = 1; }
  void e(int p) { int &r = cells_[p][0]; auto f = [&] { cells_.erase(2); }; f(); r = 1; } // expected-error {{'r' was taken from 'cells_' before the call of 'f', which changes 'cells_' [weavec-safe:stale-borrow]}}
  void g(int p) { int &r = cells_[p][0]; auto f = [this] { touch(2); }; f(); r = 1; }
  void h(int p) { int &r = cells_[p][0]; auto f = [this] { drop(2); }; f(); r = 1; } // expected-error {{'r' was taken from 'cells_' before the call of 'f', which changes 'cells_' [weavec-safe:stale-borrow]}}
};
void x(std::map<int, std::vector<int>> &m) { int &r = m[1][0]; auto f = [&] { m[2]; }; f(); r = 1; }
void y(std::map<int, std::vector<int>> &m) { int &r = m[1][0]; auto f = [&] { m.erase(2); }; f(); r = 1; } // expected-error {{'r' was taken from 'm' before the call of 'f', which changes 'm' [weavec-safe:stale-borrow]}}
void z(std::map<int, std::vector<int>> &m) { for (auto &[k, v] : m) { auto f = [&] { m[2]; }; f(); } }
} // namespace w90
namespace w91 {
struct S { std::map<int, std::vector<int>> cells_; std::set<int> seen; int n = 0;
  void d1(int p) { auto f = [&] { cells_[2]; }; int &r = cells_[p][0]; f(); r = 1; }
  void d2(int p) { int &r = cells_[p][0]; auto f = [&](int x) { cells_[x]; }; f(p); r = 1; }
  void d3(int p) { auto f = [this] { cells_[2]; }; int &r = cells_[p][0]; f(); r = 1; }
  void d4(int p) { auto f = [&](int x) { seen.insert(x); }; int &r = cells_[p][0]; f(p); r = 1; }
  void d5(int p) { auto f = [&](int x) { cells_.emplace(x, 3); }; int &r = cells_[p][0]; f(p); r = 1; }
  void d6(int p) { auto f = [&](int x) { cells_[x]; }; int &r = cells_[p][0]; f(p); r = 1; }
};
void x(std::map<int, std::vector<int>> &m) { auto f = [&] { m[2]; }; int &r = m[1][0]; f(); r = 1; }
} // namespace w91
namespace w92 {
struct Node { std::string name; std::vector<Node> kids; std::vector<std::unique_ptr<Node>> own; Node *up = nullptr; int n = 0; };
void a(std::vector<int> &v) { std::function<void(std::vector<int> &)> f = [](std::vector<int> &w) { w.push_back(1); }; int &r = v[0]; f(v); r = 1; } // expected-error {{'r' was taken from 'v' before the call to the lambda, which may change what 'v' owns [weavec-safe:stale-borrow]}}
void b(std::vector<int> &v) { std::function<void(std::vector<int> &)> f = [](std::vector<int> &w) { w[0] = 1; }; int &r = v[0]; f(v); r = 1; }
void c(std::vector<int> &v) { std::function<void(std::vector<int> &)> f = [](std::vector<int> &w) { w[0] = 1; }; f = [](std::vector<int> &w) { w.clear(); }; int &r = v[0]; f(v); r = 1; } // expected-error {{'r' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
void d(std::vector<int> &v, bool k) { std::function<void(std::vector<int> &)> f = [](std::vector<int> &w) { w[0] = 1; }; if (k) f = [](std::vector<int> &w) { w.clear(); }; int &r = v[0]; f(v); r = 1; } // expected-error {{'r' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
void e(std::vector<int> &v) { std::function<void(std::vector<int> &)> f = [](std::vector<int> &w) { w[0] = 1; }; std::function<void(std::vector<int> &)> g = [](std::vector<int> &w) { w.clear(); }; std::swap(f, g); int &r = v[0]; f(v); r = 1; } // expected-error {{'r' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
void set(std::function<void(std::vector<int> &)> &f) { f = [](std::vector<int> &w) { w.clear(); }; }
void g(std::vector<int> &v) { std::function<void(std::vector<int> &)> f = [](std::vector<int> &w) { w[0] = 1; }; set(f); int &r = v[0]; f(v); r = 1; } // expected-error {{'r' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
void h(std::vector<int> &v) { std::function<void(std::vector<int> &)> f = [](std::vector<int> &w) { w[0] = 1; }; auto &q = f; q = [](std::vector<int> &w) { w.clear(); }; int &r = v[0]; f(v); r = 1; } // expected-error {{'r' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
void i(std::vector<int> &v) { std::function<void(std::vector<int> &)> f = [](std::vector<int> &w) { w[0] = 1; }; auto k = [&] { f = [](std::vector<int> &w) { w.clear(); }; }; k(); int &r = v[0]; f(v); r = 1; } // expected-error {{'r' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}}
void j(Node &n) { std::function<void(Node &, std::string_view)> f = [&](Node &m, std::string_view p) { m.name += p; for (Node &k : m.kids) f(k, m.name); }; f(n, ""); }
void k(Node &n) { std::function<void(Node &, std::string_view)> f = [&](Node &m, std::string_view p) { m.name += p; for (Node &k : m.kids) f(m, k.name); }; f(n, ""); } // expected-error {{the loop over 'm.kids' continues after the call to the lambda, which may change what 'm' owns [weavec-safe:stale-borrow]}} // expected-error {{'k.name' points into 'm', which the lambda may change [weavec-safe:call-alias]}}
void l(Node &n) { std::function<void(Node &, Node *)> f = [&](Node &m, Node *up) { m.up = up; for (auto &k : m.own) f(*k, &m); }; f(n, nullptr); } // expected-error {{the address of 'up' is kept by 'm.up', and 'l' only borrows it [weavec-safe:escape]}} // expected-error {{the loop over 'm.own' continues after the call to the lambda, which may change what 'm' owns [weavec-safe:stale-borrow]}} // expected-error {{the lambda may change 'm.own' through '*k', which is passed with '&m' [weavec-safe:call-alias]}}
void m(Node &n) { std::function<void(Node &)> f = [&](Node &m) { for (auto &k : m.kids) { f(k); if (k.kids.empty()) m.kids.clear(); } }; f(n); } // expected-error {{the loop over 'm.kids' continues after 'clear' may have changed 'm.kids' [weavec-safe:stale-borrow]}}
void o(Node &n) { std::function<int(const Node &)> f = [&](const Node &m) { int t = 1; for (const auto &k : m.kids) t += f(k); return t; }; for (Node &k : n.kids) k.n = f(k); }
void p(Node &n) { std::function<void(Node &)> f = [&](Node &m) { n.kids.clear(); }; for (Node &k : n.kids) f(k); } // expected-error {{the loop over 'n.kids' continues after the call of 'f', which changes 'n.kids' [weavec-safe:stale-borrow]}} // expected-error {{'f' may change 'n.kids', which is passed with it [weavec-safe:call-alias]}}
void q(Node &n) { std::map<std::string, int> memo; std::function<int(const std::string &)> f = [&](const std::string &s) -> int { if (auto it = memo.find(s); it != memo.end()) return it->second; int t = s.empty() ? 0 : f(s.substr(1)); memo[s] = t; return t; }; f(n.name); }
void s(std::vector<int> &v) { std::map<int, int> memo; std::function<int(int)> f = [&](int x) -> int { int &t = memo[x]; if (x > 0 && !t) t = f(x - 1) + 1; return t; }; f(v[0]); }
void t(std::vector<int> &v) { std::vector<int> memo(9); std::function<int(int)> f = [&](int x) -> int { if ((int)memo.size() <= x) memo.resize(x + 1); int &t = memo[x]; if (x > 0 && !t) t = f(x - 1) + 1; return t; }; f(v[0]); } // expected-error {{'t' was taken from 'memo' before the call of 'f', which changes 'memo' [weavec-safe:stale-borrow]}}
void u(std::string &s) { std::function<std::string_view(std::string_view)> f = [](std::string_view x) { return x.substr(1); }; auto w = f(s); s.clear(); (void)w.size(); } // expected-error {{'w' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void w(std::string &s) { std::function<std::string_view(std::string_view)> f = [&s](std::string_view) -> std::string_view { return s; }; auto w = f("a"); s.clear(); (void)w.size(); } // expected-error {{'w' points into 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void x(Node &n) { std::function<void(Node &, const std::string &)> f = [](Node &m, const std::string &s) { m.kids.clear(); m.name = s; }; f(n, n.kids[0].name); } // expected-error {{'n.kids[0].name' points into 'n', which the lambda may change [weavec-safe:call-alias]}}
void y(Node &n) { auto f = [](Node &m, const std::string &s) { m.kids.clear(); m.name = s; }; f(n, n.kids[0].name); } // expected-error {{'n.kids[0].name' points into 'n', which the lambda may change [weavec-safe:call-alias]}}
void z(Node &n) { auto f = [](Node &m, const std::string &s) { m.name = s; m.kids.clear(); }; f(n, n.kids[0].name); } // expected-error {{'n.kids[0].name' points into 'n', which the lambda may change [weavec-safe:call-alias]}}
void aa(Node &n) { auto f = [&](Node &m, const std::string &s) { n.kids.clear(); m.name = s; }; f(n, n.kids[0].name); } // expected-error {{'f' may change 'n', which is passed with it [weavec-safe:call-alias]}}
void bb(Node &n) { auto f = [&n](const std::string &s) { n.kids.clear(); n.name = s; }; f(n.kids[0].name); } // expected-error {{'f' may change 'n.kids', which is passed with it [weavec-safe:call-alias]}}
void cc(Node &n) { auto f = [&n](const std::string &s) { n.name = s; n.kids.clear(); }; f(n.kids[0].name); } // expected-error {{'f' may change 'n.kids', which is passed with it [weavec-safe:call-alias]}}
} // namespace w92
