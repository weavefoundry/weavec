// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 193: a pointer that the library takes as an iterator is a
// place that only a function which writes stores anything in.
#include <algorithm>
#include <array>
#include <iterator>
#include <memory>
#include <numeric>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>
std::vector<std::string> a(int argc, char **argv) { return {argv + 1, argv + argc}; }
std::vector<std::string> b(int argc, char **argv) { return std::vector<std::string>(argv + 1, argv + argc); }
std::vector<std::string> c(int argc, char **argv) { std::vector<std::string> v(argv + 1, argv + argc); return v; }
std::vector<std::string> d(int argc, char **argv) { std::vector<std::string> v; for (int i = 1; i < argc; ++i) v.push_back(argv[i]); return v; }
std::vector<std::string> e(int argc, char **argv) { std::vector<std::string> v; for (char *s : std::span(argv, argc)) v.emplace_back(s); return v; }
std::vector<int> f(const int *p, int n) { return {p, p + n}; }
std::vector<int> g(const int *p, int n) { return std::vector<int>(p, p + n); }
std::string h(const char *p, int n) { return {p, p + n}; }
std::string i(const char *p, int n) { return std::string(p, p + n); }
std::vector<std::string_view> j(int argc, char **argv) { return {argv + 1, argv + argc}; }
int k(int argc, char **argv);
int main(int argc, char **argv) { std::vector<std::string> args(argv + 1, argv + argc); const std::span rest(argv, argc); std::vector<std::string_view> v(argv + 1, argv + argc); return int(args.size() + rest.size() + v.size()) + k(argc, argv); }
std::string n(int);
void p1(std::string_view *a, int c, const std::string &s) { std::fill(a, a + c, std::string_view(s)); } // expected-error {{the address of 's' is kept by 'a', and 'p1' only borrows it [weavec-safe:escape]}}
void p2(std::string_view *a, const std::vector<std::string> &s) { std::copy(s.begin(), s.end(), a); } // expected-error {{'a' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
int p3() { std::string_view a[4]; { std::string s = n(1); std::fill(a, a + 4, std::string_view(s)); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int p4() { std::string_view a[4]; { std::vector<std::string> s{n(1)}; std::copy(s.begin(), s.end(), a); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int p5() { std::string_view a[4]; { std::string s[2]; std::copy(s, s + 2, a); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int p6() { std::string_view a[4]; { std::string s[2]; std::copy(std::begin(s), std::end(s), std::begin(a)); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int p7() { std::string_view a[4]; { std::string s[2]; std::transform(s, s + 2, a, [](const std::string &x) { return std::string_view(x); }); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int p8() { std::array<std::string_view, 4> a; { std::string s[2]; std::transform(s, s + 2, a.data(), [](const std::string &x) { return std::string_view(x); }); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int p9() { std::string_view a[4]; { std::string s = n(1); std::replace(a, a + 4, std::string_view(), std::string_view(s)); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pa() { std::string_view a[4]; { std::string s = n(1); std::fill_n(a, 2, std::string_view(s)); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pb() { std::string_view a[4]; { std::string s = n(1); std::generate(a, a + 4, [&] { return std::string_view(s); }); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pc() { std::string_view a[4]; { std::string s = n(1); std::string_view b[4]{s}; std::swap_ranges(a, a + 4, b); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pd() { std::string_view a[4]; { std::string s = n(1); std::string_view b[4]{s}; std::move(b, b + 4, a); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pe() { std::string_view a[4]; { std::string s = n(1); std::string_view b[4]{s}; std::copy_backward(b, b + 4, a + 4); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pf() { std::string_view a[4]; { std::string s = n(1); std::string_view b[4]{s}; std::partial_sum(b, b + 4, a, [](auto x, auto) { return x; }); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pg() { std::string_view a[4]; { std::string s = n(1); std::string_view b[4]{s}; std::merge(b, b + 4, b, b + 4, a); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int ph() { std::string_view a[4]; { std::string s = n(1); std::string_view b[4]{s}; std::iter_swap(a, b); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pi() { std::string_view a[4]; { std::string s = n(1); std::uninitialized_fill(a, a + 4, std::string_view(s)); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pj() { std::string_view a[4]; { std::string s = n(1); std::construct_at(a, s); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pl() { std::string_view a[4]; { std::string s = n(1); std::ranges::fill(a, std::string_view(s)); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pm() { std::string_view a[4]; { std::string s = n(1); std::ranges::fill(a, a + 4, std::string_view(s)); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pn() { std::string_view a[4]; { std::string s = n(1); std::string_view b[4]{s}; std::ranges::copy(b, b + 4, a); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int po() { std::string_view a[4]; { std::string s = n(1); std::vector<std::string_view> b{s}; std::ranges::copy(b, a); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pq() { std::string_view a[4]; { std::string s = n(1); std::vector<std::string_view> b{s}; std::ranges::replace(a, std::string_view(), std::string_view(s)); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
int pr() { std::string_view a[4]; { std::string s = n(1); std::vector<std::string_view> b{s}; std::sample(b.begin(), b.end(), a, 2, std::minstd_rand()); } return int(a[0].size()); } // expected-error {{'a' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
