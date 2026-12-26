// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 107: a struct of references. A function that is given one
// takes what its members refer to to be apart; the check is where it is made.

#include <functional>
#include <memory>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

namespace given {
using VV = std::vector<std::vector<int>>;
struct FS { virtual ~FS() = default; virtual bool remove(const std::string &p) = 0; virtual const std::vector<int> &all() const = 0; };
struct Ctx { VV &v; std::vector<int> &e; };
struct Ctx2 { const std::vector<int> &g; FS &files; std::string_view name; };
int ok1(Ctx &c) { c.v.clear(); return (int)c.e.size(); }
int ok2(Ctx c) { c.v.clear(); return (int)c.e.size(); }
int ok3(Ctx2 &c) { c.files.remove("a"); return (int)c.g.size() + (int)c.name.size(); }
int bad0(Ctx &c) { int &x = c.v[0][0]; c.v.clear(); return x; } // expected-error {{'x' points into 'c.v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
int bad1(Ctx &c) { const std::vector<int> &x = c.v[0]; c.v.clear(); return (int)x.size(); } // expected-error {{'x' points into 'c.v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
void g(Ctx c); void g2(Ctx2 c);
void bad2(VV &v) { g({v, v[0]}); } // expected-error {{'v[0]' points into 'v', which 'Ctx' may change through its member 'v' [weavec-safe:call-alias]}}
void bad3(VV &v) { Ctx c{v, v[0]}; g(c); } // expected-error {{'v[0]' points into 'v', which 'Ctx' may change through its member 'v' [weavec-safe:call-alias]}}
void bad4(FS &f) { g2({f.all(), f, "x"}); } // expected-error {{'f.all()' points into 'f', which 'Ctx2' may change through its member 'files' [weavec-safe:call-alias]}}
void bad5(FS &f) { g2({.g = f.all(), .files = f, .name = "x"}); } // expected-error {{'f.all()' points into 'f', which 'Ctx2' may change through its member 'files' [weavec-safe:call-alias]}}
class W { VV &v_; std::vector<int> &e_; public:
  W(VV &v) : v_(v), e_(v[0]) {} // expected-error {{'v[0]' points into 'v', which 'W' may change through its member 'v_' [weavec-safe:call-alias]}}
  int run() { v_.clear(); v_.shrink_to_fit(); return e_[1]; } };
class W5 { const VV &v_; const std::vector<int> &e_; public:
  W5(const VV &v) : v_(v), e_(v[0]) {}
  int run() { return e_[1]; } };
void ok6(VV &v, std::vector<int> &e) { g({v, e}); }
struct P { std::vector<int> &all; int *at; };
int bad7(P &p) { p.all.clear(); return *p.at; }
int ok8(P p) { p.all.clear(); return (int)p.all.size(); }
struct G { std::vector<int> names; std::vector<int> more; };
struct Ctx5 { const G &graph; G &out; };
struct Ctx6 { const std::vector<int> &names; G &out; };
struct Ctx7 { std::vector<int> &names; std::vector<int> &more; };
void all(Ctx5 c); void all(Ctx6 c); void all(Ctx7 c);
void bad9(G &g) { all(Ctx5{g, g}); } // expected-error {{'g' is what, or a part of what, 'Ctx5' may change through its member 'out' [weavec-safe:call-alias]}}
void bad10(G &g) { all(Ctx6{g.names, g}); } // expected-error {{'g.names' is what, or a part of what, 'Ctx6' may change through its member 'out' [weavec-safe:call-alias]}}
void ok11(G &g) { all(Ctx7{g.names, g.more}); }
void bad12(G &g) { all(Ctx7{g.names, g.names}); } // expected-error {{'g.names' is what, or a part of what, 'Ctx7' may change through its member 'names' [weavec-safe:call-alias]}}
void ok13(G &g, const G &k) { all(Ctx5{k, g}); }
} // namespace given

