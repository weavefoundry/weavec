// RFC 0045 §7 (amendment): before C++20, libstdc++'s `std::variant` of a class
// with a destructor says its alternatives' storage as bytes. A pointer to an
// alternative is one into storage that changes type in place all the same.
// RUN: %weavec_cxx -std=c++17 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <string>
#include <variant>
#include <vector>
#include <weavec.h>

struct Holder {
  std::variant<long, std::string> value;
  std::map<int, std::variant<std::vector<int>, std::string>> values;
  std::string *name = nullptr;
  const long *number = nullptr;
  void get() WEAVEC_ESCAPES {
    name = &std::get<std::string>(value); // expected-error {{a pointer into 'value', whose contents change type, is stored in 'this->name'}}
  }
  void getIf() WEAVEC_ESCAPES {
    name = std::get_if<std::string>(&value); // expected-error {{a pointer into 'value', whose contents change type, is stored in 'this->name'}}
  }
  void element() WEAVEC_ESCAPES {
    name = &std::get<std::string>(values[1]); // expected-error {{a pointer into 'values', whose contents change type, is stored in 'this->name'}}
  }
  void bytes() WEAVEC_ESCAPES { number = std::get_if<long>(&value); }
  void local() {
    std::string *now = std::get_if<std::string>(&value);
    if (now != nullptr)
      now->clear();
  }
};
