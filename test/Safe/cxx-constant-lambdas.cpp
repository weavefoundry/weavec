// RFC 0046, amendment 51: a constant table of `std::function`s made from lambdas
// that capture nothing holds nothing that two threads could change.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <functional>
#include <map>
#include <string>
#include <string_view>
int number(int);
struct Entry {
  std::string_view help;
  std::function<int(std::string &)> run;
};
static const std::map<std::string_view, Entry> Table{
    {"a", {"help", [](std::string &) { return number(3); }}}};
static const std::map<std::string_view, std::function<int(std::string &)>>
    Lambdas{{"a", [](std::string &) { return number(3); }}};
static const std::map<std::string_view, std::function<int()>> Mutable{ // expected-error {{every thread can reach the global 'Mutable', and 'std::map<std::string_view, std::function<int ()>>' is not safe to share [weavec-safe:thread-share]}}
    {"a", [n = 0]() mutable { return ++n; }}};
static std::map<std::string_view, std::function<int()>> NotConstant{ // expected-error {{every thread can reach the global 'NotConstant', and 'std::map<std::string_view, std::function<int ()>>' is not safe to share [weavec-safe:thread-share]}}
    {"a", [] { return number(1); }}};
int run(std::string &text) {
  return Table.at("a").run(text) + Lambdas.at("a")(text) + Mutable.at("a")() +
         NotConstant.at("a")();
}
