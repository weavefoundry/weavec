// RFC 0052 §3, §4.1, amendments: a copy of an object that holds a view points
// where the view does, not into the object it was copied from; and a call ends
// it only if an object the callee may change can own what it views.
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <string>
#include <string_view>
#include <vector>

struct Token {
  std::string_view text;
  int line = 0;
};

// Owns no text: only a position in what it was given.
struct Lexer {
  std::string_view text;
  std::size_t at = 0;
  Token next() { return Token{text.substr(at++, 1), 1}; }
};
class Parser {
public:
  explicit Parser(Lexer &lexer) : lexer_(lexer) {}
  void advance() { current_ = lexer_.next(); }
  Token take() {
    Token token = current_;
    advance();
    return token;
  }
  std::size_t two() {
    const Token first = take();
    const Token second = take();
    depths_.push_back(1);
    return first.text.size() + second.text.size();
  }
  std::size_t kept() {
    const Token first = seen_[0];
    seen_.push_back(current_);
    return first.text.size();
  }
  std::size_t inside() {
    const Token &first = seen_[0];
    seen_.push_back(current_);
    return first.text.size(); // expected-error {{'first' points into 'seen_', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  }

private:
  Lexer &lexer_;
  Token current_;
  std::vector<int> depths_;
  std::vector<Token> seen_;
};
std::size_t outlives(const std::string &source) {
  Token token;
  {
    Lexer lexer{source};
    Parser parser(lexer);
    token = parser.take();
  }
  return token.text.size();
}
std::size_t sourceChanged() {
  std::string source = "a b";
  Lexer lexer{source};
  Parser parser(lexer);
  const Token token = parser.take();
  source.clear();
  return token.text.size(); // expected-error {{'token' points into 'source', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}

// Owns the text it gives views of.
struct Reader {
  std::string text;
  std::string_view line() const { return text; }
  void read() { text.assign(100, 'x'); }
};
class Session {
public:
  explicit Session(Reader &reader) : reader_(reader) {}
  void advance() {
    reader_.read();
    current_ = Token{reader_.line(), 1};
  }
  std::size_t stale() {
    const Token token = current_;
    advance();
    return token.text.size(); // expected-error {{'token' points into 'this object', which the call to 'advance' may reach through its object [weavec-safe:stale-borrow]}}
  }

private:
  Reader &reader_;
  Token current_;
};
class Owner {
public:
  Token take() { return Token{own_, 1}; }
  void advance() { own_.assign(100, 'c'); }
  std::size_t stale() {
    const Token token = take();
    advance();
    return token.text.size(); // expected-error {{'token' points into 'this object', which 'advance' may have changed [weavec-safe:stale-borrow]}}
  }

private:
  std::string own_ = "own";
};
std::size_t ownerDied() {
  Token token;
  {
    Owner owner;
    token = owner.take();
  }
  return token.text.size(); // expected-error {{'token' points into 'owner', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

// An assignment takes the views of what it is given, whose own lifetime does
// not matter.
std::size_t assigned() {
  Token token;
  {
    const std::string text = "a";
    token = Token{text, 1};
  }
  return token.text.size(); // expected-error {{'token' points into 'text', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t copied(const std::string &text) {
  Token token;
  {
    const Token other{text, 1};
    token = other;
  }
  return token.text.size();
}
struct Line {
  Token first;
  void set(const Token &token) { first = token; }
};
std::size_t stored() {
  Line line;
  {
    const std::string text = "a";
    line.set(Token{text, 1});
  }
  return line.first.text.size(); // expected-error {{'line' points into 'text', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
