// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046, amendment 71: what a projection returns to an algorithm that only
// compares is read there.

#include <algorithm>
#include <memory>
#include <vector>
namespace projections {
struct Node {
  std::vector<std::unique_ptr<Node>> children;
  int n = 0;
};
bool a(const Node &p, const Node &c) {
  return std::ranges::find(p.children, &c, [](const std::unique_ptr<Node> &w) {
           return w.get();
         }) != p.children.end();
}
bool b(const Node &p, const Node &c) {
  return std::ranges::find(p.children, &c, &std::unique_ptr<Node>::get) !=
         p.children.end();
}
bool c(const Node &p) {
  return std::ranges::any_of(
      p.children,
      [](Node *n) {
        n->n = 1;
        return true;
      },
      // expected-error@+1 {{'w' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
      [](const std::unique_ptr<Node> &w) { return w.get(); });
}
void d(const Node &p) {
  std::ranges::for_each(
      p.children, [](Node *n) { n->n = 1; },
      // expected-error@+1 {{'w' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
      [](const std::unique_ptr<Node> &w) { return w.get(); });
}
bool e(const Node &p, const Node &c) {
  return std::ranges::find_if(p.children, [&](const auto &w) {
           return w.get() == &c;
         }) != p.children.end();
}
Node *f(const Node &p) {
  // expected-error@+1 {{'p.children[(unsigned int)i]' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  auto at = [&](int i) { return p.children[(unsigned)i].get(); };
  return at(0);
}
bool g(const Node &p, Node *c) {
  return std::ranges::count(p.children, c,
                            [](const auto &w) { return w.get(); }) != 0;
}
} // namespace projections
