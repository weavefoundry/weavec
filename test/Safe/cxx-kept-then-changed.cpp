// RFC 0053 amendment 88: a constructor that keeps a view of what a parameter
// owns does not change that afterwards.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>

struct A {
  std::string_view v;
  explicit A(std::string &s) : v(s) { s += "a longer string"; } // expected-error {{'v' keeps a borrow of 's', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
  void no1() {}
};
struct B {
  const int &first;
  explicit B(std::vector<int> &s) : first(s[0]) { s.clear(); } // expected-error {{'first' keeps a borrow of 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  void no2() {}
};
struct C {
  std::vector<int>::iterator at;
  explicit C(std::vector<int> &s) {
    at = s.begin();
    s.push_back(1); // expected-error {{'at' keeps a borrow of 's', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  }
  void no3() {}
};
struct D {
  std::string_view v;
  explicit D(std::string &s) : v(s) {
    v = {};
    s.clear();
  }
  void ok1() {}
};
struct E {
  std::string_view v;
  explicit E(std::string &s) {
    s.clear();
    v = s;
  }
  void ok2() {}
};
struct F {
  std::string_view v;
  std::size_t n;
  explicit F(std::string &s) : v(s), n(s.size()) { n += s.find('a'); }
  void ok3() {}
};
struct G {
  std::string_view v;
  explicit G(std::string &s) : v(s) { s = "other"; } // expected-error {{'v' keeps a borrow of 's', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  void no4() {}
};
struct H {
  std::string_view v;
  explicit H(std::string &s) : v(s) {
    s = "other";
    v = s;
  }
  void ok5() {}
};
struct I {
  std::vector<std::string_view> v;
  explicit I(std::vector<std::string> &s) {
    for (auto &e : s)
      v.push_back(e);
    s.pop_back(); // expected-error {{'v' keeps a borrow of 's', which 'pop_back' may have changed [weavec-safe:stale-borrow]}}
  }
  void no6() {}
};
struct J {
  std::vector<std::string_view> v;
  explicit J(std::vector<std::string> &s) {
    s.pop_back();
    for (auto &e : s)
      v.push_back(e);
  }
  void ok7() {}
};
struct K {
  std::string_view v;
  explicit K(std::string &s, bool b) : v(s) {
    if (b) {
      s.clear(); // expected-error {{'v' keeps a borrow of 's', which 'clear' may have changed [weavec-safe:stale-borrow]}}
    }
  }
  void no8() {}
};
struct L {
  std::string_view v;
  explicit L(std::string &s, bool b) : v(s) {
    if (b) {
      s.clear();
      v = s;
    }
  }
  void ok9() {}
};
struct M {
  std::vector<int> &all;
  explicit M(std::vector<int> &s) : all(s) {
    s.clear();
    all.push_back(1);
  }
  void ok10() {}
};
struct N {
  std::map<int, int> &all;
  std::map<int, int>::iterator at;
  explicit N(std::map<int, int> &s) : all(s), at(s.begin()) { s.emplace(1, 2); }
  void ok11() {}
};
struct O {
  std::map<int, int>::iterator at;
  explicit O(std::map<int, int> &s) : at(s.begin()) { s.erase(1); } // expected-error {{'at' keeps a borrow of 's', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  void no12() {}
};
class Lexer {
  std::string text_;
  std::size_t pos_ = 0;

public:
  explicit Lexer(std::string t) : text_(std::move(t)) {}
  std::string_view next() { return std::string_view(text_).substr(pos_++, 1); }
  void refill() { text_ = "a"; }
};
class Parser {
  Lexer &lexer_;
  std::string_view now_, then_;

public:
  explicit Parser(Lexer &l) : lexer_(l), now_(l.next()), then_(l.next()) {}
  void ok13() {}
};
class Stale {
  Lexer &lexer_;
  std::string_view now_;

public:
  explicit Stale(Lexer &l) : lexer_(l), now_(l.next()) { l.refill(); } // expected-error {{'now_' keeps a borrow of 'l.text_', which 'refill' may have changed [weavec-safe:stale-borrow]}}
  void no14() {}
};
class Other {
  std::string text_;

public:
  std::string_view next();
};
class Parses {
  Other &lexer_;
  std::string_view now_, then_;

public:
  explicit Parses(Other &l) : lexer_(l), now_(l.next()), then_(l.next()) {}
  void ok15() {}
};
struct R {
  std::string_view v;
  std::vector<std::string> w;
  explicit R(std::vector<std::string> &&s) : v(s[0]), w(std::move(s)) {}
  void ok18() {}
};
