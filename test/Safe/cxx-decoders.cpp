// RFC 0053, amendment 271: what a function that reads from a view leaves in
// another view is of the characters, and not of the view.
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
bool dec(std::string_view *input, std::string_view *result);
bool dec2(std::string_view &input, std::string_view &result);
inline bool dec3(std::string_view *input, std::string_view *result) {
  *result = input->substr(1);
  input->remove_prefix(1);
  return true;
}
bool dec4(std::span<const int> *input, std::span<const int> *result);
bool dec5(std::string *input, std::string_view *result);
struct Own {
  std::string s;
};
struct Slice {
  std::string_view v;
  int n = 0;
};
bool dec6(Slice *input, Slice *result);
bool dec7(Slice *input, const int **result);
bool dec8(std::string_view *input, const std::string_view **result);
std::string_view a1(const std::string &t WEAVEC_LIFETIMEBOUND) {
  std::string_view e = t, k;
  dec(&e, &k);
  return k;
}
std::string_view a2(const std::string &t WEAVEC_LIFETIMEBOUND) {
  std::string_view e = t, k;
  dec2(e, k);
  return k;
}
std::string_view a3(const std::string &t WEAVEC_LIFETIMEBOUND) {
  std::string_view e = t, k;
  dec3(&e, &k);
  return k;
}
std::span<const int> a4(const std::vector<int> &t WEAVEC_LIFETIMEBOUND) {
  std::span<const int> e = t, k;
  dec4(&e, &k);
  return k;
}
std::string_view a5(const std::string &t WEAVEC_LIFETIMEBOUND) {
  std::string e = t;
  std::string_view k;
  dec5(&e, &k);
  // expected-error@+1 {{what is returned points into 'e', which does not outlive the function [weavec-safe:escape]}}
  return k;
}
Slice a6(const std::string &t WEAVEC_LIFETIMEBOUND) {
  Slice e{t}, k;
  dec6(&e, &k);
  return k;
}
std::string_view a7(const std::string &t) {
  std::string_view e = t, k;
  dec(&e, &k);
  return k;
}
std::string_view a8() {
  std::string t = "abc";
  std::string_view e = t, k;
  dec(&e, &k);
  // expected-error@+1 {{what is returned points into 't', which does not outlive the function [weavec-safe:escape]}}
  return k;
}
std::size_t a9() {
  std::string t = "abc";
  std::string_view e = t, k;
  dec(&e, &k);
  t += "x";
  // expected-error@+1 {{'k' points into 't', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
  return k.size();
}
std::size_t a10() {
  std::string t = "abc";
  std::string_view e = t, k;
  dec(&e, &k);
  e = {};
  return k.size();
}
std::size_t a11() {
  Slice e, k;
  {
    Slice e;
    dec6(&e, &k);
  }
  return k.v.size();
}
std::size_t a12() {
  const int *k = nullptr;
  {
    Slice e;
    dec7(&e, &k);
  }
  // expected-error@+1 {{'k' points into 'e', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return k ? *k : 0;
}
std::size_t a13() {
  const std::string_view *k = nullptr;
  {
    std::string_view e;
    dec8(&e, &k);
  }
  // expected-error@+1 {{'k' points into 'e', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return k ? k->size() : 0;
}
