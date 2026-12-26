// RUN: %weavec_cxx -std=c++20 -fweavec-safe -fsyntax-only -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
//
// RFC 0053, amendment 103: what functions that call each other keep of what they
// are given is read until it no longer grows, however many ways lead from one to
// the other.

#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
struct Node;
using P = std::unique_ptr<Node>;
struct Unary { int op; P operand; };
struct Binary { int op; P left; P right; };
struct Call { std::string name; std::vector<P> args; };
struct Node { std::variant<int, Unary, Binary, Call> node; };
class Printer {
public:
  explicit Printer(std::string &out) : out_(out) {}
  void print(const Node &node, int needed) { std::visit([&](const auto &each) { write(each, needed); }, node.node); }
private:
  void write(int number, int) { out_ += std::to_string(number); }
  void write(const Unary &node, int needed) { enclosed(needed > 6, [&](Printer &self) { self.print(*node.operand, 6); }); }
  void write(const Binary &node, int needed) {
    const int own = node.op;
    enclosed(needed > own, [&](Printer &self) { self.print(*node.left, own); self.print(*node.right, own + 1); });
  }
  void write(const Call &node, int) { for (const P &arg : node.args) print(*arg, 0); }
  template <class F> void enclosed(bool parens, F &&body) { if (parens) out_ += '('; body(*this); if (parens) out_ += ')'; }
  std::string &out_;
};
// One of the functions that call each other keeps what it is given.
class Naming {
public:
  explicit Naming(std::vector<std::string_view> &names) : names_(names) {}
  void walk(const Node &node, int depth) { std::visit([&](const auto &each) { visit(each, depth); }, node.node); }
  void text(std::string_view name, int depth) { other(name, depth); }
private:
  void visit(int, int) {}
  void visit(const Unary &node, int depth) { below(depth, [&](Naming &self) { self.walk(*node.operand, 6); }); }
  void visit(const Binary &node, int depth) { below(depth, [&](Naming &self) { self.walk(*node.left, depth); }); }
  void visit(const Call &node, int depth) { text(node.name, depth); } // expected-error {{'this' would keep a borrow of the parameter 'node.name', which is lent for the call only [weavec-safe:escape]}}
  template <class F> void below(int, F &&body) { body(*this); }
  void other(std::string_view name, int depth) { if (depth > 0) text(name, depth - 1); else third(name, depth); }
  void third(std::string_view name, int depth) { if (depth < -1) other(name, 0); names_.push_back(name); }
  std::vector<std::string_view> &names_;
};
struct Names {
  std::vector<std::string_view> all;
  void one(std::string_view name, int depth) { if (depth > 0) two(name, depth - 1); }
  void two(std::string_view name, int depth) { if (depth > 1) one(name, depth - 1); else three(name, depth); }
  void three(std::string_view name, int depth) { if (depth > 1) one(name, depth - 1); else if (depth > 0) two(name, depth); all.push_back(name); }
  void none(std::string_view name, int depth) { if (depth > 0) ever(name, depth - 1); }
  void ever(std::string_view name, int depth) { if (depth > 1) none(name, depth - 1); size += name.size(); }
  std::size_t size = 0;
};
void use(const auto &...);
void keeps(int n) { Names names; { std::string s = "a"; names.one(s, n); } use(names.all); } // expected-error {{'names' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
void leaves(int n) { Names names; { std::string s = "a"; names.none(s, n); } use(names.all); }
