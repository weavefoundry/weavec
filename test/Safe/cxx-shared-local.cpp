// RFC 0044 amendment 23: what a local std::shared_ptr points to ends with it,
// unless another is seen that shares it: one it was copied from, or one that it
// was given to.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <memory>
#include <vector>

struct Node {
  int value = 0;
};

Node *made() {
  auto p = std::make_shared<Node>();
  p->value = 2;
  return p.get(); // expected-error {{what is returned points into 'p', which does not outlive the function [weavec-safe:escape]}}
}

struct Tree {
  std::vector<std::shared_ptr<Node>> all;
  std::map<int, std::shared_ptr<Node>> byKey;
  std::shared_ptr<Node> last;
  std::shared_ptr<Node> share(int key) const;

  // Another owner keeps it.
  Node *add() {
    auto p = std::make_shared<Node>();
    all.push_back(p);
    return p.get();
  }
  Node *move() {
    auto p = std::make_shared<Node>();
    Node *at = p.get();
    all.push_back(std::move(p));
    return at;
  }
  Node *find(int key) {
    auto p = byKey[key];
    return p.get();
  }
  Node *search(int value) {
    std::shared_ptr<Node> p;
    for (auto &each : all)
      if (each->value == value)
        p = each;
    return p.get();
  }
  // None is seen.
  Node *shared(int key) {
    auto p = share(key);
    return p.get(); // expected-error {{what is returned points into 'p', which does not outlive the function [weavec-safe:escape]}}
  }
  Node &again() {
    std::shared_ptr<Node> p;
    p = std::make_shared<Node>();
    return *p; // expected-error {{what is returned points into 'p', which does not outlive the function [weavec-safe:escape]}}
  }
  int value() {
    auto p = std::make_shared<Node>();
    return p->value;
  }
  std::shared_ptr<int> part() {
    auto p = std::make_shared<Node>();
    return std::shared_ptr<int>(p, &p->value);
  }
};
