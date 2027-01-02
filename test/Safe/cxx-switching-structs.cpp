// RFC 0045 (amendment 22): a pointer that a struct holds into storage that
// changes type is kept as a plain one is.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
#include <string>
#include <variant>
#include <vector>
#include <weavec.h>
struct Number { const int *at = nullptr; };
struct Text { std::string *at = nullptr; };
struct S { std::variant<long, std::string> v; Text t; std::vector<Text> all; std::string *p = nullptr;
  void a() WEAVEC_ESCAPES { t = Text{std::get_if<std::string>(&v)}; } // expected-error {{a pointer into 'v', whose contents change type, is stored in 'this->t' [weavec-safe:escape]}}
  void b() WEAVEC_ESCAPES { all.push_back(Text{&std::get<std::string>(v)}); } // expected-error {{a pointer into 'v', whose contents change type, is stored in 'this->all' [weavec-safe:escape]}}
  void c() WEAVEC_ESCAPES { p = &std::get<std::string>(v); } // expected-error {{a pointer into 'v', whose contents change type, is stored in 'this->p' [weavec-safe:escape]}}
  void d() WEAVEC_ESCAPES { all.push_back({std::get_if<std::string>(&v)}); } // expected-error {{a pointer into 'v', whose contents change type, is stored in 'this->all' [weavec-safe:escape]}}
  void e() WEAVEC_ESCAPES { t.at = std::get_if<std::string>(&v); } // expected-error {{a pointer into 'v', whose contents change type, is stored in 'this->t.at' [weavec-safe:escape]}}
  void f() WEAVEC_ESCAPES { Text x; x.at = std::get_if<std::string>(&v); t = x; } // expected-error {{a pointer into 'v', whose contents change type, is stored in 'this->t' [weavec-safe:escape]}}
  explicit S(int) WEAVEC_ESCAPES : v(std::string("a")), t{std::get_if<std::string>(&v)} {} // expected-error {{a pointer into 'v', whose contents change type, is stored in 't' [weavec-safe:escape]}}
};
struct H { std::vector<std::variant<long, std::string>> v; std::vector<Text> all; Text t;
  void a() { all.push_back(Text{&std::get<std::string>(v[0])}); } // expected-error {{a pointer into 'v', whose contents change type, is stored in 'this->all' [weavec-safe:escape]}}
  void b() { for (auto &e : v) if (auto *s = std::get_if<std::string>(&e)) all.push_back(Text{s}); } // expected-error {{a pointer into 'v', whose contents change type, is stored in 'this->all' [weavec-safe:escape]}}
  void c() { std::vector<Text> here; for (auto &e : v) if (auto *s = std::get_if<std::string>(&e)) here.push_back(Text{s}); }
};
void g(std::vector<std::variant<long, std::string>> &v, std::vector<Text> &all) {
  for (auto &e : v) if (auto *s = std::get_if<std::string>(&e)) all.push_back(Text{s}); // expected-error {{a pointer into 'v', whose contents change type, is stored in 'all' [weavec-safe:escape]}}
}
void h(std::vector<std::variant<long, std::string>> &v, std::vector<std::string *> &all) {
  for (auto &e : v) if (auto *s = std::get_if<std::string>(&e)) all.push_back(s); // expected-error {{a pointer into 'v', whose contents change type, is stored in 'all' [weavec-safe:escape]}}
}
std::vector<Text> r(std::vector<std::variant<long, std::string>> &v) {
  std::vector<Text> all;
  for (auto &e : v) if (auto *s = std::get_if<std::string>(&e)) all.push_back(Text{s});
  return all;
}
