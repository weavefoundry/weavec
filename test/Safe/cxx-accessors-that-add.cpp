// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 231: a function that is not 'const', beside one of its
// name that is, may add an element where its body, in its class, shows that:
// `return counters_[name];` of a map. Callers' borrows end where that ends
// them. One that is defined outside its class still only gives access.
#include <map>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
class M {
public:
  int &counter(const std::string &name) { return counters_[name]; }
  int counter(const std::string &name) const { auto it = counters_.find(name); return it == counters_.end() ? 0 : it->second; }
  std::vector<int> &row(int i) { return rows_.at(i); }
  const std::vector<int> &row(int i) const { return rows_.at(i); }
  int &grow(int i) { if (i >= (int)v_.size()) v_.resize(i + 1); return v_[i]; }
  int grow(int i) const { return i < (int)v_.size() ? v_[i] : 0; }
  int &fill(int i);
  int fill(int i) const { return v_[i]; }
private:
  std::map<std::string, int> counters_;
  std::map<int, std::vector<int>> rows_;
  std::vector<int> v_;
};
int &M::fill(int i) { v_.resize(i + 1); return v_[i]; } // expected-error {{'this->v_' is changed in a member function that is 'const' or has a 'const' overload, which only gives access [weavec-safe:owner-path]}}
int a1(M &m) { int &a = m.counter("a"); int &b = m.counter("b"); return a + b; }
int a2(M &m) { int &a = m.grow(1); int &b = m.grow(2); return a + b; } // expected-error {{'a' points into 'm.v_', which 'grow' may have changed [weavec-safe:stale-borrow]}}
int a3(M &m) { auto &a = m.row(1); auto &b = m.row(2); return a[0] + b[0]; }
int a4(M &m) { int &a = m.grow(1); auto &b = m.row(2); return a + b[0]; }
int a5(M &m) { int &a = m.counter("a"); m.grow(2) = 1; return a; }
int a6(M &m) { int &a = m.grow(3); m.counter("x") = 1; return a; }
template <typename T> class G {
public:
  T &get(int i) { v_.resize(i + 1); return v_[i]; }
  const T &get(int i) const { return v_[i]; }
private:
  std::vector<T> v_;
};
int b1(G<int> &g) { int &a = g.get(1); int &b = g.get(2); return a + b; } // expected-error {{'a' points into 'g.v_', which 'get' may have changed [weavec-safe:stale-borrow]}}
int b2(const G<int> &g) { const int &a = g.get(1); const int &b = g.get(2); return a + b; }
