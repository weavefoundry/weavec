// RFC 0053, amendment 135: what a callee is given may own what the callback
// passed beside it changes, by another name for it; and a body that borrows a
// member as `const` looks at it.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <functional>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
namespace aliased {
struct WEAVEC_ALIASED Al {
  std::vector<std::string> names;
  std::vector<std::string> lines;
};
template <typename F>
void each(Al &n, F f) {
  const auto &v = n.names;
  for (auto &s : v) // expected-error {{the loop over 'v' continues after the call to 'operator()', which may change what 'n' owns [weavec-safe:stale-borrow]}}
    f(n, s); // expected-error {{'s' points into 'n', which 'operator()' may change [weavec-safe:call-alias]}}
}
void w1(Al &a) {
  each(a, [](Al &n, const std::string &) { n.names.clear(); });
}
template <typename F>
void each2(Al &n, F f) {
  for (auto &s : std::as_const(n.names)) // expected-error {{the loop over 'std::as_const(n.names)' continues after the call to 'operator()', which may change what 'n' owns [weavec-safe:stale-borrow]}}
    f(n, s); // expected-error {{'s' points into 'n', which 'operator()' may change [weavec-safe:call-alias]}}
}
void w2(Al &a) {
  each2(a, [](Al &n, const std::string &) { n.names.clear(); });
}
void w3(Al &a, Al &b) {
  each(a, [&](Al &, const std::string &) { b.names.clear(); }); // expected-error {{the lambda may change what the object that 'a' refers to owns, through another pointer to it [weavec-safe:call-alias]}}
}
template <typename F>
void each3(Al &n, F f) {
  for (auto &s : n.names) // expected-error {{the loop over 'n.names' continues after the call to 'operator()', which may change what 'n' owns [weavec-safe:stale-borrow]}}
    f(n, s); // expected-error {{'s' points into 'n', which 'operator()' may change [weavec-safe:call-alias]}}
}
void w4(Al &a) {
  each3(a, [](Al &n, const std::string &) { n.names.clear(); });
}
void w5(Al &a, Al &b) {
  each3(a, [&](Al &, const std::string &) { b.names.clear(); }); // expected-error {{the lambda may change what the object that 'a' refers to owns, through another pointer to it [weavec-safe:call-alias]}}
}
void w5b(Al &a) {
  each3(a, [&](Al &, const std::string &) { a.names.clear(); }); // expected-error {{the lambda may change 'a.names', which is passed with it [weavec-safe:call-alias]}}
}
template <typename F>
void each4(Al &n, F f) {
  for (auto &s : n.names)
    f(s);
}
void w6(Al &a, Al &b) {
  each4(a, [&](const std::string &) { b.names.clear(); }); // expected-error {{the lambda may change what the object that 'a' refers to owns, through another pointer to it [weavec-safe:call-alias]}}
}
void cl(Al &n, const std::string &);
void w7(Al &n) {
  for (auto &s : n.names) // expected-error {{the loop over 'n.names' continues after the call to 'cl', which may change what 'n' owns [weavec-safe:stale-borrow]}}
    cl(n, s); // expected-error {{'s' points into 'n', which 'cl' may change [weavec-safe:call-alias]}}
}
void w8(Al &n) {
  const auto &v = n.names;
  for (auto &s : v) // expected-error {{the loop over 'v' continues after the call to 'cl', which may change what 'n' owns [weavec-safe:stale-borrow]}}
    cl(n, s); // expected-error {{'s' points into 'n', which 'cl' may change [weavec-safe:call-alias]}}
}
void w9(Al &n) {
  for (auto &s : std::as_const(n.names)) // expected-error {{the loop over 'std::as_const(n.names)' continues after the call to 'cl', which may change what 'n' owns [weavec-safe:stale-borrow]}}
    cl(n, s); // expected-error {{'s' points into 'n', which 'cl' may change [weavec-safe:call-alias]}}
}
template <typename F>
void each5(Al &n, F f) {
  const auto &v = n.names;
  for (auto &s : v)
    f(s);
}
void w10(Al &a, Al &b) {
  each5(a, [&](const std::string &) { b.names.clear(); }); // expected-error {{the lambda may change what the object that 'a' refers to owns, through another pointer to it [weavec-safe:call-alias]}}
}
void w11(Al &a) {
  each5(a, [&](const std::string &) { a.names.clear(); }); // expected-error {{the lambda may change 'a.names', which is passed with it [weavec-safe:call-alias]}}
}
template <typename F>
void each6(Al &n, F f) {
  const std::string &s = n.names[0];
  f(s);
  std::string t = s;
}
void w12(Al &a, Al &b) {
  each6(a, [&](const std::string &) { b.names.clear(); }); // expected-error {{the lambda may change what the object that 'a' refers to owns, through another pointer to it [weavec-safe:call-alias]}}
}

} // namespace aliased
namespace owners {
struct Node {
  std::vector<std::string> names;
  std::vector<std::string> lines;
  std::unique_ptr<Node> next;
  std::vector<std::unique_ptr<Node>> kids;
};
using P = std::unique_ptr<Node>;
template <typename F>
void a(P &n, F &&f) {
  for (auto &s : n->names)
    f(s);
}
template <typename F>
void b(P &n, F f) {
  for (auto &s : n->names)
    f(s);
}
template <typename F>
void c(const P &n, F f) {
  for (auto &s : n->names)
    f(s);
}
template <typename F>
void d(std::vector<Node> &v, F f) {
  for (auto &s : v[0].names)
    f(s);
}
void w1(P &n) {
  a(n, [&](const std::string &) { n->names.clear(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
void w2(P &n) {
  b(n, [&](const std::string &) { n->names.clear(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
void w3(P &n) {
  c(n, [&](const std::string &) { n->names.clear(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
void w4(P &n) {
  c(n, [&](const std::string &) { n->next->names.clear(); });
}
void w5(P &n) {
  c(n->next, [&](const std::string &) { n->next->names.clear(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
void w6(P &n) {
  c(n, [&](const std::string &) { n.reset(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
void w7(std::vector<Node> &v) {
  d(v, [&](const std::string &) { v[0].names.clear(); }); // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
}
void w8(std::vector<Node> &v) {
  d(v, [&](const std::string &) { v[0].next.reset(); }); // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
}
void w9(std::vector<Node> &v) {
  d(v, [&](const std::string &) { // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
    Node &n = v[0];
    n.names.clear();
  });
}
void w10(P &n) {
  c(n, [n = n.get()](const std::string &) { n->names.clear(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
void w11(std::vector<P> &v) {
  c(v[0], [&](const std::string &) { v[0]->names.clear(); }); // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}}
}
void w12(Node &n) {
  c(n.next, [&](const std::string &) { n.next->names.clear(); }); // expected-error {{the lambda may change 'n.next', which is passed with it [weavec-safe:call-alias]}}
}
void w13(P &n) {
  Node *m = n.get();
  c(n, [&](const std::string &) { m->names.clear(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
void w14(P &n) {
  Node &m = *n;
  c(n, [&](const std::string &) { m.names.clear(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
template <typename F>
void deep(const Node &n, F f) {
  for (auto &s : n.next->names)
    f(s);
}
void w16(Node &n) {
  deep(n, [&](const std::string &) { n.next->names.clear(); }); // expected-error {{the lambda may change 'n.next', which is passed with it [weavec-safe:call-alias]}}
}
void w17(Node &n) {
  Node &m = *n.next;
  deep(n, [&](const std::string &) { m.names.clear(); }); // expected-error {{the lambda may change 'n.next', which is passed with it [weavec-safe:call-alias]}}
}
void ok1(P &n) {
  a(n, [&](const std::string &s) { n->lines.push_back(s); });
}
void ok2(P &n) {
  c(n, [&](const std::string &s) { n->lines.push_back(s); });
}
void ok3(P &n) {
  Node &m = *n;
  c(n, [&](const std::string &s) { m.lines.push_back(s); });
}
void w20(std::vector<Node> &v) {
  auto it = v.begin();
  d(v, [&](const std::string &) { it->names.clear(); }); // expected-error {{'[&](const std::string &) { it->names....' points into 'v', which 'd' may change [weavec-safe:call-alias]}}
}
struct Ctx {
  Node &n;
};
void w21(P &n) {
  Ctx x{*n};
  c(n, [&](const std::string &) { x.n.names.clear(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}

} // namespace owners
namespace members {
struct WEAVEC_ALIASED Al {
  std::vector<std::string> names;
  std::vector<std::string> lines;
};
template <typename F>
void each(Al &n, F f) {
  const auto &v = n.names;
  for (auto &s : v) // expected-error {{the loop over 'v' continues after the call to 'operator()', which may change what 'n' owns [weavec-safe:stale-borrow]}}
    f(n, s); // expected-error {{'s' points into 'n', which 'operator()' may change [weavec-safe:call-alias]}}
}
void w1(Al &a) {
  each(a, [](Al &n, const std::string &) { n.names.clear(); });
}
template <typename F>
void each2(Al &n, F f) {
  for (auto &s : std::as_const(n.names)) // expected-error {{the loop over 'std::as_const(n.names)' continues after the call to 'operator()', which may change what 'n' owns [weavec-safe:stale-borrow]}}
    f(n, s); // expected-error {{'s' points into 'n', which 'operator()' may change [weavec-safe:call-alias]}}
}
void w2(Al &a) {
  each2(a, [](Al &n, const std::string &) { n.names.clear(); });
}
void w3(Al &a, Al &b) {
  each(a, [&](Al &, const std::string &) { b.names.clear(); }); // expected-error {{the lambda may change what the object that 'a' refers to owns, through another pointer to it [weavec-safe:call-alias]}}
}
struct Node {
  std::vector<std::string> names;
  std::vector<std::string> lines;
  std::string *cur = nullptr;
  std::unique_ptr<Node> next;
  std::vector<std::unique_ptr<Node>> kids;
  template <typename F>
  void each(F &&f) {
    for (auto &s : names)
      f(s);
  }
  template <typename F>
  void constEach(F &&f) {
    const auto &v = names;
    for (auto &s : v)
      f(s);
  }
  template <typename F>
  void constEach2(F &&f) const {
    for (auto &s : names)
      f(s);
  }
  template <typename F>
  void asConst(F &&f) {
    for (auto &s : std::as_const(names))
      f(s);
  }
  template <typename F>
  void viaOther(F &&f) {
    each(f);
  }
  template <typename F>
  void viaSelf(F &&f) {
    Node &m = *this;
    for (auto &s : m.lines)
      f(s);
  }
  template <typename F>
  void idx(F &&f) {
    const std::string &s = names[0];
    f(s);
    std::string t = s;
  }
  const std::string &first() const { return names[0]; }
  template <typename F>
  void viaAcc(F &&f) {
    const std::string &s = first();
    f(s);
    std::string t = s;
  }
  template <typename F>
  void deep(F &&f) {
    for (auto &s : next->names)
      f(s);
  }
  template <typename F>
  void kidsOf(F &&f) {
    for (auto &k : kids)
      f(*k);
  }
  template <typename F>
  void both(F &&f) {
    for (auto &s : names) // expected-error {{the loop over 'this->names' continues after the call to 'operator()', which may change what 'this object' owns [weavec-safe:stale-borrow]}}
      f(*this, s); // expected-error {{'s' points into 'this object', which 'operator()' may change through '*this' [weavec-safe:call-alias]}}
  }
  virtual void virt(const std::function<void(const std::string &)> &f) {
    for (auto &s : names)
      f(s);
  }
  void ext(const std::function<void(const std::string &)> &f);
  void self1() {
    each([this](const std::string &) { names.clear(); }); // expected-error {{the lambda may change 'names', which is passed with it [weavec-safe:call-alias]}}
  }
  void self2() {
    constEach([this](const std::string &) { names.clear(); }); // expected-error {{the lambda may change 'names', which is passed with it [weavec-safe:call-alias]}}
  }
  void self3() {
    viaSelf([this](const std::string &) { lines.clear(); }); // expected-error {{the lambda may change 'lines', which is passed with it [weavec-safe:call-alias]}}
  }
  void okSelf() {
    each([this](const std::string &s) { lines.push_back(s); });
  }
};
void w4(Node &n) {
  n.each([&](const std::string &) { n.names.clear(); }); // expected-error {{the lambda may change 'n.names', which is passed with it [weavec-safe:call-alias]}}
}
void w5(Node &n) {
  n.constEach([&](const std::string &) { n.names.clear(); }); // expected-error {{the lambda may change 'n.names', which is passed with it [weavec-safe:call-alias]}}
}
void w6(Node &n) {
  n.constEach2([&](const std::string &) { n.names.clear(); }); // expected-error {{the lambda may change 'n.names', which is passed with it [weavec-safe:call-alias]}}
}
void w7(Node &n) {
  n.asConst([&](const std::string &) { n.names.clear(); }); // expected-error {{the lambda may change 'n.names', which is passed with it [weavec-safe:call-alias]}}
}
void w8(Node &n) {
  n.viaOther([&](const std::string &) { n.names.clear(); }); // expected-error {{the lambda may change 'n.names', which is passed with it [weavec-safe:call-alias]}}
}
void w9(Node &n) {
  n.viaSelf([&](const std::string &) { n.lines.clear(); }); // expected-error {{the lambda may change 'n.lines', which is passed with it [weavec-safe:call-alias]}}
}
void w10(Node &n) {
  n.idx([&](const std::string &) { n.names.clear(); }); // expected-error {{the lambda may change 'n.names', which is passed with it [weavec-safe:call-alias]}}
}
void w11(Node &n) {
  n.viaAcc([&](const std::string &) { n.names.clear(); }); // expected-error {{the lambda may change 'n.names', which is passed with it [weavec-safe:call-alias]}}
}
void w12(Node &n) {
  n.deep([&](const std::string &) { n.next.reset(); }); // expected-error {{the lambda may change 'n.next', which is passed with it [weavec-safe:call-alias]}}
}
void w13(Node &n) {
  n.deep([&](const std::string &) { n.next->names.clear(); }); // expected-error {{the lambda may change 'n.next', which is passed with it [weavec-safe:call-alias]}}
}
void w14(Node &n) {
  n.kidsOf([&](Node &) { n.kids.clear(); }); // expected-error {{the lambda may change 'n.kids', which is passed with it [weavec-safe:call-alias]}}
}
void w15(Node &n) {
  n.both([](Node &m, const std::string &) { m.names.clear(); });
}
void w16(Node &n) {
  n.virt([&](const std::string &s) { n.lines.push_back(s); }); // expected-error {{the lambda may change 'n.lines', which is passed with it [weavec-safe:call-alias]}}
}
void w17(Node &n) {
  n.ext([&](const std::string &s) { n.lines.push_back(s); }); // expected-error {{the lambda may change 'n.lines', which is passed with it [weavec-safe:call-alias]}}
}
void w18(std::unique_ptr<Node> &n) {
  n->each([&](const std::string &) { n->names.clear(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
void w19(std::unique_ptr<Node> &n) {
  n->each([&](const std::string &) { n.reset(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
void w20(std::unique_ptr<Node> &n) {
  n->constEach([&](const std::string &) { n->names.clear(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
void w21(Node &n) {
  n.next->each([&](const std::string &) { n.next->names.clear(); }); // expected-error {{the lambda may change 'n.next', which is passed with it [weavec-safe:call-alias]}}
}
void w22(Node &n) {
  n.next->each([&](const std::string &) { n.next.reset(); }); // expected-error {{the lambda may change 'n.next', which is passed with it [weavec-safe:call-alias]}}
}
void w23(Node *n) {
  n->constEach2([&](const std::string &) { n->names.clear(); }); // expected-error {{the lambda may change 'n.names', which is passed with it [weavec-safe:call-alias]}}
}
template <typename F>
void outer(std::unique_ptr<Node> &n, F &&f) {
  for (auto &s : n->names)
    f(s);
}
void w24(std::unique_ptr<Node> &n) {
  outer(n, [&](const std::string &) { n->names.clear(); }); // expected-error {{the lambda may change 'n', which is passed with it [weavec-safe:call-alias]}}
}
template <typename F>
void two(Node &n, std::vector<std::string> &v, F &&f) {
  for (auto &s : v)
    f(s);
  n.names.clear();
}
void w25(Node &n) {
  two(n, n.lines, [&](const std::string &) { n.lines.clear(); }); // expected-error {{the lambda may change 'n.lines', which is passed with it [weavec-safe:call-alias]}}
}
template <typename F>
void byPtr(Node *n, F &&f) {
  const Node *m = n;
  for (auto &s : m->names)
    f(s);
}
void w26(Node &n) {
  byPtr(&n, [&](const std::string &) { n.names.clear(); }); // expected-error {{the lambda may change 'n.names', which is passed with it [weavec-safe:call-alias]}}
}
void ok1(Node &n) {
  n.each([&](const std::string &s) { n.lines.push_back(s); });
}
void ok2(std::unique_ptr<Node> &n) {
  n->each([&](const std::string &s) { n->lines.push_back(s); });
}
void ok3(Node *n) {
  n->constEach2([&](const std::string &s) { n->lines.push_back(s); });
}
void ok4(Node &n) {
  n.next->each([&](const std::string &s) { n.lines.push_back(s); });
}
void ok5(Node &n) {
  n.next->each([&](const std::string &s) { n.next->lines.push_back(s); }); // expected-error {{the lambda may change 'n.next', which is passed with it [weavec-safe:call-alias]}}
}
void ok6(Node &n) {
  n.viaOther([&](const std::string &s) { n.lines.push_back(s); });
}

} // namespace members
