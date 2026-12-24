//===- weavec/cell.h - Shared state checked when it is used -----*- C++ -*-===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// `weavec::cell<T>`: a value that several owners of one thread change
// (RFC 0060). Safe C++ lets a `std::shared_ptr` only read what it points to;
// a `std::shared_ptr<weavec::cell<T>>` may also write it, through `write()`.
//
//   using list = weavec::cell<std::vector<int>>;
//   void add(const std::shared_ptr<list> &to, int n) {
//     to->write()->push_back(n);
//   }
//   int total(const std::shared_ptr<list> &of) {
//     const auto items = of->read(); // a local: the loop reads through it
//     int sum = 0;
//     for (int n : *items)
//       sum += n;
//     return sum;
//   }
//
// Any number of `read()`s are in use at once, or one `write()`. The cell
// counts them, and stops the program at one more that the others exclude, as
// Rust's `RefCell` does. It is not for two threads: there, a class with a
// `std::mutex` is.
//
// The header is plain C++17 and has the same behavior with every compiler.
//
//===----------------------------------------------------------------------===//

#ifndef WEAVEC_CELL_H
#define WEAVEC_CELL_H

#include <utility>

#if defined(__has_cpp_attribute)
#if __has_cpp_attribute(gsl::Pointer)
#define WEAVEC_CELL_VIEW_(TYPE) [[gsl::Pointer(TYPE)]]
#endif
#endif
#ifndef WEAVEC_CELL_VIEW_
#define WEAVEC_CELL_VIEW_(TYPE)
#endif

/* WeaveC reports the message, at the call of `read` or `write`. */
#if defined(__has_builtin)
#if __has_builtin(__builtin_verbose_trap)
#define WEAVEC_CELL_STOP_(MESSAGE) __builtin_verbose_trap("weavec", MESSAGE)
#endif
#endif
#ifndef WEAVEC_CELL_STOP_
#include <cstdlib>
#define WEAVEC_CELL_STOP_(MESSAGE) ::std::abort()
#endif

#if defined(__GNUC__)
#define WEAVEC_CELL_INLINE_ [[gnu::always_inline]] inline
#else
#define WEAVEC_CELL_INLINE_ inline
#endif

namespace weavec {

template <class T>
class cell {
public:
  /// The value, to read. While one is in use, `write()` stops the program.
  class WEAVEC_CELL_VIEW_(T) reader {
  public:
    reader(const reader &other) noexcept : of(other.of) { ++of->uses; }
    reader &operator=(const reader &) = delete;
    ~reader() { --of->uses; }

    [[nodiscard]] const T &operator*() const noexcept { return of->value; }
    [[nodiscard]] const T *operator->() const noexcept { return &of->value; }

  private:
    friend class cell;
    explicit reader(const cell &from) noexcept : of(&from) {}
    const cell *of;
  };

  /// The value, to change. While it is in use, `read()` and `write()` stop
  /// the program.
  class WEAVEC_CELL_VIEW_(T) writer {
  public:
    writer(const writer &) = delete;
    writer &operator=(const writer &) = delete;
    ~writer() { of->uses = 0; }

    [[nodiscard]] T &operator*() const noexcept { return of->value; }
    [[nodiscard]] T *operator->() const noexcept { return &of->value; }

  private:
    friend class cell;
    explicit writer(const cell &from) noexcept : of(&from) {}
    const cell *of;
  };

  cell() = default;
  explicit cell(T from) : value(std::move(from)) {}
  cell(const cell &other) : value(other.get()) {}
  cell &operator=(const cell &other) {
    if (this != &other)
      set(other.get());
    return *this;
  }
  ~cell() = default;

  [[nodiscard]] WEAVEC_CELL_INLINE_ reader read() const {
    if (uses < 0)
      WEAVEC_CELL_STOP_("a weavec::cell is read while it is written");
    ++uses;
    return reader(*this);
  }
  [[nodiscard]] WEAVEC_CELL_INLINE_ writer write() const {
    if (uses < 0)
      WEAVEC_CELL_STOP_("a weavec::cell is written while it is written");
    if (uses > 0)
      WEAVEC_CELL_STOP_("a weavec::cell is written while it is read");
    uses = -1;
    return writer(*this);
  }

  /// A copy of the value.
  [[nodiscard]] WEAVEC_CELL_INLINE_ T get() const { return *read(); }
  /// Another value.
  WEAVEC_CELL_INLINE_ void set(T from) const { *write() = std::move(from); }

private:
  mutable T value{};
  /// The readers in use, or -1 for a writer.
  mutable long uses = 0;
};

} // namespace weavec

#undef WEAVEC_CELL_VIEW_
#undef WEAVEC_CELL_STOP_
#undef WEAVEC_CELL_INLINE_

#endif // WEAVEC_CELL_H
