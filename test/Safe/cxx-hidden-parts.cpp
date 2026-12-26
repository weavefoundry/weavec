// RFC 0053, amendment 113: a class whose implementation another file defines
// (`struct Impl;`) shows no borrow that it keeps. A function that keeps one
// says so (`WEAVEC_ESCAPES`), and its callers then see a view.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify %t/silent.cpp
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify %t/says.cpp
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %t/uses.cpp

//--- silent.h
#include <memory>
#include <string>
#include <string_view>
class Names {
public:
  Names();
  ~Names();
  Names(const Names &) = delete;
  Names &operator=(const Names &) = delete;
  void keep(std::string_view name);
  void copy(std::string_view name);
  std::string last() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};

//--- silent.cpp
#include "silent.h"
#include <vector>
struct Names::Impl {
  std::vector<std::string_view> names;
  std::vector<std::string> texts;
};
Names::Names() : impl(std::make_unique<Impl>()) {}
Names::~Names() = default;
void Names::keep(std::string_view name) {
  // expected-error@+4 {{'this->impl->names' would keep a borrow of the parameter 'name', and a file that uses 'Names' does not see what it holds [weavec-safe:escape]}}
  // expected-note@+3 {{declare the parameter WEAVEC_ESCAPES, so that callers see that what they pass is kept; or store a copy that owns its data}}
  // expected-note@+2 0+ {{explains this rule}}
  // expected-note@+1 0+ {{fix}}
  impl->names.push_back(name);
}
void Names::copy(std::string_view name) { impl->texts.emplace_back(name); }
std::string Names::last() const { return std::string(impl->names.back()); }

//--- says.h
#include <memory>
#include <string>
#include <string_view>
#include <weavec.h>
class Names {
public:
  Names();
  ~Names();
  Names(const Names &) = delete;
  Names &operator=(const Names &) = delete;
  void keep(std::string_view WEAVEC_ESCAPES name);
  std::string last() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};
class Texts {
public:
  Texts();
  ~Texts();
  void add(std::string_view text);
  std::string last() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};

//--- says.cpp
// expected-no-diagnostics
#include "says.h"
#include <vector>
struct Names::Impl {
  std::vector<std::string_view> names;
};
Names::Names() : impl(std::make_unique<Impl>()) {}
Names::~Names() = default;
void Names::keep(std::string_view name) { impl->names.push_back(name); }
std::string Names::last() const { return std::string(impl->names.back()); }

//--- uses.cpp
#include "says.h"
std::string directly(int count) {
  Names names;
  names.keep("a name that is long enough " + std::to_string(count));
  return names.last(); // expected-error {{'names' points into a temporary}}
}
void put(Names &names, std::string_view text) { names.keep(text); }
void elsewhere(Names *names, std::string_view text);
std::string through() {
  Names names;
  {
    const std::string text = "a name that is long enough";
    put(names, text);
  }
  return names.last(); // expected-error {{'names' points into 'text', whose lifetime has ended}}
}
std::string further() {
  Names names;
  {
    const std::string text = "a name that is long enough";
    elsewhere(&names, text);
  }
  return names.last(); // expected-error {{'names' points into 'text', whose lifetime has ended}}
}
std::string outlives() {
  const std::string text = "a name that is long enough";
  Names names;
  put(names, text);
  return names.last();
}
// One that keeps nothing says nothing.
std::string copied() {
  Texts texts;
  texts.add("a text that is long enough " + std::to_string(1));
  return texts.last();
}
