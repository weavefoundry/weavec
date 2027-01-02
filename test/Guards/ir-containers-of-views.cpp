// RFC 0045 amendment 32: containers, pairs and smart pointers whose elements
// hold borrows (views, pointers, structs of them) are trusted as others are:
// the library stores and compares an element and follows nothing in it. RFC
// 0048 amendment 34: a reference that a trusted function returned is believed
// where its address is kept in a local or returned. RFC 0035 amendment 18: the
// length of a literal is known when the program is compiled.
// (Without exceptions: a library's own `throw` stores to a block that is guarded.)
// RUN: %weavec_cxx -std=c++20 -O2 -fno-exceptions -fweavec-safe -S -emit-llvm %s -o - | FileCheck %s --implicit-check-not="call {{.*}}@__weavec_rt_guard" --implicit-check-not="call {{.*}}@__weavec_rt_range" --implicit-check-not="call {{.*}}@__weavec_rt_strlen" --implicit-check-not="call {{.*}}@__weavec_rt_overlap"
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>
#include <weavec.h>

struct Element {
  std::string_view type;
  std::string_view id;
};
struct Node {
  int value = 0;
  Node *next = nullptr;
};
struct Cell {
  unsigned ch = 0;
  unsigned look = 0;
};

// CHECK: define {{.*}}push_struct
void push_struct(std::vector<Element> &path, const Element &e) {
  path.push_back(e);
  path.emplace_back(e);
}
// CHECK: define {{.*}}push_literal
void push_literal(std::vector<Element> &path,
                  const std::string &WEAVEC_ESCAPES name) {
  path.push_back({name, ""});
}
// CHECK: define {{.*}}push_view
void push_view(std::vector<std::string_view> &v, std::string_view text) {
  v.push_back(text);
}
// CHECK: define {{.*}}insert_pair
void insert_pair(std::map<std::string, std::string_view> &m,
                 const std::string &key, std::string_view text) {
  m.insert({key, text});
  m.emplace(key, text);
  m[key] = text;
}
// CHECK: define {{.*}}copied
std::vector<Element> copied(const std::vector<Element> &path) { return path; }
// CHECK: define {{.*}}listed
std::vector<Element> listed(std::string_view a, std::string_view b) {
  return {{a, b}, {b, a}};
}
// CHECK: define {{.*}}owned
std::size_t owned(const std::unique_ptr<Element> &e) { return e->id.size(); }
// CHECK: define {{.*}}taken
int taken(std::vector<Node *> &nodes) {
  const Node *last = nodes.back();
  nodes.pop_back();
  return last->value;
}
// CHECK: define {{.*}}part
int part(const std::tuple<int, Node *> &both) { return std::get<0>(both); }
// CHECK: define {{.*}}compared
bool compared(const std::string &type, const Element &e) {
  return type == e.type && e.id != type;
}

class Grid {
public:
  // CHECK: define {{.*}}at
  Cell *at(unsigned i);
  // CHECK: define {{.*}}best
  Cell *best();

private:
  std::vector<Cell> cells_;
};
Cell *Grid::at(unsigned i) {
  Cell *cell = &cells_[i];
  return cell->ch == 0 ? nullptr : cell;
}
Cell *Grid::best() {
  Cell *found = nullptr;
  for (std::size_t i = 0; i < cells_.size(); ++i) {
    Cell &each = cells_[i];
    if (found == nullptr || each.ch > found->ch)
      found = &each;
  }
  return found;
}
