// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0068, amendment 14: a copy of a shared pointer that an object of an
// aliased class holds owns what it points to.

#include <memory>
#include <string>
#include <vector>
#include <weavec.h>
namespace actions {
class WEAVEC_ALIASED Tree;
struct Action {
  virtual ~Action() = default;
  virtual void run(Tree &tree) const = 0;
};
class WEAVEC_ALIASED Node {
public:
  virtual ~Node() = default;
  std::vector<std::shared_ptr<const Action>> actions;
  const Node *parent = nullptr;
};
class WEAVEC_ALIASED Tree {
public:
  std::vector<std::unique_ptr<Node>> removed;
};
void a(Tree &tree, const Node &node) {
  const std::shared_ptr<const Action> action = node.actions[0];
  tree.removed.clear();
  action->run(tree);
}
void b(Tree &tree, const Node &node) {
  const auto &each = node.actions[0];
  const std::shared_ptr<const Action> action = each;
  tree.removed.clear();
  action->run(tree);
}
void c(Tree &tree, const Node &node) {
  for (const auto &each : node.actions) {
    const std::shared_ptr<const Action> action = each;
    tree.removed.clear();
    action->run(tree);
    return;
  }
}
void d(Tree &tree, const Node &node) {
  for (const auto &each : node.actions) {
    const auto action = each;
    tree.removed.clear();
    action->run(tree);
    break;
  }
}
void e(Tree &tree, const Node &node) {
  const Node *n = &node;
  const std::shared_ptr<const Action> action = n->actions[0];
  tree.removed.clear();
  action->run(tree);
}
void f(Tree &tree, const Node &node) {
  for (const Node *n = &node; n; n = n->parent) {
    const std::shared_ptr<const Action> action = n->actions[0];
    tree.removed.clear();
    action->run(tree);
    return;
  }
}
void g(Tree &tree, const Node &node) {
  const Node *n = node.parent;
  const std::shared_ptr<const Action> action = n->actions[0];
  tree.removed.clear();
  action->run(tree);
}
void h(Tree &tree, const Node &node) {
  const Node *n = node.parent;
  const std::shared_ptr<const Action> &action = n->actions[0];
  tree.removed.clear();
  // expected-error@+1 {{'action' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
  action->run(tree);
}
void i(Tree &tree, const Node &node) {
  const Node *n = node.parent;
  const Action &action = *n->actions[0];
  tree.removed.clear();
  // expected-error@+1 {{'action' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
  action.run(tree);
}
struct Data {
  int n;
};
class WEAVEC_ALIASED Leaf : public Node {
public:
  std::shared_ptr<const Data> data;
};
int j(Tree &tree, const Leaf &node) {
  const std::shared_ptr<const Data> data = node.data;
  tree.removed.clear();
  return data->n;
}
int k(Tree &tree, const Leaf &node) {
  const Leaf *n = static_cast<const Leaf *>(node.parent);
  const std::shared_ptr<const Data> data = n->data;
  tree.removed.clear();
  return data->n;
}
class Label : public Action {
public:
  explicit Label(const std::string &s) : s_(s) {}
  void run(Tree &) const override { (void)s_.size(); }
  const std::string &s_;
};
class WEAVEC_ALIASED Named {
public:
  std::string name;
  Named *up = nullptr;
};
void m(Named &n, Tree &t) {
  Named *u = n.up;
  const std::shared_ptr<const Action> a = std::make_shared<Label>(u->name);
  const std::shared_ptr<const Action> b = a;
  n.name = "";
  b->run(t);
}
void o(Tree &t) {
  std::string s;
  std::shared_ptr<const Action> b;
  {
    std::string in;
    const std::shared_ptr<const Action> a = std::make_shared<Label>(in);
    b = a;
  }
  // expected-error@+2 {{'b' points into 'in', whose lifetime has ended [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{a borrow of 'in' is stored in 't', which outlives it [weavec-safe:escape]}}
  b->run(t);
}
} // namespace actions
