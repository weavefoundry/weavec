// What C++20 makes of a comparison is checked as the call that it is: `i == k`
// calls `k == i`, and `k != i` its opposite.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <compare>
#include <memory>
#include <utility>
#include <vector>
#include <weavec.h>

struct Keeps {
  const int *at = nullptr;
  bool operator==(const int &WEAVEC_ESCAPES v) {
    at = &v;
    return true;
  }
};
// expected-error@+1 {{the address of 'i', a parameter taken by value, is kept by 'operator==' [weavec-safe:escape]}}
bool plain(Keeps &k, int i) { return k == i; }
// expected-error@+1 {{the address of 'i', a parameter taken by value, is kept by 'operator==' [weavec-safe:escape]}}
bool turned(Keeps &k, int i) { return i == k; }
// expected-error@+1 {{the address of 'i', a parameter taken by value, is kept by 'operator==' [weavec-safe:escape]}}
bool opposite(Keeps &k, int i) { return k != i; }

struct Key {
  std::unique_ptr<int> value;
  friend bool operator==(const Key &a, const Key &b) {
    return *a.value == *b.value;
  }
  friend std::strong_ordering operator<=>(const Key &a, const Key &b) {
    return *a.value <=> *b.value;
  }
};
bool moved(Key a, const Key &b) {
  const Key other = std::move(a);
  // expected-error@+1 {{'a' is used after it was moved [weavec-safe:owner-moved]}}
  return a != b;
}
bool movedLess(Key a, const Key &b) {
  const Key other = std::move(a);
  // expected-error@+1 {{'a' is used after it was moved [weavec-safe:owner-moved]}}
  return b < a;
}
bool right(const Key &a, const Key &b) { return a != b && a < b && a >= b; }

bool view(std::vector<int> &v, int i) {
  const int &first = v.front();
  const auto popping = [&](int n) {
    v.pop_back();
    return n == i;
  };
  const bool gone = popping(1) != true;
  // expected-error@+1 {{'first' was taken from 'v' before the call of 'popping', which changes 'v' [weavec-safe:stale-borrow]}}
  return first != i && gone;
}
