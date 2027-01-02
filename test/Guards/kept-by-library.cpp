// RFC 0048 amendment 25: what the standard library keeps out of sight is placed
// in typed memory: used after its scope it is zero, not another frame's bytes.
// RUN: %weavec_cxx -std=c++20 -g -O2 -w -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: not --crash %t buffer 2>&1 | FileCheck --check-prefix=BUFFER %s
// RUN: not --crash %t facet 2>&1 | FileCheck --check-prefix=FACET %s
// CHECK: [1.5] 1;5
// BUFFER: weavec: {{null-dereference|memory-fault}}
// FACET: weavec: {{null-dereference|memory-fault}}
#include <iostream>
#include <locale>
#include <memory>
#include <sstream>
#include <string>

class Comma final : public std::numpunct<char> {
public:
  Comma() : std::numpunct<char>(1) {}

protected:
  char do_decimal_point() const override { return ';'; }
};

static std::string captured() {
  std::ostringstream text;
  auto *old = std::cout.rdbuf(text.rdbuf());
  std::cout << 1.5;
  std::cout.rdbuf(old);
  return text.str();
}
[[gnu::noinline]] static std::locale withComma() {
  Comma facet;
  return std::locale(std::locale::classic(), &facet);
}
[[gnu::noinline]] static std::unique_ptr<std::ostream> writer() {
  std::stringbuf buffer;
  return std::make_unique<std::ostream>(&buffer);
}
[[gnu::noinline]] static int fill() {
  volatile char bytes[2048];
  for (int i = 0; i < 2048; ++i)
    bytes[i] = 'x';
  return bytes[7];
}

int main(int argc, char **argv) {
  std::cout << "[" << captured() << "] ";
  {
    Comma facet;
    std::ostringstream text;
    text.imbue(std::locale(std::locale::classic(), &facet));
    text << 1.5;
    std::cout << text.str() << std::endl;
  }
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode == "buffer") {
    auto out = writer();
    fill();
    *out << "x";
  } else if (mode == "facet") {
    const std::locale loc = withComma();
    fill();
    std::cout << std::use_facet<std::numpunct<char>>(loc).decimal_point();
  }
}
