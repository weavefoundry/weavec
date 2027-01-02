// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// A call that changes what an out parameter borrows, and gives it as much again,
// has put that in its place (RFC 0073, amendment 9).
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

struct Document {
  std::string_view source;
  std::vector<std::string_view> parts;
};
class Pass {
public:
  virtual ~Pass() = default;
  virtual int run(Document &document) = 0;
};
class Manager {
public:
  int all(Document &document) const {
    int changes = 0;
    for (const auto &pass : passes_)
      changes += pass->run(document);
    return changes;
  }
  int own(std::string_view text) const {
    Document document{text, {}};
    int changes = 0;
    for (const auto &pass : passes_)
      changes += pass->run(document);
    return changes;
  }

private:
  std::vector<std::unique_ptr<Pass>> passes_;
};

struct Token {
  std::string_view text;
};
class Lexer {
public:
  bool next(Token &token);
  bool skip(Token &token) WEAVEC_BORROWED;
  bool list(std::vector<Token> &tokens);
  void reset();

private:
  std::string buffer_;
};
void last(Lexer &WEAVEC_ESCAPES lexer, Token &token) {
  while (lexer.next(token)) {
  }
}
void ended(Lexer &WEAVEC_ESCAPES lexer, Token &token) {
  lexer.next(token);
  lexer.reset(); // expected-error {{'token' keeps a borrow of 'lexer', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
void other(Lexer &WEAVEC_ESCAPES lexer, Token &one, Token &two) {
  lexer.next(one);
  lexer.next(two); // expected-error {{'one' keeps a borrow of 'lexer', which 'next' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t twice(Lexer &lexer) {
  Token token;
  lexer.next(token);
  lexer.next(token); // expected-error {{'token' points into 'lexer', which 'next' may change [weavec-safe:call-alias]}}
  return token.text.size();
}
std::size_t lists(Lexer &lexer) {
  std::vector<Token> tokens;
  lexer.list(tokens);
  lexer.list(tokens);
  return tokens.front().text.size(); // expected-error {{'tokens' points into 'lexer', which 'list' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t skips(Lexer &lexer) {
  Token token;
  while (lexer.skip(token)) {
  }
  return token.text.size();
}

// The pointers of an object of an aliased class are references.
class WEAVEC_ALIASED Block {
public:
  void branch(Block &to);
  void append(int code);

private:
  std::vector<Block *> before_;
  std::vector<int> codes_;
};
void copy(Block &to, Block &after) {
  to.branch(after);
  to.append(1);
}
