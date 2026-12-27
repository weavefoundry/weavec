// RFC 0068 amendment 3: a tree whose nodes point back is an owner that borrows
// nothing: it is built by a recursive function, copied, moved and taken apart.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
struct WEAVEC_ALIASED Node {
  std::string text;
  Node *parent = nullptr;
  std::vector<std::unique_ptr<Node>> children;
};
using Nodes = std::vector<std::unique_ptr<Node>>;
class Reader {
public:
  Nodes read() { return std::exchange(top_, {}); }

private:
  Nodes top_;
};
// Nodes whose parent is in the reader's own bytes.
class Inside {
public:
  Nodes read() WEAVEC_ESCAPES {
    auto n = std::make_unique<Node>();
    n->parent = &root_;
    top_.push_back(std::move(n));
    return std::exchange(top_, {});
  }

private:
  Node root_;
  Nodes top_;
};
class InOptional {
public:
  Nodes read() WEAVEC_ESCAPES {
    root_.emplace();
    auto n = std::make_unique<Node>();
    n->parent = &*root_;
    top_.push_back(std::move(n));
    return std::exchange(top_, {});
  }

private:
  std::optional<Node> root_;
  Nodes top_;
};
Nodes ok1() {
  return Reader().read();
}
Nodes ok2() {
  Reader r;
  return r.read();
}
int ok3() {
  Nodes n;
  {
    Reader r;
    n = r.read();
  }
  return (int)n.size();
}
Nodes bad1() {
  return Inside().read(); // expected-error {{a temporary is kept by 'read' [weavec-safe:escape]}} // expected-error {{'Inside().read()' holds a borrow of a temporary 'Inside' and is returned [weavec-safe:escape]}}
}
Nodes bad2() {
  Inside r;
  return r.read(); // expected-error {{'r.read()' holds a borrow of 'r' and is returned [weavec-safe:escape]}}
}
int bad3() {
  Nodes n;
  {
    Inside r;
    n = r.read();
  }
  return (int)n.size(); // expected-error {{'n' points into 'r', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
Nodes bad4() {
  return InOptional().read(); // expected-error {{a temporary is kept by 'read' [weavec-safe:escape]}} // expected-error {{'InOptional().read()' holds a borrow of a temporary 'InOptional' and is returned [weavec-safe:escape]}}
}
Node *bad5() {
  auto n = std::make_unique<Node>();
  return n.get(); // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
}
int bad6() {
  Node *p;
  {
    auto n = std::make_unique<Node>();
    p = n.get();
  }
  return (int)p->text.size(); // expected-error {{'p' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
Nodes bad7() {
  Node root;
  Nodes n;
  n.push_back(std::make_unique<Node>());
  n[0]->parent = &root;
  return n; // expected-error {{'n' holds a borrow of 'root' and is returned [weavec-safe:escape]}}
}
Nodes bad8() {
  std::array<Node, 2> root;
  Nodes n;
  n.push_back(std::make_unique<Node>());
  n[0]->parent = &root[1];
  return n; // expected-error {{'n' holds a borrow of 'root' and is returned [weavec-safe:escape]}}
}

// A tree that is built, copied and taken apart.
namespace tree {
class WEAVEC_ALIASED Node {
public:
  explicit Node(int kind) : kind_(kind) {}
  void append(std::unique_ptr<Node> child) {
    child->parent_ = this;
    children_.push_back(std::move(child));
  }
  std::unique_ptr<Node> clone() const {
    auto copy = std::make_unique<Node>(1);
    for (const auto &child : children_)
      copy->append(child->clone()); // 'may change children_ through copy'
    return copy;
  }

private:
  int kind_;
  Node *parent_ = nullptr;
  std::vector<std::unique_ptr<Node>> children_;
};
std::unique_ptr<Node> parse(int depth) {
  auto node = std::make_unique<Node>(1);
  for (int i = 0; i < depth; ++i)
    node->append(parse(depth - 1)); // 'may change a global through node'
  return node;
}

void both(Node &one, Node &other) {
  one.append(other.clone());
}
} // namespace tree
namespace moved {
struct WEAVEC_ALIASED Node {
  Node *parent = nullptr;
  std::vector<std::unique_ptr<Node>> children;
};
class WEAVEC_ALIASED Document {
public:
  int attach(std::unique_ptr<Node> node);

private:
  std::unique_ptr<Node> root_;
};
int attachAll(Document &document, std::vector<std::unique_ptr<Node>> nodes) {
  int count = 0;
  for (std::unique_ptr<Node> &node : nodes)
    count += document.attach(std::move(node));
  return count;
}

std::unique_ptr<Node> takeFirst(Node &node) {
  Node &above = *node.parent;
  std::unique_ptr<Node> taken = std::move(above.children.front());
  above.children.erase(above.children.begin());
  taken->parent = nullptr;
  return taken;
}
} // namespace moved
// A command that is given the document that it changes, by a pointer to its
// base.
namespace command {

class WEAVEC_ALIASED Node {
  const Node *parent_ = nullptr;
  std::vector<std::unique_ptr<Node>> children_;
};
class WEAVEC_ALIASED Document {
  std::unique_ptr<Node> root_;
};
class WEAVEC_ALIASED Command {
public:
  virtual ~Command() = default;
  virtual void apply(Document &document) WEAVEC_BORROWED = 0;
  virtual int target() const = 0;
};
class WEAVEC_ALIASED H {
public:
  explicit H(Document &document) : document_(document) {}
  int r1(std::unique_ptr<Command> command) {
    command->apply(document_);
    return command->target();
  }
  int r2(std::unique_ptr<Command> command) {
    Document &d = document_;
    command->apply(d);
    return command->target();
  }
  int r3(Command &command) {
    command.apply(document_);
    return command.target();
  }
  int r4(std::unique_ptr<Command> given) {
    auto command = std::move(given);
    command->apply(document_);
    return command->target();
  }

private:
  Document &document_;
};
class WEAVEC_ALIASED H2 {
public:
  int r5(std::unique_ptr<Command> command) {
    command->apply(*document_);
    return command->target();
  }

private:
  Document *document_ = nullptr;
};
class WEAVEC_ALIASED H3 {
public:
  int r6(std::unique_ptr<Command> command) {
    command->apply(document_);
    return command->target();
  }

private:
  Document document_;
};
} // namespace command
// A node that also views text is no reference only.
namespace views {
struct WEAVEC_ALIASED Item {
  std::string_view text;
  Item *parent = nullptr;
  std::vector<std::unique_ptr<Item>> children;
  void append(std::unique_ptr<Item> child, std::string &source) {
    source.clear();
    children.push_back(std::move(child));
  }
};
std::unique_ptr<Item> item(const std::string &source WEAVEC_LIFETIMEBOUND) {
  auto i = std::make_unique<Item>();
  i->text = source;
  return i;
}
void bad(Item &top, std::string source) {
  top.append(item(source), source); // expected-error {{'item(source)' points into 'source', which 'append' may change [weavec-safe:call-alias]}} // expected-error {{a borrow of 'source' is stored in 'top', which outlives it [weavec-safe:escape]}}
}
} // namespace views
