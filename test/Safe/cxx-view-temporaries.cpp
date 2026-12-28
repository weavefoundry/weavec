// RFC 0052 amendment 16: a reference bound to a view that is a temporary (the
// range of a loop over `std::span(v)`), and a binding to a reference that a
// struct or a tuple holds, borrow what the view or the reference does.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <ranges>
#include <span>
#include <string>
#include <tuple>
#include <vector>

long rangeA1(std::vector<std::string> us) {
  long n = 0;
  for (auto &s : us | std::views::take(2)) { // expected-error {{the loop over 'us | std::views::take(2)' continues after 'push_back' may have changed 'us' [weavec-safe:stale-borrow]}}
    us.push_back("a");
    n += s.size(); // expected-error {{'s' points into 'us', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  }
  return n;
}

long rangeA2(std::vector<std::string> us) {
  long n = 0;
  for (auto &s : std::span(us)) { // expected-error {{the loop over 'std::span(us)' continues after 'push_back' may have changed 'us' [weavec-safe:stale-borrow]}}
    us.push_back("a");
    n += s.size(); // expected-error {{'s' points into 'us', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  }
  return n;
}

long rangeA3(std::vector<std::string> us) {
  const auto &r = std::span(us);
  us.push_back("a");
  return r.size(); // expected-error {{'r' points into 'us', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}

long rangeA4(std::vector<std::string> us) {
  auto &&r = std::span(us);
  us.push_back("a");
  return r[0].size(); // expected-error {{'r' points into 'us', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}

long rangeA5(std::vector<std::string> us) {
  std::string_view a = us[0];
  auto &&r = std::span(us);
  r[0] = "b";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long rangeA6(std::vector<std::string> us) {
  std::string_view a = us[0];
  auto &&r = std::span(us);
  auto it = r.begin();
  *it = "b";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long rangeA7(std::vector<std::string> us) {
  std::string_view a = us[0];
  auto &&r = std::span(us);
  auto &&it = r.begin();
  *it = "b";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long elementA1(std::vector<std::string> us) {
  std::string_view a = us[0];
  for (auto &s : us | std::views::reverse)
    s = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long elementA2(std::vector<std::string> us) {
  std::string_view a = us[0];
  for (auto &s : us | std::views::take(2))
    s = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long elementA3(std::vector<std::string> us) {
  std::string_view a = us[0];
  auto r = us | std::views::reverse;
  auto it = r.begin();
  *it = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long elementA4(std::vector<std::string> us) {
  std::string_view a = us[0];
  for (auto &s : std::span(us))
    s = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long elementA5(std::vector<std::string> us) {
  std::string_view a = us[0];
  for (auto &s : us)
    s = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long elementA6(std::vector<std::string> us) {
  std::string_view a = us[0];
  auto it = us.rbegin();
  *it = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long elementA7(std::vector<std::string> us) {
  std::string_view a = us[0];
  auto it = std::next(us.begin());
  *it = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long elementA8(std::map<int, std::string> us) {
  std::string_view a = us[0];
  for (auto &s : us | std::views::values)
    s = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long elementA9(std::map<int, std::string> us) {
  std::string_view a = us[0];
  for (auto &[k, s] : us)
    s = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long elementA10(std::map<int, std::string> us) {
  std::string_view a = us[0];
  auto it = us.find(0); if (it == us.end()) return 0;
  it->second = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long elementA11(std::vector<std::string> us) {
  std::string_view a = us[0];
  std::string *p = us.data();
  *p = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long elementA13(std::vector<std::string> us) {
  std::string_view a = us[0];
  auto r = us | std::views::reverse;
  auto &s = r[0];
  s = "b";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long elementA14(std::vector<std::string> us) {
  std::string_view a = us[0];
  auto r = us | std::views::reverse;
  auto &s = r.front();
  s = "b";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

#ifdef __cpp_lib_ranges_zip
long elementA15(std::vector<std::string> us) {
  std::string_view a = us[0];
  for (auto &&[i, s] : std::views::zip(us, us))
    s = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
#endif

long boundA1(std::vector<std::string> us) {
  std::string_view a = us[0];
  auto [i, s] = std::tie(us[0], us[1]);
  i = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long boundA2(std::vector<std::string> us) {
  std::string_view a = us[0];
  std::pair<std::string &, int> p(us[0], 1);
  auto &[s, n] = p;
  s = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long boundA3(std::vector<std::string> us) {
  std::string_view a = us[0];
  std::pair<std::string &, int> p(us[0], 1);
  p.first = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long boundA4(std::vector<std::string> us) {
  std::string_view a = us[0];
  struct R {
    std::string &s;
    int n;
  } r{us[0], 1};
  auto [s, n] = r;
  s = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long boundA5(std::vector<std::string> us) {
  std::string_view a = us[0];
  auto t = std::tie(us[0], us[1]);
  std::get<0>(t) = "a";
  return a.size(); // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long boundG1(std::map<int, std::string> m) {
  auto [it, added] = m.emplace(1, "a");
  it->second = "b";
  const auto &[k, v] = *it;
  return v.size() + added;
}
std::vector<std::string> names();

long owned() {
  long n = 0;
  for (const auto &s : names())
    n += s.size();
  const auto &all = names();
  const std::string &first = all[0];
  return n + first.size();
}

long reads(std::vector<std::string> us) {
  long n = 0;
  const auto &r = std::span(us);
  for (auto &s : us | std::views::reverse)
    n += s.size();
  us.push_back("a");
  auto &&t = std::span(us);
  us.back() = "b";
  return n + us.size() + t.size();
}
