//===- weavec/generator.h - Values made one at a time ----------*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// `weavec::generator<T>`: what a coroutine returns that gives its values one
// at a time, with `co_yield` (RFC 0073). C++23 has `std::generator`; this one
// is for C++20, and is smaller.
//
//   weavec::generator<int> evens(const std::vector<int> &of) {
//     for (int n : of)
//       if (n % 2 == 0)
//         co_yield n;
//   }
//   int sum(const std::vector<int> &of) {
//     int total = 0;
//     for (int n : evens(of))
//       total += n;
//     return total;
//   }
//
// It is a borrow of what the coroutine was given: here `of` stays as it is
// until the loop ends, or it does not compile. What `*it` names lives until the
// next step. An exception leaves through the loop.
//
// The header is plain C++20 and has the same behavior with every compiler.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_GENERATOR_H
#define WEAVEC_GENERATOR_H

#include <coroutine>
#include <cstddef>
#include <exception>
#include <iterator>
#include <memory>
#include <type_traits>
#include <utility>

namespace weavec {

template <class T>
class [[nodiscard]] generator {
  static_assert(std::is_object_v<T> && !std::is_const_v<T>,
                "a weavec::generator gives values: weavec::generator<int>");

public:
  class promise_type {
  public:
    promise_type() = default;
    promise_type(const promise_type &) = delete;
    promise_type &operator=(const promise_type &) = delete;
    ~promise_type() = default;

    [[nodiscard]] generator get_return_object() noexcept {
      return generator(
          std::coroutine_handle<promise_type>::from_promise(*this));
    }
    [[nodiscard]] std::suspend_always initial_suspend() const noexcept {
      return {};
    }
    [[nodiscard]] std::suspend_always final_suspend() const noexcept {
      return {};
    }
    /// (What is yielded lives in the coroutine until it goes on.)
    std::suspend_always yield_value(const T &value) noexcept {
      given = std::addressof(value);
      return {};
    }
    void return_void() const noexcept {}
    void unhandled_exception() noexcept { error = std::current_exception(); }
    /// A generator awaits nothing.
    void await_transform() = delete;

  private:
    friend class generator;
    const T *given = nullptr;
    std::exception_ptr error;
  };

  class iterator {
  public:
    using iterator_concept = std::input_iterator_tag;
    using value_type = T;
    using difference_type = std::ptrdiff_t;

    iterator(iterator &&other) noexcept
        : of(std::exchange(other.of, nullptr)) {}
    iterator &operator=(iterator &&other) noexcept {
      of = std::exchange(other.of, nullptr);
      return *this;
    }
    iterator(const iterator &) = delete;
    iterator &operator=(const iterator &) = delete;
    ~iterator() = default;

    [[nodiscard]] const T &operator*() const noexcept {
      return *of.promise().given;
    }
    [[nodiscard]] const T *operator->() const noexcept {
      return of.promise().given;
    }
    iterator &operator++() {
      step(of);
      return *this;
    }
    void operator++(int) { step(of); }
    [[nodiscard]] friend bool operator==(const iterator &at,
                                         std::default_sentinel_t) noexcept {
      return !at.of || at.of.done();
    }

  private:
    friend class generator;
    explicit iterator(std::coroutine_handle<promise_type> from) noexcept
        : of(from) {}
    std::coroutine_handle<promise_type> of;
  };

  generator(generator &&other) noexcept
      : of(std::exchange(other.of, nullptr)) {}
  generator &operator=(generator &&other) noexcept {
    if (this != &other) {
      if (of)
        of.destroy();
      of = std::exchange(other.of, nullptr);
    }
    return *this;
  }
  generator(const generator &) = delete;
  generator &operator=(const generator &) = delete;
  ~generator() {
    if (of)
      of.destroy();
  }

  /// The first value: it runs the coroutine up to there. Called once.
  [[nodiscard]] iterator begin() {
    if (of)
      step(of);
    return iterator(of);
  }
  [[nodiscard]] std::default_sentinel_t end() const noexcept { return {}; }

private:
  explicit generator(std::coroutine_handle<promise_type> from) noexcept
      : of(from) {}
  static void step(std::coroutine_handle<promise_type> of) {
    if (!of || of.done())
      return;
    of.resume();
    if (of.done() && of.promise().error)
      std::rethrow_exception(std::exchange(of.promise().error, nullptr));
  }
  std::coroutine_handle<promise_type> of;
};

} // namespace weavec

#endif // WEAVEC_GENERATOR_H
