// RFC 0053, amendment 78: a view a lambda stores in what a pointer it captured
// points to, or in a member of the object it captured, is stored there.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <memory>
#include <string>
#include <string_view>
#include <vector>
struct Node {
  std::string name;
  std::string_view kind;
  std::vector<std::string_view> tags;
};
std::size_t pointer() {
  Node node;
  Node *at = &node;
  {
    std::string s = "x";
    [&] { at->kind = s; }();
  }
  return node.kind.size(); // expected-error {{'node' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t pointerCopied() {
  auto node = std::make_unique<Node>();
  Node *at = node.get();
  {
    std::string s = "x";
    [at, &s] { at->tags.push_back(s); }();
  }
  return node->tags.size() + node->tags[0].size(); // expected-error {{'node' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
std::size_t pointerMade() {
  Node node;
  {
    std::string s = "x";
    [at = &node, &s] { (*at).kind = s; }();
  }
  return node.kind.size(); // expected-error {{'node' points into 's', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct Tree {
  Node root;
  std::unique_ptr<Node> owned;
  std::vector<std::string_view> all;
  void copies() {
    std::string s = "x";
    [&] { root.name = s; owned->name = s; }();
  }
  void view(std::string_view s) {
    [&] { root.kind = s; owned->kind = s; all.push_back(s); }();
  }
  void literal() {
    std::string_view s = "x";
    [&] { root.kind = s; all.push_back(s); }();
  }
  void member() {
    std::string s = "x";
    [&] { root.kind = s; }(); // expected-error {{a borrow of 's' is stored in 'this->root', which outlives it [weavec-safe:escape]}}
  }
  void inOwned() {
    std::string s = "x";
    [this, &s] { owned->kind = s; }(); // expected-error {{a borrow of 's' is stored in 'this->owned', which outlives it [weavec-safe:escape]}}
  }
  void element() {
    std::string s = "x";
    [&] { all.push_back(s); }(); // expected-error {{a borrow of 's' is stored in 'this->all', which outlives it [weavec-safe:escape]}}
  }
  void assigned() {
    std::string s = "x";
    [&] { all[0] = s; }(); // expected-error {{a borrow of 's' is stored in 'this->all', which outlives it [weavec-safe:escape]}}
  }
  void byPointer() {
    std::string s = "x";
    Node *at = owned.get();
    [&] { at->kind = s; }(); // expected-error {{a borrow of 's' is stored in what 'at' points to, which outlives it [weavec-safe:escape]}}
  }
  void nested() {
    std::string s = "x";
    [&] { [&] { root.tags.push_back(s); }(); }(); // expected-error {{a borrow of 's' is stored in 'this->root', which outlives it [weavec-safe:escape]}}
  }
  void given() {
    std::string s = "x";
    auto set = [&](Node &node) { node.kind = s; };
    [&] { set(root); }(); // expected-error {{a borrow of 's' is stored in 'this->root', which outlives it [weavec-safe:escape]}}
  }
};