namespace lambdas {
struct G { std::vector<int> names; std::vector<int> more; };
struct Ctx { const G &graph; G &out; };
void all(Ctx &c);
void a(Ctx &c) { const auto f = [&](int i) { c.out.names.push_back(i); }; for (int n : c.graph.names) f(n); }
void b(Ctx &c) { const auto f = [&](int i) { c.out.names.push_back(i); }; for (int n : c.out.names) f(n); } // expected-error {{the loop over 'c.out.names' continues after the call of 'f', which changes 'c.out' [weavec-safe:stale-borrow]}}
void d(Ctx &c) { const auto f = [&](int) { all(c); }; for (int n : c.graph.names) f(n); }
void d2(Ctx &c) { const auto f = [&](int) { all(c); }; for (int n : c.out.names) f(n); } // expected-error {{the loop over 'c.out.names' continues after the call of 'f', which changes 'c' [weavec-safe:stale-borrow]}}
void e(Ctx &c) { const auto f = [&](int i) { c.out.names.push_back(i); }; const auto g = [&](int i) { f(i); }; for (int n : c.out.names) g(n); } // expected-error {{the loop over 'c.out.names' continues after the call of 'g', which changes 'c.out' [weavec-safe:stale-borrow]}}
void h(Ctx c) { const auto f = [&](int i) { c.out.names.push_back(i); };  for (int n : c.graph.names) f(n); }
struct Tree { std::vector<Tree> kids; int id = 0; };
struct Ctx3 { const Tree &tree; std::vector<int> &out; };
void walk(Ctx3 &c, const Tree &t) { c.out.push_back(t.id); for (const Tree &k : t.kids) walk(c, k); }
void walk2(Ctx3 &c) { for (const Tree &k : c.tree.kids) walk(c, k); }
void walk3(Ctx3 c) { for (const Tree &k : c.tree.kids) walk(c, k); }
void walk4(Ctx3 &c) { for (int &k : c.out) walk(c, c.tree.kids[k]); } // expected-error {{the loop over 'c.out' continues after the call to 'walk', which may reach 'c' [weavec-safe:stale-borrow]}}
void walk5(Tree &t, std::vector<int> &out) { Ctx3 c{t, out}; for (const Tree &k : t.kids) walk(c, k); walk2(c); }
void walk6(Tree &t, std::vector<int> &out) { Ctx3 c{t, out}; for (int k : out) walk(c, t.kids[k]); walk2(c); } // expected-error {{the loop over 'out' continues after the call to 'walk', which may reach 'out' [weavec-safe:stale-borrow]}}
} // namespace lambdas

namespace classes {
using VV = std::vector<std::vector<int>>;
class W { VV &v_; std::vector<int> &e_; public:
  W(VV &v) : v_(v), e_(v[0]) {} // expected-error {{'v[0]' points into 'v', which 'W' may change through its member 'v_' [weavec-safe:call-alias]}}
  int run() { v_.clear(); return (int)e_.size(); } };
class W2 { VV &v_; int *p_ = nullptr; public:
  W2(VV &v) : v_(v) {}
  void set() { p_ = &v_[0][0]; }
  int run() { v_.clear(); return *p_; } };
class W3 { VV &v_; int *p_ = nullptr; public:
  W3(VV &v) : v_(v) {}
  void set(int *WEAVEC_ESCAPES p) { p_ = p; }
  int run() { v_.clear(); return *p_; } };
int f3(VV &v) { W3 w(v); w.set(&v[0][0]); return w.run(); }
struct C { VV &v; int *p; std::string_view s; };
void g(C &c);
void f4(VV &v) { C c{v, nullptr, {}}; c.p = &v[0][0]; g(c); }
int g2(C &c) { int *p = c.p; c.v.clear(); return *p; }
int g3(C &c) { c.v.clear(); return *c.p; }
void g4(C &c) { c.p = &c.v[0][0]; }
} // namespace classes

