// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 232: what a callable in an object changes is no change of
// that object, through each function that passes the object on.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>
struct Context { std::vector<int> v; };
class State { public: std::string name; std::vector<std::string> tags; State *parent = nullptr; std::function<void(Context &)> f;
  void entered(Context &c) const { if (f) f(c); }
  void rename() { name.clear(); } };
class M {
public:
  void s1() { g1(*states_.at("a")); }
  void s2() { g2(*states_.at("a")); } // expected-error {{'*this->states_.at("a")', which 'g2' may change, is a part of 'this' [weavec-safe:call-alias]}}
  void s3() { g3(*states_.at("a")); } // expected-error {{'*this->states_.at("a")' points into 'this object', which 'g3' may change through 'this' [weavec-safe:call-alias]}}
  void s4() { g4(*states_.at("a")); } // expected-error {{'*this->states_.at("a")' points into 'this object', which 'g4' may change through 'this' [weavec-safe:call-alias]}}
  void s5() { g5(*states_.at("a")); } // expected-error {{'*this->states_.at("a")', which 'g5' may change, is a part of 'this' [weavec-safe:call-alias]}}
  void s6() { g6(*states_.at("a")); } // expected-error {{'*this->states_.at("a")' points into 'this object', which 'g6' may change through 'this' [weavec-safe:call-alias]}}
  void s7() { g7(*states_.at("a")); } // expected-error {{'*this->states_.at("a")', which 'g7' may change, is a part of 'this' [weavec-safe:call-alias]}}
  void s8() { g8(*states_.at("a")); }
  void s9() { g9(*states_.at("a")); }
  void s10() { g10(*states_.at("a")); }
private:
  void d(State &WEAVEC_ESCAPES t) { current_ = &t; current_->rename(); } // expected-error {{'this->current_' is reached through a pointer kept in memory, and 'rename' may change what it owns [weavec-safe:owner-path]}}
  void e() { if (current_) current_->rename(); } // expected-error {{'this->current_' is reached through a pointer kept in memory, and 'rename' may change what it owns [weavec-safe:owner-path]}}
  void h() { if (current_) current_->entered(context_); }
  void g7(State &WEAVEC_ESCAPES t) { const std::string &r = states_.at("b")->name; d(t); n_ += (int)r.size(); }
  void g8(State &WEAVEC_ESCAPES t) { const std::string &r = t.name; current_ = &t; e(); n_ += (int)r.size(); }
  void g9(State &WEAVEC_ESCAPES t) { current_ = &t; current_->name.clear(); n_++; } // expected-error {{'this->current_->name' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
  void g10(State &WEAVEC_ESCAPES t) { current_ = &t; h(); n_++; }
  void a(State &WEAVEC_ESCAPES t) { current_ = &t; t.entered(context_); }
  void b(State &WEAVEC_ESCAPES t) { current_ = &t; t.rename(); }
  void c(State &t) { t.tags.push_back("x"); t.entered(context_); }
  void g1(State &WEAVEC_ESCAPES t) { const std::string &r = states_.at("b")->name; a(t); n_ += (int)r.size(); }
  void g2(State &WEAVEC_ESCAPES t) { const std::string &r = states_.at("b")->name; b(t); n_ += (int)r.size(); }
  void g3(State &WEAVEC_ESCAPES t) { const std::string &r = states_.at("b")->tags[0]; c(t); a(t); n_ += (int)r.size(); }
  void g4(State &WEAVEC_ESCAPES t) { const std::string &r = states_.at("b")->name; a(t); b(t); n_ += (int)r.size(); }
  void g5(State &WEAVEC_ESCAPES t) { State &u = t; const std::string &r = states_.at("b")->name; b(u); n_ += (int)r.size(); }
  void g6(State &WEAVEC_ESCAPES t) { a(t); a(*states_.at("c")); n_++; }
  std::map<std::string, std::unique_ptr<State>> states_;
  State *current_ = nullptr;
  Context context_;
  int n_ = 0;
};
