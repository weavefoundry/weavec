// RFC 0041 amendment 49: each condition in one form, in C++ too.
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <cassert>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <weavec.h>
#define unlikely(x) __builtin_expect(!!(x), 0)
#define likely(x) __builtin_expect(!!(x), 1)
#define CHECK(e) (__builtin_expect(!(e), 0) ? __builtin_trap() : (void)0)
int a1(const std::map<int, int> &m) {
  auto i = m.find(1);
  if (unlikely(i == m.end()))
    return 0;
  return i->second;
}
int a2(const std::map<int, int> &m) {
  auto i = m.find(1);
  CHECK(i != m.end());
  return i->second;
}
int a3(const std::map<int, int> &m, int k) {
  auto i = m.find(1);
  if (!(i != m.end() && k > 2))
    return 0;
  return i->second;
}
int a5(const std::map<int, int> &m) {
  auto i = m.find(1);
  if (likely(i == m.end()))
    // expected-error@+1 {{'i' is 'm.end()' here, which is at no element, and is read through [weavec-safe:iterator-end]}}
    return i->second;
  return 0;
}
int a6(const std::map<int, int> &m) {
  auto i = m.find(1);
  assert(i != m.end() && "there");
  return i->second;
}
template <class T> int a7(const std::map<int, T> &m) {
  auto i = m.find(1);
  if (unlikely(i == m.end()))
    return 0;
  return i->second;
}
int b7(const std::map<int, int> &m) { return a7(m); }
struct S {
  std::map<int, int> m;
  int get(int k) const {
    auto i = m.find(k);
    if (unlikely(!(i != m.end())))
      return -1;
    return i->second;
  }
};
int a8(const std::map<int, int> &m) {
  auto f = [&](int k) {
    auto i = m.find(k);
    return unlikely(i == m.end()) ? 0 : i->second;
  };
  return f(1);
}
int a9(const std::map<int, int> &m) {
  auto i = m.find(1);
  if (!(i == m.end() && m.size() > 3))
    return 1;
  // expected-error@+1 {{'i' is 'm.end()' here, which is at no element, and is read through [weavec-safe:iterator-end]}}
  return i->second;
}
