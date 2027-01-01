// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 268: a member function that says WEAVEC_BORROWED after
// its parameter list, and returns a value, returns nothing of its object, but
// at most of what the object refers to: a lexer's tokens are of its source.
// Callers believe it, and its body is checked for it.

#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
struct Token {
  std::string_view text;
  int line = 0;
};
class Lexer {
public:
  explicit Lexer(std::string_view source) : source_(source) {}
  Token next() WEAVEC_BORROWED;
  std::string_view line() WEAVEC_BORROWED;
  const Token *peek() WEAVEC_BORROWED;
  Token owned();
  std::string_view error() WEAVEC_LIFETIMEBOUND;

private:
  std::string_view source_;
  std::vector<std::string> errors_;
};
class Parser {
public:
  explicit Parser(std::string_view source) : lexer_(source) {}
  void bump() { token_ = lexer_.next(); }
  void line() { line_ = lexer_.line(); }
  // expected-error@+1 {{'this->token_' would point into 'lexer_', a part of the same object [weavec-safe:escape]}}
  void bad() { token_ = lexer_.owned(); }
  // expected-error@+1 {{'this->line_' would point into 'lexer_', a part of the same object [weavec-safe:escape]}}
  void bad2() { line_ = lexer_.error(); }
  Token both() {
    Token a = lexer_.next();
    Token b = lexer_.next();
    a.line = b.text.size();
    return a;
  }

private:
  Lexer lexer_;
  Token token_;
  std::string_view line_;
};
std::size_t two(std::string_view s) {
  Lexer lexer(s);
  const Token a = lexer.next();
  const Token b = lexer.next();
  return a.text.size() + b.text.size();
}
std::size_t twoBad(std::string_view s) {
  Lexer lexer(s);
  const Token a = lexer.owned();
  const Token b = lexer.owned();
  // expected-error@+1 {{'a' points into 'lexer', which 'owned' may have changed [weavec-safe:stale-borrow]}}
  return a.text.size() + b.text.size();
}
Token out(std::string_view s) {
  Lexer lexer(s);
  return lexer.next();
}
Token outBad(std::string_view s) {
  Lexer lexer(s);
  // expected-error@+1 {{what is returned points into 'lexer', which does not outlive the function [weavec-safe:escape]}}
  return lexer.owned();
}
Token outLocal() {
  std::string s = "a b";
  Lexer lexer(s);
  // expected-error@+1 {{what is returned points into 's', which does not outlive the function [weavec-safe:escape]}}
  return lexer.next();
}
Token dead() {
  Token t;
  {
    std::string s = "a b";
    Lexer lexer(s);
    t = lexer.next();
  }
  // expected-error@+1 {{'t' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return t;
}
std::vector<Token> all(std::string_view s) {
  Lexer lexer(s);
  std::vector<Token> v;
  for (;;) {
    Token t = lexer.next();
    if (t.text.empty())
      return v;
    v.push_back(t);
  }
}

class Own {
public:
  // expected-error@+1 {{a borrow of 'name_' is returned, and its function says that the object is only lent [weavec-safe:escape]}}
  std::string_view name() WEAVEC_BORROWED { return name_; }
  std::string_view source() WEAVEC_BORROWED { return source_; }
  Own &self() WEAVEC_BORROWED { return *this; }
  const std::string &ref() const WEAVEC_BORROWED { return name_; }
  Token tok() WEAVEC_BORROWED { return {source_.substr(0, 1), 1}; }
  // expected-error@+1 {{a borrow of 'name_' is returned, and its function says that the object is only lent [weavec-safe:escape]}}
  Token tokBad() WEAVEC_BORROWED { return {name_, 1}; }
  std::string copy() WEAVEC_BORROWED { return name_; }
  std::string_view either(bool b) WEAVEC_BORROWED {
    if (b)
      return source_;
    // expected-error@+1 {{a borrow of 'name_' is returned, and its function says that the object is only lent [weavec-safe:escape]}}
    return name_;
  }
  std::string_view lit() WEAVEC_BORROWED { return "a"; }

private:
  std::string name_;
  std::string_view source_;
};
class Base {
public:
  virtual ~Base() = default;
  virtual std::string_view name() WEAVEC_BORROWED = 0;
};
class Derived : public Base {
public:
  // expected-error@+1 {{a borrow of 'name_' is returned, and its function says that the object is only lent [weavec-safe:escape]}}
  std::string_view name() override { return name_; }

private:
  std::string name_;
};
