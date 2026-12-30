// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046 amendment 61: threads that a range-based for starts are lent an
// element each.
#include <cstdlib>
#include <functional>
#include <future>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
namespace a {
struct Item { std::string name; std::vector<int> data; int sum = 0; };
static void compute(Item &i) { i.data.push_back(1); i.sum = (int)i.data.size(); }
int l1(std::vector<Item> &v) { { std::vector<std::jthread> ts; for (auto &x : v) ts.emplace_back([&x] { x.sum = 1; }); } return v[0].sum; }
int l2(std::vector<Item> &v) { { std::vector<std::jthread> ts; for (auto &x : v) ts.emplace_back([&x] { compute(x); }); } return v[0].sum; }
int l3(std::vector<Item> &v) { { std::vector<std::jthread> ts; for (std::size_t i = 0; i < v.size(); ++i) ts.emplace_back([&v, i] { compute(v[i]); }); } return v[0].sum; }
int l4(std::vector<Item> &v) { { std::vector<std::jthread> ts; for (std::size_t i = 0; i < v.size(); ++i) ts.emplace_back([&x = v[i]] { compute(x); }); } return v[0].sum; }
int l5(std::vector<Item> &v) { { std::vector<std::jthread> ts; for (std::size_t i = 0; i < v.size(); ++i) { Item &x = v[i]; ts.emplace_back([&x] { compute(x); }); } } return v[0].sum; }
int l6() { std::vector<Item> v(3); { std::vector<std::jthread> ts; for (auto &x : v) ts.emplace_back([&x] { compute(x); }); } return v[0].sum; }
int l7() { std::vector<Item> v(3); { std::vector<std::jthread> ts; for (auto &x : v) ts.emplace_back(compute, std::ref(x)); } return v[0].sum; }
int l8() { std::vector<int> v(3); { std::vector<std::jthread> ts; for (auto &x : v) ts.emplace_back([&x] { x = 1; }); } return v[0]; }
int l9() { std::vector<Item> v(3); { std::vector<std::jthread> ts; for (auto &x : v) { ts.emplace_back([&x] { compute(x); }); x.sum = 1; } } return v[0].sum; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int l10() { std::vector<Item> v(3); { std::vector<std::jthread> ts; for (auto &x : v) { ts.emplace_back([&x] { compute(x); }); ts.emplace_back([&x] { x.sum = 1; }); } } return v[0].sum; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int l11() { std::vector<Item> v(3); { std::vector<std::jthread> ts; for (auto &x : v) ts.emplace_back([&x] { compute(x); }); v[0].sum = 3; } return v[0].sum; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int l12() { std::vector<Item> v(3); { std::vector<std::jthread> ts; for (int k = 0; k < 2; ++k) for (auto &x : v) ts.emplace_back([&x] { compute(x); }); } return v[0].sum; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int l13() { std::vector<Item> v(3); { std::vector<std::jthread> ts; for (auto &x : v) ts.emplace_back([&x] { compute(x); }); for (auto &t : ts) t.join(); v[0].sum = 3; } return v[0].sum; }
int l14() { std::vector<Item> v(3); { std::vector<std::jthread> ts; for (auto &x : v) { ts.emplace_back([&x] { compute(x); }); if (ts.size() > 1) v.pop_back(); } } return v[0].sum; } // expected-error {{the loop over 'v' continues after 'pop_back' may have changed 'v' [weavec-safe:stale-borrow]}} // expected-error {{'ts' points into 'v', which 'pop_back' may have changed [weavec-safe:stale-borrow]}} // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
}
namespace b {
struct Node { std::string name; std::vector<int> data; int sum = 0; };
static void compute(Node &i) { i.data.push_back(1); i.sum = (int)i.data.size(); }
using Ts = std::vector<std::jthread>;
struct Row { std::vector<Node> cells; };
int g1(std::vector<Row> &rows) { { Ts ts; for (auto &row : rows) for (auto &c : row.cells) ts.emplace_back([&c] { compute(c); }); } return 0; }
int g2() { std::vector<std::vector<int>> g(3); { Ts ts; for (auto &row : g) for (auto &c : row) ts.emplace_back([&c] { c++; }); } return g[0][0]; }
int g3() { std::vector<std::vector<int>> g(3); { Ts ts; for (auto &row : g) { for (auto &c : row) ts.emplace_back([&c] { c++; }); row.push_back(1); } } return 0; } // expected-error {{'g' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}} // expected-error {{'ts' points into 'g', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int g4() { std::vector<std::vector<int>> g(3); { Ts ts; for (auto &row : g) { for (auto &c : row) ts.emplace_back([&c] { c++; }); for (auto &c : row) ts.emplace_back([&c] { c++; }); } } return 0; } // expected-error {{'g' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}} // expected-error {{'g' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int g5() { std::vector<std::vector<int>> g(3); { Ts ts; for (auto &row : g) { for (int k = 0; k < 2; ++k) for (auto &c : row) ts.emplace_back([&c] { c++; }); } } return 0; } // expected-error {{'g' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int g7() { std::vector<std::vector<int>> g(3); { Ts ts; for (auto &row : g) { row.push_back(1); ts.emplace_back([&row] { row.clear(); }); } } return (int)g.size(); }
int g8() { std::vector<std::vector<int>> g(3); { Ts ts; for (auto &row : g) { ts.emplace_back([&row] { row.clear(); }); if (row.size() > 1) break; } } return (int)g.size(); } // expected-error {{'g' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int g9() { std::vector<std::vector<int>> g(3); { Ts ts; for (auto &row : g) ts.emplace_back([&row, &g] { row.assign(g.size(), 1); }); } return (int)g.size(); } // expected-error {{'g' is changed while the thread 'ts' reads it [weavec-safe:thread-lent]}} // expected-error {{'g' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int g10() { std::map<std::string, Node> m; { Ts ts; for (auto &[k, n] : m) ts.emplace_back([&n] { compute(n); }); } return (int)m.size(); }
int g11() { std::map<std::string, Node> m; { Ts ts; for (auto &[k, n] : m) ts.emplace_back([&n, &k] { n.name = k; }); } return (int)m.size(); }
int g12() { std::list<Node> m; std::vector<std::future<void>> fs; for (auto &n : m) fs.push_back(std::async(std::launch::async, [&n] { compute(n); })); for (auto &f : fs) f.get(); return (int)m.size(); }
int g13() { Node a[4]; { Ts ts; for (auto &n : a) ts.emplace_back(compute, std::ref(n)); } return a[0].sum; }
int g14(std::vector<Node> &v) { { Ts ts; for (auto &n : v) ts.emplace_back([&d = n.data] { d.push_back(1); }); } return 0; }
int g15(std::vector<Node> &v) { { Ts ts; for (auto &n : v) { ts.emplace_back([&d = n.data] { d.push_back(1); }); ts.emplace_back([&n] { n.sum = 1; }); } } return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int g16(std::vector<Node *> &v) { { Ts ts; for (auto &n : v) ts.emplace_back([&n] { compute(*n); }); } return 0; } // expected-error {{'n' is shared with a thread, and 'b::Node' is not safe to share [weavec-safe:thread-share]}} // expected-error {{'*n' is reached through a pointer kept in memory, and 'compute' may change what it owns [weavec-safe:owner-path]}}
int g17(std::vector<std::unique_ptr<Node>> &v) { { Ts ts; for (auto &n : v) ts.emplace_back([&n] { compute(*n); }); } return 0; }
int g18(std::vector<std::shared_ptr<Node>> &v) { { Ts ts; for (auto &n : v) ts.emplace_back([&n] { compute(*n); }); } return 0; } // expected-error {{'n' is shared with a thread, and what it points to is not safe to share [weavec-safe:thread-share]}} // expected-error {{'*n' is reached through a 'std::shared_ptr', and 'compute' may change what it owns [weavec-safe:owner-path]}}
int g19(std::span<Node> v) { { Ts ts; for (auto &n : v) ts.emplace_back([&n] { compute(n); }); } return 0; }
int g20(std::vector<Node> &v, std::vector<Node> &w) { { Ts ts; for (auto &n : v) { ts.emplace_back([&n] { compute(n); }); w.clear(); } } return 0; }
struct S { std::vector<Node> v; int n = 0;
  void run() { Ts ts; for (auto &x : v) ts.emplace_back([&x] { compute(x); }); }
  void run2() { Ts ts; for (auto &x : v) { ts.emplace_back([&x] { compute(x); }); v.clear(); } } // expected-error {{the loop over 'this->v' continues after 'clear' may have changed 'v' [weavec-safe:stale-borrow]}} // expected-error {{'ts' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}} // expected-error {{'v' is changed while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
  void run3() { Ts ts; for (auto &x : v) { ts.emplace_back([&x] { compute(x); }); n++; } }
  void run4() { Ts ts; for (auto &x : this->v) ts.emplace_back([&x, this] { x.sum = n; }); }
};
int g21() { std::vector<Node> v(3); { Ts ts; for (auto &x : v) { Node *p = &x; ts.emplace_back([p] { compute(*p); }); } } return 0; }
int g22() { std::vector<Node> v(3); Ts ts; for (auto &x : v) ts.emplace_back([&x] { compute(x); }); Node &last = v.back(); last.sum = 1; return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int g23() { std::vector<Node> v(3); Ts ts; Node *keep = nullptr; for (auto &x : v) { if (keep) keep->sum = 1; ts.emplace_back([&x] { compute(x); }); keep = &x; } return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int g24() { std::vector<Node> v(3); Ts ts; for (auto &x : v) { ts.emplace_back([&x] { compute(x); }); ts.back().join(); } return 0; }
}
namespace c {
struct Node { std::string name; std::vector<int> data; int sum = 0; };
static void compute(Node &i) { i.data.push_back(1); i.sum = (int)i.data.size(); }
using Ts = std::vector<std::jthread>;
int k1(std::vector<Node> &v) { Ts ts; for (std::size_t i = 0; i < v.size(); ++i) { Node &x = v[i]; ts.emplace_back([&x] { compute(x); }); x.sum = 1; } return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int k2(std::vector<Node> &v) { Ts ts; for (std::size_t i = 0; i < v.size(); ++i) { Node &x = v[i]; x.sum = 1; ts.emplace_back([&x] { compute(x); }); } return 0; }
int k3(std::vector<Node> &v) { Ts ts; for (std::size_t i = 0; i < v.size(); ++i) { Node &x = v[i]; ts.emplace_back([&x] { compute(x); }); if (i) v[i - 1].sum = 1; } return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int k4(std::vector<Node> &v) { Ts ts; for (std::size_t i = 0; i < v.size(); ++i) { Node &x = v[i / 2]; ts.emplace_back([&x] { compute(x); }); } return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int k5(std::vector<Node> &v) { Ts ts; for (int k = 0; k < 2; ++k) for (std::size_t i = 0; i < v.size(); ++i) { Node &x = v[i]; ts.emplace_back([&x] { compute(x); }); } return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int k6(std::vector<Node> &v) { Ts ts; for (std::size_t i = 0; i < v.size(); ++i) { Node &x = v[i]; ts.emplace_back([&x] { compute(x); }); if (x.sum) i = 0; } return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int k7(std::vector<Node> &v) { Ts ts; for (std::size_t i = 0; i < v.size(); ++i) { Node &x = v[i]; Node &y = v[i]; ts.emplace_back([&x] { compute(x); }); ts.emplace_back([&y] { compute(y); }); } return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}} // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int k8(std::vector<Node> &v) { Ts ts; for (auto &x : v) { Node *p = &x; ts.emplace_back([p] { compute(*p); }); p->sum = 1; } return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int k9(std::vector<Node> &v) { Ts ts; for (auto &x : v) { Node *p = &x; p = &v[0]; ts.emplace_back([p] { compute(*p); }); } return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int k11(std::vector<Node> &v) { Ts ts; for (auto &x : v) { ts.emplace_back(compute, std::ref(x)); ts.emplace_back(compute, std::ref(x)); } return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int k12(std::vector<Node> &v) { Ts ts; for (auto &x : v) for (auto &y : v) if (&x != &y) ts.emplace_back([&x] { compute(x); }); return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int k13(std::vector<Node> &v) { Ts ts; for (auto &x : v) for (auto &y : v) ts.emplace_back([&y] { compute(y); }); return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int k14(std::vector<Node> &v) { Ts ts; for (auto &x : v) { ts.emplace_back([&x] { compute(x); }); } for (auto &x : v) x.sum = 1; return 0; } // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int k15(std::vector<Node> &v) { Ts ts; for (auto &x : v) { ts.emplace_back([&x] { compute(x); }); } ts.clear(); for (auto &x : v) x.sum = 1; return 0; }
int k16(std::vector<Node> &v) { Ts ts; again: for (auto &x : v) { ts.emplace_back([&x] { compute(x); }); } if (ts.size() < 5) goto again; return 0; } // expected-error {{'goto' is not followed by the rules [weavec-safe:not-modeled]}} // expected-error {{'v' is used while the thread 'ts' may be changing it [weavec-safe:thread-lent]}}
int k17(std::vector<Node> &v) { Ts ts; auto spawn = [&ts](Node &n) { ts.emplace_back([&n] { compute(n); }); }; for (auto &x : v) spawn(x); return 0; } // expected-error {{'spawn' was taken from 'v' before the call to 'operator()', which may change what 'v' owns [weavec-safe:stale-borrow]}} // expected-error {{'spawn' points into 'v', which 'operator()' may change through 'x' [weavec-safe:call-alias]}} // expected-error {{'n' is shared with a thread, and 'Node' is not safe to share [weavec-safe:thread-share]}}
int k18(std::vector<Node> &v, std::vector<Node> &w) { Ts ts; for (auto &x : v) { ts.emplace_back([&x] { compute(x); }); w[0].sum = 1; } return 0; }
int k19(std::vector<Node> &v, Node &w) { Ts ts; for (auto &x : v) { ts.emplace_back([&x] { compute(x); }); w.sum = 1; } return 0; } // expected-error {{'w' is changed while the thread 'ts' may be changing 'v', which may be the same object [weavec-safe:thread-lent]}}
}
namespace d {
struct Node { int sum = 0; };
static void work(Node *n) { n->sum++; }
using Ts = std::vector<std::jthread>;
int k2(std::vector<Node> &v) { Ts ts; for (auto &x : v) { ts.emplace_back(work, &x); } return 0; }
int k3(std::vector<Node> &v) { Ts ts; for (auto &x : v) { Node *const p = &x; ts.emplace_back([p] { work(p); }); } return 0; }
int k4(std::vector<Node> &v) { Ts ts; for (auto &x : v) { ts.emplace_back([p = &x] { work(p); }); } return 0; }
}
