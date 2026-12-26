// RFC 0053 amendment 89: a pointer or a reference that a function finds by a
// view (a const Item * by a std::string_view) is not in what the view names,
// unless that could hold it; a view passed to a member function that is
// declared and not seen is kept nowhere when nothing the object leads to has a
// place for one (a printer on its stream); and a call through a pointer to a
// member function keeps no argument the function takes by reference.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <cstdint>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct Item {
  std::string name;
  int weight = 0;
};
class Bag {
public:
  const Item *find(std::string_view name) const;
  Item &at(std::string_view name);
  const char *in(std::string_view s) const;
  const int &pick(std::span<const int> v) const;
  const Item &item(std::span<const Item> v) const;
  const std::string &name(std::span<const Item> v) const;
  const Item *is(std::string_view name [[clang::lifetimebound]]) const;

private:
  std::vector<Item> items;
};
struct Verb {
  std::string object() const;
};
int ok1(const Bag &b, const Verb &v) {
  const Item *i = b.find(v.object());
  return i != nullptr ? i->weight : 0;
}
int ok2(Bag &b, const Verb &v) {
  Item &i = b.at(v.object());
  return i.weight;
}
const char *no3(const Bag &b) {
  std::string t = "a";
  return b.in(t); // expected-error {{what is returned points into 't', which does not outlive the function [weavec-safe:escape]}}
}
const int &no4(const Bag &b) {
  std::vector<int> v{1};
  return b.pick(v); // expected-error {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
}
const Item &no5(const Bag &b) {
  std::vector<Item> v(1);
  return b.item(v); // expected-error {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
}
const std::string &no6(const Bag &b) {
  std::vector<Item> v(1);
  return b.name(v); // expected-error {{what is returned points into 'v', which does not outlive the function [weavec-safe:escape]}}
}
int no7(const Bag &b, const Verb &v) {
  const Item *i = b.is(v.object());
  return i->weight; // expected-error {{'i' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
struct W {
  std::ostream &o;
  int d = 0;
  void q(std::string_view);
  void ok11(const std::string &s) { q(s); }
  void ok12(const std::vector<std::string> &v) {
    for (auto &s : v)
      q(s);
  }
  void ok13() {
    std::string s = "a";
    q(s);
  }
};
struct P {
  std::ostream *o;
  int d = 0;
  void q(std::string_view);
  void ok14(const std::string &s) { q(s); }
};
struct V {
  std::ostream &o;
  std::string_view v;
  void q(std::string_view);
  void no15(const std::string &s) { q(s); } // expected-error {{'this' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
  void no16() {
    std::string s;
    q(s); // expected-error {{a borrow of 's' is stored in 'this', which outlives it [weavec-safe:escape]}}
  }
};
struct Lines {
  std::vector<std::string> &all;
  void q(std::string_view);
  void ok17(const std::string &s) { q(s); }
};
struct LV {
  std::vector<std::string_view> &all;
  void q(std::string_view);
  void no18(const std::string &s) { q(s); } // expected-error {{'this' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
};
struct Base {
  virtual ~Base() = default;
  virtual void f(std::string_view) = 0;
};
struct B {
  Base &b;
  void q(std::string_view);
  void no19(const std::string &s) { q(s); } // expected-error {{'this' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
};
struct N {
  std::unique_ptr<std::ostream> o;
  std::istream &in;
  void q(std::string_view);
  void ok110(const std::string &s) { q(s); }
};
struct Sink {
  std::vector<std::shared_ptr<std::vector<std::string_view>>> all;
};
struct S1 {
  Sink &s;
  void q(std::string_view);
  void no111(const std::string &s) { q(s); } // expected-error {{'this' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
};
struct Tree {
  std::unique_ptr<Tree> l;
  std::string_view v;
};
struct S2 {
  Tree &t;
  void q(std::string_view);
  void no112(const std::string &s) { q(s); } // expected-error {{'this' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
};
struct S3 {
  std::ostream &o;
  void q(std::string_view, std::vector<std::string_view> &out);
  void no113(std::vector<std::string_view> &out) {
    std::string s;
    q(s, out); // expected-error {{a borrow of 's' is stored in 'this', which outlives it [weavec-safe:escape]}} expected-error {{a borrow of 's' is stored in 'out', which outlives it [weavec-safe:escape]}}
  }
};
struct S4 {
  std::ostream &o;
  void q(std::string_view, std::vector<std::string> &out);
  void ok114(std::vector<std::string> &out) {
    std::string s;
    q(s, out);
  }
};
struct S5 {
  std::ostream &o;
  std::shared_ptr<std::string_view> p;
  void q(std::string_view);
  void no115() {
    std::string s;
    q(s); // expected-error {{a borrow of 's' is stored in 'this', which outlives it [weavec-safe:escape]}}
  }
};
struct S6 {
  std::ostream &o;
  const char *p = nullptr;
  void q(std::string_view);
  void no116() {
    std::string s;
    q(s); // expected-error {{a borrow of 's' is stored in 'this', which outlives it [weavec-safe:escape]}}
  }
};
class Game {
public:
  Game(std::ostream &o) : out(o) { table["go"] = &Game::go; }
  void run(std::string_view line) {
    std::string text(line);
    if (auto it = table.find("go"); it != table.end())
      (this->*it->second)(text);
  }

private:
  using Handler = void (Game::*)(const std::string &);
  void go(const std::string &w) { out << w; }
  std::ostream &out;
  std::map<std::string, Handler> table;
  std::vector<std::function<void()>> listeners;
};
void ok40() {
  Game g(std::cout);
  g.run("go");
}
