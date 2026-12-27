// RFC 0050 amendment 15: `std::format` compares its format with the types of
// its arguments when the program is compiled; what is left is that a string it
// is given ends, which is checked where safe code gives it.
// REQUIRES: cxx-format
// RUN: %weavec_cxx -std=c++20 -O1 -g -w -fweavec-safe %s -o %t
// RUN: %t fine | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t open 2>&1 | FileCheck %s --check-prefix=OPEN
// RUN: %weavec_cxx -std=c++20 -O1 -g -w -fweavec-safe -fweavec-checks=verify %s -o %t.verify
// RUN: %t.verify fine 2>&1 | FileCheck %s --check-prefix=FINE
// RUN: %weavec_cxx -std=c++20 -O2 -w -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --check-prefix=IR
// FINE-NOT: weavec
// FINE: a:   7 b 'x' 2.50 <c> literal text (3)
// FINE-NOT: weavec
#include <cstdio>
#include <format>
#include <string>
#include <string_view>

struct Mark {
  char c;
};
template <> struct std::formatter<Mark> {
  constexpr auto parse(std::format_parse_context &context) {
    return context.begin();
  }
  auto format(const Mark &mark, std::format_context &context) const {
    return std::format_to(context.out(), "<{}>", mark.c);
  }
};

[[gnu::noinline]] std::string joined(const std::string &name, int n,
                                     std::string_view kind, double d, Mark m) {
  return std::format("{}: {:>3} {} '{}' {:.2f} {} {}", name, n, kind, 'x', d, m,
                     "literal");
}

[[gnu::noinline]] std::string text(const char *p, int n) {
  // OPEN: weavec: unterminated-string at {{.*}}formats.cpp:[[@LINE+1]]
  return std::format("{} ({})", p, n);
}

int main(int argc, char **argv) {
  const std::string_view what = argc > 1 ? argv[1] : "";
  const char open[3] = {'a', 'b', 'c'};
  if (what == "open")
    return static_cast<int>(text(open, 3).size());
  std::printf("%s %s\n", joined("a", 7, "b", 2.5, Mark{'c'}).c_str(),
              text("text", 3).c_str());
}

// The library's code runs as a trusted copy of it, its virtual functions too.
// IR-LABEL: define {{.*}}joined
// IR-NOT: call {{.*}}@__weavec_rt_{{(guard|range|strlen|string)}}
// IR: ret void
