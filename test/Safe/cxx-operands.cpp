// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0052, amendment 28: a borrow that one operand takes, and that another, which
// runs before it is used, may end.
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
struct Store { std::vector<std::string> names; std::map<std::string, int> counts; std::string title; int next(); int size() const { return static_cast<int>(names.size()); } int id_ = 0; int fresh() { return ++id_; } };
int take(std::string_view a, int b); int both(const std::string &a, const std::string &b); int value(std::string a, int b);
int grow(Store &s) { s.names.push_back("x"); return 1; }
std::string text(Store &s) { s.names.push_back("x"); return "y"; }
int a1(Store &s) { return take(s.names[0], grow(s)); } // expected-error {{'s.names[0]' points into 's', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
int a2(Store &s) { return value(s.names[0], grow(s)); }
int a3(Store &s) { return both(s.title, text(s)); }
int a4(Store &s) { return both(s.names[0], text(s)); } // expected-error {{'s.names[0]' points into 's', which 'text' may change before it is used [weavec-safe:stale-borrow]}}
int a5(Store &s) { return take(s.names[0], s.size()); }
int a6(Store &s) { return take(s.names[0], s.fresh()); }
int a7(Store &s) { return take(s.names[0], s.next()); } // expected-error {{'s.names[0]' points into 's', which 'next' may change before it is used [weavec-safe:stale-borrow]}}
void a8(Store &s) { s.names[0] = text(s); }
void a9(Store &s) { s.names[0] += text(s); }
void a10(Store &s) { s.names[0].append(text(s)); } // expected-error {{'s.names[0]' points into 's', which 'text' may change before it is used [weavec-safe:stale-borrow]}}
void a11(Store &s) { std::cout << s.names[0] << grow(s) << '\n'; }
void a12(Store &s) { s.names[static_cast<std::size_t>(grow(s))] = s.names[0]; } // expected-error {{'s.names[0]' points into 's', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
void a13(Store &s) { s.counts[text(s)] = s.next(); }
void a14(Store &s) { s.names.push_back(text(s)); }
void a15(Store &s) { s.counts.emplace(s.names[0], grow(s)); } // expected-error {{'s.names[0]' points into 's', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
struct Pair { std::string_view a; int b; };
int use(Pair p);
int a16(Store &s) { return use(Pair{s.names[0], grow(s)}); } // expected-error {{'s.names[0]' points into 's', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
int a17(Store &s) { return use({s.names[0], grow(s)}); } // expected-error {{'s.names[0]' points into 's', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
struct Named { std::string_view a; Named(int b, std::string_view a); };
int a18(Store &s) { Named n{grow(s), s.names[0]}; return static_cast<int>(n.a.size()); }
int a19(Store &s) { Named n(grow(s), s.names[0]); return static_cast<int>(n.a.size()); } // expected-error {{'s.names[0]' points into 's', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
int a20(Store &s) { std::string x = s.names[0] + text(s); return static_cast<int>(x.size()); } // expected-error {{'s.names[0]' points into 's', which 'text' may change before it is used [weavec-safe:stale-borrow]}}
int a21(std::unique_ptr<Store> &p) { return take(p->names[0], grow(*p)); } // expected-error {{'p->names[0]' points into 'p', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
struct Parser { std::string src; std::size_t at = 0; std::vector<std::string> out;
  std::string_view peek() const { return src; }
  char next() { return src[at++]; }
  int read(); std::string word() { std::string w; w += next(); return w; }
  void emit(std::string_view kind, std::string v) { out.push_back(std::string(kind) + v); }
  void run() { emit(peek(), word()); }
  void run2() { emit(out[0], word()); }
  void twice(std::string_view kind, std::string v) { out.push_back(v); out.push_back(std::string(kind)); }
  void run3() { twice(out[0], word()); } // expected-error {{'this->out[0]' points into 'this object', which 'twice' may change through 'this' [weavec-safe:call-alias]}}
  int add(int a, int b) { out.push_back("x"); return a + b; }
  int nested() { return add(add(1, 2), add(3, 4)); }
};
namespace result {
struct Store { std::vector<std::string> names; };
int take(const std::string &a, int b);
int grow(Store &s) { s.names.push_back("x"); return 1; }
int f(Store &s) { return take(s.names[0], grow(s)); } // expected-error {{'s.names[0]' points into 's', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
int g(Store &s) { return static_cast<int>(s.names[0].append(1, static_cast<char>(grow(s))).size()); } // expected-error {{'s.names[0]' points into 's', which 'grow' may change before it is used [weavec-safe:stale-borrow]}}
}
