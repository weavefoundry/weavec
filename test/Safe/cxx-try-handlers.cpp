// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0044 §10, amendment 25: a handler is reached from each constructor,
// destructor and call of its `try` block that may throw, with what had ended.
#include <weavec/generator.h>
#include <weavec/task.h>
#include <map>
#include <mutex>
#include <functional>
#include <span>
#include <string>
#include <string_view>
using weavec::generator;
using weavec::run;
using weavec::task;
#include <thread>
struct Store { std::vector<std::string> names; };
void sink(std::string_view s);
void may();
void t1(Store &s) {
  std::string_view v = s.names.at(0);
  try { s.names.clear(); may(); } catch (const std::exception &e) { sink(v); } // expected-error {{'v' points into 's.names', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void t2(Store &s) {
  std::string_view v = s.names.at(0);
  try { may(); s.names.clear(); } catch (const std::exception &e) { sink(v); } // expected-error {{'v' points into 's.names', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
task<int> t3(Store &s) {
  std::string_view v = s.names.at(0);
  try { co_await weavec::yield(); may(); } catch (const std::exception &e) { sink(v); } // expected-error {{'v' points into 's', which may change during the suspension here [weavec-safe:stale-borrow]}}
  co_return 1;
}

namespace constructed {
void sink(std::string_view s);
struct T { explicit T(int); };
struct D { D(); ~D() noexcept(false); };
struct Op { int operator+(int) const; explicit operator bool() const; };
void c1(std::vector<std::string> names) {
  std::string_view v = names.at(0);
  names.clear();
  try { T t(1); } catch (const std::exception &e) { sink(v); } // expected-error {{'v' points into 'names', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void c2(std::vector<std::string> names) {
  std::string_view v = names.at(0);
  names.clear();
  try { auto t = std::make_unique<T>(1); } catch (const std::exception &e) { sink(v); } // expected-error {{'v' points into 'names', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void c3(std::vector<std::string> names) {
  std::string_view v = names.at(0);
  try { names.clear(); T t(1); } catch (const std::exception &e) { sink(v); } // expected-error {{'v' points into 'names', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void c4(std::vector<std::string> names) {
  std::string_view v = names.at(0);
  names.clear();
  try { throw T(1); } catch (const T &e) { sink(v); } // expected-error {{'v' points into 'names', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void c5(std::vector<std::string> names) {
  std::string_view v = names.at(0);
  names.clear();
  try { D d; } catch (const T &e) { sink(v); } // expected-error {{'v' points into 'names', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void c6(std::vector<std::string> names) {
  std::string_view v = names.at(0);
  names.clear();
  try { new T(1); } catch (const T &e) { sink(v); } // expected-error {{'new' makes a block no object owns [weavec-safe:raw-owner]}} // expected-error {{'v' points into 'names', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void c7(std::vector<std::string> names, const Op &o) {
  std::string_view v = names.at(0);
  names.clear();
  try { if (o) return; } catch (const T &e) { sink(v); } // expected-error {{'v' points into 'names', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void c8(std::vector<std::string> names) {
  std::string_view v = names.at(0);
  names.clear();
  try { const std::string t("x"); } catch (const T &e) { sink(v); } // expected-error {{'v' points into 'names', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
}
