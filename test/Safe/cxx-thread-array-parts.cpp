// RUN: %weavec_cxx %cxx_threads -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046, amendment 57: threads of one function may have parts of one array at
// the same time, if they were made so that no two share an element: the halves
// of `weavec::split_at`, the parts of `weavec::chunks` and `weavec::chunk`, what
// `first(n)` and `subspan(n)` give, and `subspan(i * size, size)` in the turns of
// a loop.

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <future>
#include <numeric>
#include <span>
#include <thread>
#include <vector>
#include <weavec/parts.h>

void work(std::span<int> v);
int total(std::span<const int> v);
using Team = std::vector<std::jthread>;

void halves(std::span<int> v) {
  const auto left = v.first(v.size() / 2);
  const auto right = v.subspan(v.size() / 2);
  std::jthread t([left] { work(left); });
  work(right);
}

void halves2(std::vector<int> &v) {
  const std::size_t mid = v.size() / 2;
  const auto [low, high] = weavec::split_at(v, mid);
  std::jthread t([low] { work(low); });
  work(high);
}

void halves3(std::vector<int> &v, std::size_t mid) {
  std::jthread t([low = std::span(v).first(mid)] { work(low); });
  work(std::span(v).subspan(mid));
}

void halves4(std::vector<int> &v, std::size_t mid) {
  const auto parts = weavec::split_at(v, mid);
  std::jthread t([low = parts.first] { work(low); });
  work(parts.second);
}

void nested(std::vector<int> &v, std::size_t a, std::size_t b) {
  const auto rest = std::span(v).subspan(a);
  std::jthread t([low = std::span(v).first(a)] { work(low); });
  std::jthread u([mid = rest.first(b)] { work(mid); });
  work(rest.subspan(b));
}

void chunked(std::vector<int> &v) {
  Team team;
  for (const auto part : weavec::chunks(v, 100))
    team.emplace_back([part] { work(part); });
}

void chunked2(std::vector<int> &v) {
  Team team;
  const std::size_t size = (v.size() + 3) / 4;
  for (std::size_t i = 0; i < 4; ++i) {
    const auto part = weavec::chunk(v, i, size);
    if (part.empty())
      break;
    part[0] = 1;
    team.emplace_back([part] { work(part); });
  }
}

void chunked3(std::vector<int> &v) {
  Team team;
  const std::size_t size = (v.size() + 3) / 4;
  for (int i = 0; i < 4; ++i)
    team.emplace_back([part = weavec::chunk(v, static_cast<std::size_t>(i), size)] { work(part); });
}

void chunked4(std::vector<int> &v) {
  Team team;
  const std::size_t size = (v.size() + 3) / 4;
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([&v, i, size] { work(weavec::chunk(v, i, size)); });
}

void subspans(std::vector<int> &v) {
  std::array<int, 4> sums{};
  Team team;
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([part = weavec::chunk(v, i, 25), &sum = sums[i]] { sum = total(part); });
  team.clear();
  (void)total(sums);
}

int futures(std::vector<int> &v) {
  std::vector<std::future<int>> parts;
  for (const auto part : weavec::chunks(v, 100))
    parts.push_back(std::async(std::launch::async, [part] { work(part); return total(part); }));
  int sum = 0;
  for (auto &part : parts)
    sum += part.get();
  return sum + total(v);
}

