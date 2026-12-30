// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 214: a function whose body changes only what the objects
// own that it is given reaches nothing through the pointers in them: a walk
// over nodes that know their parent.
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>
#include <weavec.h>
namespace w93a {
struct WEAVEC_ALIASED Node { std::string name; std::vector<Node> kids; std::vector<std::unique_ptr<Node>> own; Node *up = nullptr; int n = 0; };
void z(Node &m, const std::string &s) { m.name = s; m.kids.clear(); }
void z1(Node &n) { z(n, n.kids[0].name); } // expected-error {{'n.kids[0].name' points into 'n', which 'z' may change [weavec-safe:call-alias]}}
void l(Node &m, Node *up) { m.up = up; for (auto &k : m.own) l(*k, &m); }
void j(Node &m, std::string_view p) { m.name += p; for (Node &k : m.kids) j(k, m.name); }
void j1(Node &m, std::string_view p) { m.name += p; for (auto &k : m.own) j1(*k, m.name); }
void j2(Node &m, const std::string &p) { m.name += p; for (Node &k : m.kids) j2(k, m.name); }
void f1(Node &n) { std::function<void(Node &, const std::string &)> f = [&](Node &m, const std::string &p) { m.name += p; for (Node &k : m.kids) f(k, m.name); }; f(n, ""); }
void f2(Node &n) { std::function<void(Node &, const std::string &)> f = [&](Node &m, const std::string &p) { m.name += p; for (auto &k : m.own) f(*k, m.name); }; f(n, ""); }
void f3(Node &n) { std::function<void(Node &, std::string_view)> f = [&](Node &m, std::string_view p) { m.name += p; for (auto &k : m.own) f(*k, m.name); }; f(n, ""); }
} // namespace w93a
namespace w94 {
struct Node { std::string name; std::vector<Node> kids; std::vector<std::unique_ptr<Node>> own; Node *up = nullptr; int n = 0; };
void a(Node &m, const std::string &p) { m.name += p; for (Node &k : m.kids) a(k, "x"); }
void b(Node &m) { m.name += "p"; for (Node &k : m.kids) b(k); }
void c(Node &m, const std::string &p) { for (Node &k : m.kids) { k.name = p; c(k, m.name); } }
void d(Node &m, int p) { m.n += p; for (Node &k : m.kids) d(k, m.n); }
void e(Node &m, const int &p) { m.n += p; for (Node &k : m.kids) e(k, m.n); }
void f(Node &m, const std::string &p) { m.name += p; std::string s = m.name; for (Node &k : m.kids) f(k, s); }
void g(Node &m, const std::string &p); 
void h(Node &m) { for (Node &k : m.kids) g(k, m.name); } // expected-error {{the loop over 'm.kids' continues after the call to 'g', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void i(Node &m, std::string &p) { m.name += p; for (Node &k : m.kids) i(k, m.name); }
void j(Node &m, const Node &p) { m.name += p.name; for (Node &k : m.kids) j(k, m); } // expected-error {{'k', which 'j' may change, is a part of 'm' [weavec-safe:call-alias]}}
} // namespace w94
namespace w95 {
struct Node { std::string name; std::vector<Node> kids; int n = 0; };
void a(Node &m, const std::string &p) { m.name += p; for (Node &k : m.kids) a(k, "x"); }
void b(Node &m) { m.name += "p"; for (Node &k : m.kids) b(k); }
void c(Node &m, const std::string &p) { for (Node &k : m.kids) { k.name = p; c(k, m.name); } }
void d(Node &m, int p) { m.n += p; for (Node &k : m.kids) d(k, m.n); }
void e(Node &m, const int &p) { m.n += p; for (Node &k : m.kids) e(k, m.n); }
void f(Node &m, const std::string &p) { m.name += p; std::string s = m.name; for (Node &k : m.kids) f(k, s); }
void g(Node &m, const std::string &p); 
void h(Node &m) { for (Node &k : m.kids) g(k, m.name); }
void i(Node &m, std::string &p) { m.name += p; for (Node &k : m.kids) i(k, m.name); }
void j(Node &m, const Node &p) { m.name += p.name; for (Node &k : m.kids) j(k, m); }
} // namespace w95
namespace w96 {
struct Node { std::string name; std::vector<Node> kids; Node *up = nullptr; int n = 0; };
void a(Node &m, const std::string &p) { m.name += p; for (Node &k : m.kids) a(k, "x"); }
void b(Node &m) { m.name += "p"; for (Node &k : m.kids) b(k); }
void c(Node &m, const std::string &p) { for (Node &k : m.kids) { k.name = p; c(k, m.name); } }
void d(Node &m, int p) { m.n += p; for (Node &k : m.kids) d(k, m.n); }
void e(Node &m, const int &p) { m.n += p; for (Node &k : m.kids) e(k, m.n); }
void f(Node &m, const std::string &p) { m.name += p; std::string s = m.name; for (Node &k : m.kids) f(k, s); }
void g(Node &m, const std::string &p); 
void h(Node &m) { for (Node &k : m.kids) g(k, m.name); } // expected-error {{the loop over 'm.kids' continues after the call to 'g', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void i(Node &m, std::string &p) { m.name += p; for (Node &k : m.kids) i(k, m.name); }
void j(Node &m, const Node &p) { m.name += p.name; for (Node &k : m.kids) j(k, m); } // expected-error {{'k', which 'j' may change, is a part of 'm' [weavec-safe:call-alias]}}
} // namespace w96
namespace w96a {
struct WEAVEC_ALIASED Node { std::string name; std::vector<Node> kids; Node *up = nullptr; int n = 0; };
void a(Node &m, const std::string &p) { m.name += p; for (Node &k : m.kids) a(k, "x"); }
void b(Node &m) { m.name += "p"; for (Node &k : m.kids) b(k); }
void c(Node &m, const std::string &p) { for (Node &k : m.kids) { k.name = p; c(k, m.name); } }
void d(Node &m, int p) { m.n += p; for (Node &k : m.kids) d(k, m.n); }
void e(Node &m, const int &p) { m.n += p; for (Node &k : m.kids) e(k, m.n); }
void f(Node &m, const std::string &p) { m.name += p; std::string s = m.name; for (Node &k : m.kids) f(k, s); }
void g(Node &m, const std::string &p); 
void h(Node &m) { for (Node &k : m.kids) g(k, m.name); }
void i(Node &m, std::string &p) { m.name += p; for (Node &k : m.kids) i(k, m.name); }
void j(Node &m, const Node &p) { m.name += p.name; for (Node &k : m.kids) j(k, m); }
} // namespace w96a
namespace w97 {
struct Node { std::string name; std::vector<Node> kids; Node *up = nullptr; int n = 0; };
struct Ctx { std::vector<int> &out; std::vector<int> *p; int n; };
struct Own { std::vector<int> v; std::vector<int> *p; };
void a(Node &m) { int &r = m.kids[0].n; m.up->kids.clear(); r = 1; } // 1 // expected-error {{'m.up->kids' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
void up(Node &k) { k.up->kids.clear(); } // expected-error {{'k.up->kids' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
void up2(Node *k) { k->up->kids.clear(); } // expected-error {{'k->up->kids' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
void up3(Node &k) { Node *q = k.up; q->kids.clear(); } // expected-error {{'q->kids' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
void up4(Node &k) { for (Node *q = &k; q; q = q->up) q->kids.clear(); } // expected-error {{'q->kids' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
void up5(Node &k) { up(k); }
void up6(Node &k) { Node &q = *k.up; up2(&q); } // expected-error {{'&q' is reached through a pointer kept in memory, and 'up2' may change what it owns [weavec-safe:owner-path]}}
void up7(Node &k) { auto f = [&] { k.up->kids.clear(); }; f(); } // expected-error {{'k.up->kids' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
void up8(Node &k) { std::swap(k, *k.up); } // expected-error {{'*k.up' is reached through a pointer kept in memory, and 'swap' may change what it owns [weavec-safe:owner-path]}}
void up9(Node &k) { *k.up = Node(); } // expected-error {{'*k.up' is reached through a pointer kept in memory, and 'operator=' may change what it owns [weavec-safe:owner-path]}}
void b1(Node &m) { for (Node &k : m.kids) up(k); } // expected-error {{the loop over 'm.kids' continues after the call to 'up', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void b2(Node &m) { for (Node &k : m.kids) up2(&k); } // expected-error {{the loop over 'm.kids' continues after the call to 'up2', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void b3(Node &m) { for (Node &k : m.kids) up3(k); } // expected-error {{the loop over 'm.kids' continues after the call to 'up3', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void b4(Node &m) { for (Node &k : m.kids) up4(k); } // expected-error {{the loop over 'm.kids' continues after the call to 'up4', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void b5(Node &m) { for (Node &k : m.kids) up5(k); } // expected-error {{the loop over 'm.kids' continues after the call to 'up5', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void b6(Node &m) { for (Node &k : m.kids) up6(k); } // expected-error {{the loop over 'm.kids' continues after the call to 'up6', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void b7(Node &m) { for (Node &k : m.kids) up7(k); } // expected-error {{the loop over 'm.kids' continues after the call to 'up7', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void b8(Node &m) { for (Node &k : m.kids) up8(k); } // expected-error {{the loop over 'm.kids' continues after the call to 'up8', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void b9(Node &m) { for (Node &k : m.kids) up9(k); } // expected-error {{the loop over 'm.kids' continues after the call to 'up9', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void c1(Ctx &c) { c.out.clear(); }
void c2(Ctx &c) { c.p->clear(); }
void c3(Ctx c) { c.out.clear(); }
void c4(Ctx c) { c.p->clear(); }
void c5(Own &c) { c.v.clear(); }
void c6(Own &c) { c.p->clear(); }
void d1(std::vector<int> &v) { Ctx c{v, nullptr, 0}; int &r = v[0]; c1(c); r = 1; } // expected-error {{'r' points into 'v', which the call to 'c1' may reach through 'c' [weavec-safe:stale-borrow]}}
void d2(std::vector<int> &v, std::vector<int> &w) { Ctx c{w, &v, 0}; int &r = v[0]; c2(c); r = 1; } // expected-error {{'r' points into 'v', which the call to 'c2' may reach through 'c' [weavec-safe:stale-borrow]}}
void d3(std::vector<int> &v) { Ctx c{v, nullptr, 0}; int &r = v[0]; c3(c); r = 1; } // expected-error {{'r' points into 'v', which the call to 'c3' may reach through 'c' [weavec-safe:stale-borrow]}}
void d4(std::vector<int> &v, std::vector<int> &w) { Ctx c{w, &v, 0}; int &r = v[0]; c4(c); r = 1; } // expected-error {{'r' points into 'v', which the call to 'c4' may reach through 'c' [weavec-safe:stale-borrow]}}
void d5(std::vector<int> &v) { Own c{{}, &v}; int &r = v[0]; c5(c); r = 1; }
void d6(std::vector<int> &v) { Own c{{}, &v}; int &r = v[0]; c6(c); r = 1; } // expected-error {{'r' points into 'v', which the call to 'c6' may reach through 'c' [weavec-safe:stale-borrow]}}
struct P { std::vector<std::span<Node>> rows; };
struct P2 { std::map<int, std::vector<Node *>> rows; };
struct P3 { std::vector<Ctx> rows; };
struct P4 { Ctx in; };
void e1(std::span<Node> s) { s[0].kids.clear(); }
void e2(std::span<Node> &s) { s[0].kids.clear(); }
void e3(std::vector<std::span<Node>> &s) { s[0][0].kids.clear(); }
void e4(P &s) { s.rows[0][0].kids.clear(); }
void e5(P &s) { for (auto &r : s.rows) for (Node &n : r) n.kids.clear(); } // expected-error {{the loop over 's.rows' continues after 'clear' may have changed 's.rows' [weavec-safe:stale-borrow]}}
void e6(P3 &s) { s.rows[0].out.clear(); }
void e7(P3 &s) { for (Ctx &c : s.rows) c.out.clear(); }
void e8(P4 &s) { s.in.out.clear(); }
void e9(P3 &s) { Ctx &c = s.rows[0]; c.out.clear(); }
void g1(std::vector<Node> &v) { std::span<Node> s(v); Node &r = v[0].kids[0]; e1(s); r.n = 1; } // expected-error {{'r' points into 'v', which the call to 'e1' may reach through 's' [weavec-safe:stale-borrow]}}
void g2(std::vector<Node> &v) { std::span<Node> s(v); Node &r = v[0].kids[0]; e2(s); r.n = 1; } // expected-error {{'r' points into 'v', which the call to 'e2' may reach through 's' [weavec-safe:stale-borrow]}}
void g3(std::vector<Node> &v) { std::vector<std::span<Node>> s{v}; Node &r = v[0].kids[0]; e3(s); r.n = 1; } // expected-error {{'r' points into 'v', which the call to 'e3' may reach through 's' [weavec-safe:stale-borrow]}}
void g4(std::vector<Node> &v) { P s{{v}}; Node &r = v[0].kids[0]; e4(s); r.n = 1; } // expected-error {{'r' points into 'v', which the call to 'e4' may reach through 's' [weavec-safe:stale-borrow]}}
void g5(std::vector<Node> &v) { P s{{v}}; Node &r = v[0].kids[0]; e5(s); r.n = 1; } // expected-error {{'r' points into 'v', which the call to 'e5' may reach through 's' [weavec-safe:stale-borrow]}}
void g6(std::vector<int> &v) { P3 s; s.rows.push_back({v, nullptr, 0}); int &r = v[0]; e6(s); r = 1; } // expected-error {{'r' points into 'v', which the call to 'e6' may reach through 's' [weavec-safe:stale-borrow]}}
void g7(std::vector<int> &v) { P3 s; s.rows.push_back({v, nullptr, 0}); int &r = v[0]; e7(s); r = 1; } // expected-error {{'r' points into 'v', which the call to 'e7' may reach through 's' [weavec-safe:stale-borrow]}}
void g8(std::vector<int> &v) { P4 s{{v, nullptr, 0}}; int &r = v[0]; e8(s); r = 1; } // expected-error {{'r' points into 'v', which the call to 'e8' may reach through 's' [weavec-safe:stale-borrow]}}
void g9(std::vector<int> &v) { P3 s; s.rows.push_back({v, nullptr, 0}); int &r = v[0]; e9(s); r = 1; } // expected-error {{'r' points into 'v', which the call to 'e9' may reach through 's' [weavec-safe:stale-borrow]}}
} // namespace w97
namespace w99 {
struct Node { std::string name; std::vector<Node> kids; std::vector<std::unique_ptr<Node>> own; Node *up = nullptr; int n = 0;
  void a() { name += "x"; for (Node &k : kids) k.a(); }
  void b() { name += "x"; for (auto &k : own) k->b(); }
  void c(int d) { n = d; for (auto &k : own) { k->up = this; k->c(d + 1); } } // expected-error {{'this' is kept by 'k->up', and 'c' only borrows it [weavec-safe:escape]}}
  void d() { for (size_t i = 0; i < own.size(); ++i) own[i]->d(); name.clear(); }
  void e(const std::string &p) { name = p + name; for (auto &k : own) k->e(name); }
  void f(std::vector<std::string> &out) { out.push_back(name); for (auto &k : own) k->f(out); }
  void g() { for (auto &k : own) { k->g(); kids.clear(); } }
  void h() { for (auto &k : own) { k->h(); own.clear(); } } // expected-error {{the loop over 'this->own' continues after 'clear' may have changed 'own' [weavec-safe:stale-borrow]}}
  void i() { for (auto &k : own) if (k->up) k->up->j(); }
  void j() { n++; }
};
} // namespace w99
namespace w100 {
struct WEAVEC_ALIASED Node { std::string name; std::vector<std::unique_ptr<Node>> own; Node *up = nullptr; int n = 0; };
void f2(Node &n) { std::function<void(Node &, const std::string &)> f = [&](Node &m, const std::string &p) { m.name += p; for (auto &k : m.own) f(*k, m.name); }; f(n, ""); }
void f3(Node &n) { std::function<void(Node &)> f = [&](Node &m) { m.name += "p"; for (auto &k : m.own) f(*k); }; f(n); }
void f4(Node &n) { std::function<void(Node &)> f = [](Node &m) { m.name += "p"; }; f(n); }
void f5(Node &n) { int i = 0; std::function<void(Node &)> f = [&](Node &m) { m.name += "p"; ++i; }; f(n); }
void f6(Node &n) { int i = 0; auto f = [&](Node &m) { m.name += "p"; ++i; }; f(n); }
void f7(Node &n) { auto f = [](Node &m, const std::string &p) { m.name += p; }; f(n, "x"); }
void f8(Node &n) { std::function<void(Node &, const std::string &)> f = [](Node &m, const std::string &p) { m.name += p; }; f(n, "x"); }
} // namespace w100
namespace w104 {
struct N; struct C { N &r; };
struct N { std::vector<int> v; std::vector<N> kids; int n = 0; N *peer; N &ref; std::reference_wrapper<N> rw; std::vector<N *> list; std::vector<std::reference_wrapper<N>> rws; std::shared_ptr<N> sh; std::span<N> sp; std::optional<std::reference_wrapper<N>> opt; std::vector<C> cs; std::function<void()> fn; std::map<int, N *> mp; std::map<int, C> ms; std::tuple<int, N &> tu; std::unique_ptr<N> up;
 void grow() { v.push_back(1); } N &self() { return *this; } };
void Fa(N &k) { k.peer->v.clear(); } // expected-error {{'k.peer->v' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
void a_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fa(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fa', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fb(N &k) { k.ref.v.clear(); }
void b_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fb(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fb', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fc(N &k) { k.rw.get().v.clear(); }
void c_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fc(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fc', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fd(N &k) { k.list[0]->v.clear(); } // expected-error {{'k.list[0]->v' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
void d_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fd(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fd', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fe(N &k) { (*k.list[0]).v.clear(); } // expected-error {{'(*k.list[0]).v' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
void e_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fe(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fe', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Ff(N &k) { for (N *p : k.list) p->v.clear(); } // expected-error {{'p->v' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
void f_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Ff(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Ff', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fg(N &k) { for (auto &p : k.rws) p.get().v.clear(); } // expected-error {{the loop over 'k.rws' continues after 'clear' may have changed 'k.rws' [weavec-safe:stale-borrow]}}
void g_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fg(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fg', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fh(N &k) { k.sh->v.clear(); } // expected-error {{'k.sh->v' is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
void h_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fh(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fh', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fi(N &k) { k.sp[0].v.clear(); }
void i_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fi(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fi', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fj(N &k) { for (N &p : k.sp) p.v.clear(); }
void j_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fj(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fj', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fl(N &k) { for (N &p : k.sp) p.grow(); }
void l_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fl(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fl', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fm(N &k) { k.opt->get().v.clear(); }
void m_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fm(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fm', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fn(N &k) { for (N *p : k.list) { N &q = *p; q.grow(); } } // expected-error {{'q' is reached through a pointer kept in memory, and 'grow' may change what it owns [weavec-safe:owner-path]}}
void n_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fn(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fn', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fo(N &k) { N &q = k.ref; q.grow(); }
void o_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fo(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fo', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fp(N &k) { k.ref.grow(); }
void p_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fp(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fp', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fq(N &k) { k.rw.get().grow(); }
void q_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fq(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fq', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fr(N &k) { k.sp.front().grow(); }
void r_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fr(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fr', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fs(N &k) { N &q = k.n ? k.ref : k; q.grow(); }
void s_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fs(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fs', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Ft(N &k) { for (auto &c : k.cs) c.r.grow(); } // expected-error {{the loop over 'k.cs' continues after 'grow' may have changed 'k.r' [weavec-safe:stale-borrow]}}
void t_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Ft(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Ft', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fu(N &k) { k.cs[0].r.grow(); }
void u_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fu(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fu', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fv2(N &k) { C &c = k.cs[0]; c.r.grow(); }
void v2_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fv2(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fv2', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fw(N &k) { for (C &c : k.cs) { N &q = c.r; q.grow(); } } // expected-error {{the loop over 'k.cs' continues after 'grow' may have changed 'k.r' [weavec-safe:stale-borrow]}}
void w_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fw(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fw', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fx(N &k) { k.fn(); }
void x_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fx(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fx', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fy(N &k) { k.mp.begin()->second->grow(); } // expected-error {{'k.mp.begin()->second' is reached through a pointer kept in memory, and 'grow' may change what it owns [weavec-safe:owner-path]}}
void y_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fy(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fy', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fz(N &k) { for (auto &[i, p] : k.ms) p.r.grow(); } // expected-error {{the loop over 'k.ms' continues after 'grow' may have changed 'k.r' [weavec-safe:stale-borrow]}}
void z_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fz(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fz', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Faa(N &k) { std::get<1>(k.tu).grow(); }
void aa_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Faa(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Faa', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fbb(N &k) { k.up->peer->grow(); } // expected-error {{'k.up->peer' is reached through a pointer kept in memory, and 'grow' may change what it owns [weavec-safe:owner-path]}}
void bb_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fbb(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fbb', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fcc(N &k) { auto &q = *k.up; q.ref.grow(); }
void cc_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fcc(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fcc', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fdd(N &k) { k.self().ref.grow(); }
void dd_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fdd(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fdd', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
void Fee(N &k) { for (N &j : k.kids) j.ref.grow(); } // expected-error {{the loop over 'k.kids' continues after 'grow' may have changed 'k.ref' [weavec-safe:stale-borrow]}}
void ee_b(N &m) { int &r = m.v[0]; for (N &k : m.kids) Fee(k); r = 1; } // expected-error {{the loop over 'm.kids' continues after the call to 'Fee', which may reach 'm.kids' [weavec-safe:stale-borrow]}}
} // namespace w104
