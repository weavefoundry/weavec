// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 234: a member function that keeps what it is given, given
// what its own object owns, from inside the class and from outside.
#include <span>
#include <vector>
#include <weavec.h>
class C {
public:
  void a2() { keep(vec_); vec_.push_back(1); s_[0] = 1; } // expected-error {{'this->s_' would point into 'vec_', a part of the same object [weavec-safe:escape]}}
  void keep(std::vector<int> &WEAVEC_ESCAPES a) { s_ = std::span<int>(a); }
  std::vector<int> vec_;
  std::span<int> s_;
};
int f1() { C c; { std::vector<int> v(3); c.keep(v); } return c.s_[0]; } // expected-error {{'c' points into 'v', whose lifetime has ended [weavec-safe:stale-borrow]}}
int f2() { C c; std::vector<int> v(3); c.keep(v); v.push_back(1); return c.s_[0]; } // expected-error {{'c' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
int f3() { C c; c.keep(c.vec_); c.vec_.push_back(1); return c.s_[0]; } // expected-error {{'c' points into 'c.vec_', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
