// RFC 0053, amendment 116: how programs change trees and lists whose nodes own
// each other, and find their nodes.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>

// One template finds the node for both twins.
class Item {
public:
  const Item *next() const { return after.get(); }
  Item *next() { return after.get(); }
  const Item *next(std::string_view v) const { return find(next(), v); }
  Item *next(std::string_view v) { return find(next(), v); }
  void drop() { after.reset(); }
  void cut(std::string_view v) { chop(next(), v); }
  const Item *chopped(std::string_view v) const;
  Item *chopped(std::string_view v) {
    return chop(next(), v); // expected-error {{'this->next()' is changed in a member function that is 'const' or has a 'const' overload}}
  }

private:
  template <class N> static N *find(N *n, std::string_view v) {
    while (n != nullptr && n->value != v)
      n = n->next();
    return n;
  }
  static Item *chop(Item *n, std::string_view v) {
    if (n != nullptr && n->value != v)
      n->drop();
    return n;
  }
  std::string value;
  std::unique_ptr<Item> after;
};

// A handle that its constructor's body fills, asked twice.
struct Tree {
  std::string value;
  std::unique_ptr<Tree> first;
  Tree *child() { return first.get(); }
  const Tree *child() const { return first.get(); }
};
class Handle {
public:
  Handle(Tree *n) { node = n; }
  Handle child() const {
    return Handle(node != nullptr ? node->child() : nullptr);
  }
  Tree *get() const { return node; }

private:
  Tree *WEAVEC_BORROWED node;
};
bool twice() {
  Tree doc;
  const Handle h(&doc);
  const bool a = h.child().child().get() != nullptr;
  const bool b = h.child().child().get() != nullptr;
  return a || b;
}
Tree *outlived() {
  Tree doc;
  const Handle h(&doc);
  return h.get(); // expected-error {{'doc'}}
}

// Taking a node out, through a link that is named by a reference.
struct WEAVEC_ALIASED Node {
  std::string value;
  std::unique_ptr<Node> first, next;
  Node *prev = nullptr;
};
void put(Node &parent, Node *child, std::unique_ptr<Node> n) {
  std::unique_ptr<Node> &link =
      child->prev != nullptr ? child->prev->next : parent.first;
  link = std::move(n);
}
void drop_next(Node &n) {
  std::unique_ptr<Node> rest = std::exchange(n.next, nullptr);
  if (rest)
    n.next = std::exchange(rest->next, nullptr);
}
void take_all(std::vector<std::unique_ptr<Node>> &nodes) {
  std::vector<std::unique_ptr<Node>> all = std::exchange(nodes, {});
  if (!all.empty())
    nodes.push_back(std::exchange(all[0], nullptr));
}

// An attribute that knows its document.
class WEAVEC_ALIASED Document {
public:
  int error = 0;
};
class WEAVEC_ALIASED Attribute {
public:
  void set_document(Document *d) { document = d; }

private:
  Document *document = nullptr;
};
class Attributes {
public:
  void add(std::unique_ptr<Attribute> a);

private:
  std::vector<std::unique_ptr<Attribute>> all;
};
class WEAVEC_ALIASED Element {
public:
  Document *document();
  void read() {
    auto a = std::make_unique<Attribute>();
    a->set_document(document());
    attributes.add(std::move(a));
  }

private:
  Attributes attributes;
};
