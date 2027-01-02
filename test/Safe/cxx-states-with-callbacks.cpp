// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 232: a state that a member function is given, beside the
// states that it borrows from and the context that a callback changes.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
struct Context { std::map<std::string, int> counters; std::vector<int> v; };
class State { public: std::string name; State *parent = nullptr; std::function<void(Context &)> f;
  void entered(Context &c) const { if (f) f(c); } };
class M {
public:
  void s1() { int &x = context_.v[0]; enter(*states_.at("a")); x = 1; } // expected-error {{'x' points into 'context_', which 'enter' may have changed [weavec-safe:stale-borrow]}}
  void s2() { int &x = context_.v[0]; go(*states_.at("a")); x = 1; } // expected-error {{'x' points into 'context_', which 'go' may have changed [weavec-safe:stale-borrow]}}
  void s3() { const std::string &x = states_.at("a")->name; go(*states_.at("a")); count_ += (int)x.size(); }
  void s4() { fits(*states_.at("a")); } // expected-error {{'*this->states_.at("a")' points into 'this object', which 'fits' may change through 'this' [weavec-safe:call-alias]}}
  void s5() { up(*states_.at("a")); } // expected-error {{'*this->states_.at("a")', which 'up' may change, is a part of 'this' [weavec-safe:call-alias]}}
private:
  void enter(State &WEAVEC_ESCAPES t) { current_ = &t; current_->entered(context_); }
  void go(State &WEAVEC_ESCAPES t) { enter(t); }
  void fits(State &WEAVEC_ESCAPES t) { const std::string &r = states_.at("b")->name; enter(t); t.name.clear(); count_ += (int)r.size(); }
  void up(State &WEAVEC_ESCAPES t) { const std::string &r = states_.at("b")->name; t.parent->name.clear(); count_ += (int)r.size(); } // expected-error {{'t.parent->name' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
  std::map<std::string, std::unique_ptr<State>> states_;
  State *current_ = nullptr;
  Context context_;
  int count_ = 0;
};
