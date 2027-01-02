// RFC 0048 §4 (amendment): what a view points to is not kept by the view (the
// flow follows it), and a function's address outlives everything.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <span>
#include <string_view>
#include <vector>
#include <weavec.h>

class Runtime {
public:
  int base = 1;
};
using Body = int (*)(Runtime &, int);
class Builtin {
public:
  Builtin(int arity, Body body) : arity_(arity), body_(body) {}
  void replace(Body body) { body_ = body; }
  int call(Runtime &runtime, int x) const { return arity_ + body_(runtime, x); }

private:
  int arity_;
  Body body_;
};
int twice(Runtime &runtime, int x) { return runtime.base * 2 * x; }
int called() {
  Runtime runtime;
  Builtin builtin(0, twice);
  builtin.replace(twice);
  std::vector<Body> bodies{twice};
  bodies.push_back(twice);
  return builtin.call(runtime, 1) + bodies[0](runtime, 1);
}

int main(int argc, char **argv) {
  std::size_t total = 0;
  for (const std::string_view each :
       std::span(argv, static_cast<std::size_t>(argc)).subspan(1))
    total += each.size();
  const std::vector<const char *> all(argv, argv + argc);
  return total + all.size() > 3 ? 1 : 0;
}

// The neighbors: a container of pointers keeps the pointer, and a member
// keeps an object's address.
class Registry {
  std::vector<Runtime *> all_;
  Runtime *last_ = nullptr;

public:
  void add(Runtime *runtime) {
    all_.push_back(runtime); // expected-error {{the address of 'runtime' is kept by 'push_back', and 'add' only borrows it [weavec-safe:escape]}}
    last_ = runtime;         // expected-error {{the address of 'runtime' is kept by 'last_', and 'add' only borrows it [weavec-safe:escape]}}
  }
};
std::span<int> window() {
  std::vector<int> values{1, 2};
  return std::span(values.data(), 1); // expected-error {{[weavec-safe:escape]}}
}
