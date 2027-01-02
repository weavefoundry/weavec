// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendments 143 and 144: the members of a struct that a function is
// given are apart, unless the functions of the program join them.
#include <string>
#include <string_view>
#include <vector>

struct Reader {
  std::string text;
  std::string_view line() const { return text; }
  void read() { text.assign(100, 'x'); }
};

// What a renderer passes to its functions: a text, and where to write.
struct Context {
  std::string_view text;
  std::string &out;
  std::vector<std::string_view> words;
};
std::size_t writes(Context &context) {
  const std::string_view text = context.text;
  context.out += "x";
  context.out.clear();
  return text.size();
}
std::size_t word(Context &context) {
  const std::string_view text = context.words[0];
  context.out += text;
  return text.size();
}
std::size_t of_out(Context &context) {
  const std::string_view text = context.out;
  context.out += "x";
  return text.size(); // expected-error {{'text' points into 'context.out', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t gives(std::string_view text) {
  std::string out;
  Context context{text, out, {text}};
  return writes(context) + word(context);
}
std::size_t gives_the_same() {
  std::string out;
  Context context{out, out, {}};
  return writes(context); // expected-error {{'words' of 'context' may point into 'out', which 'writes' may change through its member 'out' [weavec-safe:call-alias]}}
}
std::size_t gives_a_word() {
  std::string out;
  Context context{"", out, {out}};
  return word(context); // expected-error {{'words' of 'context' may point into 'out', which 'word' may change through its member 'out' [weavec-safe:call-alias]}}
}

// A function of the class stores there what it took from the reader.
struct Lines {
  Reader &reader;
  std::string_view now;
  void next() {
    reader.read();
    now = reader.line();
  }
};
std::size_t of_reader(Lines &lines) {
  const std::string_view now = lines.now;
  lines.reader.read(); // expected-error {{'lines.now' keeps a borrow of 'lines.reader', which 'read' may have changed [weavec-safe:stale-borrow]}}
  return now.size(); // expected-error {{'now' points into 'lines.reader', which 'read' may have changed [weavec-safe:stale-borrow]}}
}
// Or a function that is given one.
struct Plain {
  Reader &reader;
  std::string_view now;
  std::string_view name;
};
void next(Plain &plain) {
  plain.reader.read();
  plain.now = plain.reader.line();
}
std::size_t of_reader(Plain &plain) {
  const std::string_view now = plain.now;
  plain.reader.read(); // expected-error {{'plain.now' keeps a borrow of 'plain.reader', which 'read' may have changed [weavec-safe:stale-borrow]}}
  return now.size(); // expected-error {{'now' points into 'plain.reader', which 'read' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t of_name(Plain &plain) {
  const std::string_view name = plain.name;
  plain.reader.read(); // expected-error {{'plain.now' keeps a borrow of 'plain.reader', which 'read' may have changed [weavec-safe:stale-borrow]}}
  return name.size();
}
std::size_t lines(Reader &reader) {
  Lines lines{reader, ""};
  std::size_t n = 0;
  for (int i = 0; i < 3; ++i) {
    lines.next();
    n += lines.now.size();
  }
  return n;
}
