// RFC 0052 amendment 21: moving from an element, by its place or by a
// std::move_iterator, ends the borrows into it; and a view swapped with one a
// temporary owns points where that one did.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>
void see(std::string_view s);
struct P {
  std::string s;
};
void a(std::vector<std::string> &v) {
  std::string_view sv = v[0];
  std::string t = std::move(v[0]);
  see(sv); // expected-error {{'sv' points into 'v', and 'v[0]' was moved [weavec-safe:stale-borrow]}}
}
void b(std::vector<P> &v) {
  std::string_view sv = v[0].s;
  std::string t = std::move(v[0].s);
  see(sv); // expected-error {{'sv' points into 'v', and 'v[0].s' was moved [weavec-safe:stale-borrow]}}
}
void c(std::vector<P> &v) {
  std::string_view sv = v[0].s;
  P t = std::move(v[0]);
  see(sv); // expected-error {{'sv' points into 'v', and 'v[0]' was moved [weavec-safe:stale-borrow]}}
}
void d(P *p) {
  std::string_view sv = p->s;
  std::string t = std::move(p->s);
  see(sv); // expected-error {{'sv' points into 'p.s', which was moved [weavec-safe:stale-borrow]}}
}
void e(std::vector<std::unique_ptr<P>> &v) {
  P *p = v[0].get();
  auto t = std::move(v[0]);
  see(p->s);
}
void f(std::vector<std::string> &v) {
  std::string_view sv = v[0];
  auto it = std::make_move_iterator(v.begin());
  std::string t = *it;
  see(sv); // expected-error {{'sv' points into 'v', and 'it' was moved [weavec-safe:stale-borrow]}}
}
void g(std::vector<std::string> &v) {
  std::string_view sv = v[0];
  std::vector<std::string> w(std::make_move_iterator(v.begin()),
                             std::make_move_iterator(v.end()));
  see(sv); // expected-error {{'sv' points into 'v', and 'std::make_move_iterator(v.begin())' was moved [weavec-safe:stale-borrow]}}
}
void h(std::vector<std::string> &v, std::vector<std::string> &w) {
  std::string_view sv = v[0];
  w.insert(w.end(), std::make_move_iterator(v.begin()),
           std::make_move_iterator(v.end()));
  see(sv); // expected-error {{'sv' points into 'v', and 'std::make_move_iterator(v.begin())' was moved [weavec-safe:stale-borrow]}}
}
void i(std::vector<std::unique_ptr<P>> &v, std::vector<std::unique_ptr<P>> &w) {
  P *p = v[0].get();
  w.insert(w.end(), std::make_move_iterator(v.begin()),
           std::make_move_iterator(v.end()));
  see(p->s);
}
#ifdef __cpp_lib_ranges_as_rvalue
void j(std::vector<std::string> &v) {
  std::string_view sv = v[0];
  for (std::string s : v | std::views::as_rvalue)
    see(s);
  see(sv); // #as_rvalue
  // expected-error@#as_rvalue {{'sv' points into 'v', and '__begin1' was moved [weavec-safe:stale-borrow]}}
}
#endif
void k(std::vector<std::string> &v, std::vector<std::string> &w) {
  std::string_view sv = v[0];
  std::copy(std::make_move_iterator(v.begin()),
            std::make_move_iterator(v.end()), std::back_inserter(w));
  see(sv); // expected-error {{'sv' points into 'v', and 'std::make_move_iterator(v.begin())' was moved [weavec-safe:stale-borrow]}}
}
void l(std::vector<std::string> &v, std::vector<std::string> &w) {
  std::string_view sv = v[0];
  auto a = std::make_move_iterator(v.begin());
  auto z = std::make_move_iterator(v.end());
  if (a != z)
    ++a;
  see(sv);
  w.assign(a, z);
}
thread_local std::string_view kept;
void m(std::string_view out) {
  std::string s = "x";
  std::string_view w = s;
  std::swap(out, *std::make_unique<std::string_view>(w));
  kept = out; // expected-error {{a borrow is stored in the global 'kept', which outlives every function [weavec-safe:escape]}}
}
std::string_view n() {
  std::string s = "x";
  std::string_view out;
  std::swap(out, *std::make_unique<std::string_view>(s));
  return out; // expected-error {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
}
std::string o(std::vector<std::string> &v) {
  auto &s = v[0];
  std::string t = std::move(v[0]);
  s = "again";
  return t + s;
}
std::string q(std::vector<P> &v) {
  auto &s = v[0];
  std::string t = std::move(s.s);
  s.s = "again";
  return t + s.s;
}
void r(std::vector<std::string> &v) {
  for (auto it = v.begin(); it != v.end(); ++it) {
    std::string t = std::move(*it);
    see(t);
  }
}
