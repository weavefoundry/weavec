// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 257: a template of the program that keeps what it is
// given, and says so on its pack, keeps no temporary where a constructor takes
// the argument by value.
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
namespace buses {
struct Device {
  virtual ~Device() = default;
  virtual int size() const = 0;
};
struct Ram final : Device {
  std::vector<int> v;
  explicit Ram(std::size_t n) : v(n) {}
  int size() const override { return static_cast<int>(v.size()); }
};
struct Console final : Device {
  std::string &out;
  std::string in;
  Console(std::string &out, std::string_view in) : out(out), in(in) {}
  int size() const override { return static_cast<int>(out.size()); }
};
struct Named final : Device {
  std::string name;
  double k;
  Named(std::string name, double k) : name(std::move(name)), k(k) {}
  int size() const override { return static_cast<int>(name.size()); }
};
struct View final : Device {
  std::string_view name;
  explicit View(std::string_view name) : name(name) {}
  int size() const override { return static_cast<int>(name.size()); }
};
struct RefInt final : Device {
  const int &r;
  explicit RefInt(const int &r) : r(r) {}
  int size() const override { return r; }
};
struct Fn final : Device {
  std::function<int()> f;
  explicit Fn(std::function<int()> f) : f(std::move(f)) {}
  int size() const override { return f(); }
};
struct Bus {
  std::vector<std::unique_ptr<Device>> all;
  template <class D, class... A> D &attach(A &&WEAVEC_ESCAPES... args) {
    auto d = std::make_unique<D>(std::forward<A>(args)...);
    D &made = *d;
    all.push_back(std::move(d));
    return made;
  }
  template <class D, class... A> void put(A &&WEAVEC_ESCAPES... args) {
    all.push_back(std::make_unique<D>(std::forward<A>(args)...));
  }
  int size() const {
    int n = 0;
    for (const auto &d : all)
      n += d->size();
    return n;
  }
};
int a(int n) {
  std::string out;
  Bus bus;
  bus.attach<Ram>(std::size_t{4});
  bus.attach<Ram>(4);
  bus.attach<Console>(out, "hey");
  bus.attach<Named>(std::string("a"), 2);
  bus.attach<Named>("a", n + 1);
  bus.put<Named>("a", n + 1);
  bus.put<Ram>(3);
  return bus.size();
}
int b1(int n) {
  Bus bus;
  // expected-error@+1 {{a temporary is kept by 'attach' [weavec-safe:escape]}}
  bus.attach<RefInt>(n + 1);
  return bus.size();
}
int b2() {
  Bus bus;
  // expected-error@+1 {{a temporary is kept by 'attach' [weavec-safe:escape]}}
  bus.attach<View>(std::string("a long enough text to be in a block"));
  return bus.size();
}
int b3() {
  Bus bus;
  std::string s = "a long enough text to be in a block";
  bus.attach<View>(std::string_view(s));
  s += "x";
  // expected-error@+1 {{'bus' points into 's', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
  return bus.size();
}
int b4() {
  Bus bus;
  std::string s = "a long enough text to be in a block";
  bus.put<View>(std::string_view(s));
  s += "x";
  // expected-error@+1 {{'bus' points into 's', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
  return bus.size();
}
int b5() {
  Bus bus;
  {
    int n = 3;
    bus.put<Fn>([&n] { return n; });
  }
  // expected-error@+1 {{'bus' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return bus.size();
}
int b6() {
  Bus bus;
  int n = 3;
  bus.put<Fn>([n] { return n; });
  return bus.size();
}
} // namespace buses
namespace registries {
// More forwarding templates.
struct Item {
  std::string name;
  int n;
  Item(std::string name, int n) : name(std::move(name)), n(n) {}
};
struct Holder {
  const std::string &r;
  int n;
  Holder(const std::string &r, int n) : r(r), n(n) {}
};
struct Base {
  virtual ~Base() = default;
  virtual int f() const = 0;
};
struct A1 final : Base {
  const std::string &r;
  int k;
  A1(const std::string &r, int k) : r(r), k(k) {}
  int f() const override { return static_cast<int>(r.size()) + k; }
};
struct A2 final : Base {
  std::shared_ptr<int> p;
  int k;
  A2(std::shared_ptr<int> p, int k) : p(std::move(p)), k(k) {}
  int f() const override { return *p + k; }
};
struct A3 final : Base {
  int *q;
  explicit A3(int *WEAVEC_ESCAPES q) : q(q) {}
  int f() const override { return *q; }
};
class Reg {
  std::map<std::string, std::shared_ptr<Base>> all_;
  std::vector<Item> items_;

public:
  template <class T, class... Args>
  T &make(const std::string &name, Args &&WEAVEC_ESCAPES... args) {
    // expected-error@+1 {{the new 'A1' would refer to a temporary 'std::string' that 'make_shared' makes of this, which is gone when the call returns [weavec-safe:escape]}}
    auto made = std::make_shared<T>(std::forward<Args>(args)...);
    T &one = *made;
    all_.insert_or_assign(name, std::move(made));
    return one;
  }
  template <class... Args> Item &item(Args &&...args) {
    return items_.emplace_back(std::forward<Args>(args)...);
  }
  int sum() const {
    int n = 0;
    for (const auto &[k, v] : all_)
      n += v->f();
    return n;
  }
};
int good() {
  const std::string s = "s";
  auto p = std::make_shared<int>(3);
  Reg r;
  r.make<A1>("a", s, 4);
  r.make<A2>("b", p, 4);
  r.make<A2>("c", std::make_shared<int>(4), 4);
  r.make<A2>("d", std::move(p), 4);
  r.item("x", 4).n = 3;
  r.item(std::string("x"), 4);
  return r.sum();
}
int bad1() {
  Reg r;
  // expected-error@+1 {{a temporary is kept by 'make' [weavec-safe:escape]}}
  r.make<A1>("a", std::string("x"), 4);
  return r.sum();
}
int bad2() {
  Reg r;
  r.make<A1>("a", "a text", 4);
  return r.sum();
}
int bad3() {
  Reg r;
  int n = 0;
  r.make<A3>("a", &n);
  // expected-error@+1 {{'n' is destroyed before 'r', whose destructor may use it [weavec-safe:stale-borrow]}}
  return r.sum();
}
int g3() {
  int n = 0;
  Reg r;
  r.make<A3>("a", &n);
  return r.sum();
}
Reg g4(int &WEAVEC_ESCAPES k) {
  Reg r;
  r.make<A3>("a", &k);
  return r;
}
Reg b4() {
  int n = 0;
  Reg r;
  r.make<A3>("a", &n);
  // expected-error@+1 {{'r' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
  return r;
}
// expected-error@+1 {{the address of 'p' is kept by 'make', and 'b5' only borrows it [weavec-safe:escape]}}
void b5(Reg &r, int *p) { r.make<A3>("a", p); }
void b6(Reg &r) {
  int n = 0;
  // expected-error@+1 {{a borrow of 'n' is stored in what 'make' keeps, which outlives it [weavec-safe:escape]}}
  r.make<A3>("a", &n);
}
} // namespace registries
