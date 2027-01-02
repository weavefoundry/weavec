// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// A callable that captured a reference or a pointer to an object of an aliased
// class refers to it as a local does, in a container with other callables too;
// what it captured of what the object owns is a borrow (RFC 0068, amendment
// 11).
#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
class WEAVEC_ALIASED Node {
public:
  virtual ~Node() = default;
  template <typename T> T &add() { auto m = std::make_unique<T>(); T &r = *m; kids.push_back(std::move(m)); return r; }
  int pos = 0; std::vector<int> v; std::string name; void clear() { kids.clear(); }
private:
  std::vector<std::unique_ptr<Node>> kids;
};
class Sprite : public Node { public: void image(std::string s) { img = std::move(s); } std::string img; };
struct T { std::vector<std::function<void()>> f; void go() { for (auto &e : f) e(); } };
void a() { Node s; Node &h = s.add<Node>(); Node &g = h.add<Node>(); T t; t.f.push_back([&g] { g.pos = 1; }); t.f.push_back([&h] { h.pos = 1; }); t.go(); t.go(); }
void b() { Node s; Node &h = s.add<Node>(); Sprite &g = h.add<Sprite>(); T t; t.f.push_back([&g] { g.pos = 1; }); t.f.push_back([&h] { h.pos = 1; }); t.go(); t.go(); }
void c() { Node s; Node &h = s.add<Node>(); Sprite &g = h.add<Sprite>(); T t; t.f.push_back([&g] { g.image("x"); }); t.f.push_back([&h] { h.pos = 1; }); t.go(); t.go(); }
void d() { Node s; Node &h = s.add<Node>(); Sprite &g = s.add<Sprite>(); T t; t.f.push_back([&g] { g.image("x"); }); t.f.push_back([&h] { h.pos = 1; }); t.go(); t.go(); }
void e() { Node s; Node &h = s.add<Node>(); Sprite &g = h.add<Sprite>(); auto x = [&g] { g.image("x"); }; auto y = [&h] { h.pos = 1; }; x(); y(); x(); }
void f() { Node s; Node &h = s.add<Node>(); Sprite &g = h.add<Sprite>(); auto x = [&g, &h] { g.image("x"); h.pos = 1; }; x(); x(); }
void g() { Node s; Node &h = s.add<Node>(); Sprite &g = h.add<Sprite>(); auto x = [&g, &h] { h.pos = 1; g.pos = 2; }; x(); x(); }
void a2() { T t; { Node s; Node &h = s.add<Node>(); Sprite &g = h.add<Sprite>(); t.f.push_back([&g] { g.pos = 1; }); t.f.push_back([&h] { h.pos = 1; }); } t.go(); } // expected-error {{'t' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
void c2() { Node s; Sprite &g = s.add<Sprite>(); int &n = g.v[0]; T t; t.f.push_back([&n] { n = 1; }); t.f.push_back([&g] { g.v.clear(); }); t.go(); t.go(); } // expected-error {{'t' was taken from 's.kids' before the call to 'go', which may call the lambda, which changes 's.kids' [weavec-safe:stale-borrow]}}
void d2() { Node s; Sprite &g = s.add<Sprite>(); T t; t.f.push_back([&g] { g.v.clear(); }); s.clear(); t.go(); t.go(); }
void e2() { Node s; Sprite &g = s.add<Sprite>(); T t; t.f.push_back([&s] { s.clear(); }); t.f.push_back([&g] { g.v.clear(); }); t.go(); t.go(); }
void f2() { Node s; Sprite &g = s.add<Sprite>(); T t; std::string_view n = g.name; t.f.push_back([n] { (void)n.size(); }); g.name = "x"; t.go(); } // expected-error {{'t' points into 's.kids', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
void g2() { Node s; Sprite &g = s.add<Sprite>(); T t; Sprite *p = &g; t.f.push_back([p] { p->pos = 1; }); s.clear(); t.go(); }
void h2() { T t; { Node s; Sprite *p = &s.add<Sprite>(); t.f.push_back([p] { p->pos = 1; }); } t.go(); } // expected-error {{'t' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
