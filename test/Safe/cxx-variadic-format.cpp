// RFC 0041 amendment 26, in C++: a safe function passes its variadic
// arguments on with its own printf format, a member function's included; it
// reads none, and a lambda does not see the list.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note,remark %s
#include <cstdarg>
#include <cstdio>
#include <string>

[[gnu::format(printf, 1, 2)]] static std::string format(const char *text, ...) {
  va_list args;
  va_start(args, text);
  va_list again;
  va_copy(again, args);
  const int size = std::vsnprintf(nullptr, 0, text, again);
  va_end(again);
  std::string out(size > 0 ? static_cast<std::size_t>(size) : 0, '\0');
  std::vsnprintf(out.data(), out.size() + 1, text, args);
  va_end(args);
  return out;
}
struct Log {
  int level = 0;
  // (`this` is argument 1.)
  [[gnu::format(printf, 2, 3)]] void write(const char *text, ...) {
    va_list args;
    va_start(args, text);
    std::vfprintf(stderr, text, args);
    va_end(args);
  }
  [[gnu::format(printf, 2, 3)]] void twice(const char *text, ...) {
    va_list args;
    va_start(args, text);
    std::vfprintf(stderr, text, args);
    std::vfprintf(stderr, text, args); // expected-error {{[weavec-safe:variadic]}}
    va_end(args);
  }
};
std::string use(Log &log, int n) {
  log.write("%d\n", n);
  return format("%s-%d", "a", n);
}
int sum(int count, ...) {
  va_list args;
  va_start(args, count); // expected-error {{[weavec-safe:variadic]}}
  int total = va_arg(args, int); // expected-error {{[weavec-safe:variadic]}}
  va_end(args);
  return total;
}
[[gnu::format(printf, 1, 2)]] void hidden(const char *text, ...) {
  va_list args;
  va_start(args, text);
  auto print = [&] { std::vprintf(text, args); }; // expected-error {{[weavec-safe:variadic]}}
  print();
  va_end(args);
}
// RFC 0041 amendment 29: the format that nothing compares, of a member, a
// template and a lambda.
struct Sink {
  void line(const char *text, ...) {
    va_list args;
    va_start(args, text);
    std::vprintf(text, args); // expected-error {{'text' is a format, and nothing compares it with the arguments that the callers of 'line' give [weavec-safe:variadic]}}
    va_end(args);
  }
};
template <typename T> void one(const char *text, T value) {
  std::printf(text, value); // expected-error {{the callers of 'one' give [weavec-safe:variadic]}}
}
void numbers(Sink &sink) {
  sink.line("%d\n", 1);
  one("%d\n", 1);
  const auto print = [](const char *text, int value) {
    std::printf(text, value); // expected-error {{the callers of this lambda give [weavec-safe:variadic]}}
  };
  print("%d\n", 1);
}
