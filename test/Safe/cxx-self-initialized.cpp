// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -w %s -o %t
// RUN: %t | FileCheck %s
//
// A variable may be initialized with itself: a misspelled name that Clang takes
// for the variable, or a recursive lambda that captures its own callable by
// value. The rules follow a local to what it was made from, and end there; the
// local is zeroes until it is made (RFC 0051 §2.3).
// expected-no-diagnostics

#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

template <class T> void itself() {
  T a = a;
  T b = std::move(b);
  const T &c = c;
  T d = a.empty() ? d : a;
}

int capturesItself() {
  std::function<int(int)> f = [f](int n) { return n == 0 ? 0 : f(n - 1); };
  std::function<int(int)> g = [g = std::move(g)](int n) { return g(n); };
  std::function<int(int)> h = [&h](int n) { return n == 0 ? 7 : h(n - 1); };
  std::printf("empty: %d\n", f(0));
  try {
    f(1);
  } catch (const std::bad_function_call &) {
    std::puts("nothing to call");
  }
  return h(3);
}

int main() {
  itself<std::string>();
  itself<std::string_view>();
  const std::shared_ptr<int> state = state;
  // CHECK: null: 1
  std::printf("null: %d\n", state == nullptr);
  // CHECK: empty: 0
  // CHECK: nothing to call
  // CHECK: seven: 7
  std::printf("seven: %d\n", capturesItself());
}
