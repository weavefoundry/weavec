// RFC 0046 §4 (amendment): a `const` global made when the program starts is
// immutable if its views name only literals and other globals; the note names
// the member that keeps one from being so.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include <weavec.h>

struct Case {
  std::string_view source;
  std::string_view expected;
  int count = 0;
};
const std::vector<Case> Cases{{"a", "b"}, {"c", "d", 3}};
const std::map<std::string, std::string_view> Names{{"a", "b"}, {"c", "d"}};
const std::unordered_map<std::string_view, int> Keywords{{"if", 1}, {"do", 2}};
const std::string Text = "abc";
const std::vector<std::string_view> Views{Text, "b"};
class Token {
public:
  Token(std::string_view text, int kind) : text_(text), kind_(kind) {}
  std::string_view text() const { return text_; }

private:
  std::string_view text_;
  int kind_;
};
const std::vector<Token> Tokens{{"a", 1}, {"b", 2}};
std::vector<Case> build() {
  std::vector<Case> all;
  all.push_back({"a", "b"});
  return all;
}
const std::vector<Case> Built = build();
class Named {
public:
  virtual ~Named() = default;
  std::string_view name = "a";
};
const std::vector<std::shared_ptr<const Named>> &names() {
  static const std::vector<std::shared_ptr<const Named>> all{
      std::make_shared<const Named>()};
  return all;
}

// The neighbors: a view of a temporary, a local, a `thread_local` or what a
// function elsewhere returns.
std::string make();
std::string_view elsewhere();
thread_local std::string Scratch;
const std::vector<std::string_view> Temporary{make()}; // expected-error {{every thread can reach the global 'Temporary', and 'std::vector<std::string_view>' is not safe to share [weavec-safe:thread-share]}}
const std::vector<Case> InMember{{make(), "b"}}; // expected-error {{every thread can reach the global 'InMember', and 'std::vector<Case>' is not safe to share [weavec-safe:thread-share]}} expected-note {{the member 'source' of 'Case', a 'std::string_view', may view what is not 'const' or what dies first; initialize it only from string literals and other 'const' globals}}
const Token Made{std::string("a"), 1}; // expected-error {{every thread can reach the global 'Made', and 'Token' is not safe to share [weavec-safe:thread-share]}}
const std::string_view Elsewhere = elsewhere(); // expected-error {{every thread can reach the global 'Elsewhere', and 'std::string_view' is not safe to share [weavec-safe:thread-share]}}
const std::vector<std::string_view> OfThread{Scratch}; // expected-error {{every thread can reach the global 'OfThread', and 'std::vector<std::string_view>' is not safe to share [weavec-safe:thread-share]}}
struct Holder {
  std::string_view text;
  Holder() : text(Scratch) {} // expected-error {{a borrow of 'Scratch', which is thread_local, is stored in 'text', which may outlive the thread or see it change [weavec-safe:escape]}}
};
const std::vector<Holder> Holders(3); // expected-error {{every thread can reach the global 'Holders', and 'std::vector<Holder>' is not safe to share [weavec-safe:thread-share]}}
std::size_t local(const std::string &text) {
  static const std::vector<std::string_view> views{text}; // expected-error {{every thread can reach the global 'views', and 'std::vector<std::string_view>' is not safe to share [weavec-safe:thread-share]}}
  return views.size();
}
struct Counter {
  mutable int hits = 0;
  std::string name;
};
const Counter Counted{0, make()}; // expected-error {{every thread can reach the global 'Counted', and 'Counter' is not safe to share [weavec-safe:thread-share]}} expected-note {{the member 'hits' of 'Counter' is 'mutable', so 'const' does not keep it from changing}}
std::vector<int> Growing; // expected-error {{every thread can reach the global 'Growing', and 'std::vector<int>' is not safe to share [weavec-safe:thread-share]}} expected-note {{'const' if it never changes}}
