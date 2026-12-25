// RFC 0053 amendment 62: a constructor may call or destroy a polymorphic object it
// is given, and change what a view it is given points to.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
struct Node {
  virtual ~Node() = default;
  virtual void f() {}
};
using NodePtr = std::unique_ptr<Node>;
struct Ref final : Node {
  std::string &x;
  explicit Ref(std::string &a) : x(a) {}
  void f() override { x.clear(); }
  ~Ref() override { x.clear(); }
};
struct Keeps {
  NodePtr a, b;
  explicit Keeps(NodePtr p) : a(nullptr), b(std::move(p)) {}
};
struct KeepsMany {
  std::vector<NodePtr> a;
  explicit KeepsMany(NodePtr p) { a.push_back(std::move(p)); }
};
struct Runs {
  NodePtr a;
  explicit Runs(NodePtr p) : a(std::move(p)) { a->f(); }
};
struct RunsLater {
  NodePtr a;
  explicit RunsLater(NodePtr p) : a(std::move(p)) { go(); }
  void go() { a->f(); }
};
struct Drops {
  NodePtr a, b;
  explicit Drops(NodePtr p) : a(std::move(p)), b(nullptr) { a.reset(); }
};
struct Unseen {
  NodePtr a;
  explicit Unseen(NodePtr p);
};
// A constructor that only keeps a polymorphic object ends nothing.
int a1(std::string &x) {
  NodePtr p = std::make_unique<Ref>(x);
  std::string_view r = x;
  Keeps s(std::move(p));
  return r.size();
}

int a2(std::string &x) {
  NodePtr p = std::make_unique<Ref>(x);
  std::string_view r = x;
  KeepsMany s(std::move(p));
  return r.size();
}

int a3(std::string &x) {
  NodePtr p = std::make_unique<Ref>(x);
  std::string_view r = x;
  auto s = std::make_unique<Keeps>(std::move(p));
  return r.size();
}

// One that calls or destroys it, or whose body the unit has not, may.
int b1(std::string &x) {
  NodePtr p = std::make_unique<Ref>(x);
  std::string_view r = x;
  Runs s(std::move(p));
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'Runs' may reach through 'std::move(p)' [weavec-safe:stale-borrow]}}
}

int b2(std::string &x) {
  NodePtr p = std::make_unique<Ref>(x);
  std::string_view r = x;
  RunsLater s(std::move(p));
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'RunsLater' may reach through 'std::move(p)' [weavec-safe:stale-borrow]}}
}

int b3(std::string &x) {
  NodePtr p = std::make_unique<Ref>(x);
  std::string_view r = x;
  Drops s(std::move(p));
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'Drops' may reach through 'std::move(p)' [weavec-safe:stale-borrow]}}
}

int b4(std::string &x) {
  NodePtr p = std::make_unique<Ref>(x);
  std::string_view r = x;
  Unseen s(std::move(p));
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'Unseen' may reach through 'std::move(p)' [weavec-safe:stale-borrow]}}
}

int b5(std::string &x) {
  NodePtr p = std::make_unique<Ref>(x);
  std::string_view r = x;
  auto s = std::make_unique<Runs>(std::move(p));
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'make_unique' may reach through 'std::move(p)' [weavec-safe:stale-borrow]}}
}

int b6(std::string &x) {
  NodePtr p = std::make_unique<Ref>(x);
  std::string_view r = x;
  std::vector<Runs> s;
  s.emplace_back(std::move(p));
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'emplace_back' may reach through 'std::move(p)' [weavec-safe:stale-borrow]}}
}

// A function that is not a member, the same.
struct Look final : Node {
  const std::string &x;
  explicit Look(const std::string &a) : x(a) {}
};
void keep(NodePtr p, std::vector<NodePtr> &v) {
  v.push_back(std::move(p));
}
void run_then_keep(NodePtr p, std::vector<NodePtr> &v) {
  p->f();
  v.push_back(std::move(p));
}
int c1(const std::string &x) {
  std::string_view r = x;
  std::vector<NodePtr> v;
  keep(std::make_unique<Look>(x), v);
  return r.size();
}

