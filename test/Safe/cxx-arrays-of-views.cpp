// RFC 0052 amendment 24: a local array of views or pointers holds what is stored
// in its elements, as a std::array does, and so does a range that an algorithm
// of std::ranges fills.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <vector>
char b1() {
  std::string_view names[2];
  {
    std::string s = "x";
    names[0] = s;
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char b2() {
  std::string_view names[2];
  {
    std::string s = "x";
    for (auto &n : names)
      n = s;
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char b3() {
  std::array<std::string_view, 2> names;
  {
    std::string s = "x";
    std::fill(names.begin(), names.end(), s);
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char b4() {
  std::string_view names[2];
  {
    std::string s = "x";
    std::string_view *p = names;
    *p = s;
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char b5() {
  std::string_view names[2];
  {
    std::string s = "x";
    auto f = [&] { names[0] = s; };
    f();
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b6(int k) {
  int *ps[2] = {};
  {
    int x = 3;
    ps[0] = &x;
  }
  return *ps[0]; // expected-error {{'ps' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct Tok {
  std::string_view text;
  int kind;
};
int ok1(const std::string &s) {
  std::string_view parts[4];
  int n = 0;
  for (std::size_t i = 0; i < s.size() && n < 4; ++i)
    parts[n++] = std::string_view(s).substr(i, 1);
  int t = 0;
  for (int i = 0; i < n; ++i)
    t += parts[i].size();
  return t;
}
int ok2() {
  const char *names[] = {"a", "b"};
  int t = 0;
  for (const char *n : names)
    t += n[0];
  return t;
}
int ok3() {
  int a = 1, b = 2;
  int *ps[] = {&a, &b};
  for (int *p : ps)
    *p += 1;
  return *ps[0] + b;
}
int ok6(const std::string &s) {
  Tok toks[3] = {};
  toks[0] = {s, 1};
  toks[1].text = s;
  toks[1].kind = 2;
  return toks[0].text.size() + toks[1].kind;
}
int ok7() {
  std::vector<int> v{1, 2};
  int *ps[2] = {&v[0], &v[1]};
  return *ps[0];
}
int bad7() {
  std::vector<int> v{1, 2};
  int *ps[2] = {&v[0], &v[1]};
  v.push_back(1);
  return *ps[0]; // expected-error {{'ps' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int bad8() {
  Tok toks[3] = {};
  {
    std::string s = "x";
    toks[0].text = s;
  }
  return toks[0].text[0]; // expected-error {{'toks' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int bad9() {
  Tok toks[3] = {};
  {
    std::string s = "x";
    toks[0] = {s, 1};
  }
  return toks[0].text[0]; // expected-error {{'toks' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int bad10() {
  std::string_view grid[2][2];
  {
    std::string s = "x";
    grid[0][1] = s;
  }
  return grid[0][1][0]; // expected-error {{'grid' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct H {
  std::string_view names[2];
};
int bad11() {
  H h;
  {
    std::string s = "x";
    h.names[0] = s;
  }
  return h.names[0][0]; // expected-error {{'h' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
void bad12(H &h) {
  std::string s = "x";
  h.names[0] = s; // expected-error {{a borrow of 's' is stored in 'h.names[0]', which outlives it [weavec-safe:escape]}}
}
int ok13(int argc, char **argv) {
  char *copy[4];
  for (int i = 0; i < argc && i < 4; ++i)
    copy[i] = argv[i];
  return copy[0][0];
}
using V = std::vector<std::string_view>;
char l8() {
  V names(2);
  {
    std::string s = "x";
    std::ranges::generate(names, [&] { return std::string_view(s); });
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l8b() {
  V names(2);
  {
    std::string s = "x";
    std::ranges::fill(names, s);
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l8c() {
  V names(2);
  {
    std::string s = "x";
    std::ranges::fill(names, std::string_view(s));
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l8d() {
  V names(2);
  {
    std::string s = "x";
    std::string_view w = s;
    std::ranges::replace(names, w, w);
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l8e() {
  V names(2);
  {
    std::string s = "x";
    V o(1);
    o[0] = s;
    std::ranges::swap_ranges(names, o);
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l8f() {
  V names(2);
  {
    std::vector<std::string> s(2);
    std::ranges::transform(
        s, names.begin(), [](std::string &x) -> std::string_view { return x; });
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l8g() {
  std::string_view names[2];
  {
    std::string s = "x";
    std::ranges::generate(names, [&] { return std::string_view(s); });
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l8h() {
  std::string_view names[2];
  {
    std::string s = "x";
    std::ranges::fill(names, s);
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l8i() {
  std::string_view names[2];
  {
    std::string s = "x";
    std::fill(names, names + 2, s);
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l8j() {
  std::string_view names[2];
  {
    std::string s = "x";
    std::fill(std::begin(names), std::end(names), s);
  }
  return names[0][0]; // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
char l8k(std::vector<std::string_view> &names) {
  std::string s = "x";
  std::ranges::fill(names, s); // expected-error {{a borrow of 's' is stored in 'names', which outlives it [weavec-safe:escape]}}
  return 'a';
}
void k6(std::vector<int *> &o) {
  std::ranges::fill(o, nullptr);
}
void k7(std::vector<const char *> &o) {
  std::ranges::fill(o, "x");
}
void k8(std::vector<int *> &o) {
  int x = 0;
  std::fill(o.begin(), o.end(), &x); // expected-error {{a borrow of 'x' is stored in 'o.begin()', which outlives it [weavec-safe:escape]}}
}
void k9(std::vector<int *> &o) {
  int x = 0;
  std::ranges::fill(o, &x); // expected-error {{a borrow of 'x' is stored in 'o', which outlives it [weavec-safe:escape]}}
}
int k10() {
  std::vector<int *> o(2);
  {
    int x = 0;
    std::fill(o.begin(), o.end(), &x);
  }
  return *o[0]; // expected-error {{'o' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
