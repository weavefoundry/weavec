// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 212: a member of an element that an iterator, a lookup or
// a structured binding gives is apart from the others of its class, whichever
// element it is of.
#include <functional>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>
namespace w84 {
struct Cell { std::string s; std::set<int> deps; std::vector<int> uses; std::vector<int> more; };
struct S {
  std::unordered_map<int, Cell> cells_; std::map<int, Cell> m_; std::vector<Cell> v_;
  void a(int p) { Cell &c = cells_[p]; for (int u : c.uses) if (auto it = cells_.find(u); it != cells_.end()) it->second.deps.erase(p); }
  void b(int p) { Cell &c = cells_[p]; for (int u : c.uses) cells_[u].deps.insert(p); }
  void c(int p) { Cell &c = cells_[p]; for (int u : c.uses) cells_[u].more.push_back(p); }
  void d(int p) { Cell &c = cells_[p]; for (int u : c.uses) cells_[u].uses.push_back(p); } // expected-error {{the loop over 'c.uses' continues after 'push_back' may have changed 'cells_' [weavec-safe:stale-borrow]}}
  void e(int p) { Cell &c = cells_[p]; for (int u : c.uses) if (auto it = cells_.find(u); it != cells_.end()) it->second.uses.push_back(p); } // expected-error {{the loop over 'c.uses' continues after 'push_back' may have changed 'cells_' [weavec-safe:stale-borrow]}}
  void f(int p) { Cell &c = cells_.at(p); for (int u : c.uses) cells_.at(u).deps.erase(p); }
  void g(int p) { for (int u : cells_[p].uses) cells_[u].deps.erase(p); }
  void h(int p) { for (int u : v_[p].uses) v_[u].deps.erase(p); }
  void i(int p) { Cell &c = v_[p]; for (int u : c.uses) v_[u].deps.erase(p); }
  void j(int p) { for (int u : cells_[p].uses) { auto it = cells_.find(u); it->second.deps.erase(p); } } // expected-error {{'it' may be 'cells_.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}}
  void k(int p) { for (int u : cells_[p].uses) for (auto &[q, c] : cells_) c.deps.erase(u); }
  void l(int p) { for (int u : cells_[p].uses) for (auto &[q, c] : cells_) c.uses.push_back(u); } // expected-error {{the loop over 'this->cells_[p].uses' continues after 'push_back' may have changed 'cells_' [weavec-safe:stale-borrow]}}
  void m(int p) { for (int u : cells_[p].uses) cells_.erase(u); } // expected-error {{the loop over 'this->cells_[p].uses' continues after 'erase' may have changed 'cells_' [weavec-safe:stale-borrow]}}
  void n(int p) { for (int u : cells_[p].uses) { auto &c = cells_[u]; c = Cell{}; } } // expected-error {{the loop over 'this->cells_[p].uses' continues after 'operator=' may have changed 'cells_' [weavec-safe:stale-borrow]}}
  void o(int p) { for (int u : m_[p].uses) if (auto it = m_.find(u); it != m_.end()) { Cell &c = it->second; c.deps.clear(); } }
  void q(int p) { std::function<void(int)> visit = [&](int x) { for (int d : cells_[x].deps) visit(d); }; visit(p); }
  void r(int p) { auto visit = [&](auto &self, int x) -> void { for (int d : cells_[x].deps) self(self, d); }; visit(visit, p); }
  void s(int x) { for (int d : cells_[x].deps) s(d); }
  void t(int x) { for (int d : cells_[x].deps) { cells_[x].deps.erase(d); t(d); } } // expected-error {{the loop over 'this->cells_[x].deps' continues after 'erase' may have changed 'cells_' [weavec-safe:stale-borrow]}}
  void u(int p) { std::function<void(int)> visit = [&](int x) { for (int d : v_[x].deps) visit(d); v_.push_back({}); }; visit(p); } // expected-error {{the loop over 'this->v_[x].deps' continues after the call of 'visit', which changes 'v_' [weavec-safe:stale-borrow]}}
  void w(int p) { std::function<void(int)> visit = [&](int x) { for (int d : cells_[x].deps) visit(d); cells_.erase(x); }; visit(p); } // expected-error {{the loop over 'this->cells_[x].deps' continues after the call of 'visit', which changes 'cells_' [weavec-safe:stale-borrow]}}
  void x(int p) { std::function<void(int)> visit = [&](int x) { for (auto &[k, c] : cells_) visit(k); cells_[x]; }; visit(p); } // expected-error {{the loop over 'this->cells_' continues after the call of 'visit', which changes 'cells_' [weavec-safe:stale-borrow]}}
  void y(int p) { auto touch = [&](int x) { cells_[x]; }; for (int d : cells_[p].deps) touch(d); }
  void z(int p) { auto touch = [&](int x) { cells_[x]; }; for (auto &[k, c] : cells_) touch(k); } // expected-error {{the loop over 'this->cells_' continues after the call of 'touch', which changes 'cells_' [weavec-safe:stale-borrow]}}
};
} // namespace w84
namespace w85 {
struct Cell { std::string s; std::set<int> deps; std::vector<int> uses; std::vector<int> more; };
struct S {
  std::unordered_map<int, Cell> cells_; std::map<int, Cell> m_; std::vector<Cell> v_;
  void a(int p) { for (int u : cells_[p].uses) { auto it = cells_.find(u); it->second = Cell{}; } } // expected-error {{'it' may be 'cells_.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}} // expected-error {{the loop over 'this->cells_[p].uses' continues after 'operator=' may have changed 'cells_' [weavec-safe:stale-borrow]}}
  void b(int p) { for (int u : cells_[p].uses) for (auto &[k, c] : cells_) c = Cell{}; } // expected-error {{the loop over 'this->cells_[p].uses' continues after 'operator=' may have changed 'cells_' [weavec-safe:stale-borrow]}}
  void c(int p) { auto it = cells_.find(p); Cell &c = it->second; int &x = c.uses[0]; cells_[p].uses.clear(); x = 1; } // expected-error {{'it' may be 'cells_.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}} // expected-error {{'x' points into 'cells_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  void d(int p) { auto it = cells_.find(p); Cell &c = it->second; int &x = c.uses[0]; cells_[p] = Cell{}; x = 1; } // expected-error {{'it' may be 'cells_.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}} // expected-error {{'x' points into 'cells_', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void e(int p) { auto it = cells_.find(p); int &x = it->second.uses[0]; cells_[p].uses.clear(); x = 1; } // expected-error {{'it' may be 'cells_.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}} // expected-error {{'x' points into 'cells_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  void f(int p) { int &x = cells_[p].uses[0]; auto it = cells_.find(p); it->second.uses.clear(); x = 1; } // expected-error {{'it' may be 'cells_.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}} // expected-error {{'x' points into 'cells_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  void g(int p) { int &x = cells_[p].uses[0]; Cell &c = cells_.find(p)->second; c.uses.clear(); x = 1; } // expected-error {{'cells_.find(p)' may be 'cells_.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}} // expected-error {{'x' points into 'cells_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  void h(int p) { int &x = cells_[p].uses[0]; Cell &c = cells_.find(p)->second; c.deps.clear(); x = 1; } // expected-error {{'cells_.find(p)' may be 'cells_.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}}
  void i(int p) { int &x = cells_[p].uses[0]; Cell &c = cells_.find(p)->second; c = Cell{}; x = 1; } // expected-error {{'cells_.find(p)' may be 'cells_.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}} // expected-error {{'x' points into 'cells_', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void j(int p) { int &x = cells_[p].uses[0]; auto &e = *cells_.find(p); e.second.uses.clear(); x = 1; } // expected-error {{'cells_.find(p)' may be 'cells_.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}} // expected-error {{'x' points into 'cells_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  void k(int p) { int &x = cells_[p].uses[0]; auto &e = *cells_.find(p); e.second = Cell{}; x = 1; } // expected-error {{'cells_.find(p)' may be 'cells_.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}} // expected-error {{'x' points into 'cells_', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void l(int p) { int &x = cells_[p].uses[0]; auto &e = *cells_.find(p); std::swap(e.second, v_[0]); x = 1; } // expected-error {{'cells_.find(p)' may be 'cells_.end()', and is read through before it is compared with it [weavec-safe:iterator-end]}} // expected-error {{'x' was taken from 'cells_' before the call to 'swap', which may change what 'cells_' owns [weavec-safe:stale-borrow]}}
  void m(int p) { const std::string &x = cells_[p].s; for (auto &[k, c] : cells_) c.s.clear(); x.size(); }
  void n(int p) { const char &x = cells_[p].s[0]; for (auto &[k, c] : cells_) c.s.clear(); (void)(x + 1); } // expected-error {{'x' points into 'cells_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  void o(int p) { const char &x = cells_[p].s[0]; for (auto &[k, c] : cells_) c.uses.clear(); (void)(x + 1); }
};
} // namespace w85
