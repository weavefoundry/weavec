// RFC 0046 amendment 48: a constant table of values that own what they hold, or
// of lambdas that call functions of other files.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <variant>
struct Code {
  std::string language;
};
using Content = std::variant<int, Code>;
struct Viewed {
  std::string_view of;
};
using Views = std::variant<int, Viewed>;
std::string make();
int size(const std::string &);
std::string_view bad(std::string_view name) {
  static const std::map<std::string_view, std::string_view> t = {{"a", make()}}; // expected-error {{every thread can reach the global 't', and 'std::map<std::string_view, std::string_view>' is not safe to share [weavec-safe:thread-share]}}
  return t.at(name);
}
int bad2(std::string_view name) {
  static const std::map<std::string_view, Views> t = {{"a", Viewed{make()}}}; // expected-error {{every thread can reach the global 't', and 'std::map<std::string_view, Views>' is not safe to share [weavec-safe:thread-share]}}
  return (int)t.at(name).index();
}
int bad3(std::string_view name) {
  static const std::map<std::string_view, Content> t = {{make(), Code{}}}; // expected-error {{every thread can reach the global 't', and 'std::map<std::string_view, Content>' is not safe to share [weavec-safe:thread-share]}}
  return (int)t.at(name).index();
}
int bad4(int n) {
  static const std::map<std::string, std::function<int(int)>> t = { // expected-error {{every thread can reach the global 't', and 'std::map<std::string, std::function<int (int)>>' is not safe to share [weavec-safe:thread-share]}}
      {"a", [k = 0](int i) mutable { return k += i; }}};
  return t.at("a")(n);
}
int ok(int n) {
  static const std::map<std::string, std::function<int(int)>> t = {
      {"a", [](int i) { return size(std::to_string(i)); }}};
  return t.at("a")(n);
}
const std::string &named();
std::string_view bad5(const std::string &n) {
  static const std::map<std::string,
                        std::function<std::string_view(const std::string &)>>
      t = {{"a", [](const std::string &s) -> std::string_view { return s; }}};
  return t.at("a")(n);
}

struct Record {
  std::map<std::string, std::string> fields;
  const std::string &language() const;
};
Content read(const std::string &kind, const Record &record) {
  static const std::map<std::string, std::function<Content(const Record &)>>
      readers = {
          {"code", [](const Record &from) { return Code{from.language()}; }},
  };
  return readers.at(kind)(record);
}