namespace held {
struct M { std::vector<int> &v; void flip() { v.clear(); } };
struct H1 { M &m; void go() { m.flip(); } };
struct H2 { M *m; void go() { m->flip(); } };
struct H3 { M m; void go() { m.flip(); } };
int a1(std::vector<int> &v) { M m{v}; H1 h{m}; int &s = v[0]; h.go(); return s; } // expected-error {{'s' points into 'v', which the call to 'go' may reach through its object [weavec-safe:stale-borrow]}}
int a2(std::vector<int> &v) { M m{v}; H2 h{&m}; int &s = v[0]; h.go(); return s; } // expected-error {{'s' points into 'v', which the call to 'go' may reach through its object [weavec-safe:stale-borrow]}}
int a3(std::vector<int> &v) { H3 h{M{v}}; int &s = v[0]; h.go(); return s; } // expected-error {{'s' points into 'v', which the call to 'go' may reach through its object [weavec-safe:stale-borrow]}}
int a4(std::vector<int> &v) { M h{v}; int &s = v[0]; h.flip(); return s; } // expected-error {{'s' points into 'v', which the call to 'flip' may reach through its object [weavec-safe:stale-borrow]}}
struct H4 { M *m; void go() { m->v.clear(); } };
struct H5 { std::vector<int> *m; void go() { m->clear(); } };
struct H6 { M *m; void go() { change(*m); } static void change(M &x) { x.v.clear(); } };
struct H7 { std::vector<M *> all; void go() { for (M *m : all) m->flip(); } };
struct H8 { std::vector<M *> all; void go() { all[0]->v.clear(); } };
int a5(std::vector<int> &v) { M m{v}; H4 h{&m}; int &s = v[0]; h.go(); return s; } // expected-error {{'s' points into 'v', which the call to 'go' may reach through its object [weavec-safe:stale-borrow]}}
int a6(std::vector<int> &v) { H5 h{&v}; int &s = v[0]; h.go(); return s; } // expected-error {{'s' points into 'v', which the call to 'go' may reach through its object [weavec-safe:stale-borrow]}}
int a7(std::vector<int> &v) { M m{v}; H6 h{&m}; int &s = v[0]; h.go(); return s; } // expected-error {{'s' points into 'v', which the call to 'go' may reach through its object [weavec-safe:stale-borrow]}}
int a8(std::vector<int> &v) { M m{v}; H7 h{{&m}}; int &s = v[0]; h.go(); return s; } // expected-error {{'s' points into 'v', which the call to 'go' may reach through its object [weavec-safe:stale-borrow]}}
int a9(std::vector<int> &v) { M m{v}; H8 h{{&m}}; int &s = v[0]; h.go(); return s; } // expected-error {{'s' points into 'v', which the call to 'go' may reach through its object [weavec-safe:stale-borrow]}}
} // namespace held

namespace context {
struct Graph { std::vector<std::string> names; };
class FileSystem {
public:
  virtual ~FileSystem() = default;
  virtual bool remove(const std::string &path) = 0;
};
struct Context {
  const Graph &graph;
  FileSystem &files;
  std::ostream &out;
};
void clean(Context &context) {
  FileSystem &files = context.files;
  const bool removed = files.remove("main.o");
  context.out << removed << '\n';
}
} // namespace context

namespace captured {
struct Graph { std::vector<std::string> outputs; };
class FileSystem {
public:
  virtual ~FileSystem() = default;
  virtual bool remove(std::string_view path) = 0;
};
struct Context { const Graph &graph; FileSystem &files; };
int clean(Context &context) {
  int removed = 0;
  const auto remove = [&](std::string_view path) { removed += context.files.remove(path); };
  for (const std::string &output : context.graph.outputs)
    remove(output);
  return removed;
}
} // namespace captured

namespace tools {
struct Graph { std::vector<std::string> names; };
struct Context { const Graph &graph; std::ostream &out; };
struct Tool {
  std::string_view name;
  std::function<int(Context &)> run;
};
const Tool *find_tool(std::string_view name);
int run_two(std::ostream &out) {
  Graph graph;
  Context context{graph, out};
  const int first = find_tool("graph")->run(context);
  return first + find_tool("query")->run(context);
}
} // namespace tools

namespace loader {
struct Source { std::string text; };
struct Scope { std::vector<std::string_view> names; };
class Graph {
public:
  const Source &add_source(std::string text) {
    return *sources_.emplace_back(std::make_unique<Source>(Source{std::move(text)}));
  }
  Scope &root() { return root_; }
private:
  std::vector<std::unique_ptr<Source>> sources_;
  Scope root_;
};
class Loader {
public:
  explicit Loader(Graph &graph) : graph_(graph) {}
  void load(std::string text) {
    const Source &source = graph_.add_source(std::move(text));
    load_source(source, graph_.root());
  }
private:
  void load_source(const Source &WEAVEC_ESCAPES source, Scope &scope) {
    scope.names.push_back(source.text);
  }
  Graph &graph_;
};
} // namespace loader
