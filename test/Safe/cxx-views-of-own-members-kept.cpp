// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 234: a view of a member that a helper stores in another
// member is one of the same object, as it is where no helper does it.
#include <array>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
class A {
public:
  void a1() { s_ = std::span<int>(arr_); } // expected-error {{'this->s_' would point into 'arr_', a part of the same object [weavec-safe:escape]}}
  void a2() { keep(arr_); } // expected-error {{'this->s_' would point into 'arr_', a part of the same object [weavec-safe:escape]}}
  void a3() { keep(vec_); } // expected-error {{'this->s_' would point into 'vec_', a part of the same object [weavec-safe:escape]}}
  void a4() { note(text_); } // expected-error {{'this->v_' would point into 'text_', a part of the same object [weavec-safe:escape]}}
  void a5() { v_ = text_; } // expected-error {{'this->v_' would point into 'text_', a part of the same object [weavec-safe:escape]}}
  int sum() const { return s_[0]; }
private:
  void keep(std::array<int, 3> &WEAVEC_ESCAPES a) { s_ = std::span<int>(a); }
  void keep(std::vector<int> &WEAVEC_ESCAPES a) { s_ = std::span<int>(a); }
  void note(const std::string &WEAVEC_ESCAPES a) { v_ = a; }
  std::array<int, 3> arr_{};
  std::vector<int> vec_;
  std::span<int> s_;
  std::string text_;
  std::string_view v_;
};
class B {
public:
  void a2() { keep(vec_); } // expected-error {{'this->s_' would point into 'vec_', a part of the same object [weavec-safe:escape]}}
  void a4() { note(text_); } // expected-error {{'this->v_' would point into 'text_', a part of the same object [weavec-safe:escape]}}
  int sum() const { return s_[0]; }
private:
  void keep(std::vector<int> &WEAVEC_ESCAPES a) { s_ = std::span<int>(a); }
  void note(const std::string &WEAVEC_ESCAPES a) { v_ = a; }
  std::vector<int> vec_;
  std::span<int> s_;
  std::string text_;
  std::string_view v_;
};
class C {
public:
  void a2() { keep(vec_); vec_.push_back(1); s_[0] = 1; } // expected-error {{'this->s_' would point into 'vec_', a part of the same object [weavec-safe:escape]}}
  C() = default; C(const C &) = delete; C &operator=(const C &) = delete;
private:
  void keep(std::vector<int> &WEAVEC_ESCAPES a) { s_ = std::span<int>(a); }
  std::vector<int> vec_;
  std::span<int> s_;
};
