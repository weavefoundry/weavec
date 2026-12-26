// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 108: a view that a function says it keeps nothing of
// (WEAVEC_BORROWED), and one given to a virtual function, which says so if it
// keeps it (WEAVEC_ESCAPES).

#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>
#include <weavec.h>

namespace table {
class StringTable {
public:
  std::string_view intern(std::string_view WEAVEC_BORROWED text);
  StringTable() = default;
  StringTable(const StringTable &) = delete;
  StringTable &operator=(const StringTable &) = delete;
private:
  std::deque<std::string> storage_;
  std::unordered_set<std::string_view> index_;
};
std::size_t use(StringTable &table) { return table.intern(std::to_string(1)).size(); }
std::size_t use_local() { StringTable table; table.intern(std::to_string(1)); return table.intern("x").size(); }
struct Raw { void raw(std::string_view text); std::vector<std::string_view> all; };
void use_raw(Raw &table) { table.raw(std::to_string(1)); } // expected-error {{a borrow of a temporary 'std::string' is stored in 'table', which outlives it [weavec-safe:escape]}}
std::string_view StringTable::intern(std::string_view text) {
  if (auto at = index_.find(text); at != index_.end()) return *at;
  storage_.push_back(std::string(text));
  index_.insert(storage_.back());
  return storage_.back();
}
class Bad {
public:
  void a(std::string_view WEAVEC_BORROWED text) { v_ = text; } // expected-error {{the view 'text' is kept here, and its function says that it is only lent [weavec-safe:escape]}}
  void b(std::string_view WEAVEC_BORROWED text) { all_.push_back(text); } // expected-error {{the view 'text' is kept here, and its function says that it is only lent [weavec-safe:escape]}}
  void c(std::string_view WEAVEC_BORROWED text) { std::string_view t = text; keep(t.substr(1)); } // expected-error {{the view 'text' is kept here, and its function says that it is only lent [weavec-safe:escape]}}
  void d(std::string_view WEAVEC_BORROWED text) { auto f = [&] { v_ = text; }; f(); } // expected-error {{the view 'text' is kept here, and its function says that it is only lent [weavec-safe:escape]}}
  void keep(std::string_view s) { v_ = s; }
  virtual void v(std::string_view WEAVEC_BORROWED text) = 0;
  virtual ~Bad() = default;
protected:
  std::string_view v_;
  std::vector<std::string_view> all_;
};
struct Bad2 : Bad { void v(std::string_view text) override { v_ = text; } }; // expected-error {{the view 'text' is kept here, and 'table::Bad2::v', which is virtual, does not say so [weavec-safe:escape]}}
void p(const char *WEAVEC_BORROWED p) { (void)p; } // expected-error {{WEAVEC_BORROWED is on a parameter that is not a view passed by value [weavec-safe:bad-annotation]}}
void q(const std::string &WEAVEC_BORROWED p) { (void)p; } // expected-error {{WEAVEC_BORROWED is on a parameter that is not a view passed by value [weavec-safe:bad-annotation]}}
void r(std::string WEAVEC_BORROWED p) { (void)p; } // expected-error {{WEAVEC_BORROWED is on a parameter that is not a view passed by value [weavec-safe:bad-annotation]}}
struct Obs { virtual ~Obs() = default; virtual void note(std::string_view t) = 0; virtual void hold(std::string_view WEAVEC_ESCAPES t) = 0; };
struct O1 : Obs { void note(std::string_view t) override { last = t; } void hold(std::string_view WEAVEC_ESCAPES t) override { last = t; } std::string_view last; }; // expected-error {{the view 't' is kept here, and 'table::O1::note', which is virtual, does not say so [weavec-safe:escape]}}
struct O2 final : Obs { void note(std::string_view t) override { all.emplace_back(t); } void hold(std::string_view WEAVEC_ESCAPES t) override { all.emplace_back(t); } std::vector<std::string> all; };
struct O3 : Obs { void note(std::string_view WEAVEC_ESCAPES t) override { last = t; } std::string_view last; }; // expected-error {{the view 't' is kept here, and 'table::Obs::note', which is virtual, does not say so [weavec-safe:escape]}}
void lend(Obs &o) { std::string s = "x"; o.note(s); o.note(std::to_string(1)); }
void lend2(Obs &o) { std::string s = "x"; o.hold(s); } // expected-error {{a borrow of 's' is stored in what 'hold' keeps, which outlives it [weavec-safe:escape]}}
void lend3(O1 &o) { std::string s = "x"; o.hold(s); } // expected-error {{a borrow of 's' is stored in what 'hold' keeps, which outlives it [weavec-safe:escape]}}
} // namespace table

namespace observer {
class Observer {
public:
  virtual ~Observer() = default;
  virtual void message(std::string_view text) = 0;
};
class Builder {
public:
  explicit Builder(Observer &observer) : observer_(observer) {}
  void build() {
    const std::string text = "started";
    observer_.message(text);
  }
private:
  Observer &observer_;
};
void remove_all(Observer &files, std::vector<std::string> names) {
  for (const std::string &name : names)
    files.message(name);
}
} // namespace observer

namespace scope {
struct Source { std::string text; };
struct Scope { std::vector<std::string_view> names; };
void add(const Source &WEAVEC_ESCAPES source, Scope &scope) {
  scope.names.push_back(source.text);
}
} // namespace scope
