//===- weavec/parts.h - Parts of one array, for several threads -*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Parts of an array that share no element, so that each may go to a thread of
// its own (RFC 0046, amendment 57). They are `std::span`s:
//
//   void twice(std::vector<int> &values) {
//     std::vector<std::jthread> team;
//     for (const auto part : weavec::chunks(values, 1000))
//       team.emplace_back([part] {
//         for (int &value : part)
//           value *= 2;
//       });
//   }
//
//   const auto [low, high] = weavec::split_at(values, values.size() / 2);
//
//   for (std::size_t i = 0; i < 4; ++i)
//     team.emplace_back([part = weavec::chunk(values, i, size)] { ... });
//
// The rules of Safe C++ know that two parts of one cut are apart. The header is
// plain C++20 and has the same behavior with every compiler.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_PARTS_H
#define WEAVEC_PARTS_H

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <span>
#include <utility>

/* What refers to the elements that it was made of. */
#if defined(__has_cpp_attribute)
#if __has_cpp_attribute(gsl::Pointer)
#define WEAVEC_PARTS_VIEW [[gsl::Pointer]]
#endif
#endif
#ifndef WEAVEC_PARTS_VIEW
#define WEAVEC_PARTS_VIEW
#endif

namespace weavec {

/// A `std::span` of the elements of a `Range`.
template <class Range>
using part_of = std::span<typename decltype(std::span(
    std::declval<Range &>()))::element_type>;

/// The parts of an array, `size` elements each; the last may have fewer.
template <class T>
class WEAVEC_PARTS_VIEW chunk_range {
public:
  class WEAVEC_PARTS_VIEW iterator {
  public:
    using iterator_concept = std::forward_iterator_tag;
    using iterator_category = std::input_iterator_tag;
    using value_type = std::span<T>;
    using difference_type = std::ptrdiff_t;
    using reference = std::span<T>;
    using pointer = void;

    iterator() = default;
    iterator(std::span<T> of, std::size_t each) noexcept
        : rest(of), size(each) {}

    [[nodiscard]] std::span<T> operator*() const noexcept {
      return rest.first(std::min(size, rest.size()));
    }
    iterator &operator++() noexcept {
      rest = rest.subspan(std::min(size, rest.size()));
      return *this;
    }
    iterator operator++(int) noexcept {
      iterator before = *this;
      ++*this;
      return before;
    }
    [[nodiscard]] friend bool operator==(const iterator &a,
                                         const iterator &b) noexcept {
      return a.rest.size() == b.rest.size();
    }
    [[nodiscard]] friend bool operator==(const iterator &at,
                                         std::default_sentinel_t) noexcept {
      return at.rest.empty();
    }

  private:
    std::span<T> rest;
    std::size_t size = 1;
  };

  chunk_range(std::span<T> range, std::size_t size) noexcept
      : of(range), each(std::max<std::size_t>(size, 1)) {}

  [[nodiscard]] iterator begin() const noexcept { return iterator(of, each); }
  [[nodiscard]] std::default_sentinel_t end() const noexcept { return {}; }
  /// How many parts there are.
  [[nodiscard]] std::size_t size() const noexcept {
    return of.size() / each + (of.size() % each != 0 ? 1 : 0);
  }

private:
  std::span<T> of;
  std::size_t each;
};

/// The elements of `range` before the one at `at`, and the others. (`at` is no
/// more than its size, or the program stops.)
template <class Range>
[[nodiscard]] auto split_at(Range &&range, std::size_t at)
    -> std::pair<part_of<Range>, part_of<Range>> {
  const part_of<Range> all(range);
  return {all.first(at), all.subspan(at)};
}

/// The parts of `range`, `size` elements each (at least 1); the last may have
/// fewer.
template <class Range>
[[nodiscard]] auto chunks(Range &&range, std::size_t size)
    -> chunk_range<typename part_of<Range>::element_type> {
  return {part_of<Range>(range), size};
}

/// The part at `index` of those that `chunks(range, size)` gives; empty where
/// there is none.
template <class Range>
[[nodiscard]] auto chunk(Range &&range, std::size_t index, std::size_t size)
    -> part_of<Range> {
  const part_of<Range> all(range);
  const std::size_t each = std::max<std::size_t>(size, 1);
  if (index > all.size() / each)
    return all.first(0);
  const part_of<Range> rest = all.subspan(index * each);
  return rest.first(std::min(each, rest.size()));
}

} // namespace weavec

#undef WEAVEC_PARTS_VIEW

#endif // WEAVEC_PARTS_H
