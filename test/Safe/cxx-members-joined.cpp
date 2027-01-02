// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendments 141 and 144: what a function of the class changes, by the
// members it goes through, and which of them the views in the others point into,
// by what the functions of the class store there.
#include <string>
#include <string_view>
#include <vector>

struct Token {
  std::string_view text;
  int kind = 0;
};
struct Reader {
  std::string text;
  std::string_view line() const { return text; }
  void read() { text.assign(100, 'x'); }
};
class Lexer {
public:
  Lexer(Reader &reader, std::string_view text, std::vector<std::string> &out)
      : reader_(reader), first_{reader.line()}, text_(text), out_(out) {}
  void advance() {
    reader_.read(); // expected-error {{'first_' keeps a borrow of 'reader_', which 'read' may have changed [weavec-safe:stale-borrow]}}
    current_ = Token{reader_.line(), 1};
  }
  void note() { out_.push_back("x"); }
  std::size_t helper() {
    const std::string_view word = text_.substr(1);
    note();
    return word.size();
  }
  std::size_t other_text() {
    const std::string_view word = text_;
    reader_.read(); // expected-error {{'first_' keeps a borrow of 'reader_', which 'read' may have changed [weavec-safe:stale-borrow]}}
    advance();
    return word.size();
  }
  std::size_t of_out() {
    const std::string_view word = out_[0];
    note();
    return word.size(); // expected-error {{'word' points into 'out_', which the call to 'note' may reach through its object [weavec-safe:stale-borrow]}}
  }
  std::size_t by_call() {
    const Token token = current_;
    advance();
    return token.text.size(); // expected-error {{'token' points into 'reader_', which the call to 'advance' may reach through its object [weavec-safe:stale-borrow]}}
  }
  std::size_t direct() {
    const Token token = current_;
    reader_.read(); // expected-error {{'first_' keeps a borrow of 'reader_', which 'read' may have changed [weavec-safe:stale-borrow]}} expected-error {{'current_' keeps a borrow of 'reader_', which 'read' may have changed [weavec-safe:stale-borrow]}}
    return token.text.size(); // expected-error {{'token' points into 'reader_', which 'read' may have changed [weavec-safe:stale-borrow]}}
  }
  std::size_t made_with_it() {
    const std::string_view text = first_.text;
    reader_.read(); // expected-error {{'first_' keeps a borrow of 'reader_', which 'read' may have changed [weavec-safe:stale-borrow]}} expected-error {{'current_' keeps a borrow of 'reader_', which 'read' may have changed [weavec-safe:stale-borrow]}}
    return text.size(); // expected-error {{'text' points into 'reader_', which 'read' may have changed [weavec-safe:stale-borrow]}}
  }
  std::size_t loop() {
    std::size_t n = 0;
    for (const char c : current_.text) { // expected-error {{the loop over 'this->current_.text' continues after 'read' may have changed 'reader_' [weavec-safe:stale-borrow]}}
      reader_.read(); // expected-error {{'first_' keeps a borrow of 'reader_', which 'read' may have changed [weavec-safe:stale-borrow]}} expected-error {{'current_' keeps a borrow of 'reader_', which 'read' may have changed [weavec-safe:stale-borrow]}}
      n += c == 'x';
    }
    return n;
  }

private:
  Reader &reader_;
  Token first_;
  Token current_;
  std::string_view text_;
  std::vector<std::string> &out_;
};
