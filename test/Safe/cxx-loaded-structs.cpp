// RFC 0058 amendment 27: a struct whose borrows are plain pointers, copied out of
// memory, holds what a pointer loaded from there is: a reference. It points into
// nothing that a change of the container ends. A view in it is still a borrow.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stack>
#include <string>
#include <string_view>
#include <vector>

struct Token {
  std::string name;
  double value = 0;
  double *variable = nullptr;
};

double add(std::stack<Token> &tokens) {
  Token b = tokens.top();
  tokens.pop();
  Token a = tokens.top();
  tokens.pop();
  return a.value + (b.variable != nullptr ? *b.variable : b.value);
}
double last(std::vector<Token> &tokens) {
  const Token b = std::move(tokens.back());
  tokens.pop_back();
  return b.value;
}
struct Reader {
  std::vector<Token> all;
  Token current;
  void next() {
    current = all.back();
    all.pop_back();
    if (current.variable != nullptr)
      current.value = *current.variable;
  }
};

// A reference to one ends with it.
double reference(std::vector<Token> &tokens) {
  const Token &b = tokens.back();
  tokens.pop_back();
  return b.value; // expected-error {{'b' points into 'tokens', which 'pop_back' may have changed [weavec-safe:stale-borrow]}}
}
struct Word {
  std::string_view text;
  double *variable = nullptr;
};
struct Text {
  std::string all;
  std::vector<Word> words;
};
// (A view in memory is a reference too: RFC 0058.)
std::size_t view(Text &text) {
  const Word w = text.words.back();
  text.words.pop_back();
  return w.text.size();
}
std::size_t word(std::vector<Word> &words) {
  const Word w = words.back();
  words.pop_back();
  return w.text.size();
}
std::size_t text(std::vector<Text> &texts) {
  const std::string_view w = texts.back().all;
  texts.pop_back();
  return w.size(); // expected-error {{'w' points into 'texts', which 'pop_back' may have changed [weavec-safe:stale-borrow]}}
}
// One that was made here points where it was made to.
double made() {
  Token t;
  {
    double x = 1;
    t = Token{"x", 0, &x};
  }
  return *t.variable; // expected-error {{'t' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
