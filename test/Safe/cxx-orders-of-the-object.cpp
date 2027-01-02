// RFC 0053, amendment 273: a const member function of a polymorphic object
// that a member refers to changes nothing that a lambda's caller borrowed.
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <functional>
#include <memory>
#include <vector>
#include <weavec.h>
struct Order {
  virtual ~Order() = default;
  virtual bool Same(int a, int b) const = 0;
  virtual void set(int) = 0;
  int plain() const;
};
struct Calls {
  std::function<void()> f;
  void run() const { f(); }
};
class Files {
public:
  void Each(const std::function<bool(int)> &f) const;
  void a1(int key) const {
    Each([&](int file) { return order_->Same(file, key); });
  }
  void a2(int key) const {
    Each([this, key](int file) { return order_->Same(file, key); });
  }
  void a3(int key) const {
    Each([&](int file) { return order_->plain() == file + key; });
  }
  void a4(int key) const {
    Each([&](int file) { return two_->Same(file, key); });
  }
  void a5(int key) const {
    Each([&](int file) { return three_->Same(file, key); });
  }
  void a6(int key) {
    // expected-error@+1 {{the lambda may change 'four_', which is passed with it [weavec-safe:call-alias]}}
    Each([&](int file) {
      four_->set(file);
      return true;
    });
  }
  void a7(int key) const {
    Each([&](int file) {
      calls_.run();
      return true;
    });
  }
  void a8(int key) const {
    const Order &o = *order_;
    Each([&](int file) { return o.Same(file, key); });
  }
  void a9(int key) const {
    std::vector<int> v{1};
    const int &x = v[0];
    Each([&](int file) { return order_->Same(file, x); });
  }
  void a10(int key) const {
    Each([&](int file) { return five_.Same(file, key); });
  }

private:
  struct Rev : Order {
    bool Same(int a, int b) const override { return a == b; }
    void set(int) override {}
  };
  Files();
  const std::shared_ptr<const Order> order_;
  std::unique_ptr<const Order> two_;
  std::shared_ptr<Order> three_;
  std::unique_ptr<Order> four_;
  const Order &five_;
  Calls calls_;
};