class Grid {
public:
  void step(std::size_t workers) {
    const std::size_t size = (cells_.size() + workers - 1) / workers;
    {
      Team team;
      for (std::size_t k = 0; k < workers; ++k) {
        const auto out = weavec::chunk(next_, k, size);
        team.emplace_back([this, out, from = k * size] {
          for (std::size_t i = 0; i < out.size(); ++i)
            out[i] = around(from + i);
        });
      }
    }
    cells_.swap(next_);
  }

private:
  int around(std::size_t i) const { return cells_[i] + 1; }
  std::vector<int> cells_, next_;
};
// Wrong ones.
void w1(std::span<int> v) {
  const auto left = v.first(v.size() / 2);
  const auto right = v.subspan(v.size() / 2 - 1);
  std::jthread t([left] { work(left); });
  work(right); // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void w2(std::vector<int> &v, std::size_t mid) {
  const auto [low, high] = weavec::split_at(v, mid);
  std::jthread t([low] { work(low); });
  work(low); // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void w3(std::vector<int> &v, std::size_t mid) {
  const auto [low, high] = weavec::split_at(v, mid);
  std::jthread t([low] { work(low); });
  v[0] = 1; // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void w4(std::vector<int> &v, std::size_t mid) {
  const auto left = std::span(v).first(mid);
  ++mid;
  const auto right = std::span(v).subspan(mid);
  std::jthread t([left] { work(left); });
  work(right); // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void w5(std::vector<int> &v) {
  Team team;
  for (const auto part : weavec::chunks(v, 100)) {
    team.emplace_back([part] { work(part); });
    work(part); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void w6(std::vector<int> &v) {
  Team team;
  for (const auto part : weavec::chunks(v, 100)) {
    team.emplace_back([part] { work(part); });
    team.emplace_back([part] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void w7(std::vector<int> &v) {
  Team team;
  for (int j = 0; j < 2; ++j)
    for (const auto part : weavec::chunks(v, 100))
      team.emplace_back([part] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}

void w8(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    const std::size_t size = 10 - i;
    team.emplace_back([part = weavec::chunk(v, i, size)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void w9(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([part = weavec::chunk(v, i / 2, 10)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}

void w10(std::vector<int> &v) {
  Team team;
  for (int j = 0; j < 2; ++j)
    for (std::size_t i = 0; i < 4; ++i)
      team.emplace_back([part = weavec::chunk(v, i, 10)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}

void w11(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([part = weavec::chunk(v, i, 10)] { work(part); });
  (void)v[0]; // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}

void w12(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([part = weavec::chunk(v, i, 10)] { work(part); });
  v.clear(); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}

void w13(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    const auto all = std::span(v);
    team.emplace_back([part = weavec::chunk(v, i, 10)] { work(part); });
    all[0] = 1; // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void w14(std::vector<int> &v, bool more) {
  Team team;
  std::size_t m = 3;
  while (more) {
    const std::size_t n = m++;
    team.emplace_back([part = std::span(v).first(n)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
    work(std::span(v).subspan(n));
  }
}

void w15(std::vector<int> &v, int more) {
  Team team;
  while (more-- > 0) {
    const std::size_t n = static_cast<std::size_t>(more);
    const auto [low, high] = weavec::split_at(v, n);
    work(high); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
    team.emplace_back([low] { work(low); });
  }
}

void w16(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    const auto row = weavec::chunk(v, i, 100);
    for (std::size_t j = 0; j < 4; ++j)
      team.emplace_back([part = weavec::chunk(row, j, 25)] { work(part); });
  }
}

void w17(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    const auto row = weavec::chunk(v, i, 100);
    for (std::size_t j = 0; j < 4; ++j) {
      team.emplace_back([part = weavec::chunk(row, j, 25)] { work(part); });
      work(row); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
    }
  }
}

void w18(std::vector<int> &v) {
  auto left = std::span(v).first(3);
  const auto right = std::span(v).subspan(3);
  std::jthread t([right] { work(right); });
  left = v; // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  work(left);
}

void w19(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([&v, i] { work(weavec::chunk(v, i, 10)); v[0] = 1; }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}

void w20(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    team.emplace_back([part = weavec::chunk(v, i, 10)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
    team.emplace_back([&v, i] { v[i] = 1; }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void w21(std::vector<int> &v, std::vector<int> &w) {
  std::jthread t([part = std::span(v).first(3)] { work(part); });
  work(std::span(w).subspan(3));
}

// Loops that run again, numbers that change, parts of members.
void a1(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([part = weavec::chunk(v, i, 10)] { work(part); });
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([part = weavec::chunk(v, i, 20)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}

void a2(std::vector<int> &v) {
  Team team;
  for (int j = 0; j < 2; ++j)
    for (std::size_t i = 0; i < 4; ++i)
      team.emplace_back([&v, i] { v[i] = 1; }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}

void a3(std::vector<int> &v) {
  Team team;
  for (int j = 0; j < 2; ++j)
    for (std::size_t i = 0; i < 4; ++i)
      team.emplace_back([&v, i] { work(weavec::chunk(v, i, 3)); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}

void a4(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    team.emplace_back([&v, i] { v[i] = 1; }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
    if (i == 2)
      i = 0;
  }
}

void a5(std::vector<int> &v) {
  Team team;
  std::size_t size = 10;
  for (std::size_t i = 0; i < 4; ++i) {
    team.emplace_back([part = weavec::chunk(v, i, size)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
    --size;
  }
}

void a6(std::vector<int> &v, std::vector<int> &w) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    team.emplace_back([part = weavec::chunk(v, i, w.size())] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
    w.pop_back();
  }
}

void a7(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([part = weavec::chunk(v, i, 10)] { work(part); });
  const std::vector<int> &same = v; // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  (void)total(same);
}

void a8(std::vector<int> &v) {
  std::span<int> all = v;
  std::jthread t([part = all.first(3)] { work(part); });
  std::jthread u([part = std::span(v).subspan(2)] { work(part); }); // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void a9(std::vector<int> &v, std::vector<int> &w) {
  std::span<int> all = v;
  std::jthread t([part = all.first(3)] { work(part); });
  all = w; // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  work(all.subspan(1)); // expected-error {{'w' is changed while the thread 't' may be changing 'v', which may be the same object [weavec-safe:thread-lent]}}
  all = v;
  work(all);
}

void a10(std::vector<int> &v) {
  Team team;
  for (const auto part : weavec::chunks(v, 10)) {
    const auto [low, high] = weavec::split_at(part, 5);
    team.emplace_back([low] { work(low); });
    team.emplace_back([high] { work(high); });
  }
}

void a11(std::vector<int> &v) {
  Team team;
  for (const auto part : weavec::chunks(v, 10)) {
    const auto [low, high] = weavec::split_at(part, 5);
    team.emplace_back([low] { work(low); });
    work(high);
    work(low); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void a12(std::vector<int> &v) {
  const auto [low, high] = weavec::split_at(v, 5);
  const auto [low2, high2] = weavec::split_at(v, 6);
  std::jthread t([low] { work(low); });
  std::jthread u([high2] { work(high2); }); // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void a13(std::vector<int> &v) {
  const auto [low, high] = weavec::split_at(v, 5);
  const auto [low2, high2] = weavec::split_at(v, 5);
  std::jthread t([low] { work(low); });
  std::jthread u([high2] { work(high2); });
}

class Members {
public:
  void f() {
    std::jthread t([part = std::span(cells_).first(3)] { work(part); });
    cells_[4] = 1; // expected-error {{'cells_' is changed while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  }
  void g() {
    std::jthread t([part = std::span(cells_).first(3)] { work(part); });
    work(std::span(cells_).subspan(3));
    count_ = 1;
  }
  void h() {
    std::jthread t([part = std::span(cells_).first(3)] { work(part); });
    work(std::span(cells_).subspan(2)); // expected-error {{'cells_' is changed while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  }
  void i() {
    std::jthread t([part = std::span(cells_).first(3)] { work(part); });
    clear(); // expected-error {{'*this' is changed while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  }
  void clear() { cells_.clear(); }

private:
  std::vector<int> cells_;
  int count_ = 0;
};
void a14(std::array<int, 8> &v) {
  std::jthread t([part = std::span(v).first<4>()] { work(part); });
  work(std::span(v).subspan<4>());
}

void a15(std::array<int, 8> &v) {
  std::jthread t([part = std::span(v).first<4>()] { work(part); });
  work(std::span(v).subspan<3>()); // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void a16() {
  std::vector<int> v(100);
  Team team;
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([part = weavec::chunk(v, i, 25)] { work(part); });
  team.clear();
  (void)total(v);
}

void a17(std::vector<int> &v, std::size_t n) {
  Team team;
  while (n != 0) {
    const auto rest = std::span(v).first(n);
    team.emplace_back([rest] { work(rest); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
    n /= 2;
  }
}

void a18(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    std::size_t k = i;
    k = 0;
    team.emplace_back([part = weavec::chunk(v, k, 25)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void a19(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    const std::size_t k = i * 2;
    team.emplace_back([part = weavec::chunk(v, k, 25)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void a20(std::vector<int> &v) {
  auto [low, high] = weavec::split_at(v, 5);
  std::jthread t([low] { work(low); });
  work(high);
}

void a21(std::vector<int> &v) {
  auto [low, high] = weavec::split_at(v, 5);
  high = low;
  std::jthread t([low] { work(low); });
  work(high); // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void a22(std::vector<int> &v) {
  auto parts = weavec::split_at(v, 5);
  std::jthread t([low = parts.first] { work(low); });
  work(parts.second);
}

void a23(std::vector<int> &v) {
  auto parts = weavec::split_at(v, 5);
  parts.second = parts.first;
  std::jthread t([low = parts.first] { work(low); });
  work(parts.second); // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void a24(std::vector<int> &v) {
  Team team;
  for (unsigned i = 0; i < 40; i += 2147483648U)
    team.emplace_back([&v, i] { v[i] = 1; }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}

void a25(std::vector<int> &v) {
  std::jthread t([all = std::span(v)] { work(all.first(5)); });
  work(std::span(v).subspan(5)); // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void a26(std::vector<int> &v) {
  auto [low, high] = weavec::split_at(v, 5);
  std::jthread t([&low] { work(low); });
  work(high);
}

void a27(std::vector<int> &v) {
  auto [low, high] = weavec::split_at(v, 5);
  std::jthread t(work, low);
  std::ranges::fill(high, 0);
}

// How a part is named and used.
void b1(std::vector<int> &v) {
  const auto low = std::span(v).first(5);
  const auto high = std::span(v).subspan(5);
  std::jthread t([&] { work(low); });
  work(high);
}

void b2(std::vector<int> &v) {
  auto [low, high] = weavec::split_at(v, 5);
  std::jthread t([&] { work(low); });
  work(high);
}

void b3(std::vector<int> &v) {
  auto [low, high] = weavec::split_at(v, 5);
  std::jthread t(work, low);
  std::ranges::fill(high, 0);
}

void b4(std::vector<int> &v) {
  auto [low, high] = weavec::split_at(v, 5);
  std::thread t(work, low);
  std::ranges::sort(high);
  std::sort(high.begin(), high.end());
  for (int &x : high)
    ++x;
  high[0] = 1;
  t.join();
}

void b5(std::vector<int> &v) {
  auto [low, high] = weavec::split_at(v, 5);
  std::thread t(work, low);
  for (int &x : low) // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
    ++x;
  t.join();
}

void b6(const std::vector<int> &v) {
  auto [low, high] = weavec::split_at(v, 5);
  int a = 0;
  std::thread t([&a, low] { a = total(low); });
  const int b = total(high);
  (void)total(low);
  t.join();
  (void)(a + b);
}

void b7(std::vector<int> &v) {
  const auto half = static_cast<std::ptrdiff_t>(v.size() / 2);
  std::thread t([&v, half] { std::sort(v.begin(), v.begin() + half); });
  std::sort(v.begin() + half, v.end()); // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
  t.join();
}

void b8(std::vector<int> &v) {
  const std::size_t half = v.size() / 2;
  std::thread t([part = std::span(v).first(half)] { std::sort(part.begin(), part.end()); });
  std::ranges::sort(std::span(v).subspan(half));
  t.join();
  std::inplace_merge(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(half), v.end());
}

void b9(std::span<int> data, unsigned count) {
  std::vector<std::thread> team;
  const std::size_t size = (data.size() + count - 1) / count;
  for (unsigned i = 0; i < count; ++i)
    team.emplace_back(work, weavec::chunk(data, i, size));
  for (auto &each : team)
    each.join();
  work(data);
}

void b10(std::span<int> data, unsigned count) {
  std::vector<std::thread> team;
  const std::size_t size = data.size() / count;
  for (unsigned i = 0; i < count; ++i)
    team.emplace_back(work, data.subspan(i * size, size));
  for (auto &each : team)
    each.join();
}

void b11(std::vector<int> &v) {
  auto [low, high] = weavec::split_at(v, 5);
  std::jthread t([&] { work(low); });
  low = high; // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}} // expected-error {{'low' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void b12(std::vector<int> &v) {
  auto [low, high] = weavec::split_at(v, 5);
  std::jthread t([&] { work(low); });
  work(low); // expected-error {{'low' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void b13(std::vector<int> &v) {
  auto low = std::span(v).first(5);
  const auto high = std::span(v).subspan(5);
  std::jthread t([&] { work(low); });
  low = high; // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}} // expected-error {{'low' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

// `v.subspan(i * size, size)`, and the ways to say that the last is shorter.
void d1(std::span<int> data, std::size_t count) {
  Team team;
  const std::size_t size = data.size() / count;
  for (std::size_t i = 0; i < count; ++i)
    team.emplace_back([part = data.subspan(i * size, size)] { work(part); });
}

void d2(std::vector<int> &v, unsigned count) {
  Team team;
  const std::size_t size = (v.size() + count - 1) / count;
  for (unsigned i = 0; i < count; ++i) {
    const std::size_t begin = i * size;
    if (begin >= v.size())
      break;
    const std::size_t length = std::min(size, v.size() - begin);
    team.emplace_back([part = std::span(v).subspan(begin, length)] { work(part); });
  }
}

void d3(std::vector<int> &v, unsigned count) {
  Team team;
  const std::size_t size = (v.size() + count - 1) / count;
  for (unsigned i = 0; i < count; ++i) {
    const std::size_t begin = std::size_t{i} * size;
    const std::size_t end = std::min(begin + size, v.size());
    const std::span<int> part = std::span(v).subspan(begin, end - begin);
    team.emplace_back([part] { work(part); });
  }
}

void d4(std::vector<int> &v) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([part = std::span(v).subspan(i * 5).first(5)] { work(part); });
}

void d5(std::vector<int> &v) {
  std::vector<std::future<int>> team;
  for (std::size_t i = 0; i < 4; ++i)
    team.push_back(std::async(std::launch::async, total, std::span<const int>(v).subspan(i * 5, 5)));
}

void d6(std::vector<int> &v, std::size_t size) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([part = std::span(v).subspan(i * size, size + 1)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}

void d7(std::vector<int> &v, std::size_t size) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i)
    team.emplace_back([part = std::span(v).subspan(i * size, std::max(size, v.size()))] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}

void d8(std::vector<int> &v, int size) {
  Team team;
  for (int i = 0; i < 4; ++i)
    team.emplace_back([part = std::span(v).subspan(i * size, size)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
}

void d9(std::vector<int> &v, std::size_t size) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    const std::size_t begin = i * size;
    const std::size_t end = std::min(begin + size + 1, v.size());
    team.emplace_back([part = std::span(v).subspan(begin, end - begin)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void d10(std::vector<int> &v, std::size_t size) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    std::size_t begin = i * size;
    begin -= 1;
    team.emplace_back([part = std::span(v).subspan(begin, size)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void d11(std::vector<int> &v, std::size_t size) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    const std::size_t begin = i * size;
    team.emplace_back([part = std::span(v).subspan(begin, size)] { work(part); });
    work(weavec::chunk(v, i, size)); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void d12(std::vector<int> &v, std::size_t size) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    const std::size_t begin = i * size;
    for (int j = 0; j < 2; ++j)
      team.emplace_back([part = std::span(v).subspan(begin, size)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void d13(std::span<std::span<int>> v) {
  std::jthread t([part = v.first(3)] { work(part[0]); });
  work(v.subspan(3)[0]); // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void d14(std::vector<std::vector<int>> &v) {
  std::jthread t([part = std::span(v).first(3)] { for (auto &each : part) each.push_back(1); });
  for (auto &each : std::span(v).subspan(3))
    each.push_back(1);
}

void d15(std::vector<int> &v) {
  auto [low, high] = weavec::split_at(v, 4);
  std::jthread t([low] { work(low); });
  for (int &x : high)
    ++x;
  for (int x : low) // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
    (void)x;
}

void d16(std::vector<std::span<int>> &v) {
  std::jthread t([part = std::span(v).first(3)] { work(part[0]); });
  work(v[4]); // expected-error {{'v' is used while the thread 't' may be changing it [weavec-safe:thread-lent]}}
}

void d17(std::vector<int> &v, std::size_t size) {
  Team team;
  for (std::size_t i = 0; i < 4; ++i) {
    const std::size_t end = std::min((i + 1) * size, v.size());
    const std::size_t begin = i * size;
    team.emplace_back([part = std::span(v).subspan(begin, end - begin)] { work(part); });
  }
}

void d18(std::vector<int> &v, unsigned workers) {
  Team team;
  const std::size_t size = v.size() / workers;
  for (unsigned i = 0; i < workers; ++i) {
    const std::size_t begin = i * size;
    const std::size_t end = i + 1 == workers ? v.size() : begin + size;
    team.emplace_back([part = std::span(v).subspan(begin, end - begin)] { work(part); });
  }
}

void d19(std::vector<int> &v, unsigned workers) {
  Team team;
  const std::size_t size = v.size() / workers;
  for (unsigned i = 0; i < workers; ++i) {
    const std::size_t begin = i * size;
    const std::size_t length = (i == workers - 1) ? v.size() - begin : size;
    team.emplace_back([part = std::span(v).subspan(begin, length)] { work(part); });
  }
}

void d20(std::vector<int> &v, unsigned workers) {
  Team team;
  const std::size_t size = v.size() / workers;
  for (unsigned i = 0; i < workers; ++i) {
    const std::size_t begin = i * size;
    const std::size_t end = i == 0 ? v.size() : begin + size;
    team.emplace_back([part = std::span(v).subspan(begin, end - begin)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void d21(std::vector<int> &v, unsigned workers) {
  Team team;
  const std::size_t size = v.size() / workers;
  for (unsigned i = 0; i <= workers; ++i) {
    const std::size_t begin = i * size;
    const std::size_t end = i + 1 == workers ? v.size() : begin + size;
    team.emplace_back([part = std::span(v).subspan(begin, end - begin)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void d22(std::vector<int> &v, unsigned workers, unsigned other) {
  Team team;
  const std::size_t size = v.size() / workers;
  for (unsigned i = 0; i < workers; ++i) {
    const std::size_t begin = i * size;
    const std::size_t end = i + 1 == other ? v.size() : begin + size;
    team.emplace_back([part = std::span(v).subspan(begin, end - begin)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}

void d23(std::vector<int> &v) {
  Team team;
  const std::size_t size = 4;
  for (std::size_t i = 0; i < 4; ++i) {
    const std::size_t begin = i * size;
    const std::size_t end = std::min((i + 2) * size, v.size());
    team.emplace_back([part = std::span(v).subspan(begin, end - begin)] { work(part); }); // expected-error {{'v' is used while the thread 'team' may be changing it [weavec-safe:thread-lent]}}
  }
}
