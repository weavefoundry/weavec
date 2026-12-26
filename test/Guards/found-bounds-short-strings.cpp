// RFC 0056, amendment 58: a short string's characters are in the string, and a
// function that walks them, or gives them to the C library, has their bound.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

struct Node {
  int k = 0;
  std::string value;
};
[[gnu::noinline]] int length(const char *p) {
  int n = 0;
  while (*p != 0) {
    ++p;
    ++n;
  }
  return n;
}
[[gnu::noinline]] bool same(const char *a, const char *b) {
  return strcmp(a, b) == 0;
}
int main() {
  const std::string local = "ToDo";
  // CHECK: 4 1
  printf("%d %d\n", length(local.c_str()), same(local.c_str(), "ToDo"));
  std::vector<Node> nodes;
  nodes.push_back({1, "ToDo"});
  // CHECK: 4 1
  printf("%d %d\n", length(nodes[0].value.c_str()),
         same("ToDo", nodes[0].value.c_str()));
  auto node = std::make_unique<Node>();
  node->value = "ToDo";
  // CHECK: 4 1
  printf("%d %d\n", length(node->value.c_str()),
         same("ToDo", node->value.c_str()));
  node->value = std::string(40, 'x');
  // CHECK: 40
  printf("%d\n", length(node->value.c_str()));
}
