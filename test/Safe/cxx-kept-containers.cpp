// RFC 0048 amendment 24: a local container of pointers keeps nothing: what is
// put into it needs no WEAVEC_ESCAPES. A pointer read out of one is what was
// put in, and one that is stored where it outlives the call is kept.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <map>
#include <memory>
#include <queue>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>

struct Node {
  int value = 0;
  std::vector<std::unique_ptr<Node>> kids;
};

int sum(const Node &root) {
  std::vector<const Node *> stack;
  stack.push_back(&root);
  int all = 0;
  while (!stack.empty()) {
    const Node *node = stack.back();
    stack.pop_back();
    all += node->value;
    for (const auto &kid : node->kids)
      stack.push_back(kid.get());
  }
  return all;
}
int depth(const Node &root) {
  std::vector<std::pair<const Node *, int>> stack;
  stack.push_back({&root, 1});
  int deepest = 0;
  while (!stack.empty()) {
    auto [node, level] = stack.back();
    stack.pop_back();
    deepest = std::max(deepest, level);
    for (const auto &kid : node->kids)
      stack.emplace_back(kid.get(), level + 1);
  }
  return deepest;
}
int widest(const Node &root) {
  std::queue<const Node *> next;
  next.push(&root);
  std::size_t most = 0;
  while (!next.empty()) {
    most = std::max(most, next.size());
    const Node *node = next.front();
    next.pop();
    for (const auto &kid : node->kids)
      next.push(kid.get());
  }
  return static_cast<int>(most);
}
int counted(const Node *root) {
  std::map<const Node *, int> seen;
  std::map<int, const Node *> byValue;
  seen[root] = 1;
  byValue[root->value] = root;
  return byValue.begin()->second->value;
}
struct Tree {
  Node root;
  int size() const {
    std::vector<const Node *> stack;
    stack.push_back(&root);
    int n = 0;
    while (!stack.empty()) {
      const Node *node = stack.back();
      stack.pop_back();
      ++n;
      for (const auto &kid : node->kids)
        stack.push_back(kid.get());
    }
    return n;
  }
};
// The caller sees what the result holds.
std::vector<const Node *> nodes(const Node &root) {
  std::vector<const Node *> all;
  all.push_back(&root);
  return all;
}
std::vector<const Node *> dangling() {
  Node mine;
  return nodes(mine); // expected-error {{'nodes(mine)' holds a borrow of 'mine' and is returned [weavec-safe:escape]}}
}

struct Index {
  std::vector<const Node *> saved;
  std::vector<std::pair<const Node *, int>> pairs;
  std::map<std::string, const Node *> named;
  const Node *last = nullptr;

  void subscript(const std::string &name, const Node *node) {
    named[name] = node; // expected-error {{the address of 'node' is kept by 'named[name]', and 'subscript' only borrows it [weavec-safe:escape]}}
  }
  void element(const Node *node) {
    saved.back() = node; // expected-error {{the address of 'node' is kept by 'saved.back()', and 'element' only borrows it [weavec-safe:escape]}}
  }
  void first(const Node *node) {
    *saved.begin() = node; // expected-error {{the address of 'node' is kept by '*saved.begin()', and 'first' only borrows it [weavec-safe:escape]}}
  }
  void either(bool one, const Node *node) {
    (one ? last : saved[0]) = node; // expected-error {{the address of 'node' is kept by 'one ? last : saved[0]', and 'either' only borrows it [weavec-safe:escape]}}
  }
  void subscriptKept(const std::string &name, const Node *WEAVEC_ESCAPES node) {
    named[name] = node;
  }

  void whole(const Node &root) {
    std::vector<const Node *> stack;
    stack.push_back(&root);
    saved = std::move(stack); // expected-error {{the address of 'root' is kept by 'this->saved', and 'whole' only borrows it [weavec-safe:escape]}}
  }
  void popped(const Node &root) {
    std::vector<const Node *> stack;
    stack.push_back(&root);
    const Node *node = stack.back();
    last = node; // expected-error {{the address of 'root' is kept by 'last', and 'popped' only borrows it [weavec-safe:escape]}}
  }
  void made(const Node &root) {
    std::vector<const Node *> stack{&root};
    for (const Node *node : stack)
      saved.push_back(node); // expected-error {{the address of 'root' is kept by 'push_back', and 'made' only borrows it [weavec-safe:escape]}}
  }
  void bound(const Node &root) {
    std::vector<std::pair<const Node *, int>> stack;
    stack.emplace_back(&root, 1);
    for (auto &[node, level] : stack)
      last = node; // expected-error {{the address of 'root' is kept by 'last', and 'bound' only borrows it [weavec-safe:escape]}}
  }
  void copied(const Node &root) {
    std::vector<const Node *> stack;
    stack.push_back(&root);
    auto other = stack;
    named["x"] = other[0]; // expected-error {{the address of 'root' is kept by 'named["x"]', and 'copied' only borrows it [weavec-safe:escape]}}
  }
  void found(const Node &root) {
    std::map<int, const Node *> byValue;
    byValue[1] = &root;
    last = byValue.find(1)->second; // expected-error {{the address of 'root' is kept by 'last', and 'found' only borrows it [weavec-safe:escape]}}
  }
  void inLambda(const Node &root) {
    std::vector<const Node *> stack;
    auto put = [&] { stack.push_back(&root); };
    put();
    last = stack[0]; // expected-error {{the address of 'root' is kept by 'last', and 'inLambda' only borrows it [weavec-safe:escape]}}
  }
  void nested(const Node &root) {
    std::vector<std::vector<const Node *>> levels(1);
    levels[0].push_back(&root);
    last = levels[0][0]; // expected-error {{the address of 'root' is kept by 'last', and 'nested' only borrows it [weavec-safe:escape]}}
  }
  void passed(const Node &root) {
    std::vector<const Node *> stack;
    stack.push_back(&root);
    keep(stack.back()); // expected-error {{the address of 'root' is kept by 'keep', and 'passed' only borrows it [weavec-safe:escape]}}
  }
  void keep(const Node *WEAVEC_ESCAPES node) { last = node; }
  // The kids are in blocks of their own: references (RFC 0058).
  void lastKid(const Node &root) {
    std::vector<const Node *> kids;
    for (const auto &kid : root.kids)
      kids.push_back(kid.get());
    if (!kids.empty())
      last = kids.back();
  }
};
