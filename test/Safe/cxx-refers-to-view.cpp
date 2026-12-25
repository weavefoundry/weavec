// RFC 0053, amendment 79: what an object holds that a constructor makes only by
// giving its members the parameters; and one that refers to an object which
// holds views and owns nothing (a lexer) borrows that object, not only what
// its views point to.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
struct Token { std::string_view text; int kind = 0; };
struct Lexer {
  std::string_view text;
  std::size_t at = 0;
  Token next() { return Token{text.substr(at++, 1), 1}; }
};
struct Names {
  std::vector<std::string_view> all;
  int intern(std::string_view name) { all.push_back(name); return (int)all.size(); }
};
class Scanner {
public:
  Scanner(std::string_view text, Names &names) : text_(text), names_(names) {}
  std::optional<int> next() {
    if (at_ == text_.size())
      return std::nullopt;
    return names_.intern(text_.substr(at_++, 1));
  }
private:
  std::string_view text_;
  std::size_t at_ = 0;
  Names &names_;
};
class Parser {
public:
  explicit Parser(Lexer &lexer) : lexer_(lexer) {}
  Token take() { return lexer_.next(); }
private:
  Lexer &lexer_;
};
class Prepared {
public:
  explicit Prepared(Lexer &lexer) : lexer_(lexer) { first_ = 1; }
  Token take() { return lexer_.next(); }
private:
  Lexer &lexer_;
  int first_ = 0;
};
int scan(std::string_view text) {
  Names names;
  Scanner scanner(text, names);
  int sum = 0;
  while (auto id = scanner.next())
    sum += *id;
  return sum;
}
std::size_t outlivesLexer(const std::string &source) {
  Token token;
  {
    Lexer lexer{source};
    Parser parser(lexer);
    token = parser.take();
  }
  return token.text.size();
}

std::size_t sourceEnds() {
  Token token;
  {
    std::string source = "a";
    Lexer lexer{source};
    Parser parser(lexer);
    token = parser.take();
  }
  return token.text.size(); // expected-error {{'token' points into 'source', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int sourceChanges() {
  std::string text = "a";
  Names names;
  Scanner scanner(text, names);
  text = "b";
  return scanner.next().value_or(0); // expected-error {{'scanner' points into 'text', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}
int namesEnd(std::string_view text) {
  std::optional<Scanner> scanner;
  {
    Names names;
    scanner.emplace(text, names);
  }
  return scanner->next().value_or(0); // expected-error {{'scanner' points into 'names', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::string_view element(std::string_view text) {
  Names names;
  names.all.push_back("x");
  Scanner scanner(text, names);
  std::string_view &first = names.all[0];
  scanner.next();
  return first; // expected-error {{'first' points into 'names', which the call to 'next' may reach through its object [weavec-safe:stale-borrow]}}
}
std::size_t lexerEnds(const std::string &source) {
  std::vector<Parser> parsers;
  {
    Lexer lexer{source};
    parsers.push_back(Parser(lexer));
  }
  return parsers[0].take().text.size(); // expected-error {{'parsers' points into 'lexer', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t preparedLexerEnds(const std::string &source) {
  std::vector<Prepared> parsers;
  {
    Lexer lexer{source};
    parsers.push_back(Prepared(lexer));
  }
  return parsers[0].take().text.size(); // expected-error {{'parsers' points into 'lexer', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t emplaced(const std::string &source) {
  std::vector<Prepared> parsers;
  {
    Lexer lexer{source};
    parsers.emplace_back(lexer);
  }
  Prepared &parser = parsers[0]; // expected-error {{'parsers' points into 'lexer', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return parser.take().text.size(); // expected-error {{'parser' points into 'lexer', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t made(const std::string &source) {
  std::unique_ptr<Prepared> parser;
  {
    Lexer lexer{source};
    parser = std::make_unique<Prepared>(lexer);
  }
  return parser->take().text.size(); // expected-error {{'parser' points into 'lexer', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
// (What an element keeps of an argument that is not a view.)
struct Table { std::vector<int> rows; };
struct Cursor { Cursor(Table &table) : table(table) {} Table &table; std::size_t size() { return table.rows.size(); } };
std::size_t twoCursors() {
  Table table;
  std::vector<Cursor> cursors;
  cursors.emplace_back(table);
  cursors.emplace_back(table);
  std::size_t all = 0;
  for (Cursor &each : cursors)
    all += each.size();
  return all;
}
std::size_t tableEnds() {
  std::vector<Cursor> cursors;
  {
    Table table;
    cursors.emplace_back(table);
  }
  return cursors[0].size(); // expected-error {{'cursors' points into 'table', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
// (A token cut by a lambda that steps the view it captured.)
class Tokens {
public:
  void split(std::string_view text) {
    auto rest = text;
    auto next = [&]() -> std::optional<Token> {
      if (rest.empty())
        return std::nullopt;
      Token token{rest.substr(0, 1), 1};
      rest.remove_prefix(1);
      return token;
    };
    while (auto token = next())
      all_.push_back(*token);
  }
  void splitLocal() {
    std::string text = "a b";
    std::string_view rest = text;
    auto next = [&] { return Token{rest.substr(0, 1), 1}; };
    all_.push_back(next()); // expected-error {{a borrow of 'text' is stored in 'this->all_', which outlives it [weavec-safe:escape]}}
  }
  void inOptional() {
    std::string text = "a b";
    [&] { last_->text = text; }(); // expected-error {{a borrow of 'text' is stored in 'this->last_', which outlives it [weavec-safe:escape]}}
  }
private:
  std::vector<Token> all_;
  std::optional<Token> last_;
};
