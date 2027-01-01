// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// (RFC 0041 amendment 48.)
// RUN: %weavec_cxx -fno-builtin -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0068, amendment 14: an object that is made from one of an aliased class,
// which refers to it or borrows from what it owns.

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>
namespace trees {
class WEAVEC_ALIASED Node {
public:
  Node() = default;
  Node(const Node &) = delete;
  virtual ~Node() = default;
  std::vector<std::shared_ptr<const std::function<void()>>> handlers;
  std::vector<std::unique_ptr<Node>> kids;
  template <class T, class... Args> T &add(Args &&...args) {
    auto made = std::make_unique<T>(std::forward<Args>(args)...);
    T &out = *made;
    // expected-error@+1 {{'this' would keep a borrow of the parameter 'args', which is lent for the call only [weavec-safe:escape]}}
    insert(std::move(made));
    return out;
  }
  void insert(std::unique_ptr<Node> child);
  void clear();
};
class WEAVEC_ALIASED Tree {
public:
  void enroll(Node &node);
  void steal(Node &node);
  std::vector<Node *> nodes_;
  std::vector<std::shared_ptr<const std::function<void()>>> all;
};
class WEAVEC_ALIASED Pane;
class WEAVEC_ALIASED Handle : public Node {
public:
  explicit Handle(Pane &pane) : pane_(&pane) {}
  Pane *pane_;
};
class WEAVEC_ALIASED Name : public Node {
public:
  explicit Name(const std::string &s WEAVEC_LIFETIMEBOUND) : s_(s) {}
  const std::string &s_;
};
class WEAVEC_ALIASED Pane : public Node {
public:
  Pane() { add<Handle>(*this); }
  // expected-error@+1 {{'this->title' is a part of 'this object', which 'add' may change through 'this' [weavec-safe:call-alias]}}
  void more() { add<Name>(title); }
  std::string title;
};
void Tree::enroll(Node &node) { nodes_.push_back(&node); }
void Tree::steal(Node &node) { all.push_back(node.handlers[0]); }
} // namespace trees
namespace lists {
void use(const std::string &);
class WEAVEC_ALIASED Node {
public:
  virtual ~Node() = default;
  std::vector<std::string> names;
  std::vector<std::unique_ptr<Node>> kids;
  void take(Node &from);
  void merge(Node &from) {
    // expected-error@+1 {{the loop over 'from.names' continues after 'push_back', which may change it through another pointer [weavec-safe:stale-borrow]}}
    for (const std::string &s : from.names)
      names.push_back(s);
  }
  void merge2(const Node &from) {
    const std::string &s = from.names[0];
    names.clear();
    // expected-error@+1 {{'s' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
    use(s);
  }
  void merge3(Node &from) {
    auto kid = std::move(from.kids.back());
    from.kids.pop_back();
    kids.push_back(std::move(kid));
  }
};
void two(Node &a, Node &b) {
  const std::string &s = a.names[0];
  b.names.clear();
  // expected-error@+1 {{'s' points into what an object of a WEAVEC_ALIASED class owns, which 'clear' may have changed through another pointer to it [weavec-safe:stale-borrow]}}
  use(s);
}
void user(Node &n) {
  n.take(n);
  n.merge3(n);
  two(n, n);
}
class WEAVEC_ALIASED Other {
public:
  virtual ~Other() = default;
  std::vector<std::string> names;
};
class WEAVEC_ALIASED Both : public Node, public Other {};
void three(Node &a, Other &b) {
  const std::string &s = a.names[0];
  b.names.clear();
  use(s);
}
// expected-error@+1 {{'n' is passed twice to 'three', which may change it [weavec-safe:call-alias]}}
void user2(Both &n) { three(n, n); }
void four(std::vector<std::string> &v, Node &n) {
  n.names.clear();
  v.push_back("");
}
// expected-error@+1 {{'n.names' is a part of 'n', which 'four' may change [weavec-safe:call-alias]}}
void user3(Node &n) { four(n.names, n); }
} // namespace lists
namespace lent {
void use(std::string_view);
class WEAVEC_ALIASED Ui;
class WEAVEC_ALIASED Widget {
public:
  virtual ~Widget() = default;
  Ui *ui = nullptr;
  std::vector<std::unique_ptr<Widget>> kids;
};
class WEAVEC_ALIASED Ui {
public:
  void open(std::unique_ptr<Widget> w);
  void rename(std::string s) { name = std::move(s); }
  std::string name;
  std::vector<std::unique_ptr<Widget>> kids;
};
class WEAVEC_ALIASED Menu : public Widget {
public:
  explicit Menu(const Ui &WEAVEC_BORROWED ui);
  float x = 0;
};
class WEAVEC_ALIASED Label : public Widget {
public:
  explicit Label(const Ui &u) : text(u.name) {}
  std::string_view text;
};
class WEAVEC_ALIASED Label2 : public Widget {
public:
  // expected-error@+1 {{a borrow of 'u.name' is kept here, and its function says that it is only lent [weavec-safe:escape]}}
  explicit Label2(const Ui &WEAVEC_BORROWED u) : text(u.name) {}
  std::string_view text;
};
class WEAVEC_ALIASED Keep : public Widget {
public:
  // expected-error@+1 {{the address of 'u' is kept by 'at', and 'Keep' only borrows it [weavec-safe:escape]}}
  explicit Keep(const Ui &WEAVEC_BORROWED u) : at(&u) {}
  const Ui *at;
};
class WEAVEC_ALIASED Keep2 : public Widget {
public:
  explicit Keep2(Ui &u) : at(&u) {}
  Ui *at;
};
void a(Ui &ui) {
  auto made = std::make_unique<Menu>(ui);
  ui.open(std::move(made));
}
void b(Ui &ui) {
  auto made = std::make_unique<Label>(ui);
  ui.rename("");
  // expected-error@+1 {{'made' points into 'ui.name', which 'rename' may have changed [weavec-safe:stale-borrow]}}
  use(made->text);
}
void c(Ui &ui) {
  auto made = std::make_unique<Keep2>(ui);
  ui.rename("");
  use(made->at->name);
  ui.open(std::move(made));
}
void d(Ui &ui) {
  auto made = std::make_unique<Label>(ui);
  // expected-error@+1 {{'std::move(made)' points into 'ui', which 'open' may change [weavec-safe:call-alias]}}
  ui.open(std::move(made));
}
std::unique_ptr<Widget> e() {
  Ui ui;
  // expected-error@+1 {{'std::make_unique<Keep2>(ui)' holds a borrow of 'ui' and is returned [weavec-safe:escape]}}
  return std::make_unique<Keep2>(ui);
}
std::unique_ptr<Widget> f() {
  Ui ui;
  return std::make_unique<Menu>(ui);
}
} // namespace lent
namespace made {
void use(const std::string &);
class WEAVEC_ALIASED Ui;
class WEAVEC_ALIASED Widget {
public:
  virtual ~Widget() = default;
};
class WEAVEC_ALIASED Ui {
public:
  void open(std::unique_ptr<Widget> w);
  void rename(std::string s) { name = std::move(s); }
  std::string name;
};
class WEAVEC_ALIASED Keep2 : public Widget {
public:
  explicit Keep2(Ui &u) : at(&u) {}
  Ui *at;
};
void c(Ui &ui) {
  auto made = std::make_unique<Keep2>(ui);
  ui.open(std::move(made));
}
void c1(Ui &ui) {
  auto made = std::make_unique<Keep2>(ui);
  ui.rename("");
  ui.open(std::move(made));
}
void c2(Ui &ui) {
  auto made = std::make_unique<Keep2>(ui);
  use(made->at->name);
  ui.open(std::move(made));
}
} // namespace made
