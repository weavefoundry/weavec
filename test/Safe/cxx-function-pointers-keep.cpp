// RFC 0069 §4: a function, a lambda or a functor that keeps what a parameter
// refers to goes only where the type of the pointer says so, and not into a
// `std::function`, which cannot.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <vector>
#include <weavec.h>
struct Store {
  std::vector<const int *> all;
  void hold(const int *WEAVEC_ESCAPES p) { all.push_back(p); }
};
static thread_local const int *kept = nullptr;
static void keep(const int *WEAVEC_ESCAPES p) { kept = p; }
static void keep_ref(const int &WEAVEC_ESCAPES p) { kept = &p; }
static void look(const int *p) { (void)p; }
struct Keeper {
  void operator()(const int *WEAVEC_ESCAPES p) const { kept = p; }
};

using Keep = void (*)(const int *WEAVEC_ESCAPES);
using Plain = void (*)(const int *);
struct Ops {
  Keep keep;
  void (*ref)(const int &WEAVEC_ESCAPES);
  Plain look;
};
// The type of the pointer says so.
static const Ops ops{keep, keep_ref, look};
Keep pick(bool b) { return b ? keep : nullptr; }
int said() {
  Ops o{ops};
  o.keep = ops.keep;
  o.keep = [](const int *WEAVEC_ESCAPES p) { kept = p; };
  const auto inside = [](int k) -> Keep { return k ? keep : nullptr; };
  return o.keep == keep && inside(1) != nullptr && pick(true) ? 1 : 0;
}
template <class F> static void each(F f) {
  static const int one = 1;
  f(&one);
}
void lambdas() {
  each([](const int *p) { look(p); });
  each([](const int *WEAVEC_ESCAPES p) { keep(p); });
}

// It does not.
static const Ops wrong{
    keep,
    keep_ref,
// expected-error@+1 {{'keep' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
    keep,
};
Plain picks() {
// expected-error@+1 {{'keep' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
  return keep;
}
void assigned(Ops &o) {
// expected-error@+1 {{'keep' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
  o.look = keep;
// expected-error@+1 {{'o.keep' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
  o.look = o.keep;
// expected-error@+1 {{the lambda keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
  o.look = [](const int *WEAVEC_ESCAPES p) { kept = p; };
}
void erased(std::vector<std::function<void(const int *)>> &all) {
// expected-error@+1 {{'keep' keeps its parameter 1, and nothing that calls it through 'std::function<void (const int *)>' sees that [weavec-safe:escape]}}
  std::function<void(const int *)> f = keep;
// expected-error@+1 {{the callable keeps its parameter 1, and nothing that calls it through 'std::function<void (const int *)>' sees that [weavec-safe:escape]}}
  std::function<void(const int *)> g = Keeper{};
// expected-error@+1 {{the lambda keeps its parameter 1, and nothing that calls it through 'std::function<void (const int *)>' sees that [weavec-safe:escape]}}
  all.push_back([](const int *WEAVEC_ESCAPES p) { kept = p; });
// expected-error@+1 {{the lambda keeps its parameter 1, and nothing that calls it through 'std::function<void (const int *)>' sees that [weavec-safe:escape]}}
  all.emplace_back([](const int *WEAVEC_ESCAPES p) { kept = p; });
  all.emplace_back(look);
}
void bound(Store &store) {
// expected-error@+1 {{'Store::hold' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
  auto f = std::bind_front(&Store::hold, &store);
// expected-error@+1 {{'Store::hold' keeps its parameter 1, and the type of the pointer it is given to does not say so [weavec-safe:escape]}}
  void (Store::*hold)(const int *) = &Store::hold;
}
void deduced() {
// expected-error@+1 {{'keep' keeps its parameter 1, and the template it is given to sees only its type [weavec-safe:escape]}}
  each(keep);
}
// And a call through one that says so keeps what it is given.
void called(Keep k) {
  int x = 1;
// expected-error@+1 {{a borrow of 'x' is stored in what the function it is given to keeps, which outlives it [weavec-safe:escape]}}
  k(&x);
}
