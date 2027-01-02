// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0071 §3: an index of a container of the library is compared with `size()`
// and with the number of elements it was made with, if nothing changes that.
#include <weavec.h>
#include <algorithm>
#include <array>
#include <iterator>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <vector>
int visit(int);
int cost(const std::vector<int> &v, std::size_t i);
void grow(std::vector<int> &v);
int a1(const std::vector<int> &v) { int s = 0; for (std::size_t i = 0; i <= v.size(); ++i) s += v[i]; return s; } // expected-error {{'v[i]' is out of bounds in the last turn of its loop, which goes on while 'i <= v.size()': 'v' has 'v.size()' elements [weavec-safe:index-bound]}}
int a2(const std::vector<int> &v) { int s = 0; for (std::size_t i = 0; i < v.size(); ++i) if (v[i] > v[i + 1]) ++s; return s; } // expected-error {{'v[i + 1]' is out of bounds in the last turn of its loop, which goes on while 'i < v.size()': 'v' has 'v.size()' elements [weavec-safe:index-bound]}}
int a3(const std::vector<int> &v) { int s = 0; for (std::size_t i = 0; i + 1 < v.size(); ++i) if (v[i] > v[i + 1]) ++s; return s; }
int a4(const std::vector<int> &v) { return v[v.size()]; } // expected-error {{'v[v.size()]' is always out of bounds: 'v' has 'v.size()' elements [weavec-safe:index-bound]}}
int a5(const std::vector<int> &v) { return v[v.size() - 1]; }
int a6(const std::string &v) { return v[v.size()]; }
int a7(std::string_view v) { return v[v.size()]; } // expected-error {{'v[v.size()]' is always out of bounds: 'v' has 'v.size()' elements [weavec-safe:index-bound]}}
int a8(std::vector<int> v) { int s = 0; for (int i = 0; i <= (int)v.size(); ++i) s += v[i]; return s; } // expected-error {{'v[i]' is out of bounds in the last turn of its loop, which goes on while 'i <= (int)v.size()': 'v' has 'v.size()' elements [weavec-safe:index-bound]}}
int a9(std::vector<int> v) { int s = 0; for (int i = static_cast<int>(v.size()); i >= 0; --i) s += v[i]; return s; } // expected-error {{'v[i]' is out of bounds in the first turn of its loop, where 'i' is 'static_cast<int>(v.size())': 'v' has 'v.size()' elements [weavec-safe:index-bound]}}
int b1(std::vector<int> v) { int s = 0; for (std::size_t i = 0; i < v.size(); ++i) { v.push_back(1); s += v[i + 1]; if (s > 100) v.clear(); } return s; }
int b2(int n) { std::vector<int> dp(n); dp[0] = 1; for (int i = 1; i <= n; ++i) dp[i] = dp[i - 1] + 1; return dp[n]; } // expected-error {{'dp[i]' is out of bounds in the last turn of its loop, which goes on while 'i <= n': 'dp' has 'n' elements [weavec-safe:index-bound]}} // expected-error {{'dp[n]' is always out of bounds: 'dp' has 'n' elements [weavec-safe:index-bound]}}
int b3(int n) { std::vector<int> dp(n + 1); dp[0] = 1; for (int i = 1; i <= n; ++i) dp[i] = dp[i - 1] + 1; return dp[n]; }
int b4(int n) { std::vector<int> dp(n); dp.push_back(1); return dp[n]; }
int b5(int n) { std::vector<int> dp(n); grow(dp); return dp[n]; }
int b6(int n) { std::vector<int> dp{n}; return dp[n]; }
int b7(int n) { std::vector<int> dp(n, 0); std::iota(dp.begin(), dp.end(), 0); int s = 0; for (int x : dp) s += x; return s + dp[n]; } // expected-error {{'dp[n]' is always out of bounds: 'dp' has 'n' elements [weavec-safe:index-bound]}}
int b8() { std::array<int, 4> a{}; int s = 0; for (std::size_t i = 0; i <= a.size(); ++i) s += a[i]; return s; } // expected-error {{'a[i]' is out of bounds in the last turn of its loop, which goes on while 'i <= a.size()': 'a' has 4 elements [weavec-safe:index-bound]}}
int b9() { std::array<int, 4> a{}; return a[4]; } // expected-error {{'a[4]' is always out of bounds: 'a' has 4 elements [weavec-safe:index-bound]}}
int c1(std::span<const int> v) { int s = 0; for (std::size_t i = 0; i < v.size(); ++i) s += v[i + 1]; return s; } // expected-error {{'v[i + 1]' is out of bounds in the last turn of its loop, which goes on while 'i < v.size()': 'v' has 'v.size()' elements [weavec-safe:index-bound]}}
int c2(const std::vector<int> &v) { int s = 0; for (std::size_t i = 0; i < v.size(); ++i) { s += visit(i) + cost(v, i); s += v[i + 1]; } return s; } // expected-error {{'v[i + 1]' is out of bounds in the last turn of its loop, which goes on while 'i < v.size()': 'v' has 'v.size()' elements [weavec-safe:index-bound]}}
struct S {
  std::vector<int> v_;
  void more();
  int d1() { int s = 0; for (std::size_t i = 0; i < v_.size(); ++i) { more(); s += v_[i + 1]; } return s; }
  int d2() { int s = 0; for (std::size_t i = 0; i < v_.size(); ++i) { s += v_[i + 1]; } return s; } // expected-error {{'v_[i + 1]' is out of bounds in the last turn of its loop, which goes on while 'i < v_.size()': 'v_' has 'v_.size()' elements [weavec-safe:index-bound]}}
  int d3() { return v_[v_.size()]; } // expected-error {{'v_[v_.size()]' is always out of bounds: 'v_' has 'v_.size()' elements [weavec-safe:index-bound]}}
  int d4(const S &o) { return v_[o.v_.size()]; }
  int d5(const S &o) { return o.v_[o.v_.size()]; } // expected-error {{'o.v_[o.v_.size()]' is always out of bounds: 'v_' has 'o.v_.size()' elements [weavec-safe:index-bound]}}
};
int e1(int n) { std::vector<int> v(n); auto add = [&] { v.push_back(1); }; add(); return v[n]; }
int e2(int n) { std::vector<int> v(n); int s = 0; auto add = [&] { v.push_back(1); }; for (std::size_t i = 0; i < v.size() && i < 9; ++i) add(); for (std::size_t i = 0; i < v.size(); ++i) { if (s < 5) add(); s += v[i + 1]; } return s; }
int e3(std::vector<int> &v) { int s = 0; std::size_t i = 0; while (i < v.size()) { s += v[i + 1]; ++i; } return s; } // expected-error {{'v[i + 1]' is out of bounds in the last turn of its loop, which goes on while 'i < v.size()': 'v' has 'v.size()' elements [weavec-safe:index-bound]}}
int e4(std::vector<std::vector<int>> &v) { int s = 0; for (std::size_t i = 0; i < v.size(); ++i) for (std::size_t j = 0; j <= v[i].size(); ++j) s += v[i][j]; return s; } // expected-error {{'v[i][j]' is out of bounds in the last turn of its loop, which goes on while 'j <= v[i].size()': 'v[i]' has 'v[i].size()' elements [weavec-safe:index-bound]}}
int e5(std::vector<int> &v, int n) { v.resize(n); return v[n]; }
int e6(std::vector<std::vector<int>> &v) { int s = 0; for (std::size_t i = 0; i < v.size(); ++i) for (std::size_t j = 0; j < v[i].size(); ++j) s += v[i][j]; return s; }
int e7(int n, int m) { std::vector<std::vector<int>> g(n, std::vector<int>(m)); int s = 0; for (int i = 0; i <= n; ++i) s += g[i][0]; return s; } // expected-error {{'g[i]' is out of bounds in the last turn of its loop, which goes on while 'i <= n': 'g' has 'n' elements [weavec-safe:index-bound]}}
int e8(std::vector<int> &v) { int s = 0; for (std::size_t i = v.size(); i > 0; --i) s += v[i]; return s; } // expected-error {{'v[i]' is out of bounds in the first turn of its loop, where 'i' is 'v.size()': 'v' has 'v.size()' elements [weavec-safe:index-bound]}}
int e9(std::vector<int> &v) { std::sort(v.begin(), v.end()); int s = 0; for (std::size_t i = v.size(); i > 0; --i) s += v[i - 1]; return s; }
int f1(int n) { std::vector<int> v(n); for (auto &x : v) x = 1; auto &w = v; w.push_back(2); return v[n]; }
int f2(int n) { std::vector<int> v(n); std::vector<int> u; std::swap(u, v); u.push_back(1); return u[n - 1] + v[n]; }
int f3(int n) { std::vector<std::string> v(n); std::string s; for (int i = 0; i < n; ++i) s += v[i][v[i].size()]; return s.size(); }
int f4(int n) { std::vector<std::vector<int>> v(n); int s = 0; for (int i = 0; i < n; ++i) for (std::size_t j = 0; j < v[i].size(); ++j) { v[i].push_back(1); s += v[i][j + 1]; } return s; }
int f5(int n) { std::vector<std::vector<int>> v(n); int s = 0; for (int i = 0; i < n; ++i) for (std::size_t j = 0; j < v[i].size(); ++j) { auto &r = v[i]; r.push_back(1); s += v[i][j + 1]; } return s; }
int f6(int n) { std::vector<std::vector<int>> v(n); int s = 0; for (std::size_t j = 0; j < v[j].size(); ++j) s += v[j][j + 1]; return s; }
int f7(int n) { std::vector<bool> v(n); return v[n]; } // expected-error {{'v[n]' is always out of bounds: 'v' has 'n' elements [weavec-safe:index-bound]}}
int f8(std::vector<int> v) { int s = 0; for (std::size_t i = 0; i < v.size(); ++i) { if (i + 1 == v.size()) break; s += v[i + 1]; } return s; }
int f9(std::vector<int> v) { int s = 0; for (std::size_t i = 0; i < v.size(); ++i) s += i + 1 < v.size() ? v[i + 1] : 0; return s; }
int g1(const std::vector<int> &a, const std::vector<int> &b) { int s = 0; for (std::size_t i = 0; i <= a.size(); ++i) s += b[i]; return s; }
template <typename T> int g2(const std::vector<T> &a) { int s = 0; for (std::size_t i = 0; i <= a.size(); ++i) s += a[i]; return s; } // expected-error {{'a[i]' is out of bounds in the last turn of its loop, which goes on while 'i <= a.size()': 'a' has 'a.size()' elements [weavec-safe:index-bound]}}
int g3(const std::vector<int> &a) { return g2(a); }
int g4(int n) { std::vector<int> v(n); v = std::vector<int>(n + 1); return v[n]; }
int g5(int n) { std::vector<int> v(n); auto f = [v, n]() { return v[n - 1]; }; return f() + v[n]; }
int g6(int n) { std::vector<int> v(n); auto it = std::back_inserter(v); *it = 3; return v[n]; }
