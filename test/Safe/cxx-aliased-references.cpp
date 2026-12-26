// RFC 0068: a pointer or a reference to an object of an aliased class is a
// reference in a local as it is in a member: a call that changes, or removes,
// the object leaves it. A borrow into what such an object owns ends at a
// change of any object that may be the same one, or own it.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

class WEAVEC_ALIASED Node {
public:
  explicit Node(std::string text) : name(std::move(text)) {}
  void remove(const Node &child);
  void clear() { children.clear(); }
  void rename(std::string_view text) { name = std::string(text); }
  Node *next();
  virtual ~Node() = default;
  virtual void visit();
  std::string name;
  std::vector<std::unique_ptr<Node>> children;
  Node *parent = nullptr;
};

void keep(std::unique_ptr<Node> node);
void change(std::vector<std::unique_ptr<Node>> &nodes);
void both(Node &one, Node &other);

// §2: calls, and moves of an owner.
void removeEach(Node &node) {
  for (Node *child = node.next(); child != nullptr;) {
    Node *following = child->next();
    node.remove(*child);
    child = following;
  }
}
void parentRemoves(Node &child) { child.parent->remove(child); }
void ownChild(Node &node) { node.remove(*node.children.at(0)); }
std::string afterChange(std::vector<std::unique_ptr<Node>> &nodes) {
  Node &first = *nodes.at(0);
  change(nodes);
  return first.name;
}
void besideOwner(Node &node) { both(node, *node.children.at(0)); }
Node *moved() {
  auto node = std::make_unique<Node>("a");
  Node *raw = node.get();
  keep(std::move(node));
  raw->rename("b");
  return raw;
}
void worklist(Node &root) {
  std::vector<Node *> todo{&root};
  while (!todo.empty()) {
    Node *node = todo.back();
    todo.pop_back();
    node->visit();
    for (auto &child : node->children)
      todo.push_back(child.get());
  }
}

// What the function itself does to the owner ends them as before.
std::string reset() {
  auto node = std::make_unique<Node>("a");
  Node *raw = node.get();
  node.reset();
  return raw->name; // expected-error {{'raw' points into 'node', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}
std::string grown(std::vector<std::unique_ptr<Node>> &nodes) {
  std::unique_ptr<Node> &first = nodes.at(0);
  nodes.push_back(std::make_unique<Node>("b"));
  return first->name; // expected-error {{'first' points into 'nodes', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
std::string left() {
  Node *raw = nullptr;
  {
    auto node = std::make_unique<Node>("a");
    raw = node.get();
  }
  return raw->name; // expected-error {{'raw' points into 'node', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
Node *returned() {
  auto node = std::make_unique<Node>("a");
  Node *raw = node.get();
  return raw; // expected-error {{what is returned points into 'node', which does not outlive the function [weavec-safe:escape]}}
}

// §3: what an aliased object owns.
std::string otherOne(Node &one, Node &other) {
  std::string_view name = one.name;
  other.rename("x");
  return std::string(name); // expected-error {{'name' points into what an object of a WEAVEC_ALIASED class owns, which 'rename' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
std::string itsOwner(Node &one, Node &other) {
  std::string_view name = one.name;
  other.clear();
  return std::string(name); // expected-error {{which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
std::string throughParent(Node &node) {
  std::string_view name = node.name;
  node.parent->rename("x");
  return std::string(name); // expected-error {{which 'rename' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
std::string ofParent(Node &node) {
  std::string_view name = node.parent->name;
  node.rename("x");
  return std::string(name); // expected-error {{which 'rename' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
std::string ofOwner(std::unique_ptr<Node> &owner, Node &node) {
  std::string_view name = owner->name;
  node.rename("x");
  return std::string(name); // expected-error {{which 'rename' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
std::string byOwner(std::unique_ptr<Node> &owner, Node &node) {
  std::string_view name = node.name;
  owner.reset();
  return std::string(name); // expected-error {{which 'reset' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
}
void loop(Node &one, Node &other) {
  for (auto &child : one.children) // expected-error {{the loop over 'one.children' continues after 'clear', which may change it through another pointer [weavec-safe:stale-borrow]}}
    other.clear();
}

// Not what another member holds, a copy, or the object itself.
void anotherMember(Node &one, Node &other) {
  for (auto &child : one.children)
    other.name += child->name;
}
std::string copied(Node &one, Node &other) {
  const std::string name = one.name;
  other.clear();
  return name;
}
std::string whole(Node &one, Node &other) {
  std::string &name = one.name;
  other.rename("x");
  return name;
}
// Nor what a node's child does: a tree is walked in place.
void walk(Node &node) {
  node.name += "!";
  for (auto &child : node.children)
    walk(*child);
}
void Node::visit() {
  for (auto &child : children)
    child->visit();
}
