// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 140: a value that is a view or an owner, which a member
// function returns, is a view of what the function made it from.
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

struct Cow {
  std::string_view text;
  std::string own;
};
class Parser {
public:
  explicit Parser(std::string_view source) : source_(source) {}
  void add() { cows_.push_back(cow()); }
  void add_own() {
    cows_.push_back(own()); // expected-error {{'this->cows_' would point into 'text_', a part of the same object [weavec-safe:escape]}}
  }
  void add_either(bool own) {
    cows_.push_back(either(own)); // expected-error {{'this->cows_' would point into 'text_', a part of the same object [weavec-safe:escape]}}
  }
  std::string_view given() && { return source_; }
  std::vector<Cow> cows() && { return std::move(cows_); }
  std::string_view text() && {
    return text_; // expected-error {{what is returned points into 'text_', which the caller of a function with '&&' gives up [weavec-safe:escape]}}
  }
  Cow text_cow() && {
    return {text_, ""}; // expected-error {{what is returned points into 'text_', which the caller of a function with '&&' gives up [weavec-safe:escape]}}
  }
  Cow cow() const { return {source_.substr(1), "x"}; }
  Cow own() const { return {text_, "x"}; }
  Cow either(bool own) const {
    if (own)
      return {text_, ""};
    return {source_, ""};
  }
  void change() { text_ += "x"; }

private:
  const std::string_view source_;
  std::string text_;
  std::vector<Cow> cows_;
};
Cow made(const std::string &text WEAVEC_LIFETIMEBOUND) {
  Parser parser(text);
  return parser.cow();
}
std::vector<Cow> all(const std::string &text WEAVEC_LIFETIMEBOUND) {
  Parser parser(text);
  parser.add();
  return std::move(parser).cows();
}
Cow dangles(const std::string &text WEAVEC_LIFETIMEBOUND) {
  Parser parser(text);
  return parser.own(); // expected-error {{what is returned points into 'parser.text_', which does not outlive the function [weavec-safe:escape]}}
}
std::size_t source_dies() {
  Cow cow;
  {
    std::string text = "text";
    Parser parser(text);
    cow = parser.cow();
  }
  return cow.text.size(); // expected-error {{'cow' points into 'text', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t parser_dies() {
  const std::string text = "text";
  Cow cow;
  {
    Parser parser(text);
    cow = parser.cow();
  }
  return cow.text.size();
}
