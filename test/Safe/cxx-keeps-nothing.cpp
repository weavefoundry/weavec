// RFC 0053, amendment 116: a member function that says WEAVEC_BORROWED after
// its parameter list keeps nothing of its object, and one that says it of a
// parameter of an aliased class keeps no address of it; the body is checked.
// What an aliased class keeps of another pointer, the parameter says.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>

// A view of a part of the object, in what a parameter refers to.
struct Context {
  std::string_view WEAVEC_BORROWED at;
};
struct Element {
  std::string name;
  std::string_view parse(std::string_view p WEAVEC_LIFETIMEBOUND,
                         Context &c) WEAVEC_BORROWED;
  std::string_view keeps(std::string_view p WEAVEC_LIFETIMEBOUND,
                         Context &c) WEAVEC_BORROWED;
  std::string_view silent(std::string_view p WEAVEC_LIFETIMEBOUND, Context &c);
};
std::string_view all(std::string_view p WEAVEC_LIFETIMEBOUND, Context &c) {
  while (!p.empty()) {
    Element element;
    p = element.parse(p, c);
  }
  return p;
}
std::string_view unsaid(std::string_view p WEAVEC_LIFETIMEBOUND, Context &c) {
  Element element;
  return element.silent(p, c); // expected-error {{a borrow of 'element' is stored in 'c', which outlives it}}
}
std::string_view Element::parse(std::string_view p, Context &c) {
  c.at = p;
  name = std::string(p);
  return p.substr(1);
}
std::string_view Element::keeps(std::string_view p, Context &c) {
  c.at = name; // expected-error {{'c.at' would keep a borrow of 'name', and 'keeps' says that it keeps none (WEAVEC_BORROWED)}}
  return p.substr(1);
}

// Objects that others keep pointers to.
class WEAVEC_ALIASED Node {
public:
  explicit Node(std::string v) : value(std::move(v)) {}
  virtual ~Node() = default;
  virtual std::unique_ptr<Node> clone() const WEAVEC_BORROWED = 0;
  void insert(const Node &WEAVEC_BORROWED add) { all.push_back(add.clone()); }
  void insert_elsewhere(const Node &WEAVEC_BORROWED add);
  void keep(const Node &WEAVEC_BORROWED add) {
    last = &add; // expected-error {{the address of 'add' is kept by 'last', and 'keep' only borrows it}}
  }
  void link(const Node &add) { last = &add; }
  void set_value(const char *WEAVEC_NULL_TERMINATED v) { value = v; }
  void set_text(const char *v) {
    text = v; // expected-error {{the address of 'v' is kept by 'text', and 'set_text' only borrows it}}
  }
  void read(FILE *f) { value += static_cast<char>(fgetc(f)); }
  void edit(int *step);

private:
  std::string value;
  std::vector<std::unique_ptr<Node>> all;
  const Node *last = nullptr;
  const char *text = nullptr;
};
class WEAVEC_ALIASED Leaf : public Node {
public:
  explicit Leaf(std::string v) : Node(std::move(v)) {}
  std::unique_ptr<Node> clone() const override {
    return std::make_unique<Leaf>("copy");
  }
};
class WEAVEC_ALIASED Copy : public Node {
public:
  Copy() : Node("copy") {}
  std::unique_ptr<Node> clone() const override {
    auto made = std::make_unique<Copy>();
    made->from = this; // expected-error {{'this' is kept by 'made->from', and 'clone' only borrows it}}
    return made;
  }

private:
  const Copy *from = nullptr;
};
class WEAVEC_ALIASED Listed : public Node {
public:
  explicit Listed(std::vector<const Listed *> &list) : Node("listed") {
    list.push_back(this);
  }
  std::unique_ptr<Node> clone() const override { return nullptr; }
};
void temporaries(Node &node, std::vector<const Listed *> &list) {
  node.insert(Leaf("a"));
  node.insert_elsewhere(Leaf("b"));
  node.link(Leaf("c")); // expected-error {{a temporary is kept by 'link'}}
  node.insert(Listed(list)); // expected-error {{a temporary is kept by its own constructor}}
}

// Pointers to a local, a handle, a number: none is kept.
struct Close {
  void operator()(FILE *f) const { fclose(f); }
};
void edits(Node &node) {
  char text[32];
  snprintf(text, sizeof text, "%d", 7);
  node.set_value(text);
  std::unique_ptr<FILE, Close> f(fopen("x", "r"));
  if (f)
    node.read(f.get());
}
FILE *opened(const char *WEAVEC_NULL_TERMINATED name) {
  return fopen(name, "rb");
}
void reads(Node &node) {
  if (FILE *f = opened("x")) {
    node.read(f);
    fclose(f);
  }
}
void change(Node *node, int *step);
void steps() {
  Leaf leaf("a");
  {
    int step = 0;
    change(&leaf, &step);
    leaf.edit(&step);
  }
  leaf.set_value("b");
}

// It is for views, and for objects that others keep pointers to.
void misplaced(int *WEAVEC_BORROWED count) {} // expected-error {{WEAVEC_BORROWED is on a parameter that is neither a view passed by value nor a reference}}

// Copies and moves that the compiler writes keep nothing of what they copy.
class WEAVEC_ALIASED Item {
public:
  explicit Item(std::string v) : text(std::move(v)) {}
  std::string text;
  const Item *next = nullptr;
};
class WEAVEC_ALIASED Tracked {
public:
  Tracked() = default;
  Tracked(const Tracked &other) = delete;
  Tracked(Tracked &&WEAVEC_ESCAPES other) : from(&other) {}
  const Tracked *from = nullptr;
};
struct Holder {
  explicit Holder(const Item &WEAVEC_ESCAPES item) : at(&item) {}
  const Item *at;
};
void moved(std::vector<Item> &items, std::vector<std::optional<Item>> &slots,
           std::vector<std::pair<int, Item>> &pairs,
           std::vector<Tracked> &tracked) {
  items.push_back(Item("a"));
  items.emplace_back(Item("b"));
  slots.push_back(Item("c"));
  slots.emplace_back(Item("d"));
  pairs.emplace_back(1, Item("e"));
  std::optional<Item> one(Item("f"));
  const auto owned = std::make_unique<Item>(Item("g"));
  const auto holder = std::make_unique<Holder>(Item("h")); // expected-error {{a temporary is kept by 'make_unique'}}
  tracked.push_back(Tracked()); // expected-error {{a temporary is kept by 'push_back'}}
}
