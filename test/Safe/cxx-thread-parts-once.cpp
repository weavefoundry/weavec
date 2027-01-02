// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046 amendment 63: a cut whose place is computed (`split_at(v,
// std::min(n, v.size()))`) is one cut for the names that it gives.
#include <algorithm>
#include <thread>
#include <vector>
#include <weavec/parts.h>
void one(std::vector<int> &v, std::size_t n) {
  std::vector<std::jthread> team;
  const auto [mine, others] = weavec::split_at(v, n);
  for (const auto part : weavec::chunks(others, n)) team.emplace_back([part] { part[0] = 1; });
  mine[0] = 1;
}
void two(std::vector<int> &v, std::size_t n) {
  std::vector<std::jthread> team;
  const auto [mine, others] = weavec::split_at(v, std::min(n, v.size()));
  for (const auto part : weavec::chunks(others, n)) team.emplace_back([part] { part[0] = 1; });
  mine[0] = 1;
}
void three(std::vector<int> &v, std::size_t n) {
  std::vector<std::jthread> team;
  const auto [mine, others] = weavec::split_at(v, n);
  for (const auto part : weavec::chunks(others, n)) team.emplace_back([part] { part[0] = 1; });
  others[0] = 1; // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}
std::size_t pick();
void four(std::vector<int> &v) {
  std::vector<std::jthread> team;
  for (int k = 0; k < 2; ++k) {
    const auto [low, high] = weavec::split_at(v, pick());
    team.emplace_back([low] { low[0] = 1; }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
    high[0] = 1;
  }
}
void five(std::vector<int> &v) {
  for (int k = 0; k < 2; ++k) {
    const auto [low, high] = weavec::split_at(v, pick());
    std::jthread t([low] { low[0] = 1; });
    high[0] = 1;
  }
}
void six(std::vector<int> &v) {
  const auto [low, high] = weavec::split_at(v, pick());
  const auto [low2, high2] = weavec::split_at(v, pick());
  std::jthread t([low] { low[0] = 1; });
  high2[0] = 1; // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}
void seven(std::vector<int> &v) {
  std::vector<std::jthread> team;
  for (const auto part : weavec::chunks(v, pick())) team.emplace_back([part] { part[0] = 1; });
}
void eight(std::vector<int> &v) {
  std::vector<std::jthread> team;
  for (int k = 0; k < 2; ++k)
    for (const auto part : weavec::chunks(v, pick())) team.emplace_back([part] { part[0] = 1; }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}
void nine(std::vector<int> &v) {
  std::vector<std::jthread> team;
  const auto halves = weavec::split_at(v, v.size() / pick());
  team.emplace_back([a = halves.first] { a[0] = 1; });
  team.emplace_back([a = halves.second] { a[0] = 1; });
}
void ten(std::vector<int> &v) {
  std::vector<std::jthread> team;
  for (const auto part : weavec::chunks(v, pick())) {
    const auto [a, b] = weavec::split_at(part, pick());
    team.emplace_back([a] { a[0] = 1; });
    team.emplace_back([b] { b[0] = 1; });
  }
}
void eleven(std::vector<int> &v) {
  std::vector<std::jthread> team;
  for (const auto part : weavec::chunks(v, pick())) {
    const auto [a, b] = weavec::split_at(part, pick());
    team.emplace_back([a] { a[0] = 1; });
    team.emplace_back([part] { part[0] = 1; }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}
void twelve(std::vector<int> &v) {
  std::vector<std::jthread> team;
  for (int k = 0; k < 2; ++k) {
    const auto [low, high] = weavec::split_at(v, pick());
    high[0] = 1; // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
    if (k == 0) team.emplace_back([low] { low[0] = 1; });
  }
}
// Amendment 65: a parameter that refers to a view, which may be assigned
// between two cuts.
void thirteen(std::span<int> &p, std::size_t n) { auto [m, o] = weavec::split_at(p, n); std::jthread t([o] { o[0] = 1; }); m[0] = 1; }
void fourteen(std::span<int> &&p, std::size_t n) { auto [m, o] = weavec::split_at(p, n); std::jthread t([o] { o[0] = 1; }); m[0] = 1; }
void fifteen(std::span<int> &p) { std::vector<std::jthread> t; for (auto r : weavec::chunks(p, 3)) t.emplace_back([r] { r[0] = 1; }); }
void sixteen(std::span<int> &p) { auto [a, b] = weavec::split_at(p, 3); auto [c, d] = weavec::split_at(b, 3); std::jthread t([c] { c[0] = 1; }); d[0] = 1; a[0] = 2; }
void seventeen(std::span<int> &p, std::size_t n) { auto [m, o] = weavec::split_at(p, n); std::jthread t([o] { o[0] = 1; }); p = p.subspan(1); auto [q, r] = weavec::split_at(p, n); q[0] = 1; } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
void eighteen(std::span<int> &p) { auto [a, b] = weavec::split_at(p, 3); auto [c, d] = weavec::split_at(p, 3); std::jthread t([a] { a[0] = 1; }); d[0] = 1; } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
void nineteen(std::span<int> &p) { std::vector<std::jthread> t; for (int i = 0; i < 3; ++i) for (auto a : weavec::chunks(p, 3)) t.emplace_back([a] { a[0] = 1; }); } // expected-error {{'p' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
