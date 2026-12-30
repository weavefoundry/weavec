// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 232: `enter(find(name))`, a part of the object that a
// function keeps and does not change, is apart from the members it changes.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
struct Context { std::map<std::string, int> counters; };
class State { public: std::string name; State *parent = nullptr; std::string initial; std::function<void(Context &)> f;
  void entered(Context &c) const { if (f) f(c); }
  void plain(Context &c) const { c.counters["x"]++; } };
class M {
public:
  void s0(const std::string &n) { e0(find(n)); }
  void s1(const std::string &n) { e1(find(n)); }
  void s2(const std::string &n) { e2(find(n)); }
  void s3(const std::string &n) { e3(find(n)); }
  void s4(const std::string &n) { e4(find(n)); }
  void s5(const std::string &n) { e5(find(n)); }
  void s6(const std::string &n) { e6(find(n)); }
  void s7(const std::string &n) { e7(find(n)); }
  void s8(const std::string &n) { e8(find(n)); }
  void s9(const std::string &n) { e9(find(n)); }
  void s10(const std::string &n) { e10(find(n)); }
  void s11(const std::string &n) { e11(find(n)); }
  void s12(const std::string &n) { e12(find(n)); } // expected-error {{'this->find(n)' points into 'this object', which 'e12' may change through 'this' [weavec-safe:call-alias]}}
  void s13(const std::string &n) { e13(find(n)); } // expected-error {{'this->find(n)' points into 'this object', which 'e13' may change through 'this' [weavec-safe:call-alias]}}
  void s14(const std::string &n) { e14(find(n)); }
  State &find(const std::string &n) { return *states_.at(n); }
private:
  void look(const State &s) { count_ += (int)s.name.size(); }
  void e6(State &WEAVEC_ESCAPES t) { current_ = &find("x"); current_->entered(context_); }
  void e7(State &WEAVEC_ESCAPES t) { State &o = find("x"); o.entered(context_); }
  void e8(State &WEAVEC_ESCAPES t) { current_ = states_.at("x").get(); current_->entered(context_); }
  void e9(State &WEAVEC_ESCAPES t) { State &o = find("x"); o.plain(context_); }
  void e10(State &WEAVEC_ESCAPES t) { find("x"); context_.counters["y"]++; }
  void e11(State &WEAVEC_ESCAPES t) { State &o = find("x"); look(o);  }
  void e12(State &WEAVEC_ESCAPES t) { State &o = find("x"); o.f = nullptr; }
  void e13(State &WEAVEC_ESCAPES t) { State &o = find("x"); o.name.clear(); }
  void e14(State &WEAVEC_ESCAPES t) { const State &o = find("x"); o.plain(context_); }
  void e0(State &WEAVEC_ESCAPES t) { current_ = &t; current_->entered(context_); }
  void e1(State &WEAVEC_ESCAPES t) { t.entered(context_); }
  void e2(State &WEAVEC_ESCAPES t) { t.plain(context_); }
  void e3(State &WEAVEC_ESCAPES t) { current_ = &t; current_->plain(context_); }
  void e4(State &WEAVEC_ESCAPES t) { context_.counters["x"]++; count_ += (int)t.name.size(); }
  void e5(State &WEAVEC_ESCAPES t) { if (t.f) t.f(context_); }
  std::map<std::string, std::unique_ptr<State>> states_;
  State *current_ = nullptr;
  Context context_;
  int count_ = 0;
};
class Machine {
public:
  void fire(const std::string &to) { go(find(to)); }
  State &find(const std::string &n) { return *states_.at(n); }
private:
  void go(State &WEAVEC_ESCAPES target) {
    while (current_) { current_->entered(context_); current_ = current_->parent; }
    enter(target);
  }
  void enter(State &WEAVEC_ESCAPES target) {
    current_ = &target;
    while (!current_->initial.empty()) {
      current_ = &find(current_->initial);
      current_->entered(context_);
    }
  }
  std::map<std::string, std::unique_ptr<State>> states_;
  State *current_ = nullptr;
  Context context_;
};
