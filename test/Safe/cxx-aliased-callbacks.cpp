// RFC 0068 amendment 4: a callback beside an object of an aliased class may
// change what that owns while the function walks it; one that is given the
// objects themselves, and changes those, may.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <weavec.h>

#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>
class WEAVEC_ALIASED Node {
public:
  std::string name;
  int count = 0;
  bool seen = false;
  Node *parent = nullptr;
  std::vector<std::string> names;
  std::vector<std::unique_ptr<Node>> kids;
  void add(std::unique_ptr<Node> k) {
    k->parent = this;
    kids.push_back(std::move(k));
  }
};
template <class F>
void names(Node &n, F f) {
  for (auto &s : n.names)
    f(s);
}
void each_name(Node &n, const std::function<void(const std::string &)> &f) {
  for (auto &s : n.names)
    f(s);
}
template <class F>
void kids(Node &n, F f) {
  for (auto &s : n.kids)
    f(*s);
}
void clear_names(Node &n) {
  names(n, [&](const std::string &) { n.names.clear(); }); // expected-error {{the lambda may change 'n.names', which is passed with it [weavec-safe:call-alias]}}
}
void clear_by_function(Node &n) {
  each_name(n, [&](const std::string &) { n.names.clear(); }); // expected-error {{the lambda may change 'n.names', which is passed with it [weavec-safe:call-alias]}}
}
void clear_kids(Node &n) {
  kids(n, [&](const Node &) { n.kids.clear(); }); // expected-error {{the lambda may change 'n.kids', which is passed with it [weavec-safe:call-alias]}}
}
void clear_of_another(Node &n, Node &m) {
  names(n, [&](const std::string &) { m.names.clear(); }); // expected-error {{the lambda may change what the object that 'n' refers to owns, through another pointer to it [weavec-safe:call-alias]}}
}
void taken_out(Node &n) {
  auto k = std::move(n.kids[0]);
  n.kids.erase(n.kids.begin());
  k->names.clear();
}

template <class F>
void walk(Node &n, F f) {
  f(n);
  for (auto &k : n.kids)
    walk(*k, f);
}
void walk_function(Node &n, const std::function<void(Node &)> &f) {
  f(n);
  for (auto &k : n.kids)
    walk_function(*k, f);
}
void sum(Node &root) {
  walk(root, [&](Node &n) { root.count += n.count; });
}
void rename(Node &root) {
  walk(root, [&](Node &n) {
    n.name = "x";
    root.seen = true;
  });
}
void collect(Node &root) {
  std::vector<Node *> all;
  walk(root, [&](Node &n) { all.push_back(&n); });
  for (Node *n : all)
    n->name += "!";
}
void select(Node &root, Node &selected) {
  walk(root, [&](Node &n) {
    n.seen = &n == &selected;
    if (n.seen)
      selected.count++;
  });
}
void best(Node &root) {
  Node *best = nullptr;
  walk_function(root, [&](Node &n) {
    if (best == nullptr || n.count > best->count)
      best = &n;
  });
  if (best)
    best->name = "best";
}
void join(Node &root) {
  walk_function(root, [&root](Node &n) { root.name += n.name; });
}
void grow(Node &a, Node &b) {
  walk_function(a, [&b](Node &n) { // expected-error {{the lambda may change what the object that 'a' refers to owns, through another pointer to it [weavec-safe:call-alias]}}
    b.add(std::make_unique<Node>());
    b.kids.back()->name = n.name;
  });
}
void clear_below(Node &root) {
  walk_function(root, [&](Node &) { root.kids.clear(); }); // expected-error {{the lambda may change 'root.kids', which is passed with it [weavec-safe:call-alias]}}
}
template <class F>
void outer(Node &n, F f) {
  inner(n, [&](Node &m) {
    for (auto &s : m.kids)
      f(*s);
  });
}
template <class G>
void inner(Node &n, G g) {
  g(n);
}
void clear_nested(Node &root) {
  outer(root, [&](Node &) { root.kids.clear(); }); // expected-error {{the lambda may change 'root.kids', which is passed with it [weavec-safe:call-alias]}}
}
