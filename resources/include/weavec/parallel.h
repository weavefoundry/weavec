//===- weavec/parallel.h - Work on a range in several threads --*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Loops over arrays that run in several threads (RFC 0075). Each function
// returns when all of its threads have ended:
//
//   weavec::parallel_for_each(images, [](Image &image) { image.blur(); });
//   std::vector<int> sizes = weavec::parallel_map(
//       names, [](const std::string &name) { return (int)name.size(); });
//   long sum = weavec::parallel_reduce(
//       sizes, 0L, [](int size) { return (long)size; }, std::plus<>());
//   weavec::parallel_sort(sizes);
//   weavec::parallel_chunks(pixels, width,
//       [](std::size_t y, std::span<int> row) { fill(row, y); });
//   weavec::parallel_invoke([&] { a.load(); }, [&] { b.load(); });
//
// Nothing here is trusted: it is Safe C++, checked with the code that includes
// it, and so is each lambda that it is given. One may change its argument, what
// is atomic, and a struct whose lock it takes, and nothing else that it shares
// with the other threads.
//
// There is a thread for each processor, one of which is the caller's. If `f`
// throws, the others finish their parts, and the caller gets one of the
// exceptions. The header is plain C++20 and does the same with every compiler.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_PARALLEL_H
#define WEAVEC_PARALLEL_H

#include <weavec.h>

#include <algorithm>
#include <cstddef>
#include <functional>
#include <future>
#include <ranges>
#include <span>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include <weavec/parts.h>

WEAVEC_SAFE_FILE

