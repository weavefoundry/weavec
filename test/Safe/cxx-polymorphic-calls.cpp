// RFC 0053 amendment 57: a call of a member function of a class with polymorphic
// objects in it reaches what they were made from, unless its body calls and
// destroys none of them.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
struct Node {
  virtual ~Node() = default;
  virtual int f() const { return 0; }
  virtual void bump() {}
};
using NodePtr = std::unique_ptr<Node>;
struct Ref final : Node {
  const std::string &x;
  explicit Ref(const std::string &a) : x(a) {}
  int f() const override { return x.size(); }
};
struct Tree {
  std::vector<NodePtr> kids;
  int n = 0;
};
class Scene {
  std::vector<NodePtr> v_;
  int n_ = 0;

public:
  void add(NodePtr n) {
    v_.push_back(std::move(n));
    ++n_;
  }
  int total() const {
    int t = 0;
    for (auto &k : v_)
      t += k->f();
    return t;
  }
  void bump() {
    for (auto &k : v_)
      k->bump();
  }
};
int a1() {
  std::string x = "a";
  Scene s;
  s.add(std::make_unique<Ref>(x));
  s.add(std::make_unique<Ref>(x));
  return s.total();
}
int a2() {
  std::string x = "a";
  const std::string &r = x;
  Scene s;
  s.add(std::make_unique<Ref>(x));
  s.add(std::make_unique<Ref>(r));
  s.bump();
  return s.total() + r.size();
}
int a4() {
  std::string x = "a";
  Scene s;
  auto put = [&](NodePtr n) { s.add(std::move(n)); };
  put(std::make_unique<Ref>(x));
  put(std::make_unique<Ref>(x));
  return s.total();
}
int a5() {
  std::string x = "a";
  Tree s;
  auto put = [&](NodePtr n) {
    s.kids.push_back(std::move(n));
    ++s.n;
  };
  put(std::make_unique<Ref>(x));
  put(std::make_unique<Ref>(x));
  return s.n;
}
int a7(const std::vector<std::string> &names) {
  Scene s;
  for (const auto &n : names)
    s.add(std::make_unique<Ref>(n));
  return s.total();
}
int a8(std::vector<std::string> &names) {
  Scene s;
  for (const auto &n : names)
    s.add(std::make_unique<Ref>(n));
  return s.total();
}
class Stage {
  std::vector<NodePtr> v_;
  NodePtr top_;
  std::string log_;

public:
  void add(NodePtr n) { v_.push_back(std::move(n)); }
  void both(NodePtr a, NodePtr b) {
    add(std::move(a));
    add(std::move(b));
  }
  void bump() {
    for (auto &k : v_)
      k->bump();
  }
  void outer() {
    log_ += "x";
    bump();
  }
  void drop() { v_.pop_back(); }
  void put(NodePtr n) { top_ = std::move(n); }
  void note() { log_ += "n"; }
};
struct Mut final : Node {
  std::string &x;
  explicit Mut(std::string &a) : x(a) {}
  void bump() override { x += "a long string that moves"; }
  ~Mut() override { x.clear(); }
};
int c1() {
  std::string x = "a";
  Stage s;
  s.add(std::make_unique<Mut>(x));
  std::string_view r = x;
  s.note();
  return r.size();
}
int c2() {
  std::string x = "a";
  Stage s;
  s.add(std::make_unique<Mut>(x));
  std::string_view r = x;
  s.both(nullptr, nullptr);
  return r.size();
}
int d1() {
  std::string x = "a";
  Stage s;
  s.add(std::make_unique<Mut>(x));
  std::string_view r = x;
  s.bump();
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'bump' may reach through its object [weavec-safe:stale-borrow]}}
}
int d2() {
  std::string x = "a";
  Stage s;
  s.add(std::make_unique<Mut>(x));
  std::string_view r = x;
  s.outer();
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'outer' may reach through its object [weavec-safe:stale-borrow]}}
}
int d3() {
  std::string x = "a";
  Stage s;
  s.add(std::make_unique<Mut>(x));
  std::string_view r = x;
  s.drop();
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'drop' may reach through its object [weavec-safe:stale-borrow]}}
}
int d4() {
  std::string x = "a";
  Stage s;
  s.put(std::make_unique<Mut>(x));
  std::string_view r = x;
  s.put(nullptr);
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'put' may reach through its object [weavec-safe:stale-borrow]}}
}
int d5() {
  std::string x = "a";
  Stage s;
  s.add(std::make_unique<Mut>(x));
  std::string_view r = x;
  auto go = [&] { s.bump(); };
  go();
  return r.size(); // expected-error {{'r' was taken from 'x' before the call of 'go', which changes 'x' [weavec-safe:stale-borrow]}}
}
int d6() {
  std::string x = "a";
  Stage s;
  s.add(std::make_unique<Mut>(x));
  std::string_view r = x;
  auto go = [&] { s.drop(); };
  go();
  return r.size(); // expected-error {{'r' was taken from 'x' before the call of 'go', which changes 'x' [weavec-safe:stale-borrow]}}
}
int c3() {
  std::string x = "a";
  Stage s;
  s.add(std::make_unique<Mut>(x));
  std::string_view r = x;
  auto go = [&] { s.note(); };
  go();
  return r.size();
}