int c2(const std::string &x) {
  std::string_view r = x;
  std::vector<NodePtr> v;
  run_then_keep(std::make_unique<Look>(x), v);
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'run_then_keep' may reach through 'v' [weavec-safe:stale-borrow]}}
}

// So for what a view given to a constructor points to.
struct Fill {
  int n = 0;
  explicit Fill(std::span<std::string> s) {
    for (std::string &t : s)
      t.clear();
  }
};
struct Late {
  std::span<std::string> m;
  explicit Late(std::span<std::string> s) : m(s) { wipe(); }
  void wipe() { m[0].clear(); }
};
struct Out {
  int n;
  explicit Out(std::span<std::string> s);
};
struct Sub : Fill {
  using Fill::Fill;
};
struct Count {
  std::size_t n;
  explicit Count(std::span<std::string> s) : n(s.size()) {
    for (const std::string &t : s)
      n = std::max(n, t.size());
  }
};
struct View {
  std::span<std::string> s;
  std::size_t at = 0;
  explicit View(std::span<std::string> t) : s(t) { next(); }
  void next() { ++at; }
};
struct Cursor {
  std::vector<std::string> *v;
  std::size_t i = 0;
};
struct Walk {
  Cursor c;
  explicit Walk(Cursor c) : c(c) {}
};
int d1(std::vector<std::string> &v) {
  std::string_view r = v[0];
  Fill f{std::span<std::string>(v)};
  return r.size(); // expected-error {{'r' points into 'v', which the call to 'Fill' may reach through 'std::span<std::string>(v)' [weavec-safe:stale-borrow]}}
}

int d2(std::vector<std::string> &v) {
  std::string_view r = v[0];
  Late f{std::span<std::string>(v)};
  return r.size(); // expected-error {{'r' points into 'v', which the call to 'Late' may reach through 'std::span<std::string>(v)' [weavec-safe:stale-borrow]}}
}

int d3(std::vector<std::string> &v) {
  std::string_view r = v[0];
  Out f{std::span<std::string>(v)};
  return r.size(); // expected-error {{'r' points into 'v', which the call to 'Out' may reach through 'std::span<std::string>(v)' [weavec-safe:stale-borrow]}}
}

int d4(std::vector<std::string> &v) {
  std::string_view r = v[0];
  Sub f{std::span<std::string>(v)};
  return r.size(); // expected-error {{'r' points into 'v', which the call to 'Fill' may reach through 'std::span<std::string>(v)' [weavec-safe:stale-borrow]}}
}

int d5(std::vector<std::string> &v) {
  std::span<std::string> s = v;
  std::string_view r = v[0];
  auto f = std::make_unique<Fill>(s);
  return r.size(); // expected-error {{'r' points into 'v', which the call to 'make_unique' may reach through 's' [weavec-safe:stale-borrow]}}
}

int d6(std::vector<std::string> &v) {
  std::span<std::string> s = v;
  std::string_view r = v[0];
  std::map<int, Fill> m;
  m.try_emplace(3, s);
  return r.size(); // expected-error {{'r' points into 'v', which the call to 'try_emplace' may reach through 's' [weavec-safe:stale-borrow]}}
}

int e1(std::vector<std::string> &v) {
  std::string_view r = v[0];
  Count f{std::span<std::string>(v)};
  return r.size() + f.n;
}

int e2(std::vector<std::string> &v) {
  std::string_view r = v[0];
  View f{std::span<std::string>(v)};
  return r.size() + f.at;
}

int e3(std::vector<std::string> &v) {
  std::string_view r = v[0];
  Walk f(Cursor{&v});
  return r.size() + f.c.i;
}

int e4(std::vector<std::string> &v) {
  std::span<std::string> s = v;
  std::string_view r = v[0];
  std::vector<Count> m;
  m.emplace_back(s);
  return r.size();
}
