// RFC 0068 amendment 3: what tells of a change of an aliased object (an event, an
// observer, an iterator over a tree) holds a reference to it and no borrow.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
class WEAVEC_ALIASED Node {
public:
  std::string text_;
  Node *next = nullptr;
};
struct Detaching {
  const Node &node;
};
struct ValueChanged {
  const Node &node;
  const std::string &before;
};
using Change = std::variant<Detaching, ValueChanged>;
class WEAVEC_ALIASED Hub {
public:
  void notify(const Change &change);
  std::vector<std::string> entries_;
};
class WEAVEC_ALIASED Document {
public:
  void ok(int id) {
    Node &node = at(id);
    hub_.notify(Detaching{node});
  }
  void ok2(int id) { hub_.notify(Change(Detaching{at(id)})); }
  void bad5(int id) {
    Node &node = at(id);
    hub_.notify(ValueChanged{node, hub_.entries_[0]}); // expected-error {{'ValueChanged{node, this->hub_.entries...' points into 'hub_', which 'notify' may change through 'this->hub_' [weavec-safe:call-alias]}}
  }
  void bad6(int id) {
    Change c = ValueChanged{at(id), hub_.entries_[0]};
    hub_.notify(c); // expected-error {{'c' points into 'hub_', which 'notify' may change through 'this->hub_' [weavec-safe:call-alias]}}
  }

private:
  Node &at(int id);
  Hub hub_;
};
class Chain {
public:
  class Iterator {
  public:
    explicit Iterator(const Node *node) : node_(node) {}
    const Node &operator*() const { return *node_; }
    const Node *const &slot() const { return node_; }
    Iterator &operator++() {
      node_ = node_->next;
      return *this;
    }
    bool operator!=(const Iterator &other) const {
      return node_ != other.node_;
    }

  private:
    const Node *node_;
  };
  explicit Chain(const Node &first) : first_(&first) {}
  Iterator begin() const { return Iterator(first_); }
  Iterator end() const { return Iterator(nullptr); }

private:
  const Node *first_;
};
const Node *okf(const Node &first) {
  for (const Node &node : Chain(first))
    if (node.text_ == "x")
      return &node;
  return nullptr;
}
const Node *bad7() {
  Node n;
  for (const Node &node : Chain(n))
    if (node.text_ == "x")
      return &node; // expected-error {{a pointer to 'n' is returned, and it does not outlive the function [weavec-safe:escape]}}
  return nullptr;
}
const std::string *bad8() {
  Node n;
  for (const Node &node : Chain(n))
    return &node.text_; // expected-error {{a pointer to 'n.text_' is returned, and it does not outlive the function [weavec-safe:escape]}}
  return nullptr;
}
const Node *const &bad9(const Node &first) {
  Chain::Iterator i(&first);
  return i.slot(); // expected-error {{what is returned points into 'i.node_', which does not outlive the function [weavec-safe:escape]}}
}
Chain bad10() {
  Node n;
  return Chain(n); // expected-error {{'Chain(n)' holds a borrow of 'n' and is returned [weavec-safe:escape]}}
}
struct Holder {
  Node node;
  Node *me() { return &node; }
};
Node *bad11() {
  Holder h;
  return h.me(); // expected-error {{a pointer to 'h.node' is returned, and it does not outlive the function [weavec-safe:escape]}}
}
Node *bad12() {
  return Holder().me(); // expected-error {{a pointer to a temporary 'Holder' is returned, and it does not outlive the function [weavec-safe:escape]}}
}

namespace observers {
class WEAVEC_ALIASED Node {
public:
  std::string text_;
  std::vector<std::unique_ptr<Node>> kids_;
  Node *up_ = nullptr;
};
class WEAVEC_ALIASED Observer {
public:
  virtual ~Observer() = default;
};
class WEAVEC_ALIASED S1 : public Observer {
public:
  void bad1(const Node &n) { last_ = n.text_; } // expected-error {{'this->last_' would keep a borrow of the parameter 'n.text_', which is lent for the call only [weavec-safe:escape]}}
  void bad2(const Node &n) { node_ = &n; }
  void ok(const Node &WEAVEC_ESCAPES n) { node_ = &n; }
  void ok2(const Node &n) {
    count(n);
    if (n.up_)
      node_ = n.up_;
  }
  void count(const Node &n);

private:
  std::string_view last_;
  const Node *node_ = nullptr;
  int n_ = 0;
};
class Finder {
public:
  void note(const Node &n) { best_ = n.text_; } // expected-error {{'this->best_' would keep a borrow of the parameter 'n.text_', which is lent for the call only [weavec-safe:escape]}}
  std::string_view best_;
};
void bad3(S1 &s) {
  Node n;
  s.ok(n);
}
int bad4() {
  std::string_view v;
  {
    Node n;
    v = n.text_;
  }
  return (int)v.size(); // expected-error {{'v' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
} // namespace observers
namespace counts {
struct WEAVEC_ALIASED Node {
  const Node *parent = nullptr;
  std::vector<std::unique_ptr<Node>> children;
};
struct Iterator {
  const Node *node = nullptr;
  const Node &operator*() const { return *node; }
  Iterator &operator++() {
    node = nullptr;
    return *this;
  }
  bool operator==(const Iterator &) const = default;
};
struct Subtree {
  const Node *root;
  Iterator begin() const { return {root}; }
  Iterator end() const { return {}; }
};
class WEAVEC_ALIASED Observer {
public:
  virtual ~Observer() = default;
};
class WEAVEC_ALIASED Statistics : public Observer {
public:
  explicit Statistics(const Node &root) {
    for (const Node &node : Subtree{&root})
      count(node);
  }

private:
  void count(const Node &node);
  std::size_t nodes_ = 0;
};
} // namespace counts
namespace visits {
struct WEAVEC_ALIASED Node {
  const Node *parent = nullptr;
  std::vector<std::unique_ptr<Node>> children;
};
struct TextChanged {
  const Node &node;
};
using Change = std::variant<TextChanged, int>;
class WEAVEC_ALIASED Observer {
public:
  virtual ~Observer() = default;
  virtual void onChange(const Change &change) = 0;
};
class WEAVEC_ALIASED Index : public Observer {
public:
  void onChange(const Change &change) override {
    std::visit(
        [this](const auto &each) {
          if constexpr (requires { each.node; })
            add(each.node);
        },
        change);
  }

private:
  void add(const Node &WEAVEC_BORROWED node) { size_ += node.children.size(); }
  std::size_t size_ = 0;
};
} // namespace visits
