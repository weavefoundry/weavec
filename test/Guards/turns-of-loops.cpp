// RFC 0053 amendment 259: what was taken from the element of one turn of a
// loop is there while the elements of others change.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && %t | FileCheck %s
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

struct Shape {
  virtual ~Shape() = default;
  virtual void collect(std::vector<Shape *> &out) WEAVEC_ESCAPES = 0;
  int id = 0;
};
struct Dot final : Shape {
  explicit Dot(int number) { id = number; }
  void collect(std::vector<Shape *> &out) WEAVEC_ESCAPES override {
    out.push_back(this);
  }
};
struct Group final : Shape {
  std::vector<std::unique_ptr<Shape>> kids;
  void collect(std::vector<Shape *> &out) WEAVEC_ESCAPES override {
    id = static_cast<int>(kids.size()) * 100;
    out.push_back(this);
    for (auto &kid : kids)
      kid->collect(out);
  }
};
struct Node {
  std::string name;
  std::vector<std::string> tags;
};

static void grow(Node &node) {
  for (int i = 0; i < 20; ++i)
    node.tags.push_back(node.name + std::to_string(i));
  node.name += " with a tail that no small string holds";
}
static void join(Node &a, Node &b) {
  a.tags.push_back(b.name);
  b.tags.insert(b.tags.begin(), a.name);
}

int main() {
  auto root = std::make_unique<Group>();
  for (int i = 1; i < 4; ++i) {
    auto group = std::make_unique<Group>();
    for (int k = 0; k < i; ++k)
      group->kids.push_back(std::make_unique<Dot>(i * 10 + k));
    root->kids.push_back(std::move(group));
  }
  std::vector<Shape *> all;
  root->collect(all);
  for (const Shape *shape : all)
    std::printf("%d ", shape->id);
  std::puts("");
  // CHECK: 300 100 10 200 20 21 300 30 31 32

  std::vector<Node> nodes(4);
  char name = 'a';
  for (Node &node : nodes)
    node.name = name++;
  std::string_view longest;
  std::vector<std::string_view> tags;
  for (Node &node : nodes) {
    grow(node);
    if (node.name.size() > longest.size())
      longest = node.name;
    for (std::string &tag : node.tags) {
      tag += "!";
      if (tag.size() == 3)
        tags.push_back(tag);
    }
  }
  std::printf("%.*s; %zu %.*s\n", static_cast<int>(longest.size()),
              longest.data(), tags.size(), static_cast<int>(tags[17].size()),
              tags[17].data());
  // CHECK: a with a tail that no small string holds; 40 b7!
  Node *before = nullptr;
  for (Node &node : nodes) {
    if (before != nullptr)
      join(*before, node);
    before = &node;
  }
  std::printf("%s %s\n", nodes[0].tags.back().c_str(),
              nodes[3].tags.front().c_str());
  // CHECK: b with a tail that no small string holds c with a tail that no small string holds

  std::map<std::string, Node> named;
  named["x"].name = "one";
  named["y"].name = "two";
  std::vector<std::string_view> names;
  for (auto &[key, node] : named) {
    grow(node);
    names.push_back(node.name);
  }
  std::printf("%.*s\n", 3, names[0].data());
  // CHECK: one
}
