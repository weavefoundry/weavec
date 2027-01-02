// RFC 0053 amendment 132: a child that is moved out of a list is its own: a
// constructor of its class hides no borrow of the list.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <weavec.h>

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>
class WEAVEC_ALIASED Node {
public:
  explicit Node(std::string named) : name(std::move(named)) {}
  std::string name;
  Node *parent = nullptr;
  std::vector<std::unique_ptr<Node>> kids;
  std::unique_ptr<Node> take(std::size_t at) {
    auto taken = std::move(kids[at]);
    kids.erase(kids.begin() + static_cast<std::ptrdiff_t>(at));
    taken->parent = nullptr;
    return taken;
  }
};
struct Tree {
  int value = 0;
  std::vector<Tree> children;
};
struct View {
  explicit View(const Tree &from WEAVEC_LIFETIMEBOUND) : node(&from) {}
  const Tree *WEAVEC_BORROWED node = nullptr;
};
std::size_t collect(const Tree &root) {
  std::vector<View> v;
  v.push_back(View(root));
  v.push_back(View(root));
  return v.size();
}
std::size_t changed(Tree &root) {
  std::vector<View> v;
  v.push_back(View(root.children[0]));
  root.children.clear();
  return v.size(); // expected-error {{'v' points into 'root.children', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
