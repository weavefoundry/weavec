// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fweavec-safe-checks=full %s -o %t
// RUN: %t | FileCheck %s
//
// RFC 0053, amendment 255: caches that const functions fill.
// CHECK: 6
// CHECK-NEXT: 12 12 polygon of 4 asked 3
// CHECK-NEXT: 2880067194370816120 89
// CHECK-NEXT: <1><2><?><1>
// CHECK-NEXT: <one>
// CHECK-NEXT: render a;render b;render c;forget;render a;
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>
struct Shape {
  virtual ~Shape() = default;
  virtual double area() const = 0;
  virtual std::string name() const = 0;
};
class Polygon final : public Shape {
  std::vector<std::pair<double, double>> points_;
  mutable std::optional<double> area_;
  mutable std::vector<double> parts_;
  mutable int asked_ = 0;

public:
  explicit Polygon(std::vector<std::pair<double, double>> p)
      : points_(std::move(p)) {}
  double area() const override {
    ++asked_;
    if (area_)
      return *area_;
    parts_.clear();
    for (std::size_t i = 0; i < points_.size(); ++i) {
      const auto &[x, y] = points_[i];
      const auto &[u, v] = points_[(i + 1) % points_.size()];
      parts_.push_back(x * v - u * y);
    }
    double sum = 0;
    for (const double p : parts_)
      sum += p;
    return *(area_ = sum / 2);
  }
  std::string name() const override {
    return "polygon of " + std::to_string(points_.size()) + " asked " +
           std::to_string(asked_);
  }
  void add(double x, double y) {
    points_.emplace_back(x, y);
    area_.reset();
  }
};
class Fib {
  mutable std::unordered_map<int, unsigned long long> memo_;

public:
  unsigned long long at(int n) const {
    if (n < 2)
      return static_cast<unsigned long long>(n);
    if (const auto it = memo_.find(n); it != memo_.end())
      return it->second;
    const unsigned long long v = at(n - 1) + at(n - 2);
    memo_.emplace(n, v);
    return v;
  }
  std::size_t size() const { return memo_.size(); }
};
class Table {
  std::map<std::string, std::string> cells_;
  mutable std::map<std::string, std::string> rendered_;
  mutable std::vector<std::string> log_;

public:
  void set(const std::string &k, std::string v) {
    cells_[k] = std::move(v);
    rendered_.erase(k);
  }
  const std::string &render(const std::string &k) const {
    auto [it, fresh] = rendered_.try_emplace(k);
    if (fresh) {
      log_.push_back("render " + k);
      const auto c = cells_.find(k);
      it->second =
          "<" + (c == cells_.end() ? std::string("?") : c->second) + ">";
    }
    return it->second;
  }
  void forget() const {
    rendered_.clear();
    log_.push_back("forget");
  }
  const std::vector<std::string> &log() const { return log_; }
};
int main() {
  std::vector<std::unique_ptr<Shape>> shapes;
  auto p = std::make_unique<Polygon>(
      std::vector<std::pair<double, double>>{{0, 0}, {4, 0}, {4, 3}});
  std::cout << p->area() << '\n';
  p->add(0, 3);
  shapes.push_back(std::move(p));
  for (const auto &s : shapes) {
    std::cout << s->area() << ' ' << s->area() << ' ' << s->name() << '\n';
  }
  const Fib fib;
  std::cout << fib.at(90) << ' ' << fib.size() << '\n';
  Table t;
  t.set("a", "1");
  t.set("b", "2");
  const std::string &a = t.render("a");
  std::cout << a << t.render("b") << t.render("c") << a << '\n';
  t.forget();
  t.set("a", "one");
  std::cout << t.render("a") << '\n';
  for (const auto &l : t.log())
    std::cout << l << ';';
  std::cout << '\n';
}
