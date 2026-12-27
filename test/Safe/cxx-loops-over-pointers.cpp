// RFC 0053 amendment 132: a loop over pointers to locals, in braces or in an
// array, goes on when what one of them points to changes.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <weavec.h>

#include <array>
#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>
std::size_t braces() {
  std::string a, b;
  for (std::string *each : {&a, &b})
    each->append("text");
  return a.size() + b.size();
}
std::size_t borrowed() {
  std::string a, b;
  for (std::string *WEAVEC_BORROWED each : {&a, &b})
    each->append("text");
  return a.size() + b.size();
}
std::size_t local() {
  std::string a, b;
  std::string *v[] = {&a, &b};
  for (std::string *each : v)
    each->append("text");
  return a.size() + b.size();
}
std::size_t list() {
  std::string a, b;
  std::initializer_list<std::string *> v = {&a, &b};
  for (std::string *each : v)
    each->append("text");
  return a.size() + b.size();
}
std::size_t array() {
  std::string a, b;
  std::array<std::string *, 2> v{&a, &b};
  auto it = v.begin();
  a.append("x");
  return (*it)->size();
}
std::size_t elements() {
  std::vector<std::string> a(2);
  std::size_t n = 0;
  for (const std::string *each : {&a[0], &a[1]}) { // expected-error {{the loop over '{&a[0], &a[1]}' continues after 'push_back' may have changed 'a' [weavec-safe:stale-borrow]}}
    a.push_back("x");
    n += each->size(); // expected-error {{'each' points into 'a', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  }
  return n;
}
std::size_t views() {
  std::string a = "x", b = "y";
  std::size_t n = 0;
  for (std::string_view each : {std::string_view(a), std::string_view(b)}) { // expected-error {{the loop over '{std::string_view(a), std::string_vie...' continues after 'operator+=' may have changed 'a' [weavec-safe:stale-borrow]}}
    a += "zzzz";
    n += each.size(); // expected-error {{'each' points into 'a', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
  }
  return n;
}
