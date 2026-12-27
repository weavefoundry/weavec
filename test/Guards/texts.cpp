// RFC 0050 amendment 13: a text that is not terminated, or shorter than the
// length it is given with, stops where safe code gives it to the library.
// RUN: %weavec_cxx -std=c++20 -O1 -g -w -fweavec-safe %s -o %t
// RUN: %t fine | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t open 2>&1 | FileCheck %s --check-prefix=OPEN
// RUN: not --crash %t short 2>&1 | FileCheck %s --check-prefix=SHORT
// RUN: not --crash %t compare 2>&1 | FileCheck %s --check-prefix=COMPARE
// RUN: %weavec_cxx -std=c++20 -O1 -g -w -fweavec-safe -fweavec-checks=verify %s -o %t.verify
// RUN: %t.verify fine 2>&1 | FileCheck %s --check-prefix=FINE
// FINE-NOT: weavec
// FINE: 3 2 1
#include <cstdio>
#include <string>
#include <string_view>

[[gnu::noinline]] std::size_t appended(const char *text) {
  std::string s;
  s += text; // OPEN: weavec: unterminated-string at {{.*}}texts.cpp:[[@LINE]]
  return s.size();
}
[[gnu::noinline]] std::size_t counted(const char *text, std::size_t n) {
  std::string s;
  s.append(text, n); // SHORT: weavec: pointer-out-of-bounds at {{.*}}texts.cpp:[[@LINE]]
  return s.size();
}
[[gnu::noinline]] bool equal(const std::string &s, const char *text) {
  return s == text; // COMPARE: weavec: unterminated-string at {{.*}}texts.cpp:[[@LINE]]
}
int main(int argc, char **argv) {
  const std::string_view what = argc > 1 ? argv[1] : "";
  const char bytes[3] = {'a', 'b', 'c'};
  if (what == "open")
    return static_cast<int>(appended(bytes));
  if (what == "short")
    return static_cast<int>(counted(bytes, 8));
  if (what == "compare")
    return equal("abcdef", bytes) ? 1 : 0;
  std::printf("%zu %zu %d\n", appended("abc"), counted(bytes, 2),
              equal("abc", "abc") ? 1 : 0);
}
