// RFC 0048 amendment 25: functions of the standard library that keep what they
// are given where no type shows it. A local lives in typed memory; a parameter
// needs WEAVEC_ESCAPES.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <iostream>
#include <locale>
#include <memory>
#include <sstream>
#include <string>
#include <weavec.h>

std::string captured() {
  std::ostringstream text;
  auto *old = std::cout.rdbuf(text.rdbuf());
  std::cout << 1;
  std::cout.rdbuf(old);
  return text.str();
}
void toBuffer(std::streambuf &buffer) {
  std::ostream out(&buffer);
  out << 1;
}
std::locale named(const std::string &name, const std::locale &other) {
  return std::locale(other, std::locale(name.c_str()), std::locale::ctype);
}

struct Log {
  std::ostream out{nullptr};
  void to(std::streambuf &buffer) {
    out.rdbuf(&buffer); // expected-error {{the address of 'buffer' is kept by 'rdbuf', and 'to' only borrows it [weavec-safe:escape]}}
  }
  void keep(std::streambuf &WEAVEC_ESCAPES buffer) { out.rdbuf(&buffer); }
  void after(std::istream &in, std::ostream &first) {
    in.tie(&first); // expected-error {{the address of 'first' is kept by 'tie', and 'after' only borrows it [weavec-safe:escape]}}
  }
};
