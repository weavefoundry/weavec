// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 145: nothing of a parameter that says WEAVEC_BORROWED, a
// view or a reference, outlives the call, in the result either.
#include <weavec.h>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
struct Extensions { std::string name; std::vector<std::string_view> views; };
struct Document { std::string source; std::vector<std::string_view> texts; };
std::unique_ptr<Document> parse(std::string source, const Extensions &WEAVEC_BORROWED extensions = {});
std::unique_ptr<Document> tied(std::string source, const Extensions &extensions = {});
std::size_t ok1() { const auto d = parse("some text"); return d->texts.size(); }
std::size_t bad1() { const auto d = tied("some text"); return d->texts.size(); } // expected-error {{'d' points into a temporary 'Extensions', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
Document one(const Extensions &WEAVEC_BORROWED e) { return {"x", {e.name}}; } // expected-error {{a borrow of 'e.name' is returned, and its function says that it is only lent [weavec-safe:escape]}}
Document two(const Extensions &WEAVEC_BORROWED e) { Document d; d.texts = e.views; return d; } // expected-error {{a borrow of what 'e.views' holds is returned, and its function says that it is only lent [weavec-safe:escape]}}
Document three(const Extensions &WEAVEC_BORROWED e, std::string_view v) { Document d; if (e.name.empty()) d.texts.push_back(v); return d; }
const std::string &four(const Extensions &WEAVEC_BORROWED e) { return e.name; } // expected-error {{a borrow of 'e.name' is returned, and its function says that it is only lent [weavec-safe:escape]}}
std::string_view five(std::string_view WEAVEC_BORROWED e) { return e.substr(1); } // expected-error {{a borrow of what 'e' holds is returned, and its function says that it is only lent [weavec-safe:escape]}}
void six(const Extensions &WEAVEC_BORROWED e, Document &d) { d.texts.push_back(e.name); } // expected-error {{'d.texts' would keep a borrow of the parameter 'e.name', which is lent for the call only [weavec-safe:escape]}}
struct Table {
  std::string_view intern(std::string_view WEAVEC_BORROWED text);
  virtual std::string_view look(const std::string &WEAVEC_BORROWED text) = 0;
  virtual ~Table() = default;
  std::deque<std::string> all;
  void add(const Extensions &WEAVEC_BORROWED e) { last = e.name; } // expected-error {{'this->last' would keep a borrow of the parameter 'e.name', which is lent for the call only [weavec-safe:escape]}}
  std::string_view last;
};
struct Keeps : Table { std::string_view look(const std::string &text) override { return text; } }; // expected-error {{a borrow of 'text' is returned, and its function says that it is only lent [weavec-safe:escape]}}
std::size_t bad2(Table &t) { const auto a = t.intern(std::to_string(1)); const auto b = t.look(std::to_string(2)); return a.size() + b.size(); } // expected-error {{'a' points into 't', which 'look' may have changed [weavec-safe:stale-borrow]}}
struct Factory { static std::unique_ptr<Document> make(const std::string &WEAVEC_BORROWED s); };
std::size_t ok3() { const auto d = Factory::make(std::to_string(1)); return d->texts.size(); }
void touch();
std::size_t ok4() { const auto d = parse("some text"); touch(); return d->texts.size(); }
void seven(const Extensions &WEAVEC_BORROWED e, Document &d) { d.texts = e.views; } // expected-error {{a borrow of what 'e.views' holds is kept here, and its function says that it is only lent [weavec-safe:escape]}}
struct Arena {
  std::deque<std::string> strings;
};
void pass(Arena &WEAVEC_PRESERVES arena); // expected-error {{WEAVEC_PRESERVES is Safe C's, and a safe C++ function does not use it [weavec-safe:bad-annotation]}}
extern "C" void from_c(int *WEAVEC_OWNED p);
void calls(Arena &arena) {
  pass(arena);
  from_c(nullptr);
}
