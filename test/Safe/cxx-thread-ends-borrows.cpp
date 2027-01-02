// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046 amendment 60: what a thread changes ends the borrows into it where
// the thread starts, here and in the callers, as a call of its function does.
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
int l1(std::vector<int> &a) { const int &x = a[0]; { std::jthread t([&a] { a.push_back(1); }); } return x; } // expected-error {{'x' was taken from 'a' before the call to 'jthread', which may call the lambda, which changes 'a' [weavec-safe:stale-borrow]}}
int l2(std::vector<int> &a) { const int &x = a[0]; std::jthread t([&a] { a.push_back(1); }); t.join(); return x; } // expected-error {{'x' was taken from 'a' before the call to 'jthread', which may call the lambda, which changes 'a' [weavec-safe:stale-borrow]}}
int l3() { std::vector<int> a{1}; const int &x = a[0]; { std::jthread t([&a] { a.push_back(1); }); } return x; } // expected-error {{'x' was taken from 'a' before the call to 'jthread', which may call the lambda, which changes 'a' [weavec-safe:stale-borrow]}}
int l4() { std::vector<int> a{1}; const int &x = a[0]; { std::jthread t([&a] { a[0]++; }); } return x; }
struct S { std::vector<int> v; std::vector<int> w;
  int m1() { const int &x = v[0]; { std::jthread t([this] { v.push_back(1); }); } return x; } // expected-error {{'x' was taken from 'v' before the call to 'jthread', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
  int m2() { const int &x = w[0]; { std::jthread t([this] { v.push_back(1); }); } return x; }
  void grow() { std::jthread t([this] { v.push_back(1); }); }
  int m3() { const int &x = v[0]; grow(); return x; } // expected-error {{'x' points into 'v', which 'grow' may have changed [weavec-safe:stale-borrow]}}
  int m4() { const int &x = w[0]; grow(); return x; }
  int m5() { for (int x : v) { grow(); if (x) return x; } return 0; } // expected-error {{the loop over 'this->v' continues after 'grow' may have changed 'v' [weavec-safe:stale-borrow]}}
};
int o1(S &s) { const int &x = s.v[0]; s.grow(); return x; } // expected-error {{'x' points into 's.v', which 'grow' may have changed [weavec-safe:stale-borrow]}}
int o2(S &s) { const int &x = s.w[0]; s.grow(); return x; }
static void growIt(std::vector<int> &a) { std::jthread t([&a] { a.push_back(1); }); }
int o3(std::vector<int> &a) { const int &x = a[0]; growIt(a); return x; } // expected-error {{'x' was taken from 'a' before the call to 'growIt', which may change what 'a' owns [weavec-safe:stale-borrow]}}
struct Pool { std::vector<int> jobs; std::mutex m;
  void run() { std::lock_guard l(m); if (!jobs.empty()) jobs.pop_back(); }
  void start(int n) { for (int i = 0; i < n; ++i) workers.emplace_back([this] { run(); }); } // expected-error {{'workers' is used without a lock on 'm' [weavec-safe:lock-held]}}
  void add(int j) { std::lock_guard l(m); jobs.push_back(j); }
  std::vector<std::jthread> workers;
};
void run() { Pool p; p.start(3); p.add(2); }
}
namespace b {
void sortAll(std::vector<int> &v); void bump(std::vector<int> &v, int n);
int a1(std::vector<int> &v) { const int &x = v[0]; std::jthread t(bump, std::ref(v), 1); t.join(); return x; } // expected-error {{'x' was taken from 'v' before the call to 'jthread', which may call 'std::ref(v)', which may change what 'std::ref(v)' holds, 'v' [weavec-safe:stale-borrow]}}
int a2(std::vector<int> &v) { const int &x = v[0]; auto f = std::async(std::launch::async, [&v] { return (int)v.size(); }); return f.get() + x; }
int a3(std::vector<int> &v) { const int &x = v[0]; auto f = std::async(std::launch::async, [&v] { v.clear(); return 1; }); return f.get() + x; } // expected-error {{'x' was taken from 'v' before the call to 'async', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
std::string_view a4(const std::vector<std::string> &names) {
  std::string_view best; std::jthread t([&] { for (const auto &n : names) if (n.size() > best.size()) best = n; }); t.join(); return best; }
int a6(std::vector<std::vector<int>> &v) { std::vector<std::jthread> ts; for (auto &row : v) ts.emplace_back([&row] { row.push_back(1); }); ts.clear(); return (int)v.size(); }
int a8(std::vector<std::string> &v) { std::string &a = v[0]; std::string_view s = a; { std::jthread t([&a] { a += "x"; }); } return (int)s.size(); } // expected-error {{'s' was taken from 'v' before the call to 'jthread', which may call the lambda, which changes 'v' [weavec-safe:stale-borrow]}}
struct C { std::vector<int> v; int sum = 0;
  void work() { sum = std::accumulate(v.begin(), v.end(), 0); }
  void grow() { v.push_back(1); }
  int b1() { const int &x = v[0]; { std::jthread t(&C::work, this); } return x; }
  int b2() { const int &x = v[0]; { std::jthread t(&C::grow, this); } return x; } // expected-error {{'x' was taken from 'v' before the call to 'jthread', which may call 'this', which may change what 'this' holds, 'v' [weavec-safe:stale-borrow]}}
};
}
namespace c {
static int par(std::vector<int> &a, const std::vector<int> &b) { std::jthread t([&a] { a.push_back(1); }); return (int)b.size(); }
static int par2(std::vector<int> &a, std::vector<int> &b) { std::jthread t([&a] { a.push_back(1); }); b.push_back(2); return 0; }
static int par3(std::vector<int> &a, const int &b) { std::jthread t([&a] { for (int &x : a) x++; }); return b; }
static void work(std::vector<int> &a) { a.push_back(1); }
static int par4(std::vector<int> &a, const std::vector<int> &b) { std::jthread t([&a] { work(a); }); int n = (int)b.size(); t.join(); return n; }
static int par5(std::vector<int> &a, const std::vector<int> &b) { { std::jthread t([&a] { work(a); }); } return (int)b.size(); }
struct S { std::vector<int> v; std::vector<int> w;
  int go(const std::vector<int> &b) { std::jthread t([this] { v.push_back(1); }); return (int)b.size(); }
  int call() { return go(v); } // expected-error {{'this->v' is a part of 'this object', which 'go' may change through 'this' [weavec-safe:call-alias]}}
  int call2() { return go(w); }
};
int u1(std::vector<int> &v) { return par(v, v); } // expected-error {{'v' is passed twice to 'par', which may change it [weavec-safe:call-alias]}}
int u2(std::vector<std::vector<int>> &v, std::size_t i, std::size_t j) { return par(v[i], v[j]); } // expected-error {{'v[i]', which 'par' may change, may be 'v[j]' [weavec-safe:call-alias]}}
int u3(std::vector<std::vector<int>> &v, std::size_t i, std::size_t j) { return par2(v[i], v[j]); } // expected-error {{'v[i]', which 'par2' may change, may be 'v[j]' [weavec-safe:call-alias]}}
int u4(std::vector<int> &v) { return v.empty() ? 0 : par3(v, v[0]); } // expected-error {{'v[0]' points into 'v', which 'par3' may change [weavec-safe:call-alias]}}
int u5(std::vector<int> &v) { return par4(v, v); } // expected-error {{'v' is passed twice to 'par4', which may change it [weavec-safe:call-alias]}}
}
namespace d {
struct G {
  std::vector<int> a, b;
  int around(std::size_t i) const { return a[i] + 1; }
  int d1(std::span<int> o1) { const int &x = a[0]; auto f = [this, o1] { o1[0] = 1; }; f(); return x; }
  int d2(std::span<int> o1) { const int &x = a[0]; auto f = [this, o1] { o1[0] = around(1); }; f(); return x; }
  int d3(std::span<int> o1) { const int &x = a[0]; auto f = [this] { around(1); }; f(); return x; }
  int d4() { std::span<int> o1 = b; auto f = [this, o1] { around(1); }; f(); return o1[0]; }
  int d5() { std::span<int> o1 = b; auto f = [this, o1] { o1[0] = 1; }; f(); return o1[0]; }
  int d6() { std::span<int> o1 = b; auto f = [this, o1] { o1[0] = around(1); }; f(); return o1[0]; }
  int d7() { std::span<int> o1 = b; auto f = [this, &o1] { o1[0] = around(1); }; f(); return o1[0]; }
  int d8() { int *o1 = &b[0]; auto f = [this, o1] { *o1 = around(1); }; f(); return *o1; }
};
}
