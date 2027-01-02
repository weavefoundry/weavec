// RFC 0053 amendment 41: a class with a call operator, passed as `const` or
// by value, changes nothing that is passed beside it, unless it holds a
// borrow or a callable.
// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <cstddef>
#include <functional>
#include <vector>

class Matrix {
public:
  explicit Matrix(std::size_t n) : n(n), cells(n * n) {}
  double &operator()(std::size_t i, std::size_t j) { return cells[i * n + j]; }
  double operator()(std::size_t i, std::size_t j) const {
    return cells[i * n + j];
  }
  std::size_t size() const { return n; }

private:
  std::size_t n;
  std::vector<double> cells;
};

Matrix operator*(const Matrix &a, const Matrix &b) {
  Matrix product(a.size());
  for (std::size_t i = 0; i < a.size(); ++i)
    for (std::size_t j = 0; j < a.size(); ++j)
      for (std::size_t k = 0; k < a.size(); ++k)
        product(i, j) += a(i, k) * b(k, j);
  return product;
}
double trace(Matrix copy, const Matrix &of) {
  return copy(0, 0) + of(1, 1);
}
void add(Matrix &into, const Matrix &from);

double squares() {
  Matrix a(2);
  a(0, 1) = 1;
  const Matrix b = a * a;
  add(a, a); // expected-error {{[weavec-safe:call-alias]}}
  return trace(a, a) + b(0, 0);
}

struct Append {
  std::vector<int> &to;
  void operator()(int v) const { to.push_back(v); }
};
void each(const Append &call, const int &first);
void each(const std::function<void(int)> &call, const int &first);
void grow() {
  std::vector<int> v{1, 2};
  each(Append{v}, v[0]); // expected-error {{[weavec-safe:call-alias]}}
  const std::function<void(int)> more = [&v](int x) { v.push_back(x); };
  each(more, v[0]); // expected-error {{[weavec-safe:call-alias]}}
}
