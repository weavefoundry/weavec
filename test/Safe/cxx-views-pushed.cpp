// RFC 0053, amendment 132: a container of objects that a constructor of the
// program made has borrows of what that was given, and adding one more ends
// none of them, unless the constructor is what changes it.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <string>
#include <vector>
struct Node {
  int value = 0;
  std::vector<Node> children;
};
struct View {
  explicit View(const Node &from WEAVEC_LIFETIMEBOUND) : node(&from) {}
  const Node *WEAVEC_BORROWED node = nullptr;
};
struct Plain {
  const Node *WEAVEC_BORROWED node = nullptr;
};
std::size_t pushed(const Node &root) {
  std::vector<View> v;
  v.push_back(View(root));
  v.push_back(View(root));
  return v.size();
}
std::size_t plain(const Node &root) {
  std::vector<Plain> v;
  v.push_back(Plain{&root});
  v.push_back(Plain{&root});
  return v.size();
}
std::size_t copied(const Node &root) {
  std::vector<View> v;
  View a(root);
  v.push_back(a);
  v.push_back(a);
  return v.size();
}
std::size_t emplaced(const Node &root) {
  std::vector<View> v;
  v.emplace_back(root);
  v.emplace_back(root);
  return v.size();
}
std::size_t two(const Node &root) {
  View a(root);
  View b = a;
  return a.node->value + b.node->value;
}
struct Table {
  std::vector<int> rows;
};
struct Scope {
  explicit Scope(Table &t WEAVEC_LIFETIMEBOUND) : table(t) {
    t.rows.push_back(1);
  }
  Table &table;
};
struct Row {
  explicit Row(Table &t WEAVEC_LIFETIMEBOUND) : at(t.rows[0]) {
    t.rows.push_back(1); // expected-error {{'at' keeps a borrow of 't.rows', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  }
  int &at;
};
int emplacedRows(Table &t) {
  std::vector<Row> v;
  v.emplace_back(t);
  v.emplace_back(t); // expected-error {{'v' was taken from 't' before the call to 'emplace_back', which may change what 't' owns [weavec-safe:stale-borrow]}}
  return v[0].at;
}
int pushedRows(Table &t) {
  std::vector<Row> v;
  v.push_back(Row(t));
  v.push_back(Row(t));
  return v[0].at; // expected-error {{'v' was taken from 't' before the call to 'Row', which may change what 't' owns [weavec-safe:stale-borrow]}}
}
