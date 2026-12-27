// RFC 0056 amendment 59: a text or an array inside an object of a library class,
// or inside a temporary, has the bound its object's frame says, wherever the
// function that indexes it is.
// RUN: %weavec_cxx -std=c++20 -O1 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fno-inline -fweavec-safe %s -o %t.calls
// RUN: %t.calls | FileCheck %s
// RUN: not --crash %t past 2>&1 | FileCheck %s --check-prefix=PAST
#include <array>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

[[gnu::noinline]] int length(const char *p) {
  int n = 0;
  while (*p != 0) {
    ++p;
    ++n;
  }
  return n;
}
[[gnu::noinline]] int zeros(std::string_view text) {
  const char *p = text.data();
  int n = 0;
  for (std::size_t i = 0; i < text.size(); ++i)
    n += p[i] == 0 ? 1 : 0;
  return n;
}
struct Two {
  int id;
  std::string text;
};
[[gnu::noinline]] std::string made() { return "made"; }
[[gnu::noinline]] int by_value(std::string text) {
  return length(text.c_str());
}
[[gnu::noinline]] int by_reference(const std::string &text) {
  return length(text.c_str());
}
[[gnu::noinline]] int in_struct(const Two &two) {
  return length(two.text.c_str());
}
[[gnu::noinline]] int in_pair(const std::pair<int, std::string> &pair) {
  return length(pair.second.c_str());
}
[[gnu::noinline]] int in_array(const std::array<char, 8> &array) {
  return length(array.data());
}
[[gnu::noinline]] int in_optional(const std::optional<std::string> &text) {
  return length(text->c_str());
}
[[gnu::noinline]] int in_variant(const std::variant<int, std::string> &text) {
  return length(std::get<1>(text).c_str());
}
[[gnu::noinline]] int at(const std::array<char, 8> &array, std::size_t i) {
  const char *p = array.data();
  return p[i]; // PAST: weavec: pointer-out-of-bounds at {{.*}}library-arrays.cpp:[[@LINE]]
}

int main(int argc, char **) {
  // CHECK: 4 3 5 2
  std::printf("%d %d %d %d\n", length(made().c_str()), by_value("abc"),
              by_reference("local"), length(std::to_string(argc + 20).c_str()));
  const Two two{1, "two"};
  // CHECK: 3 6 2
  std::printf("%d %d %d\n", in_struct(two), in_pair({1, "paired"}),
              in_array({'a', 'b'}));
  // CHECK: 5 7
  std::printf("%d %d\n", in_optional("maybe"), in_variant("variant"));
  // CHECK: 2
  std::printf("%d\n", zeros(std::string("a\0b\0", 4)));
  std::vector<std::string> all{"a", "bb"};
  // CHECK: 1
  // CHECK: 2
  for (const std::string copy : all)
    std::printf("%d\n", by_reference(copy));
  std::printf("%d\n",
              at({}, argc > 1 ? static_cast<std::size_t>(argc) + 6 : 0));
}
