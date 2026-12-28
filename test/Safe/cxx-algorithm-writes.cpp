// RFC 0052 amendment 18: an algorithm that assigns or moves the elements of a
// range ends the borrows of what they own, but what a pointer owns when it only
// moves them; one that reads them ends none.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <memory>
#include <numeric>
#include <ranges>
#include <string>
#include <vector>
struct User {
  long id = 0;
  std::string name;
};
using Users = std::vector<std::unique_ptr<User>>;

long ended1(Users us) {
  User &a = *us[0];
  (void)std::remove(us.begin(), us.end(), nullptr);
  return a.id; // expected-error {{'a' was taken from 'us' before the call to 'remove', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended2(Users us, Users vs) {
  User &a = *us[0];
  std::move(vs.begin(), vs.end(), us.begin());
  return a.id; // expected-error {{'a' was taken from 'us' before the call to 'move', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended3(std::vector<std::string> us, const std::vector<std::string> &vs) {
  std::string_view a = us[0];
  std::copy(vs.begin(), vs.end(), us.begin());
  return a.size(); // expected-error {{'a' was taken from 'us' before the call to 'copy', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended4(std::vector<std::string> us, const std::vector<std::string> &vs) {
  std::string_view a = us[0];
  std::ranges::copy(vs, us.begin());
  return a.size(); // expected-error {{'a' was taken from 'us' before the call to 'operator()', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended5(std::vector<std::string> us) {
  std::string_view a = us[0];
  std::fill(us.begin(), us.end(), "");
  return a.size(); // expected-error {{'a' was taken from 'us' before the call to 'fill', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended6(std::vector<std::string> us) {
  std::string_view a = us[0];
  std::sort(us.begin(), us.end());
  return a.size(); // expected-error {{'a' was taken from 'us' before the call to 'sort', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended7(std::vector<std::string> us) {
  std::string_view a = us[0];
  std::ranges::sort(us);
  return a.size(); // expected-error {{'a' was taken from 'us' before the call to 'operator()', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended8(std::vector<std::string> us) {
  std::string_view a = us[0];
  (void)std::unique(us.begin(), us.end());
  return a.size(); // expected-error {{'a' was taken from 'us' before the call to 'unique', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended9(std::vector<std::string> us) {
  std::string_view a = us[0];
  std::ranges::fill(us, "");
  return a.size(); // expected-error {{'a' was taken from 'us' before the call to 'operator()', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended10(std::vector<std::string> us) {
  std::string_view a = us[0];
  std::iter_swap(us.begin(), us.begin() + 1);
  return a.size(); // expected-error {{'a' was taken from 'us' before the call to 'iter_swap', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended11(std::vector<std::string> us) {
  std::string_view a = us[0];
  std::ranges::transform(us, us.begin(),
                         [](const std::string &s) { return s + "x"; });
  return a.size(); // expected-error {{'a' was taken from 'us' before the call to 'operator()', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended12(std::vector<std::string> us) {
  std::string_view a = us[0];
  std::transform(us.begin(), us.end(), us.begin(),
                 [](const std::string &s) { return s + "x"; });
  return a.size(); // expected-error {{'a' was taken from 'us' before the call to 'transform', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended13(std::vector<std::string> us) {
  std::string_view a = us[0];
  std::sort(us.begin(), us.end(),
            [](std::string &s, std::string &t) { return s < t; });
  return a.size(); // expected-error {{'a' was taken from 'us' before the call to 'sort', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended14(Users us) {
  User &a = *us[0];
  std::sort(us.begin(), us.end(),
            [](std::unique_ptr<User> &s, std::unique_ptr<User> &t) {
              s.reset();
              return s < t;
            });
  return a.id; // expected-error {{'a' was taken from 'us' before the call to 'sort', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended15(std::vector<std::string> us) {
  std::string_view a = us[0];
  std::ranges::replace(us, "a", "b");
  return a.size(); // expected-error {{'a' was taken from 'us' before the call to 'operator()', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended16(std::vector<std::string> us) {
  std::string_view a = us[0];
  for (auto &s : us | std::views::reverse)
    s = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long ended17(std::vector<std::string> us) {
  std::string_view a = us[0];
  std::copy_n(us.begin() + 1, 1, us.begin());
  return a.size(); // expected-error {{'a' was taken from 'us' before the call to 'copy_n', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long kept1(Users us) {
  User &a = *us[0];
  std::sort(us.begin(), us.end());
  std::ranges::sort(us);
  std::ranges::sort(us, {}, &std::unique_ptr<User>::get);
  std::reverse(us.begin(), us.end());
  std::rotate(us.begin(), us.begin() + 1, us.end());
  return a.id;
}

long kept2(std::vector<std::string> us) {
  std::string_view a = us[0];
  auto it = std::find(us.begin(), us.end(), "a"); if (it == us.end()) return 0;
  std::vector<std::string> o;
  std::copy(us.begin(), us.end(), std::back_inserter(o));
  std::vector<std::string> p(us.size());
  std::copy(us.begin(), us.end(), p.begin());
  std::ranges::copy(us, p.begin());
  return a.size() + it->size();
}

long kept3(std::vector<std::string> us) {
  std::string &a = us[0];
  std::sort(us.begin(), us.end());
  std::ranges::sort(us);
  return a.size();
}

long kept4(std::vector<std::string> us) {
  std::vector<std::string_view> vs(us.begin(), us.end());
  std::sort(vs.begin(), vs.end());
  std::ranges::sort(vs, {}, &std::string_view::size);
  auto [f, l] = std::ranges::unique(vs);
  vs.erase(f, l);
  std::vector<int> n(vs.size());
  std::iota(n.begin(), n.end(), 0);
  std::sort(n.begin(), n.end(), [&](int i, int j) { return vs[i] < vs[j]; });
  return vs.size();
}

long kept5(std::vector<std::string> us) {
  auto cut = std::remove_if(us.begin(), us.end(),
                            [](const std::string &s) { return s.empty(); });
  us.erase(cut, us.end());
  return us.size();
}
