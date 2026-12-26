// A class with a mutex, a condition variable or a callable keeps no borrow
// for it (RFC 0053, amendment 23): glibc keeps a mutex in a list, through
// pointers of its own, and a `std::function` gives no reference to what it
// holds but the callable itself and what its call returns.
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <any>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

template <class Lock> class Box {
public:
  template <class F> auto with(F f) {
    int n = 0;
    return f(n);
  }

private:
  Lock mu_;
};
template <class Lock> int add(Box<Lock> &box, int line) {
  return box.with([&line](int &n) {
    n += line;
    return n;
  });
}
template int add(Box<std::mutex> &, int);
template int add(Box<std::timed_mutex> &, int);
template int add(Box<std::shared_mutex> &, int);
template int add(Box<std::condition_variable> &, int);
// One that keeps a callable does.
class Keeper {
public:
  template <class F> void with(F f) { kept_ = f; }
  void keep(std::function<void()> f) { kept_ = std::move(f); } // expected-error {{'kept_' is used without a lock on 'mu_' [weavec-safe:lock-held]}} expected-error {{'std::move(f)' is stored in 'this->kept_', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]}}

private:
  std::mutex mu_;
  std::function<void()> kept_;
};

// An object that refers to one with a mutex or a callable is used again.
class Store {
  std::mutex m;
  std::string v;
public:
  void go() {
    std::lock_guard l(m);
    v += "x";
  }
};
class Session {
  Store &s;
public:
  explicit Session(Store &s) : s(s) {}
  void handle() { s.go(); }
};
struct Server {
  Store &store;
  void work() {
    Session se{store};
    se.handle();
    se.handle();
  }
};
class Bus {
  std::vector<std::function<void()>> h;
  std::vector<std::string> names{"a"};
public:
  void add(std::function<void()> f) {
    h.push_back(std::move(f));
    names.push_back("b");
  }
  void fire() const {
    for (auto &x : h)
      x();
  }
  const std::string &name() const { return names[0]; }
};
class Service {
  Bus &b;
public:
  explicit Service(Bus &b) : b(b) {}
  void run() { b.fire(); }
};
void subscribes() {
  Bus bus;
  Service s(bus);
  bus.add([] {});
  s.run();
}
// But not one that refers into it, or past its end, or into what a callable
// returns a reference to.
void use(const auto &...) {}
struct Name {
  const std::string &name;
};
void refersInto() {
  Bus bus;
  Name n{bus.name()};
  bus.add([] {});
  use(n); // expected-error {{'n' points into 'bus.names', which 'add' may have changed [weavec-safe:stale-borrow]}}
}
Service outlives() {
  Bus bus;
  return Service(bus); // expected-error {{what is returned points into 'bus', which does not outlive the function [weavec-safe:escape]}}
}
struct Getter {
  std::function<Store &()> get;
};
struct Reaches {
  Store &s;
  explicit Reaches(Getter &g) : s(g.get()) {}
};
void callsAndReplaces(Getter &g) {
  Reaches r(g);
  g.get = nullptr;
  use(r); // expected-error {{'r' points into 'g.get', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
void erasedByAny(std::any &a) {
  std::string *p = std::any_cast<std::string>(&a);
  a = 1;
  *p += "x"; // expected-error {{'p' points into 'a', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
