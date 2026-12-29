// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 185: an object of a class of the program that is made
// from a lambda keeps what the lambda captured, whichever constructor took it;
// a function that runs a lambda beside a place does not store it there; and a
// pointer to a function is never a borrow.
#include <weavec.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>
namespace made {
using Fn = std::function<void()>;
struct A {
  Fn f;
  template <class F>
  explicit A(F &&g) : f(std::forward<F>(g)) {}
  A() = default;
};
struct B {
  Fn f;
  explicit B(Fn g) : f(std::move(g)) {}
  B() = default;
};
struct C {
  Fn f;
  explicit C(const Fn &g) : f(g) {} // expected-error {{'f' would keep 'g', which may hold borrows of its caller's locals [weavec-safe:escape]}}
  C() = default;
};
struct D {
  Fn f;
  template <class F>
  explicit D(const F &g) : f(g) {}
  D() = default;
};
struct E {
  Fn f;
  template <class F>
  explicit E(F g) : f(g) {} // expected-error {{'f' would keep a borrow of the parameter 'g', which its type does not show [weavec-safe:escape]}}
  E() = default;
};
struct G {
  Fn f;
};
struct R {
  A a;
  B b;
  C c;
  D d;
  E e;
  G g;
  Fn f;
  void a1() {
    int x = 0;
    a = A([&x] { ++x; }); // expected-error {{a borrow of 'x' is stored in 'this->a', which outlives it [weavec-safe:escape]}}
  }
  void a2() {
    int x = 0;
    auto l = [&x] { ++x; };
    a = A(l); // expected-error {{a borrow of 'x' is stored in 'this->a', which outlives it [weavec-safe:escape]}}
  }
  void a3() {
    int x = 0;
    a = A{[&x] { ++x; }}; // expected-error {{a borrow of 'x' is stored in 'this->a', which outlives it [weavec-safe:escape]}}
  }
  void a4() {
    int x = 0;
    A t{[&x] { ++x; }};
    a = std::move(t); // expected-error {{a borrow of 'x' is stored in 'this->a', which outlives it [weavec-safe:escape]}}
  }
  void b1() {
    int x = 0;
    b = B([&x] { ++x; }); // expected-error {{the lambda is kept by what 'B' keeps and captures 'x' by reference [weavec-safe:escape]}}
  }
  void c1() {
    int x = 0;
    c = C([&x] { ++x; }); // expected-error {{a borrow of 'x' is stored in 'this->c', which outlives it [weavec-safe:escape]}}
  }
  void d1() {
    int x = 0;
    d = D([&x] { ++x; }); // expected-error {{a borrow of 'x' is stored in 'this->d', which outlives it [weavec-safe:escape]}}
  }
  void e1() {
    int x = 0;
    e = E([&x] { ++x; }); // expected-error {{a borrow of 'x' is stored in 'this->e', which outlives it [weavec-safe:escape]}}
  }
  void g1() {
    int x = 0;
    g = G{[&x] { ++x; }}; // expected-error {{the lambda is kept by 'f' and captures 'x' by reference [weavec-safe:escape]}}
  }
  void f1() {
    int x = 0;
    f = Fn([&x] { ++x; }); // expected-error {{the lambda is kept by 'this->f' and captures 'x' by reference [weavec-safe:escape]}}
  }
};
} // namespace made
namespace beside {
struct Task {
  std::function<void()> f;
  Task() = default;
  Task(std::function<void()> g) : f(std::move(g)) {}
};
struct Queue {
  std::vector<Task> q;
  void run() {
    for (auto &t : q)
      t.f();
  }
};
struct P {
  Task task_;
  Queue queue_;
  std::tuple<Queue, int> both_;
  std::variant<Queue, int> one_;
  std::vector<Task> all_;
  int n_ = 0;
  void a() {
    std::apply(
        [&](auto &...s) {
          ((void)s, ...);
          ++n_;
        },
        both_);
  }
  void b() {
    std::visit(
        [&](auto &s) {
          (void)s;
          ++n_;
        },
        one_);
  }
  void c() {
    std::invoke(
        [&](Queue &q) {
          q.run();
          ++n_;
        },
        queue_);
  }
  void d() {
    std::exchange(task_, Task([this] { ++n_; })); // expected-error {{the lambda is kept by what 'Task' keeps and captures 'this' [weavec-safe:escape]}}
  }
  void e() {
    std::fill(all_.begin(), all_.end(), Task([this] { ++n_; })); // expected-error {{the lambda is kept by what 'Task' keeps and captures 'this' [weavec-safe:escape]}}
  }
  void f() {
    std::apply([&](Queue &q, int &) { q.q.push_back(Task([this] { ++n_; })); }, // expected-error {{the lambda is kept by what 'Task' keeps and captures 'this' [weavec-safe:escape]}}
               both_);
  }
  void g() {
    std::visit(
        [&](auto &s) {
          if constexpr (requires { s.q; })
            s.q.push_back(Task([this] { ++n_; })); // expected-error {{the lambda is kept by what 'Task' keeps and captures 'this' [weavec-safe:escape]}}
        },
        one_);
  }
  void h() {
    auto keep = [this] { ++n_; };
    std::apply([&](Queue &q, int &) { q.q.push_back(Task(keep)); }, both_); // expected-error {{'keep' is kept by what 'Task' keeps and captures 'this' [weavec-safe:escape]}}
  }
  void i() {
    std::invoke([](Queue &q, auto f) { q.q.push_back(Task(f)); }, queue_, // expected-error {{what 'Task' keeps would keep a borrow of the parameter 'f', which is lent for the call only [weavec-safe:escape]}}
                [this] { ++n_; });
  }
  void j() {
    std::for_each(all_.begin(), all_.end(), [&](Task &t) {
      t.f();
      ++n_;
    });
  }
  void k() {
    int x = 0;
    std::for_each(all_.begin(), all_.end(),
                  [&](Task &t) { t = Task([&x] { ++x; }); }); // expected-error {{the lambda is kept by what 'Task' keeps and captures 'x' by reference [weavec-safe:escape]}}
  }
  void l() {
    int x = 0;
    std::apply([&](Queue &q, int &) { q.q.push_back(Task([&x] { ++x; })); }, // expected-error {{the lambda is kept by what 'Task' keeps and captures 'x' by reference [weavec-safe:escape]}}
               both_);
  }
};
struct Fwd {
  std::function<void()> f;
  template <class F>
  explicit Fwd(F &&g) : f(std::forward<F>(g)) {}
  Fwd() = default;
};
struct R {
  std::vector<Fwd> v;
  std::tuple<Fwd, int> t;
  int n = 0;
  void a() {
    int x = 0;
    v.emplace_back([&x] { ++x; }); // expected-error {{a borrow of 'x' is stored in 'this->v', which outlives it [weavec-safe:escape]}}
  }
  void b() {
    v.emplace_back([this] { ++n; }); // expected-error {{a callable that captures 'this' is stored in 'this->v' [weavec-safe:escape]}}
  }
  void c() {
    int x = 0;
    std::apply([&](Fwd &f, int &) { f = Fwd([&x] { ++x; }); }, t); // expected-error {{'f' would keep a callable that holds a borrow of 'x' [weavec-safe:escape]}}
  }
};
} // namespace beside
namespace systems {
struct World {
  int v;
};
struct Commands {
  std::vector<std::function<void(World &)>> c;
  void apply(World &w) {
    for (auto &f : c)
      f(w);
    c.clear();
  }
};
class Sys {
public:
  explicit Sys(std::string n) : name_(std::move(n)) {}
  virtual ~Sys() = default;
  virtual void run(World &) = 0;
  virtual void apply(World &) = 0;

protected:
  std::string name_;
  std::vector<int> access_;
};
template <class P>
struct Param;
template <>
struct Param<Commands &> {
  using State = Commands;
  static Commands &get(State &c, World &) { return c; }
  static void access(std::vector<int> &v) { v.push_back(1); }
};
template <class F, class T>
class Fn;
template <class F, class... Ps>
class Fn<F, std::tuple<Ps...>> final : public Sys {
public:
  Fn(std::string n, F f) : Sys(std::move(n)), function_(std::move(f)) {
    (add_access<Ps>(), ...);
  }
  void run(World &w) override {
    std::apply([&](auto &...s) { function_(Param<Ps>::get(s, w)...); },
               states_);
  }
  void apply(World &w) override {
    std::apply([&](auto &...s) { (s.apply(w), ...); }, states_);
  }

private:
  template <class P>
  void add_access() {
    std::vector<int> a;
    Param<P>::access(a);
    if (access_ == a)
      throw std::invalid_argument("two" + name_);
    access_ = a;
  }
  F function_;
  std::tuple<typename Param<Ps>::State...> states_;
};
template <class F, class T>
std::unique_ptr<Sys> make(std::string n, F f) {
  return std::make_unique<Fn<F, T>>(std::move(n), std::move(f));
}
void s1(Commands &) {}
} // namespace systems
namespace pointers {
struct System {
  virtual ~System() = default;
  virtual void run(int) = 0;
};
template <class F, class P>
struct FnSystem final : System {
  std::string name;
  F f;
  P p{};
  FnSystem(std::string n, F g) : name(std::move(n)), f(std::move(g)) {}
  void run(int x) override { f(x + p); }
};
template <class F>
std::unique_ptr<System> make(std::string name, F f) {
  return std::make_unique<FnSystem<F, int>>(std::move(name), std::move(f));
}
struct Entry {
  std::unique_ptr<System> s;
  std::vector<int> before;
};
struct Schedule {
  std::vector<Entry> entries;
  template <class F>
  Schedule &add(std::string name, F f) {
    entries.push_back({make(std::move(name), std::move(f)), {}});
    return *this;
  }
};
void one(int) {}

void all() {
  Schedule s;
  s.add("a", one).add("b", [](int) {}).add("c", &one);
  for (auto &e : s.entries)
    e.s->run(1);
}
} // namespace pointers
