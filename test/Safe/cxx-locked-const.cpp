// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0046, amendment 40: an object that locks its members may be changed
// through a const path, whatever its members own: no borrow of them outlives the
// lock.

#include <array>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <weavec.h>
class Slot {
public:
  void set(std::string value) { const std::lock_guard lock(mutex_); value_ = std::move(value); }
  std::string get() const { const std::lock_guard lock(mutex_); return value_; }
private:
  mutable std::mutex mutex_;
  std::string value_;
};
class Table {
public:
  explicit Table(std::size_t n) : slots_(std::make_unique<Slot[]>(n)), one_(std::make_unique<Slot>()) {}
  void set(std::size_t i, std::string value) const { slots_[i].set(std::move(value)); }
  void first(std::string value) const { one_->set(std::move(value)); }
  void other(Slot &slot, std::string value) const { slot.set(std::move(value)); }
private:
  const std::unique_ptr<Slot[]> slots_;
  const std::unique_ptr<Slot> one_;
};
// One with no lock: a caller may hold a borrow of what it changes.
class Plain {
public:
  void set(std::string value) { value_ = std::move(value); }
  const std::string &get() const { return value_; }
private:
  std::string value_;
};
class Plains {
public:
  explicit Plains(std::size_t n) : slots_(std::make_unique<Plain[]>(n)) {}
  void set(std::size_t i, std::string value) const { slots_[i].set(std::move(value)); } // expected-error {{'this->slots_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  const Plain &at(std::size_t i) const { return slots_[i]; }
private:
  const std::unique_ptr<Plain[]> slots_;
};
// The pointer itself, and what stands beside the lock.
struct Row { std::unique_ptr<Slot> slot; std::vector<int> cells; };
class Rows {
public:
  void clear() const { rows_[0].cells.clear(); } // expected-error {{'this->rows_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  void drop() const { rows_[0].slot.reset(); } // expected-error {{'this->rows_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  explicit Rows(std::size_t n) : rows_(std::make_unique<Row[]>(n)) {}
private:
  const std::unique_ptr<Row[]> rows_;
};
