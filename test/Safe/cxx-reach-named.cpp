// RFC 0052 §4.1, RFC 0053, amendment 75: a call given a parameter that holds a
// reference may change all of what the reference names, and so ends a borrow
// into it. A 'std::span' lets it change the elements only.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <span>
#include <string>
#include <string_view>
#include <vector>
void use(std::string_view);
struct Adder {
  std::vector<std::string> &lines;
  void add();
};
void byReference(Adder &a);
void byValue(Adder a);
void called(Adder &a) {
  auto &line = a.lines[0];
  a.add();
  use(line); // expected-error {{'line' points into 'a', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
}
void calledOnCopy(Adder a) {
  auto &line = a.lines[0];
  a.add();
  use(line); // expected-error {{'line' points into 'a', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
}
void throughPointer(Adder *a) {
  auto it = a->lines.begin();
  a->add();
  use(*it); // expected-error {{'it' points into 'a', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
}
void passed(Adder &a) {
  auto &line = a.lines[0];
  byReference(a);
  use(line); // expected-error {{'line' points into 'a', which the call to 'byReference' may reach through 'a' [weavec-safe:stale-borrow]}}
}
void passedByValue(Adder &a) {
  auto &line = a.lines[0];
  byValue(a);
  use(line); // expected-error {{'line' points into 'a', which the call to 'byValue' may reach through 'a' [weavec-safe:stale-borrow]}}
}
void inLambda(Adder &a) {
  auto &line = a.lines[0];
  auto f = [&] { a.lines.clear(); };
  f();
  use(line); // expected-error {{'line' was taken from 'a.lines' before the call of 'f', which changes 'a.lines' [weavec-safe:stale-borrow]}}
}
void ofAnother(Adder &a) {
  Adder b = a;
  auto &line = b.lines[0];
  a.add();
  use(line); // expected-error {{'line' points into 'a', which the call to 'add' may reach through its object [weavec-safe:stale-borrow]}}
}
void fill(std::span<std::string> lines);
void element(std::span<std::string> lines) {
  auto &line = lines[0];
  fill(lines);
  use(line);
}
void characters(std::span<std::string> lines) {
  std::string_view line = lines[0];
  fill(lines);
  use(line); // expected-error {{'line' points into 'lines', which the call to 'fill' may reach through 'lines' [weavec-safe:stale-borrow]}}
}
struct Lexer {
  std::string_view text;
  std::size_t at = 0;
  std::string_view word();
};
struct Parser {
  Lexer &lexer;
  std::vector<std::string_view> &out;
  void step();
};
void word(Parser &p) {
  auto word = p.lexer.word();
  p.step();
  use(word);
}
void lastWord(Parser &p) {
  auto &word = p.out[0];
  p.step();
  use(word); // expected-error {{'word' points into 'p', which the call to 'step' may reach through its object [weavec-safe:stale-borrow]}}
}
