// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046 amendment 53: what a `const` owner leads to is not changed through a cast to
// a derived class either.
#include <memory>
#include <string>
#include <vector>
struct Base { std::string n; virtual ~Base() = default; virtual int look() const { return 0; } };
struct Sq final : Base { std::string m; void grow() { m += "x"; } };
struct W {
  std::vector<std::unique_ptr<Base>> all;
  void a() const { dynamic_cast<Sq &>(*all[0]).grow(); } // expected-error {{'this->all[0]' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  void b() const { static_cast<Sq &>(*all[0]).grow(); } // expected-error {{'this->all[0]' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  void c() const { static_cast<Sq *>(all[0].get())->grow(); } // expected-error {{'this->all[0]' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  void d() const { if (auto *s = dynamic_cast<Sq *>(all[0].get())) s->grow(); } // expected-error {{'this->all[0]' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  void e() const { Sq &s = static_cast<Sq &>(*all[0]); s.m = "y"; } // expected-error {{'this->all[0]' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  const std::string &k() const { return static_cast<const Sq &>(*all[0]).m; }
  const std::string *l() const { return &dynamic_cast<const Sq &>(*all[0]).m; }
  std::size_t f() const { return static_cast<const Sq &>(*all[0]).m.size(); }
  std::size_t g() const { return static_cast<Sq &>(*all[0]).m.size(); }
  std::size_t h() const { if (auto *s = dynamic_cast<const Sq *>(all[0].get())) return s->m.size(); return 0; }
  int i() const { return dynamic_cast<Sq &>(*all[0]).look(); }
};
