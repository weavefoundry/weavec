// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendments 179 and 180: iterators that a program writes. A function
// that makes one gives access, and what an accessor of one returns is what its
// pointer leads to, which outlives it.
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>

// A list with iterators of its own.
template <typename V> class List {
  struct Node {
    V value;
    std::unique_ptr<Node> next;
  };
  struct Clears {
    explicit Clears(Node *at) { at->next.reset(); }
  };

public:
  template <typename N> class Iterator {
  public:
    explicit Iterator(N *at WEAVEC_LIFETIMEBOUND) : at_(at) {}
    auto &operator*() const { return at_->value; }
    Iterator &operator++() {
      at_ = at_->next.get();
      return *this;
    }
    bool operator==(const Iterator &) const = default;
    void nothing() {}

  private:
    N *at_;
  };
  Iterator<Node> begin() { return Iterator<Node>(head_.get()); }
  Iterator<const Node> begin() const { return Iterator<const Node>(head_.get()); }
  Iterator<Node> last() const { return Iterator<Node>(head_.get()); } // expected-error {{'this->head_' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  Iterator<const Node> last() { return std::as_const(*this).begin(); }
  // One that is not what the function returns may do more than give access.
  Iterator<Node> other() {
    Iterator<Node>(head_.get()).nothing(); // expected-error {{'this->head_.get()' is changed in a member function that is 'const' or has a 'const' overload, which only gives access [weavec-safe:owner-path]}}
    return Iterator<Node>(head_.get());
  }
  Iterator<const Node> other() const { return begin(); }
  Clears clear() { return Clears(head_.get()); } // expected-error {{'this->head_.get()' is changed in a member function that is 'const' or has a 'const' overload, which only gives access [weavec-safe:owner-path]}}
  Clears clear() const;
  void push(V value) {
    head_ = std::make_unique<Node>(Node{std::move(value), std::move(head_)});
  }

private:
  std::unique_ptr<Node> head_;
};
template class List<std::string>;
std::string iterates() {
  List<std::string> list;
  list.push("a");
  auto it = list.begin();
  auto other = list.begin();
  std::string &first = *it;
  first += *other;
  std::string &again = *list.begin();
  again += first;
  list.push("b");
  return *it; // expected-error {{'it' points into 'list.head_', which 'push' may have changed [weavec-safe:stale-borrow]}}
}

// What an accessor returns is what the pointer in its object leads to, and
// outlives the object, a temporary.
struct Node {
  std::string text;
  std::unique_ptr<Node> next;
};
struct At {
  std::string &text() const { return at->text; }
  std::string &below() const { return at->next->text; }
  Node *&slot() { return at; }
  std::string &either(std::string &other WEAVEC_LIFETIMEBOUND) const {
    return at ? at->text : other;
  }
  const int &number() const { return n; }
  At step() const { return At{at->next.get()}; }
  Node *at;
  int n = 0;
};
// One that owns what its pointer leads to, or may.
struct Both {
  const std::string &sometimes() const { return at ? at->text : own; }
  Node *at;
  std::string own = {};
};
struct Lazy {
  std::string &text() {
    if (!at) {
      own = std::make_unique<Node>();
      at = own.get();
    }
    return at->text;
  }
  Node *at = nullptr;
  std::unique_ptr<Node> own = {};
};
struct Outer {
  std::string &text() const { return in.text(); }
  At in;
};
class Chain {
public:
  At begin() { return At{head_.get()}; }
  void clear() { head_.reset(); }

private:
  std::unique_ptr<Node> head_ = std::make_unique<Node>();
};
void fine(Chain &c, Node *n) {
  std::string &a = c.begin().text();
  a += "x";
  std::string other;
  c.begin().either(other) += "x";
  std::string &b = At{n}.text();
  b += "x";
}
void changed(Chain &c) {
  std::string &s = c.begin().text();
  c.clear();
  s += "x"; // expected-error {{'s' points into 'c.head_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void changed_below(Chain &c) {
  std::string &s = c.begin().below();
  c.clear();
  s += "x"; // expected-error {{'s' points into 'c.head_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void in_the_temporary(Chain &c) {
  Node *&s = c.begin().slot();
  s = nullptr; // expected-error {{'s' points into a temporary 'At', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
int number(Chain &c) {
  const int &n = c.begin().number();
  return n; // expected-error {{'n' points into a temporary 'At', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
std::string &the_argument(Chain &c) {
  std::string other;
  return c.begin().either(other); // expected-error {{a reference to 'other' is returned, and it does not outlive the function [weavec-safe:escape]}}
}
std::string &of_a_local() {
  Chain c;
  return c.begin().text(); // expected-error {{what is returned points into 'c', which does not outlive the function [weavec-safe:escape]}}
}
std::string &of_a_node() {
  Node n;
  return At{&n}.text(); // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
}
std::size_t of_both(Node *n) {
  const std::string &s = Both{n}.sometimes();
  return s.size(); // expected-error {{'s' points into a temporary 'Both', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
void its_own() {
  std::string &s = Lazy{}.text();
  s += "x"; // expected-error {{'s' points into a temporary 'Lazy', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
std::string &element(std::vector<std::unique_ptr<Node>> &v WEAVEC_LIFETIMEBOUND) {
  return At{v[0].get()}.text();
}
void of_an_element(std::vector<std::unique_ptr<Node>> &v) {
  std::string &s = element(v);
  v.clear();
  s += "x"; // expected-error {{'s' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}

// Objects that point into themselves, or into what they own.
struct Ref { std::string s; std::string &r; Ref() WEAVEC_ESCAPES : r(s) {}  Ref(const Ref &) = delete; std::string &get() const { return r; } };
std::string &a9() { Ref r; return r.get(); } // expected-error {{what is returned points into 'r', which does not outlive the function [weavec-safe:escape]}}
void a10() { std::string *p; { Ref r; p = &r.get(); } *p += "x"; } // expected-error {{'p' points into 'r', whose lifetime has ended [weavec-safe:stale-borrow]}}
struct Mix2 {
  Mix2() : own(std::make_unique<Node>()) { at = own.get(); }
  std::string &text() { return at->text; }
  std::unique_ptr<Node> own;
  Node *at = nullptr;
};
std::string &b1() { Mix2 r; return r.text(); } // expected-error {{what is returned points into 'r', which does not outlive the function [weavec-safe:escape]}}
void b2() { std::string *p; { Mix2 r; p = &r.text(); } *p += "x"; } // expected-error {{'p' points into 'r', whose lifetime has ended [weavec-safe:stale-borrow]}}
void b3() { Mix2 r; std::string &p = r.text(); r.own.reset(); p += "x"; } // expected-error {{'p' points into 'r.own', which 'reset' may have changed [weavec-safe:stale-borrow]}}
void b4() { Mix2 r; std::string &p = r.text(); r = Mix2(); p += "x"; } // expected-error {{'p' points into 'r', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
