// RFC 0048 amendment 26: what a container of pointers, or an algorithm, looks
// for is kept nowhere; what it adds is.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <vector>

struct Node {
  int value = 0;
};

struct Table {
  std::map<const void *, int> byHandle;
  std::set<Node *> nodes;
  std::unordered_map<Node *, int> count;
  std::list<Node *> list;
  std::vector<Node *> order;

  void remove(Node *p) {
    byHandle.erase(p);
    nodes.erase(p);
    count.erase(p);
    list.remove(p);
    order.erase(std::remove(order.begin(), order.end(), p), order.end());
    std::erase(order, p);
  }
  bool has(Node *p) {
    return byHandle.find(p) != byHandle.end() && nodes.count(p) != 0 &&
           count.contains(p) && nodes.lower_bound(p) != nodes.end() &&
           std::find(order.begin(), order.end(), p) != order.end();
  }
  void add(Node *p) {
    nodes.insert(p); // expected-error {{the address of 'p' is kept by 'insert', and 'add' only borrows it [weavec-safe:escape]}}
  }
  void number(Node *p) {
    count[p] = 2; // expected-error {{the address of 'p' is kept by 'operator[]', and 'number' only borrows it [weavec-safe:escape]}}
  }
  void replace(Node *old, Node *with) {
    std::replace(order.begin(), order.end(), old, with); // expected-error {{the address of 'with' is kept by 'this->order.begin()', and 'replace' only borrows it [weavec-safe:escape]}}
  }
};

// An owner's pointer that is compared is not written through.
bool holds(const std::vector<std::unique_ptr<Node>> &nodes, void *handle) {
  for (const auto &node : nodes)
    if (node.get() == handle)
      return true;
  return false;
}
