// RFC 0047, amendment 24: no object of an aliased class is in storage that
// changes type in place: a pointer that another object kept to it would read
// the alternative that came after it.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>
#include <memory>
#include <string>
#include <variant>
#include <vector>

class WEAVEC_ALIASED Node {
public:
  explicit Node(int value) { data_.assign(4, value); }
  void link(Node &other) { other_ = &other; }

private:
  Node *other_ = nullptr;
  std::vector<int> data_;
};

struct Part {
  Node node{1};
  std::string text;
};

using Either = std::variant<Node, long>;
using Owner = std::variant<std::unique_ptr<Node>, long>;

void one(Node &node, Either &WEAVEC_ESCAPES either) {
  node.link(std::get<Node>(either)); // expected-error {{holds a 'Node', whose class is WEAVEC_ALIASED, where contents change type in place [weavec-safe:escape]}}
}

void part(Node &node, std::variant<Part, long> &WEAVEC_ESCAPES either) {
  Part &part = std::get<Part>(either); // expected-error {{holds a 'Node', whose class is WEAVEC_ALIASED, where contents change type in place [weavec-safe:escape]}}
  node.link(part.node);
}

// (The object lies apart, and is released as any other.)
void owned(Node &node, Owner &either) {
  if (auto *held = std::get_if<std::unique_ptr<Node>>(&either))
    node.link(**held);
}
