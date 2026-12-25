// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify %s
// expected-note@* {{'weavec fix' applies them}}
//
// The note of `call-alias` asks whether an argument can be copied; a class that
// holds containers of itself is asked once.
#include <memory>
#include <string>
#include <vector>

struct Tree {
  std::string name;
  std::vector<Tree> kids;
};
struct Node {
  std::vector<Node> all;
  std::vector<std::unique_ptr<Node>> kids;
};
void both(Tree &a, const Tree &b);
void move(Node &a, Node &b);

void copies(Tree &tree) {
  // expected-error@+3 {{'tree.kids[0]' points into 'tree', which 'both' may change through 'tree' [weavec-safe:call-alias]}}
  // expected-note@+2 {{pass a copy}}
  // expected-note@+1 {{'weavec explain call-alias' explains this rule}}
  both(tree, tree.kids[0]);
}
void owner(Node &node) {
  // expected-error@+2 {{'*node.kids[0]' points into 'node', which 'move' may change through 'node' [weavec-safe:call-alias]}}
  // expected-note@+1 {{leave out '*node.kids[0]'}}
  move(node, *node.kids[0]);
}
