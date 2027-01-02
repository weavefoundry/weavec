// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 208: an object that refers to another copies none of the
// callables that this holds.
#include <functional>
#include <string>
#include <vector>
#include <memory>
struct Task { std::function<bool()> run; };
struct Graph { std::vector<Task> tasks; };
struct R1 { explicit R1(Graph &g) : g_(g) {} Graph &g_; };
struct R2 { explicit R2(const Graph &g) : g_(g) {} Graph g_; };
struct R4 { explicit R4(Graph &g) : r_(g) {} R1 r_; };
struct R5 { explicit R5(Graph &g) : r_(g) {} R2 r_; };
int a() { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); R1 r(g); return (int)r.g_.tasks.size(); }
int b() { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); R2 r(g); return (int)r.g_.tasks.size(); }
int c() { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); R4 r(g); return (int)r.r_.g_.tasks.size(); }
int d() { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); R5 r(g); return (int)r.r_.g_.tasks.size(); }
R2 e() { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); R2 r(g); return r; } // expected-error {{'r' holds a borrow of 'made' and is returned [weavec-safe:escape]}}
R2 f() { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); R1 r(g); return R2(r.g_); } // expected-error {{'R2(r.g_)' holds a borrow of 'g' and is returned [weavec-safe:escape]}}
std::unique_ptr<R2> h() { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); R1 r(g); return std::make_unique<R2>(r.g_); } // expected-error {{'std::make_unique<R2>(r.g_)' holds a borrow of 'made' and is returned [weavec-safe:escape]}}
std::unique_ptr<R2> i() { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); return std::make_unique<R2>(g); } // expected-error {{'std::make_unique<R2>(g)' holds a borrow of 'made' and is returned [weavec-safe:escape]}}
struct R6 { Graph &g_; explicit R6(Graph &g) : g_(g) {} int run() { int n = 0; for (auto &t : g_.tasks) n += t.run(); return n; } void add(std::function<bool()> f) { g_.tasks.push_back({std::move(f)}); } };
int j() { Graph g; R6 r(g); { std::vector<int> made; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); } return r.run(); } // expected-error {{'r' points into 'made', whose lifetime has ended [weavec-safe:stale-borrow]}}
int k() { Graph g; { std::vector<int> made; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); R6 r(g); r.run(); } R6 q(g); return q.run(); } // expected-error {{'g' points into 'made', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{'q' points into 'made', whose lifetime has ended [weavec-safe:stale-borrow]}}
int l() { Graph g; std::vector<int> made; R6 r(g); g.tasks.push_back({[&made] { made.push_back(1); return true; }}); return r.run(); }
int m(Graph &g) { std::vector<int> made; R6 r(g); g.tasks.push_back({[&made] { made.push_back(1); return true; }}); return r.run(); } // expected-error {{the lambda is kept by 'run' and captures 'made' by reference [weavec-safe:escape]}}
int n(Graph &g) { std::vector<int> made; R6 r(g); r.add([&made] { made.push_back(1); return true; }); return r.run(); } // expected-error {{the lambda is kept by what 'add' keeps and captures 'made' by reference [weavec-safe:escape]}}
struct R7 { std::vector<Task> t_; explicit R7(Graph &g) { for (auto &t : g.tasks) t_.push_back(t); } };
struct R8 { Task t_; explicit R8(Graph &g) : t_(g.tasks.at(0)) {} };
struct R9 { Graph &g_; std::vector<Task> t_; explicit R9(Graph &g) : g_(g), t_(g_.tasks) {} };
struct Ra { Graph &g_; std::vector<Task> t_; explicit Ra(Graph &g) : g_(g) { t_ = g_.tasks; } };
R7 o() { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); return R7(g); } // expected-error {{'R7(g)' holds a borrow of 'made' and is returned [weavec-safe:escape]}}
R8 p() { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); return R8(g); } // expected-error {{'R8(g)' holds a borrow of 'made' and is returned [weavec-safe:escape]}}
auto q() { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); R9 r(g); return r.t_; } // expected-error {{'r.t_' holds a borrow of 'g' and is returned [weavec-safe:escape]}}
auto r() { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); Ra r(g); return r.t_; } // expected-error {{'r.t_' holds a borrow of 'g' and is returned [weavec-safe:escape]}}
Task s() { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); R6 r(g); return r.g_.tasks[0]; } // expected-error {{'r.g_.tasks[0]' holds a borrow of 'made' and is returned [weavec-safe:escape]}}
void copyOut(Graph &g, std::vector<Task> &out) { for (auto &t : g.tasks) out.push_back(t); }
std::vector<Task> t() { std::vector<Task> out; { std::vector<int> made; Graph g; g.tasks.push_back({[&made] { made.push_back(1); return true; }}); copyOut(g, out); } return out; } // expected-error {{'g' holds a callable that uses 'made', and 'copyOut' may keep a copy of it [weavec-safe:escape]}}
