// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0068, amendment 14: a view that is stored in a member which the type of the
// object does not show, because a class derived from it has the member.

#include <any>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
#include <weavec.h>
namespace handlers {
void use(std::string_view s);
class WEAVEC_ALIASED Ui;
class WEAVEC_ALIASED Node {
public:
  virtual ~Node() = default;
  Ui *ui = nullptr;
  std::shared_ptr<const std::function<void()>> on;
  std::vector<std::unique_ptr<Node>> children;
};
class WEAVEC_ALIASED Label : public Node {
public:
  std::string_view text;
  const std::string *plain = nullptr;
};
class WEAVEC_ALIASED Seen {
public:
  virtual ~Seen() = default;
  Ui *ui = nullptr;
  std::string_view text;
};
class WEAVEC_ALIASED Ui {
public:
  void dispatch(Node &target);
  void look(Seen &target);
  void store(Node &target);
  void store2(Node &target);
  void store3(Label &target) { target.text = name_; }
  void click() {
    if (focus_)
      dispatch(*focus_);
    if (seen_)
      // expected-error@+1 {{'*this->seen_' would keep a borrow of 'this object', which the same object owns and callers do not see kept [weavec-safe:escape]}}
      look(*seen_);
  }

private:
  Node *focus_ = nullptr;
  Seen *seen_ = nullptr;
  std::string name_;
};
void Ui::store(Node &target) {
  if (auto *l = dynamic_cast<Label *>(&target))
    // expected-error@+1 {{'l->text' would keep a borrow of 'name_', which its type does not show, and callers of 'store' do not see it [weavec-safe:escape]}}
    l->text = name_;
}
void Ui::store2(Node &target) {
  if (auto *l = dynamic_cast<Label *>(&target))
    l->plain = &name_;
}
} // namespace handlers
namespace plain {
class Node {
public:
  virtual ~Node() = default;
  std::vector<std::unique_ptr<Node>> children;
};
class Label : public Node {
public:
  std::string_view text;
  std::string own;
};
void set(Node &n, std::string_view s) {
  if (auto *l = dynamic_cast<Label *>(&n))
    // expected-error@+1 {{'l->text' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
    l->text = s;
}
void set1(Node &n, std::string_view WEAVEC_ESCAPES s) {
  if (auto *l = dynamic_cast<Label *>(&n))
    l->text = s;
}
void set2(Node &n, const std::string &s) {
  if (auto *l = dynamic_cast<Label *>(&n))
    // expected-error@+1 {{'l->text' would keep a borrow of the parameter 's', which is lent for the call only [weavec-safe:escape]}}
    l->text = s;
}
void set3(Label &l, std::string_view s) { l.text = s; }
void set4(Node &n, std::string_view s) {
  if (auto *l = dynamic_cast<Label *>(&n))
    l->own = s;
}
void set5(std::vector<std::unique_ptr<Node>> &all, std::string_view s) {
  for (auto &n : all)
    if (auto *l = dynamic_cast<Label *>(n.get()))
      // expected-error@+1 {{'l->text' would keep a borrow of the parameter 's', which its type does not show [weavec-safe:escape]}}
      l->text = s;
}
struct Doc {
  std::string name;
  std::unique_ptr<Node> root;
  void a(Node &n) {
    if (auto *l = dynamic_cast<Label *>(&n))
      l->text = name;
  }
  void b(Node &n);
  void c(Node &n) {
    std::string_view v = name;
    if (auto *l = dynamic_cast<Label *>(&n))
      l->text = v;
  }
  void d() {
    if (auto *l = dynamic_cast<Label *>(root.get()))
      // expected-error@+1 {{'l->text' would point into 'name', a part of the same object [weavec-safe:escape]}}
      l->text = name;
  }
};
void Doc::b(Node &n) {
  if (auto *l = dynamic_cast<Label *>(&n))
    // expected-error@+1 {{'l->text' would keep a borrow of 'name', which its type does not show, and callers of 'b' do not see it [weavec-safe:escape]}}
    l->text = name;
}
void user(Node &n) {
  Doc d;
  // expected-error@+1 {{a borrow of 'd.name' is stored in 'n', which outlives it [weavec-safe:escape]}}
  d.a(n);
}
void user2(Node &n) {
  std::string s;
  // expected-error@+2 {{a borrow of 's' is stored in what 'set1' keeps, which outlives it [weavec-safe:escape]}}
  // expected-error@+1 {{a borrow of 's' is stored in 'n', which outlives it [weavec-safe:escape]}}
  set1(n, s);
}
} // namespace plain
