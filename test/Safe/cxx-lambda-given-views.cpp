// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 146: what a local lambda does with a view that it is given,
// its body says.
#include <string>
#include <string_view>
#include <vector>
struct Options { bool wide; };
struct Link { std::string url; };
void other(std::vector<std::string_view> &v, std::string_view s);
class Writer {
public:
  explicit Writer(const Options &options) : options_(options) {}
  void ok1(const Link &l) { target(l.url); }
  void bad1(const Link &l) { member(l.url); } // expected-error {{'this' would keep a borrow of the parameter 'l.url', which is lent for the call only [weavec-safe:escape]}}
  void bad2(const Link &l) { vec(l.url); } // expected-error {{'this' would keep a borrow of the parameter 'l.url', which is lent for the call only [weavec-safe:escape]}}
  void bad3(const Link &l) { nested(l.url); } // expected-error {{'this' would keep a borrow of the parameter 'l.url', which is lent for the call only [weavec-safe:escape]}}
  void bad4(const Link &l) { call(l.url); } // expected-error {{'this' would keep a borrow of the parameter 'l.url', which is lent for the call only [weavec-safe:escape]}}
  void bad5(const Link &l) { local(l.url); } // expected-error {{'this' would keep a borrow of the parameter 'l.url', which is lent for the call only [weavec-safe:escape]}}
  void bad6(const Link &l) { byref(l.url); } // expected-error {{'this' would keep a borrow of the parameter 'l.url', which is lent for the call only [weavec-safe:escape]}}
  void bad7(const Link &l) { init(l.url); } // expected-error {{'this' would keep a borrow of the parameter 'l.url', which is lent for the call only [weavec-safe:escape]}}
  void ok2(const Link &l) { counts(l.url); }
  void ok3(const Link &l) { locally(l.url); }
private:
  void target(std::string_view url) { const auto add = [this](std::string_view p) { out_ += p; }; add(options_.wide ? "<" : "("); add(url); }
  void member(std::string_view url) { const auto add = [this](std::string_view p) { last_ = p; }; add(url); } // expected-error {{'this->last_' would keep a borrow of the parameter 'p', which is lent for the call only [weavec-safe:escape]}}
  void vec(std::string_view url) { const auto add = [&](std::string_view p) { all_.push_back(p); }; add(url); } // expected-error {{'this->all_' would keep a borrow of the parameter 'p', which is lent for the call only [weavec-safe:escape]}}
  void nested(std::string_view url) { const auto add = [&](std::string_view p) { const auto in = [&](std::string_view q) { all_.push_back(q); }; in(p); }; add(url); } // expected-error {{'this->all_' would keep a borrow of the parameter 'q', which is lent for the call only [weavec-safe:escape]}}
  void call(std::string_view url) { const auto add = [&](std::string_view p) { other(all_, p); }; add(url); }
  void local(std::string_view url) { std::string_view w; const auto add = [&](std::string_view p) { w = p; }; add(url); last_ = w; }
  void byref(std::string_view url) { auto &a = all_; const auto add = [&a](std::string_view p) { a.push_back(p); }; add(url); }
  void init(std::string_view url) { const auto add = [m = &all_](std::string_view p) { m->push_back(p); }; add(url); }
  void counts(std::string_view url) { std::size_t n = 0; const auto add = [&](std::string_view p) { n += p.size(); }; add(url); }
  void locally(std::string_view url) { std::vector<std::string_view> w; const auto add = [&](std::string_view p) { w.push_back(p); }; add(url); out_ += w[0]; }
  const Options &options_;
  std::string out_;
  std::string_view last_;
  std::vector<std::string_view> all_;
};
std::string_view b8(std::string_view s) { std::string_view w; auto add = [&](std::string_view p) { w = p; }; { std::string t(s); add(t); } return w; } // expected-error {{'w' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}} // expected-error {{what is returned points into 't', which does not outlive the function [weavec-safe:escape]}}
std::size_t b9() { std::vector<std::string_view> w; auto add = [&](auto p) { w.push_back(p); }; { std::string t; add(std::string_view(t)); } return w[0].size(); } // expected-error {{'w' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
std::size_t b10() { std::string_view w; auto add = [w](std::string_view p) mutable { auto n = w.size(); w = p; return n; }; { std::string t; add(t); } return add(""); } // expected-error {{'add' points into 't', whose lifetime has ended [weavec-safe:stale-borrow]}}
