// RFC 0053, amendment 78: a view a lambda stores in what an owner it is given,
// or captured, points to (a std::unique_ptr's object) is stored in the owner.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
struct Node {
  std::string name;
  std::string_view kind;
  const std::string *from = nullptr;
  std::vector<std::string_view> tags;
};
struct Tree {
  std::vector<Node> nodes;
  std::vector<std::unique_ptr<Node>> owned;
  std::unique_ptr<Node> root;
  std::optional<Node> last;

  void tag(std::string_view kind) {
    std::for_each(owned.begin(), owned.end(), [&](auto &n) { n->kind = kind; });
    std::for_each(owned.begin(), owned.end(), [&](auto &n) { n->tags.push_back(kind); });
    std::for_each(nodes.begin(), nodes.end(), [&](auto &n) { n.kind = kind; });
  }
  void rename() {
    std::string name = "x";
    std::for_each(owned.begin(), owned.end(), [&](auto &n) { n->name = name; });
    std::for_each(owned.begin(), owned.end(), [&](auto &n) { n->name += name; });
  }

  void each() {
    std::string s = "x";
    std::for_each(owned.begin(), owned.end(), [&](auto &n) { n->kind = s; }); // expected-error {{a borrow of 's' is stored in 'this->owned.begin()', which outlives it [weavec-safe:escape]}}
  }
  void deref() {
    std::string s = "x";
    std::for_each(owned.begin(), owned.end(), [&](std::unique_ptr<Node> &n) { (*n).kind = s; }); // expected-error {{a borrow of 's' is stored in 'this->owned.begin()', which outlives it [weavec-safe:escape]}}
  }
  void all() {
    std::string s = "x";
    std::ranges::for_each(owned, [&](auto &n) { n->kind = s; }); // expected-error {{a borrow of 's' is stored in 'this->owned', which outlives it [weavec-safe:escape]}}
  }
  void address() {
    std::string s = "x";
    std::for_each(owned.begin(), owned.end(), [&](auto &n) { n->from = &s; }); // expected-error {{a borrow of 's' is stored in 'this->owned.begin()', which outlives it [weavec-safe:escape]}}
  }
  void push() {
    std::string s = "x";
    std::for_each(owned.begin(), owned.end(), [&](auto &n) { n->tags.push_back(s); }); // expected-error {{a borrow of 's' is stored in 'this->owned.begin()', which outlives it [weavec-safe:escape]}}
  }
  void inPredicate() {
    std::string s = "x";
    std::erase_if(owned, [&](auto &n) { n->kind = s; return n->name == s; }); // expected-error {{a borrow of 's' is stored in 'this->owned', which outlives it [weavec-safe:escape]}}
  }
  void called() {
    std::string s = "x";
    auto set = [&](std::unique_ptr<Node> &n) { n->kind = s; };
    set(root); // expected-error {{a borrow of 's' is stored in 'this->root', which outlives it [weavec-safe:escape]}}
  }
  void byLocal() {
    std::string s = "x";
    auto set = [&](std::unique_ptr<Node> &n) { auto &node = *n; node.kind = s; };
    set(root); // expected-error {{a borrow of 's' is stored in 'this->root', which outlives it [weavec-safe:escape]}}
  }
  void byPointer() {
    std::string s = "x";
    auto set = [&](std::unique_ptr<Node> &n) { Node *node = n.get(); node->kind = s; };
    set(root); // expected-error {{a borrow of 's' is stored in 'this->root', which outlives it [weavec-safe:escape]}}
  }
  void byLoop() {
    std::string s = "x";
    auto set = [&](std::vector<std::unique_ptr<Node>> &all) { for (auto &n : all) n->kind = s; };
    set(owned); // expected-error {{a borrow of 's' is stored in 'this->owned', which outlives it [weavec-safe:escape]}}
  }
  void whole() {
    std::string s = "x";
    std::for_each(nodes.begin(), nodes.end(), [&](auto &n) { n = Node{"", s, nullptr, {}}; }); // expected-error {{a borrow of 's' is stored in 'this->nodes.begin()', which outlives it [weavec-safe:escape]}}
  }
};
std::size_t local() {
  auto node = std::make_unique<Node>();
  {
    std::string s = "x";
    [&] { node->kind = s; }();
  }
  return node->kind.size(); // expected-error {{'node' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t localGiven() {
  std::vector<std::unique_ptr<Node>> nodes;
  {
    std::string s = "x";
    std::for_each(nodes.begin(), nodes.end(), [&](auto &n) { n->kind = s; });
  }
  return nodes[0]->kind.size(); // expected-error {{'nodes' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t caller() {
  Tree tree;
  {
    std::string s = "x";
    tree.tag(s);
  }
  return tree.nodes[0].kind.size(); // expected-error {{'tree' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
