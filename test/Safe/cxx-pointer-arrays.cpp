// RFC 0053, amendment 132: what is reached through an element of a local array
// of pointers is of the object that the function stored there; one that was
// given to anything else (`std::swap(v[0], v[1])`) holds references.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <array>
#include <string>
#include <utility>
#include <vector>
char borrowedThroughElement() {
  std::string a = "text";
  std::string *v[] = {&a};
  const char *c = v[0]->data();
  a.append("long");
  return c[0]; // expected-error {{'c' points into 'a', which 'append' may have changed [weavec-safe:stale-borrow]}}
}
char changedThroughElement() {
  std::string a = "text";
  std::string *v[] = {&a};
  const char *c = a.data();
  v[0]->append("long");
  return c[0]; // expected-error {{'c' points into 'a', which 'append' may have changed [weavec-safe:stale-borrow]}}
}
char arrayElement() {
  std::string a = "text";
  std::array<std::string *, 1> v{&a};
  const char *c = v[0]->data();
  v[0]->append("long"); // expected-error {{'v[0]' is reached through a pointer kept in memory, and 'append' may change what it owns [weavec-safe:owner-path]}}
  return c[0]; // expected-error {{'c' points into 'a', which 'append' may have changed [weavec-safe:stale-borrow]}}
}
char vectorElement() {
  std::string a = "text";
  std::vector<std::string *> v{&a};
  const char *c = v[0]->data();
  v[0]->append("long");
  return c[0]; // expected-error {{'c' points into 'a', which 'append' may have changed [weavec-safe:stale-borrow]}}
}
void put(std::string * WEAVEC_ESCAPES * WEAVEC_COUNTED_BY(1) out,
         std::string &WEAVEC_ESCAPES s) {
  out[0] = &s;
}
std::size_t loop() {
  std::string a = "text", b;
  std::string *v[1] = {&b};
  for (std::string *p : v)
    p->append("x");
  return a.size();
}
std::size_t swapped() {
  std::string a = "text", b;
  std::string *v[2] = {&b, nullptr};
  std::swap(v[0], v[1]);
  v[1]->append("x"); // expected-error {{'v[1]' is reached through a pointer kept in memory, and 'append' may change what it owns [weavec-safe:owner-path]}}
  return a.size();
}
std::size_t stored() {
  std::string a, b;
  std::string *v[2] = {};
  v[0] = &a;
  v[1] = &b;
  for (std::string *p : v)
    p->append("x");
  v[1]->append("y");
  return a.size();
}
void counted(std::vector<std::string> &names) {
  std::string *v[2] = {};
  int n = 0;
  for (std::string &s : names)
    if (n < 2)
      v[n++] = &s;
  for (int i = 0; i < n; i++)
    v[i]->append("x");
}
int numbers(const int *x, const int *y) {
  const int *v[] = {x, y};
  int s = 0;
  for (const int *p : v)
    s += *p;
  return s;
}
