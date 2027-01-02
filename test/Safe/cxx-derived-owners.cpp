// RFC 0053, amendment 112: who gives a function a `Base &` goes by what a
// `Base` owns. So one that converts it to a derived class with owners of its
// own is an error, unless the base has virtual functions or names the class.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <string>
#include <vector>

struct Base { int kind = 0; };
struct Owning : Base { std::vector<std::string> items; };
struct Number : Base { long value = 0; };
struct Below : Number { std::string text; };

void trim(Base &base) {
  static_cast<Owning &>(base).items.clear(); // expected-error {{a 'Base' is converted to a 'Owning', which owns more, and nothing tells a caller that a 'Base' may be one}}
}

const std::string &first(const Base &base) {
  return static_cast<const Owning &>(base).items[0]; // expected-error {{a 'Base' is converted to a 'Owning', which owns more, and nothing tells a caller that a 'Base' may be one}}
}

std::size_t text(Base *base) {
  return static_cast<Below *>(base)->text.size(); // expected-error {{a 'Base' is converted to a 'Below', which owns more}}
}

// (What it owns is nothing.)
long number(const Base &base) { return static_cast<const Number &>(base).value; }

// A class that says so: a call may change what the rest of the object owns.
struct Node { virtual ~Node() = default; };
struct List : Node { std::vector<std::string> items; };
void clear(Node &node) { static_cast<List &>(node).items.clear(); }
std::size_t kept(List &list) {
  const std::string &item = list.items[0];
  clear(list);
  return item.size(); // expected-error {{'item' was taken from 'list' before the call to 'clear', which may change what 'list' owns}}
}

// A base that names the class.
template <typename Derived> struct Resets {
  void reset() { static_cast<Derived *>(this)->clear(); }
  void other();
};
struct Table : Resets<Table> {
  std::vector<std::string> rows;
  void clear() { rows.clear(); }
};
std::size_t by_name(Table &table) {
  const std::string &row = table.rows[0];
  table.reset();
  return row.size(); // expected-error {{'row' points into 'table.rows', which 'reset' may have changed}}
}
std::size_t elsewhere(Table &table) {
  const std::string &row = table.rows[0];
  table.other();
  return row.size(); // expected-error {{'row' points into 'table', which 'other' may have changed}}
}
template <typename Derived> std::size_t given(Resets<Derived> &base) {
  base.reset();
  return 0;
}
std::size_t passed(Table &table) {
  const std::string &row = table.rows[0];
  given(table);
  return row.size(); // expected-error {{'row' was taken from 'table' before the call to 'given}}
}