namespace weavec {

/// An array of any kind: a vector, a span, a `std::array`, a `T[n]`.
template <class Range>
concept parallel_range =
    std::ranges::contiguous_range<Range> && std::ranges::sized_range<Range>;

/// How many threads work at once: one for each processor.
[[nodiscard]] inline std::size_t parallel_threads() noexcept {
  return std::max<std::size_t>(std::thread::hardware_concurrency(), 1);
}

/// The size of the parts that give each thread one of `count` elements.
[[nodiscard]] inline std::size_t parallel_part(std::size_t count) noexcept {
  const std::size_t threads = parallel_threads();
  return std::max<std::size_t>(count / threads + (count % threads != 0 ? 1 : 0),
                               1);
}

/// `f(index, item)` if `f` takes both, else `f(item)`.
template <class F, class T>
decltype(auto) parallel_call(const F &f, std::size_t index, T &item) {
  if constexpr (std::is_invocable_v<const F &, std::size_t, T &>)
    return std::invoke(f, index, item);
  else
    return std::invoke(f, item);
}

/// Calls `f(part)`, a `std::span`, for each part of `size` elements of `range`
/// (the last may have fewer), or `f(i, part)` for the part `i`.
template <class Range, class F>
  requires parallel_range<Range>
void parallel_chunks(Range &&range, std::size_t size, const F &f) {
  const std::size_t count = std::ranges::size(range);
  if (count == 0)
    return;
  // (A thread for several parts, where there are many.)
  const std::size_t each = std::clamp<std::size_t>(size, 1, count);
  const std::size_t parts = parallel_part(count / each + (count % each != 0));
  const std::size_t stretch = parts < count / each ? parts * each : count;
  const auto run = [&f, each](std::size_t from, const auto stretch) {
    for (const auto part : chunks(stretch, each))
      parallel_call(f, from++, part);
  };
  // (The first of them is the caller's.)
  const auto [mine, others] = split_at(range, stretch);
  std::vector<std::future<void>> team;
  std::size_t from = parts;
  for (const auto other : chunks(others, stretch)) {
    team.push_back(std::async(std::launch::async,
                              [&run, from, other] { run(from, other); }));
    from += parts;
  }
  run(0, mine);
  for (std::future<void> &other : team)
    other.get();
}

/// Calls `f(item)`, or `f(i, item)`, for each element of `range`.
template <class Range, class F>
  requires parallel_range<Range>
void parallel_for_each(Range &&range, const F &f) {
  const std::size_t size = parallel_part(std::ranges::size(range));
  parallel_chunks(range, size, [&f, size](std::size_t which, const auto part) {
    std::size_t index = which * size;
    for (auto &item : part)
      parallel_call(f, index++, item);
  });
}

/// Calls `f(i)` for each `i` below `count`.
template <class F>
void parallel_for(std::size_t count, const F &f) {
  const std::size_t size = parallel_part(count);
  std::vector<std::future<void>> team;
  std::size_t from = 0;
  for (; count - from > size; from += size)
    team.push_back(std::async(std::launch::async, [from, size, &f] {
      for (std::size_t i = from; i < from + size; ++i)
        std::invoke(f, i);
    }));
  for (; from < count; ++from)
    std::invoke(f, from);
  for (std::future<void> &other : team)
    other.get();
}

/// What `f(item)`, or `f(i, item)`, returns for each element of `range`, in
/// their order.
template <class Range, class F>
  requires parallel_range<const Range>
[[nodiscard]] auto parallel_map(const Range &range, const F &f) {
  using Item =
      std::remove_reference_t<std::ranges::range_reference_t<const Range>>;
  using Result = std::remove_cvref_t<decltype(parallel_call(
      f, 0, std::declval<Item &>()))>;
  const std::size_t size = parallel_part(std::ranges::size(range));
  std::vector<std::future<std::vector<Result>>> team;
  std::size_t from = 0;
  for (const auto part : chunks(range, size)) {
    team.push_back(std::async(std::launch::async, [part, from, &f] {
      std::vector<Result> results;
      results.reserve(part.size());
      for (std::size_t index = from; const auto &item : part)
        results.push_back(parallel_call(f, index++, item));
      return results;
    }));
    from += size;
  }
  std::vector<Result> all;
  all.reserve(std::ranges::size(range));
  for (std::future<std::vector<Result>> &other : team) {
    std::vector<Result> results = other.get();
    std::ranges::move(results, std::back_inserter(all));
  }
  return all;
}

/// `join(join(start, f(first)), f(second))` and so on over `range`. Each thread
/// begins with `start` and the results are joined in order, so `start` has to
/// change nothing (0 for a sum) and `join` has to give the same however its
/// calls are grouped.
template <class Range, class T, class F, class Join = std::plus<>>
  requires parallel_range<const Range>
[[nodiscard]] T parallel_reduce(const Range &range, const T &start, const F &f,
                                const Join &join = {}) {
  const std::size_t size = parallel_part(std::ranges::size(range));
  std::vector<std::future<T>> team;
  for (const auto part : chunks(range, size))
    team.push_back(std::async(std::launch::async, [part, start, &f, &join] {
      T result = start;
      for (const auto &item : part)
        result = std::invoke(join, std::move(result), std::invoke(f, item));
      return result;
    }));
  T all = start;
  for (std::future<T> &other : team)
    all = std::invoke(join, std::move(all), other.get());
  return all;
}

/// Sorts `range` as `std::sort` does.
template <class Range, class Less = std::less<>>
  requires parallel_range<Range>
void parallel_sort(Range &&range, const Less &less = {}) {
  const std::size_t count = std::ranges::size(range);
  std::size_t size = parallel_part(count);
  parallel_chunks(range, size, [&less](const auto part) {
    std::sort(part.begin(), part.end(), std::cref(less));
  });
  // (Two sorted parts each are one, until there is one.)
  for (; size < count; size *= 2)
    parallel_chunks(range, size * 2, [&less, size](const auto part) {
      if (part.size() > size)
        std::inplace_merge(part.begin(), part.begin() + std::ptrdiff_t(size),
                           part.end(), std::cref(less));
    });
}

/// Calls `f` in a thread of its own, and `g` in this one.
template <class F, class G>
void parallel_invoke(const F &f, const G &g) {
  std::future<void> other = std::async(std::launch::async, [&f] { f(); });
  g();
  other.get();
}

} // namespace weavec

#endif // WEAVEC_PARALLEL_H
