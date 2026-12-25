// RFC 0048 (amendments 20 and 21): an address in an object's own bytes is
// kept however it is come by: through an accessor of the library or of the
// program (a `std::array`'s element, a short string's characters), and inside
// a struct or a container that keeps it. A pointer into a block that the
// object owns is a reference, which needs no annotation.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
#include <algorithm>
#include <any>
#include <array>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <weavec.h>

// Accessors.
struct Element {
  std::array<int, 4> cells{};
  int *at = nullptr;
  void index() { at = &cells[1]; }            // expected-error {{'this' is kept by 'at', and 'index' only borrows it}}
  void data() { at = cells.data(); }          // expected-error {{'this' is kept by 'at', and 'data' only borrows it}}
  void search() {
    at = std::max_element(cells.data(), cells.data() + 4); // expected-error {{'this' is kept by 'at', and 'search' only borrows it}}
  }
  void saying() WEAVEC_ESCAPES { at = &cells[1]; }
};
struct Holder {
  std::optional<int> maybe = 1;
  std::variant<int, long> either = 2;
  std::any some = 3;
  std::pair<std::string, int> both;
  const int *at = nullptr;
  const char *text = nullptr;
  void optional() { at = &*maybe; }                 // expected-error {{'this' is kept by 'at', and 'optional' only borrows it}}
  void variant() { at = std::get_if<int>(&either); } // expected-error {{'this' is kept by 'at', and 'variant' only borrows it}}
  void any() { at = std::any_cast<int>(&some); }     // expected-error {{'this' is kept by 'at', and 'any' only borrows it}}
  void pair() { text = std::get<0>(both).data(); }   // expected-error {{'this' is kept by 'text', and 'pair' only borrows it}}
};
struct Lexer {
  std::string source;
  const char *at = nullptr;
  Lexer() = default;
  explicit Lexer(std::string s) : source(std::move(s)), at(source.data()) {} // expected-error {{'this' is kept by 'at', and 'Lexer' only borrows it}}
  const std::string &whole() const { return source; }
  const char *begin() const { return whole().c_str(); }
  const char *elsewhere() const;
  void start() { at = source.data(); }      // expected-error {{'this' is kept by 'at', and 'start' only borrows it}}
  void first() { at = &source[0]; }         // expected-error {{'this' is kept by 'at', and 'first' only borrows it}}
  void own() { at = begin(); }              // expected-error {{'this' is kept by 'at', and 'own' only borrows it}}
  void unseen() { at = elsewhere(); }       // expected-error {{'this' is kept by 'at', and 'unseen' only borrows it}}
  void find() { at = std::strchr(source.c_str(), ' '); } // expected-error {{'this' is kept by 'at', and 'find' only borrows it}}
  void step() {
    const char *next = source.data();
    at = next + 1; // expected-error {{'this' is kept by 'at', and 'step' only borrows it}}
  }
};
void keep(std::vector<const char *> &all, const std::string &s) {
  all.push_back(s.data()); // expected-error {{the address of 's' is kept by 'push_back', and 'keep' only borrows it}}
}
void out(const char *&p, const std::string &s) {
  p = s.data(); // expected-error {{the address of 's' is kept by 'p', and 'out' only borrows it}}
}

// In a struct.
struct Text {
  const char *at = nullptr;
};
struct Number {
  const int *at = nullptr;
};
void made(std::vector<Number> &all, const int &n) {
  all.push_back(Number{&n}); // expected-error {{the address of 'n' is kept by 'all', and 'made' only borrows it}}
}
void filled(std::vector<Text> &all, const std::string &s) {
  Text t;
  t.at = s.data();
  all.push_back(t); // expected-error {{the address of 's' is kept by 'all', and 'filled' only borrows it}}
}
void given(std::vector<Number> &all, const int &WEAVEC_ESCAPES n) {
  all.push_back(Number{&n});
}
void caller(std::vector<Number> &all) {
  int local = 1;
  given(all, local); // expected-error {{a borrow of 'local' is stored in 'all', which outlives it}}
}
struct Itself {
  int n = 0;
  std::string name;
  Number number;
  Text text;
  std::vector<int *> list;
  std::unique_ptr<Number> block;
  void a() { number = Number{&n}; }         // expected-error {{'this' is kept by 'this->number', and 'a' only borrows it}}
  void b() { text = Text{name.data()}; }    // expected-error {{'this' is kept by 'this->text', and 'b' only borrows it}}
  void c() { list = {&n}; }                 // expected-error {{'this' is kept by 'this->list', and 'c' only borrows it}}
  void d() { block = std::make_unique<Number>(Number{&n}); } // expected-error {{'this' is kept by 'this->block', and 'd' only borrows it}}
  void e() WEAVEC_ESCAPES { number = Number{&n}; }
};

// What an object owns in a block, and what the flow follows in a local.
struct Blocks {
  struct Row {
    int n = 0;
    std::unique_ptr<Row> next;
  };
  std::vector<std::size_t> v;
  std::map<int, std::size_t> m;
  std::list<std::size_t> l;
  std::deque<int> d;
  std::vector<Row> rows;
  std::unique_ptr<Row> root;
  const std::size_t *at = nullptr;
  int *in = nullptr;
  Row *last = nullptr;
  Number number;
  Row *tail() { return root.get(); }
  void vector() { at = &v.front(); }
  void map() { at = &m[1]; }
  void list() { at = &l.front(); }
  void deque() { in = &d.front(); }
  void owned() { last = tail(); }
  void pointed() { last = &*root; }
  void inStruct() { number = Number{&rows[0].n}; }
};
struct Fixed {
  const char *const kinds[2] = {"a", "b"};
  const char *now = nullptr;
  const char *home = nullptr;
  const char *kind(int i) const { return kinds[i]; }
  void set(const std::string &name) {
    now = kind(1);
    home = std::getenv(name.c_str());
  }
};
std::size_t arguments(const std::string &command, const std::vector<std::string> &rest) {
  std::vector<const char *> all;
  all.push_back(command.c_str());
  for (const std::string &each : rest)
    all.push_back(each.c_str());
  Text t;
  t.at = command.data();
  return all.size();
}
