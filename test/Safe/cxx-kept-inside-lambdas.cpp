// RFC 0048 (amendment 22): an address in an object's own bytes that a struct
// holds, from a function whose body is not seen, from another object, or stored
// by a lambda through what it captured.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include <weavec.h>
struct Item { int value = 0; std::string name; };
struct Ref { const int *at = nullptr; };
void each(const std::function<void(const Item &)> &f) { Item local; f(local); }
template <class F> void with(F f) { Item local; f(local); }
void f1(std::vector<const int *> &out) {
  each([&](const Item &i) { out.push_back(&i.value); }); // expected-error {{the address of 'i' is kept by 'push_back', and 'f1' only borrows it [weavec-safe:escape]}} expected-error {{the lambda keeps what 'each' gives it in 'out', and 'each' may end it before it returns [weavec-safe:escape]}}
}
void f2(std::vector<Ref> &out) {
  each([&](const Item &i) { out.push_back(Ref{&i.value}); }); // expected-error {{the lambda keeps what 'each' gives it in 'out', and 'each' may end it before it returns [weavec-safe:escape]}}
}
void f3(std::vector<const int *> &out) {
  with([&](const Item &i) { out.push_back(&i.value); }); // expected-error {{the address of 'i' is kept by 'push_back', and 'f3' only borrows it [weavec-safe:escape]}} expected-error {{the lambda keeps what 'with' gives it in 'out', and 'with' may end it before it returns [weavec-safe:escape]}}
}
void f4(std::vector<Ref> &out) {
  with([&](const Item &i) { out.push_back(Ref{&i.value}); }); // expected-error {{the lambda keeps what 'with' gives it in 'out', and 'with' may end it before it returns [weavec-safe:escape]}}
}
void f5(std::vector<Ref> &out) {
  std::array<Item, 2> all;
  std::for_each(all.begin(), all.end(), [&](const Item &i) { out.push_back(Ref{&i.value}); }); // expected-error {{a borrow of 'all' is stored in 'out', which outlives it [weavec-safe:escape]}}
}
void f6(std::vector<const int *> &out) {
  std::array<Item, 2> all;
  std::for_each(all.begin(), all.end(), [&](const Item &i) { out.push_back(&i.value); }); // expected-error {{a borrow of 'all' is stored in 'out', which outlives it [weavec-safe:escape]}}
}
struct W { Ref r; const int *p = nullptr;
  void g() { const auto set = [this](const Item &i) { r = Ref{&i.value}; }; Item l; set(l); } // expected-error {{the address of 'i' is kept by 'this->r', and 'g' only borrows it [weavec-safe:escape]}}
  void h() { const auto set = [this](const Item &i) { p = &i.value; }; Item l; set(l); } // expected-error {{the address of 'i' is kept by 'p', and 'h' only borrows it [weavec-safe:escape]}}
  void k() { each([this](const Item &i) { r = Ref{&i.value}; }); } // expected-error {{the address of 'i' is kept by 'this->r', and 'k' only borrows it [weavec-safe:escape]}}
  void m() { each([this](const Item &i) { p = &i.value; }); } // expected-error {{the address of 'i' is kept by 'p', and 'm' only borrows it [weavec-safe:escape]}}
  void n() { each([this](const Item &i) { Ref x{&i.value}; r = x; }); } // expected-error {{the address of 'i' is kept by 'this->r', and 'n' only borrows it [weavec-safe:escape]}}
};
void f8(const std::vector<Item> &items, std::vector<Ref> &out) {
  std::for_each(items.begin(), items.end(), [&](const Item &i) { out.push_back(Ref{&i.value}); });
}
void f9(const std::vector<Item> &items, std::vector<const int *> &out) {
  std::for_each(items.begin(), items.end(), [&](const Item &i) { out.push_back(&i.value); });
}
int f6(const std::vector<Item> &items) {
  std::vector<Ref> found;
  for (const auto &i : items) found.push_back(Ref{&i.value});
  const auto add = [&](const Item &i) { found.push_back(Ref{&i.value}); };
  for (const auto &i : items) add(i);
  int sum = 0;
  for (const auto &r : found) sum += *r.at;
  return sum;
}
int f7(const std::vector<Item> &items) {
  std::vector<const int *> found;
  const auto add = [&](const Item &i) { found.push_back(&i.value); };
  for (const auto &i : items) add(i);
  std::map<std::string, const Item *> index;
  std::ranges::for_each(items, [&](const Item &i) { index[i.name] = &i; });
  std::map<std::string, Ref> refs;
  std::ranges::for_each(items, [&](const Item &i) { refs[i.name] = Ref{&i.value}; });
  return int(found.size() + index.size());
}
