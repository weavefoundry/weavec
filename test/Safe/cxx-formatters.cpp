// RFC 0053 amendment 120: what a `std::formatter` of the program is given is a
// context that the library makes for the call: what it returns of it is the
// library's, and the context keeps nothing of what is formatted.
// REQUIRES: cxx-format
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: %weavec_cxx -std=c++20 -O1 -w -fweavec-safe -DRUN %s -o %t
// RUN: %t | FileCheck %s
#include <cstdio>
#include <format>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>
struct A {
  int x;
};
struct B {
  std::string s;
};
struct C {
  std::vector<int> v;
};
enum class Color { Red, Blue };
struct D {
  int a, b;
  bool hex = false;
};
template <>
struct std::formatter<A> {
  constexpr auto parse(std::format_parse_context &c) { return c.begin(); }
  auto format(const A &a, std::format_context &c) const {
    return std::format_to(c.out(), "A({})", a.x);
  }
};
template <>
struct std::formatter<B> : std::formatter<std::string_view> {
  auto format(const B &b, std::format_context &c) const {
    return std::formatter<std::string_view>::format(b.s, c);
  }
};
template <>
struct std::formatter<C> {
  constexpr auto parse(std::format_parse_context &c) { return c.begin(); }
  template <typename Context>
  auto format(const C &v, Context &c) const {
    auto out = c.out();
    out = std::format_to(out, "[");
    bool first = true;
    for (int each : v.v) {
      if (!first)
        out = std::format_to(out, ", ");
      first = false;
      out = std::format_to(out, "{}", each);
    }
    *out++ = ']';
    return out;
  }
};
template <>
struct std::formatter<Color> : std::formatter<std::string> {
  auto format(Color color, std::format_context &c) const {
    std::string name = color == Color::Red ? "red" : "blue";
    return std::formatter<std::string>::format(name, c);
  }
};
template <>
struct std::formatter<D> {
  bool hex = false;
  constexpr std::format_parse_context::iterator
  parse(std::format_parse_context &c) {
    auto it = c.begin();
    if (it != c.end() && *it == 'x') {
      hex = true;
      ++it;
    }
    if (it != c.end() && *it != '}')
      throw std::format_error("invalid format");
    return it;
  }
  std::format_context::iterator format(const D &d,
                                       std::format_context &c) const {
    return hex ? std::format_to(c.out(), "{:x}/{:x}", d.a, d.b)
               : std::format_to(c.out(), "{}/{}", d.a, d.b);
  }
};
std::string all(const std::vector<A> &v) {
  std::string out;
  for (const A &a : v)
    std::format_to(std::back_inserter(out), "{} ", a);
  std::format_to_n(std::back_inserter(out), 3, "{}", "abcdef");
  return out + std::format("{:>10}|{:<{}}|", "r", "l", 6) +
         std::vformat("{}", std::make_format_args(out));
}

std::format_context::iterator after(int n, std::format_context &c) {
  std::string local = std::to_string(n);
  c.advance_to(std::format_to(c.out(), "{}", std::string_view(local)));
  return c.out();
}

#ifndef RUN
std::back_insert_iterator<std::string> stale(const B &b) {
  std::string buffer;
  // expected-error@+1 {{the value holds a borrow of 'buffer' and is returned [weavec-safe:escape]}}
  return std::format_to(std::back_inserter(buffer), "{}", b.s);
}
#endif

int main() {
  // CHECK: A(1) b [1, 2] blue 11/12 1/2 A(1) A(2) abc
  std::printf("%s %s\n",
              std::format("{} {} {} {} {:x} {}", A{1}, B{"b"}, C{{1, 2}},
                          Color::Blue, D{17, 18}, D{1, 2})
                  .c_str(),
              all({A{1}, A{2}}).c_str());
}
