// RFC 0053, amendment 135: a callback changes the members its body changes, of
// what a pointer it captured owns too, and may be passed beside the object if
// the callee's body does not look at them.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <functional>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
namespace captured {
struct Node {
  std::vector<std::string> names;
  std::vector<std::string> lines;
  std::vector<std::unique_ptr<Node>> kids;
  std::unique_ptr<Node> next;
  void clearNames() { names.clear(); }
  void visit(const std::function<void(const std::string &)> &f) {
    for (auto &s : names)
      f(s);
  }
};
using P = std::unique_ptr<Node>;
void copy(const std::vector<std::string> &from, std::vector<std::string> &to);
void addOne(const std::string &s, std::vector<std::string> &to);
void change(Node &n, const std::string &s);
void change2(P &n, const std::string &s);
void run(Node &n, const std::function<void()> &f);
void w1(P &n) {
  addOne(n->names[0], n->names); // expected-error {{'n->names[0]' points into 'n', which 'addOne' may change through 'n->names' [weavec-safe:call-alias]}}
}
void w2(P &n) {
  change(*n, n->names[0]); // expected-error {{'n->names[0]' points into 'n', which 'change' may change through '*n' [weavec-safe:call-alias]}}
}
void w3(P &n) {
  change2(n, n->names[0]); // expected-error {{'n->names[0]' points into 'n', which 'change2' may change [weavec-safe:call-alias]}}
}
void w4(P &n) {
  change2(n->next, n->next->names[0]); // expected-error {{'n->next->names[0]' points into 'n', which 'change2' may change through 'n->next' [weavec-safe:call-alias]}}
}
void w5(P &n) {
  copy(n->names, n->names); // expected-error {{'n->names', which 'copy' may change, may be 'n->names' [weavec-safe:call-alias]}}
}
void w6(P &n) {
  n->visit([&](const std::string &) { n->names.clear(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
void w7(P &n) {
  auto f = [&] { n->names.clear(); };
  for (auto &s : n->names) { // expected-error {{the loop over 'n->names' continues after the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
    f();
    addOne(s, n->lines); // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
  }
}
void w8(P &n) {
  change(*n->kids[0], n->kids[0]->names[0]); // expected-error {{'n->kids[0]->names[0]' points into 'n', which 'change' may change through '*n->kids[0]' [weavec-safe:call-alias]}}
}
void w9(P &n) {
  change(*n, n->kids[0]->names[0]); // expected-error {{'n->kids[0]->names[0]' points into 'n', which 'change' may change through '*n' [weavec-safe:call-alias]}}
}
void w10(P &n, int i, int j) {
  addOne(n->kids[i]->names[0], n->kids[j]->names); // expected-error {{'n->kids[i]->names[0]' points into 'n', which 'addOne' may change through 'n->kids[j]->names' [weavec-safe:call-alias]}}
}
void w11(P &n) {
  const std::string &s = n->names[0];
  auto f = [&n] { n.reset(); };
  f();
  addOne(s, n->lines); // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
void w12(P &n) {
  std::vector<std::string> &names = n->names;
  const std::string &s = names[0];
  n->clearNames();
  addOne(s, n->lines); // expected-error {{'s' points into 'n', which 'clearNames' may have changed [weavec-safe:stale-borrow]}}
}
void w13(P &n) {
  std::vector<std::string> *names = &n->names;
  const std::string &s = n->names[0];
  names->clear();
  addOne(s, n->lines); // expected-error {{'s' points into 'n', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void w14(P &n) {
  std::vector<std::string> *pick = &n->names;
  if (n->next)
    pick = &n->lines;
  const std::string &s = n->names[0];
  pick->clear();
  addOne(s, n->lines); // expected-error {{'s' points into 'n', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void w15(P &n) {
  auto &m = *n;
  const std::string &s = m.names[0];
  auto &k = *n;
  k.names.clear();
  addOne(s, n->lines); // expected-error {{'s' points into 'n', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void w16(P &n) {
  run(*n, [&] { n->names.clear(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
void w17(P &n) {
  auto t = std::tie(n->names, n->lines);
  const std::string &s = n->names[0];
  std::get<0>(t).clear();
  addOne(s, n->lines); // expected-error {{'s' points into 'n', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void w18(P &n) {
  std::pair<std::vector<std::string> &, int> t(n->names, 1);
  const std::string &s = n->names[0];
  t.first.clear();
  addOne(s, n->lines); // expected-error {{'s' points into 'n', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void w19(P &n) {
  const std::string &s = n->names[0];
  std::swap(n->names, n->lines);
  n->lines.clear();
  addOne(s, n->names); // expected-error {{'s' was taken from 'n' before the call to 'swap', which may change what 'n' owns [weavec-safe:stale-borrow]}} // expected-error {{'s' points into 'n', which 'addOne' may change through 'n->names' [weavec-safe:call-alias]}}
}
void w20(P &n) {
  const std::string &s = n->names[0];
  n->lines = std::move(n->names);
  n->lines.clear();
  addOne(s, n->names); // expected-error {{'s' points into 'n', and 'n->names' was moved [weavec-safe:stale-borrow]}} // expected-error {{'s' points into 'n', which 'addOne' may change through 'n->names' [weavec-safe:call-alias]}}
}
void ok1(P &n) {
  addOne(n->names[0], n->lines);
  copy(n->names, n->lines);
}
void ok2(P &n) {
  n->visit([&](const std::string &s) { n->lines.push_back(s); });
}
void ok3(P &n) {
  auto f = [&](const std::string &s) { n->lines.push_back(s); };
  for (auto &s : n->names)
    f(s);
}
void ok4(P &n) {
  change(*n->next, n->names[0]);
}
void ok5(P &n) {
  change(*n->kids[0], n->names[0]);
}
void ok6(P &n) {
  for (auto &k : n->kids) {
    addOne(n->names[0], k->names);
    k->clearNames();
  }
}
void ok7(P &n) {
  const std::string &s = n->lines[0];
  n->clearNames();
  addOne(s, n->names);
}
void ok8(Node *n) {
  auto f = [n](const std::string &s) { n->lines.push_back(s); };
  for (auto &s : n->names)
    f(s);
}
void ok9(Node &m) {
  Node *n = &m;
  auto f = [&](const std::string &s) {
    if (n)
      n->lines.push_back(s);
  };
  for (auto &s : n->names)
    f(s);
}
void ok10(Node &m) {
  auto n = m.next.get();
  auto f = [&](const std::string &s) { (*n).lines.push_back(s); };
  for (auto &s : m.names)
    f(s);
}

} // namespace captured
namespace pointers {
struct Node {
  std::vector<std::string> names;
  std::vector<std::string> lines;
  std::vector<std::unique_ptr<Node>> kids;
  std::unique_ptr<Node> next;
  Node *up = nullptr;
  void clearNames() { names.clear(); }
  std::vector<std::string> &all() { return names; }
};
using P = std::unique_ptr<Node>;
void addOne(const std::string &s, std::vector<std::string> &to);
void other(Node &n);
void w1(P &n) {
  auto f = [&] { n->clearNames(); };
  for (auto &s : n->names) { // expected-error {{the loop over 'n->names' continues after the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
    f();
    addOne(s, n->lines); // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
  }
}
void w2(P &n) {
  auto f = [&] { n->all().clear(); };
  for (auto &s : n->names) { // expected-error {{the loop over 'n->names' continues after the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
    f();
    addOne(s, n->lines); // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
  }
}
void w3(P &n) {
  auto f = [&] { other(*n); };
  for (auto &s : n->names) { // expected-error {{the loop over 'n->names' continues after the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
    f();
    addOne(s, n->lines); // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
  }
}
void w4(P &n) {
  auto f = [&] {
    Node &m = *n;
    m.names.clear();
  };
  for (auto &s : n->names) { // expected-error {{the loop over 'n->names' continues after the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
    f();
    addOne(s, n->lines); // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
  }
}
void w5(P &n) {
  auto f = [&] {
    auto &v = n->names;
    v.clear();
  };
  for (auto &s : n->names) { // expected-error {{the loop over 'n->names' continues after the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
    f();
    addOne(s, n->lines); // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
  }
}
void w6(P &n) {
  auto f = [&] { n = nullptr; };
  const std::string &s = n->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
void w7(P &n) {
  auto f = [&] { auto m = std::move(n); }; // expected-error {{'n' is left moved when the function returns [weavec-safe:owner-moved]}}
  const std::string &s = n->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
void w8(P &n) {
  auto f = [&] { n->next.reset(); };
  const std::string &s = n->next->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
void w9(P &n) {
  auto f = [&] { n->next->names.clear(); };
  const std::string &s = n->next->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
void w10(Node *n) {
  auto f = [n] { n->names.clear(); };
  const std::string &s = n->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n.names' before the call of 'f', which changes 'n.names' [weavec-safe:stale-borrow]}}
}
void w11(Node *n) {
  auto f = [&n] { n->names.clear(); };
  const std::string &s = n->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n.names' before the call of 'f', which changes 'n.names' [weavec-safe:stale-borrow]}}
}
void w12(Node &m) {
  Node *n = &m;
  auto f = [&n] { n->names.clear(); };
  const std::string &s = m.names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'm.names' before the call of 'f', which changes 'm.names' [weavec-safe:stale-borrow]}}
}
void w13(Node &m) {
  Node *n = &m;
  auto f = [n] { n->names.clear(); };
  const std::string &s = m.names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'm.names' before the call of 'f', which changes 'm.names' [weavec-safe:stale-borrow]}}
}
void w14(Node &m) {
  Node *n = m.next.get();
  auto f = [n] { n->names.clear(); };
  const std::string &s = m.next->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'm.next' before the call of 'f', which changes 'm.next' [weavec-safe:stale-borrow]}}
}
void w15(Node &m) {
  Node *n = m.next.get();
  auto f = [n] { n->next.reset(); };
  const std::string &s = m.next->next->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'm.next' before the call of 'f', which changes 'm.next' [weavec-safe:stale-borrow]}}
}
void w16(P &n) {
  auto f = [&] {
    for (auto &k : n->kids)
      k->names.clear();
  };
  const std::string &s = n->kids[0]->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
void w17(P &n) {
  auto f = [&](Node *) {
    n->names.swap(n->lines);
    n->lines.clear();
  };
  const std::string &s = n->names[0];
  f(nullptr);
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
void w18(P &n) {
  auto f = [&] {
    auto g = [&] { n->names.clear(); };
    g();
  };
  const std::string &s = n->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
void w19(P &n) {
  auto f = [&] { *n = Node(); };
  const std::string &s = n->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
void w20(P &n) {
  auto f = [&m = *n] { m.names.clear(); };
  const std::string &s = n->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
void w21(P &n) {
  auto f = [p = n.get()] { p->names.clear(); };
  const std::string &s = n->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
void w22(P &n) {
  auto f = [&v = n->names] { v.clear(); };
  const std::string &s = n->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
struct D : Node {
  std::vector<std::string> own;
};
void w23(std::unique_ptr<D> &n) {
  auto f = [&] { n->names.clear(); };
  const std::string &s = n->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
void w24(std::unique_ptr<D> &n) {
  auto f = [&] { n->own.clear(); };
  const std::string &s = n->own[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}
void w25(std::vector<Node> &v) {
  Node *n = &v[0];
  auto f = [n] { n->names.clear(); };
  const std::string &s = v[0].names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}
void w26(std::unique_ptr<D> &n) {
  auto f = [&] { static_cast<Node &>(*n).names.clear(); };
  const std::string &s = n->names[0];
  f();
  std::string t = s; // expected-error {{'s' was taken from 'n' before the call of 'f', which changes 'n' [weavec-safe:stale-borrow]}}
}

} // namespace pointers
