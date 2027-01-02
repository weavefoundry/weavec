// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 159: nothing changes a variable that is declared `const`,
// of a type that is `const` with all it owns, whoever refers to it. One that
// owns through a pointer, or has `mutable` members, may change.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
struct R { std::vector<int> v; mutable std::vector<int> m; std::unique_ptr<std::vector<int>> p; std::string s; };
struct Obj { ~Obj(); Obj(const std::vector<int> &v, int); std::function<void()> f; };
void any(const R &r); void any2(const std::vector<std::unique_ptr<std::vector<int>>> &r);
int a() { const R r{}; const int &x = r.v[0]; any(r); return x; } // expected-error {{'x' was taken from 'r' before the call to 'any', which may change what 'r' owns [weavec-safe:stale-borrow]}}
int b() { const R r{}; const int &x = r.m[0]; any(r); return x; } // expected-error {{'x' was taken from 'r' before the call to 'any', which may change what 'r' owns [weavec-safe:stale-borrow]}}
int c() { const R r{}; const int &x = (*r.p)[0]; any(r); return x; } // expected-error {{'x' was taken from 'r' before the call to 'any', which may change what 'r' owns [weavec-safe:stale-borrow]}}
int d() { const std::vector<std::unique_ptr<std::vector<int>>> r; const int &x = (*r[0])[0]; r[0]->push_back(1); return x; } // expected-error {{'r[0]' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
int e() { const std::vector<std::unique_ptr<std::vector<int>>> r; const int &x = (*r[0])[0]; r[0]->clear(); return x; } // expected-error {{'r[0]' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
int f() { const std::vector<int> v{1, 2}; std::vector<std::unique_ptr<Obj>> o; int s = 0; for (int i : v) { o.push_back(std::make_unique<Obj>(v, i)); s += i; } return s; }
const int &g() { const std::vector<int> v{1, 2}; return v[0]; } // expected-error {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
int h() { const int *p; { const std::vector<int> v{1, 2}; p = &v[0]; } return *p; } // expected-error {{'p' points into 'v', whose lifetime has ended [weavec-safe:stale-borrow]}}
int i(const std::vector<int> v) { std::vector<std::unique_ptr<Obj>> o; int s = 0; for (int i : v) { o.push_back(std::make_unique<Obj>(v, i)); s += i; } return s; }
int j(const std::vector<int> &v, std::vector<int> &w) { int s = 0; for (int i : v) { w.push_back(i); s += i; } return s; }
int k() { std::vector<int> u{1}; const std::vector<int> &v = u; int s = 0; for (int i : v) { u.push_back(i); s += i; } return s; } // expected-error {{the loop over 'v' continues after 'push_back' may have changed 'u' [weavec-safe:stale-borrow]}}
int l() { std::vector<int> u{1}; const auto f = [&] { u.push_back(1); }; int s = 0; for (int i : u) { f(); s += i; } return s; } // expected-error {{the loop over 'u' continues after the call of 'f', which changes 'u' [weavec-safe:stale-borrow]}}
int m() { std::vector<int> u{1}; const std::function<void()> f = [&] { u.push_back(1); }; int s = 0; for (int i : u) { f(); s += i; } return s; } // expected-error {{the loop over 'u' continues after the call of 'f', which changes 'u' [weavec-safe:stale-borrow]}}
int n() { std::vector<int> u{1}; const auto f = [u]() mutable { u.push_back(1); return &u[0]; }; return 0; }
struct V { std::vector<int> &r; void add() const { r.push_back(1); } };
int o() { std::vector<int> u{1}; const V v{u}; const int &x = u[0]; v.add(); return x; } // expected-error {{'x' points into 'u', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
int p() { std::vector<int> u{1}; const V v{u}; const int &x = v.r[0]; v.add(); return x; } // expected-error {{'x' points into 'u', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
struct Router { std::vector<std::shared_ptr<int>> boxes; };
struct Configuration { std::vector<int> voters; };
class Server { public: ~Server(); Server(int id, Configuration configuration); std::function<void()> on_stop_; };
std::size_t start_all() {
  const Configuration configuration{{1, 2, 3}};
  const auto start = [&](int id) { return std::make_unique<Server>(id, configuration); };
  std::vector<std::unique_ptr<Server>> servers;
  for (const int id : configuration.voters) servers.push_back(start(id));
  return servers.size();
}
