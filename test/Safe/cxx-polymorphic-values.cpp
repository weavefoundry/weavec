// RFC 0053 amendment 56: a polymorphic object passed by value holds what its
// caller made it from: the function may return it, or a tree made of it, and
// the caller follows its borrows through the result.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <string>
#include <vector>
struct Node {
  virtual ~Node() = default;
  virtual int f() const { return 0; }
};
using NodePtr = std::unique_ptr<Node>;
struct Bin : Node {
  NodePtr l, r;
  Bin(NodePtr a, NodePtr b) : l(std::move(a)), r(std::move(b)) {}
};
struct One : Node {
  NodePtr l;
  explicit One(NodePtr a) : l(std::move(a)) {}
};
struct Ref : Node {
  const int &x;
  explicit Ref(const int &a) : x(a) {}
  int f() const override { return x; }
};
NodePtr id(NodePtr l) {
  return l;
}
NodePtr id2(NodePtr l) {
  NodePtr m = std::move(l);
  return m;
}
NodePtr wrap(NodePtr l);
int b0() {
  NodePtr p;
  {
    int x = 1;
    p = std::make_unique<Ref>(x);
  }
  return p->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b1() {
  NodePtr p;
  {
    int x = 1;
    p = id(std::make_unique<Ref>(x));
  }
  return p->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b2() {
  NodePtr p;
  {
    int x = 1;
    p = wrap(std::make_unique<Ref>(x));
  }
  return p->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b3() {
  NodePtr p;
  {
    int x = 1;
    NodePtr q = std::make_unique<Ref>(x);
    p = wrap(std::move(q));
  }
  return p->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b4() {
  NodePtr p;
  {
    int x = 1;
    NodePtr q = std::make_unique<Ref>(x);
    p = std::make_unique<One>(std::move(q));
  }
  return p->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b5() {
  std::unique_ptr<One> p;
  {
    int x = 1;
    NodePtr q = std::make_unique<Ref>(x);
    p = std::make_unique<One>(std::move(q));
  }
  return p->l->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
NodePtr b6(const int &x) {
  return std::make_unique<Ref>(x); // expected-error {{what is returned holds a borrow of 'x', which its type 'NodePtr' does not show [weavec-safe:escape]}}
}
NodePtr b7(const int &x) {
  return std::make_unique<One>(std::make_unique<Ref>(x)); // expected-error {{what is returned holds a borrow of 'x', which its type 'NodePtr' does not show [weavec-safe:escape]}}
}
int b8() {
  std::vector<NodePtr> v;
  {
    int x = 1;
    v.push_back(wrap(std::make_unique<Ref>(x)));
  }
  return v[0]->f(); // expected-error {{'v' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::unique_ptr<One> wrap2(NodePtr l);
int b9() {
  std::unique_ptr<One> p;
  {
    int x = 1;
    p = wrap2(std::make_unique<Ref>(x));
  }
  return p->l->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
NodePtr g2(std::vector<NodePtr> l) {
  return std::move(l[0]);
}
NodePtr g3(std::vector<NodePtr> &l) {
  NodePtr p = std::move(l.back());
  l.pop_back();
  return p;
}
struct RefN : Node {
  const Node &x;
  explicit RefN(const Node &a) : x(a) {}
};
struct RefP : Node {
  const NodePtr &x;
  explicit RefP(const NodePtr &a) : x(a) {}
};
struct RefV : Node {
  const std::vector<NodePtr> &x;
  explicit RefV(const std::vector<NodePtr> &a) : x(a) {}
};
NodePtr va1(NodePtr l) {
  return l;
}
NodePtr va2(NodePtr l) {
  return std::make_unique<Bin>(std::move(l), nullptr);
}
NodePtr va3(std::vector<NodePtr> &l) {
  return std::move(l.back());
}
NodePtr va4(std::vector<NodePtr> &l) {
  NodePtr p = std::move(l.back());
  l.pop_back();
  return p;
}
NodePtr vb1(NodePtr l) {
  return std::make_unique<RefN>(*l); // expected-error {{what is returned holds a borrow of 'l', which its type 'NodePtr' does not show [weavec-safe:escape]}}
}
NodePtr vb2(NodePtr l) {
  return std::make_unique<RefP>(l); // expected-error {{what is returned holds a borrow of 'l', which its type 'NodePtr' does not show [weavec-safe:escape]}}
}
NodePtr vb3(NodePtr &l) {
  return std::make_unique<RefN>(*l); // expected-error {{what is returned holds a borrow of 'l', which its type 'NodePtr' does not show [weavec-safe:escape]}}
}
NodePtr vb4(NodePtr &l) {
  return std::make_unique<RefP>(l); // expected-error {{what is returned holds a borrow of 'l', which its type 'NodePtr' does not show [weavec-safe:escape]}}
}
NodePtr vb5(std::vector<NodePtr> &l) {
  return std::make_unique<RefV>(l); // expected-error {{what is returned holds a borrow of 'l', which its type 'NodePtr' does not show [weavec-safe:escape]}}
}
NodePtr vb6(std::vector<NodePtr> &l) {
  return std::make_unique<RefP>(l[0]); // expected-error {{what is returned holds a borrow of 'l', which its type 'NodePtr' does not show [weavec-safe:escape]}}
}
NodePtr vb7(std::vector<NodePtr> &l) {
  return std::make_unique<RefN>(*l[0]); // expected-error {{what is returned holds a borrow of 'l', which its type 'NodePtr' does not show [weavec-safe:escape]}}
}
NodePtr vb8(const Node &l) {
  return std::make_unique<RefN>(l); // expected-error {{what is returned holds a borrow of 'l', which its type 'NodePtr' does not show [weavec-safe:escape]}}
}
NodePtr mk(NodePtr l, NodePtr r) {
  return std::make_unique<Bin>(std::move(l), std::move(r));
}
NodePtr vc1() {
  auto make = [](NodePtr l, NodePtr r) -> NodePtr {
    return std::make_unique<Bin>(std::move(l), std::move(r));
  };
  return make(std::make_unique<Node>(), nullptr);
}
NodePtr vc2() {
  auto make = [](NodePtr l) -> NodePtr {
    return std::make_unique<One>(std::move(l));
  };
  return make(std::make_unique<Node>());
}
NodePtr vc3() {
  auto make = [](NodePtr l) { return std::make_unique<One>(std::move(l)); };
  return make(std::make_unique<Node>());
}
NodePtr vc4() {
  NodePtr l = std::make_unique<Node>();
  return std::make_unique<One>(std::move(l));
}
NodePtr vc5(char o, NodePtr l) {
  if (o)
    return std::make_unique<One>(std::move(l));
  return l;
}
