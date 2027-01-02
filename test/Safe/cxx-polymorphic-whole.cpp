// RFC 0053 amendment 126: an object that refers to a whole object (a stream, a
// table) keeps its borrow when what that owns changes.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
struct Engine {
  virtual ~Engine() = default;
  virtual void run() = 0;
};
struct Tree : Engine {
  std::ostream &out;
  explicit Tree(std::ostream &out WEAVEC_LIFETIMEBOUND) : out(out) {}
  void run() override { out << "x"; }
};
std::unique_ptr<Engine> make1(std::ostream &out WEAVEC_LIFETIMEBOUND) {
  return std::make_unique<Tree>(out);
}
std::unique_ptr<Engine> make2(std::ostream &WEAVEC_ESCAPES out) {
  return std::make_unique<Tree>(out);
}
std::string a() {
  std::ostringstream out;
  auto e = make1(out);
  e->run();
  out << "done";
  return out.str();
}
std::string b() {
  std::ostringstream out;
  auto e = make2(out);
  e->run();
  out << "done";
  return out.str();
}
std::string c() {
  std::ostringstream out;
  auto e = std::make_unique<Tree>(out);
  e->run();
  out << "done";
  return out.str();
}
std::string d() {
  std::ostringstream out;
  Tree e(out);
  e.run();
  out << "done";
  return out.str();
}
std::string f() {
  std::ostringstream out;
  std::unique_ptr<Engine> e = std::make_unique<Tree>(out);
  e->run();
  out << "done";
  return out.str();
}
struct Sum : Engine {
  std::vector<int> &v;
  explicit Sum(std::vector<int> &v WEAVEC_LIFETIMEBOUND) : v(v) {}
  void run() override { v.push_back(1); }
};
std::unique_ptr<Engine> make3(std::vector<int> &v WEAVEC_LIFETIMEBOUND) {
  return std::make_unique<Sum>(v);
}
int g() {
  std::vector<int> v;
  auto e = make3(v);
  e->run();
  v.push_back(2);
  e->run(); // expected-error {{'e' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  return v[0];
}
struct Tree2 {
  std::ostream &out;
  explicit Tree2(std::ostream &out) : out(out) {}
  void run() { out << "x"; }
};
struct Tree3 {
  std::ostringstream &out;
  explicit Tree3(std::ostringstream &out) : out(out) {}
  void run() { out << "x"; }
};
void c2() {
  std::ostringstream out;
  auto e = std::make_unique<Tree2>(out);
  e->run();
  out << "done";
  e->run();
}
void c3() {
  std::ostringstream out;
  auto e = std::make_unique<Tree3>(out);
  e->run();
  out << "done";
  e->run();
}
void c7() {
  std::ostringstream out;
  std::ostream &o = out;
  auto e = std::make_unique<Tree>(o);
  e->run();
  out << "done";
  e->run();
}
struct Shape {
  virtual ~Shape() = default;
  virtual int draw() = 0;
};
struct Table {
  std::vector<std::string> rows;
};
struct Cell : Shape {
  const std::string &r;
  explicit Cell(Table &t WEAVEC_LIFETIMEBOUND) : r(t.rows[0]) {}
  int draw() override { return r[0]; }
};
int k1() {
  Table t;
  t.rows.push_back("a");
  Cell e(t);
  t.rows.clear();
  return e.draw(); // expected-error {{'e' points into 't.rows', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int k2() {
  Table t;
  t.rows.push_back("a");
  auto e = std::make_unique<Cell>(t);
  t.rows.clear();
  return e->draw(); // expected-error {{'e' points into 't.rows', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int k3() {
  Table t;
  t.rows.push_back("a");
  std::unique_ptr<Shape> e = std::make_unique<Cell>(t);
  t.rows.clear();
  return e->draw(); // expected-error {{'e' points into 't.rows', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
std::unique_ptr<Shape> cell(Table &t WEAVEC_LIFETIMEBOUND) {
  return std::make_unique<Cell>(t);
}
int k4() {
  Table t;
  t.rows.push_back("a");
  auto e = cell(t);
  t.rows.clear();
  return e->draw(); // expected-error {{'e' points into 't.rows', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
struct Whole : Shape {
  Table &t;
  explicit Whole(Table &t WEAVEC_LIFETIMEBOUND) : t(t) {}
  int draw() override {
    t.rows.clear();
    return 1;
  }
};
int l1() {
  Table t;
  Whole e(t);
  t.rows.clear();
  return e.draw();
}
int l2() {
  Table t;
  auto e = std::make_unique<Whole>(t);
  t.rows.clear();
  return e->draw();
}
int l3() {
  Table t;
  std::unique_ptr<Shape> e = std::make_unique<Whole>(t);
  t.rows.clear();
  return e->draw();
}
int l4() {
  Table t;
  auto e = std::make_unique<Whole>(t);
  e->draw();
  t.rows.clear();
  return e->draw();
}
int l5() {
  Table t;
  std::vector<std::unique_ptr<Shape>> v;
  v.push_back(std::make_unique<Whole>(t));
  v[0]->draw();
  t.rows.clear();
  return v[0]->draw();
}
std::size_t viewed() {
  std::ostringstream o;
  o << "abc";
  std::string_view v = o.view();
  o << "ddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd";
  return v.size() + v[0]; // expected-error {{'v' was taken from 'o' before the call to 'operator<<', which may change what 'o' owns [weavec-safe:stale-borrow]}}
}
struct V : Shape {
  std::string_view s;
  explicit V(std::ostringstream &o WEAVEC_LIFETIMEBOUND) : s(o.view()) {}
  int draw() override { return s[0]; }
};
int made() {
  std::ostringstream o;
  o << "abc";
  std::unique_ptr<Shape> v = std::make_unique<V>(o);
  o << "dddddddddddddddddddddddddddddddddddddd";
  return v->draw(); // expected-error {{'v' was taken from 'o' before the call to 'operator<<', which may change what 'o' owns [weavec-safe:stale-borrow]}}
}
int plain() {
  std::ostringstream o;
  o << "abc";
  V v(o);
  o << "dddddddddddddddddddddddddddddddddddddd";
  return v.draw(); // expected-error {{'v' was taken from 'o' before the call to 'operator<<', which may change what 'o' owns [weavec-safe:stale-borrow]}}
}
std::unique_ptr<Shape> viewer(std::ostringstream &o WEAVEC_LIFETIMEBOUND) {
  return std::make_unique<V>(o);
}
int returned() {
  std::ostringstream o;
  o << "abc";
  auto v = viewer(o);
  o << "dddddddddddddddddddddddddddddddddddddd";
  return v->draw(); // expected-error {{'v' was taken from 'o' before the call to 'operator<<', which may change what 'o' owns [weavec-safe:stale-borrow]}}
}
