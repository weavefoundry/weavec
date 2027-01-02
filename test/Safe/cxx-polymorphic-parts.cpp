// RFC 0053 amendment 57: the borrows of a polymorphic object follow it into
// pairs, containers, optionals and classes that hold it, and through lambdas.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>
struct Node {
  virtual ~Node() = default;
  virtual int f() const { return 0; }
};
using NodePtr = std::unique_ptr<Node>;
struct Ref final : Node {
  const int &x;
  explicit Ref(const int &a) : x(a) {}
  int f() const override { return x; }
};
struct Tree {
  std::vector<NodePtr> kids;
};
struct Forest {
  std::map<std::string, Tree> trees;
  Tree &at(const std::string &n) { return trees[n]; }
};
struct Pair {
  NodePtr a;
  int n;
};
std::pair<NodePtr, int> h1(NodePtr n) {
  return {std::move(n), 1};
}
int b1() {
  std::pair<NodePtr, int> p;
  {
    int x = 1;
    p = h1(std::make_unique<Ref>(x));
  }
  return p.first->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b2() {
  Pair p{nullptr, 0};
  {
    int x = 1;
    p = Pair{std::make_unique<Ref>(x), 2};
  }
  return p.a->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b3() {
  Forest g;
  {
    int x = 1;
    g.at("a").kids.push_back(std::make_unique<Ref>(x));
  }
  return g.at("a").kids[0]->f(); // expected-error {{'g' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b4() {
  std::vector<Tree> v;
  {
    int x = 1;
    Tree t;
    t.kids.push_back(std::make_unique<Ref>(x));
    v.push_back(std::move(t));
  }
  return v[0].kids[0]->f(); // expected-error {{'v' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b5() {
  std::optional<Pair> p;
  {
    int x = 1;
    p.emplace(Pair{std::make_unique<Ref>(x), 2});
  }
  return p->a->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b6() {
  std::shared_ptr<Node> s;
  {
    int x = 1;
    s = std::make_shared<Ref>(x);
  }
  return s->f(); // expected-error {{'s' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct Own {
  std::shared_ptr<Node> s;
};
int b7() {
  Own o;
  {
    int x = 1;
    o = {std::make_shared<Ref>(x)};
  }
  return o.s->f(); // expected-error {{'o' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b8() {
  Tree t;
  {
    int x = 1;
    Tree u;
    u.kids.push_back(std::make_unique<Ref>(x));
    std::swap(t, u);
  }
  return t.kids[0]->f(); // expected-error {{'t' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b9() {
  NodePtr a[2];
  {
    int x = 1;
    a[0] = std::make_unique<Ref>(x);
  }
  return a[0]->f(); // expected-error {{'a' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b10() {
  Tree a[2];
  {
    int x = 1;
    a[0].kids.push_back(std::make_unique<Ref>(x));
  }
  return a[0].kids[0]->f(); // expected-error {{'a' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b11() {
  Tree t;
  auto put = [&](NodePtr n) { t.kids.push_back(std::move(n)); };
  {
    int x = 1;
    put(std::make_unique<Ref>(x));
  }
  return t.kids[0]->f(); // expected-error {{'t' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
void into(Tree &t, NodePtr n) {
  t.kids.push_back(std::move(n));
}
int b12() {
  Tree t;
  {
    int x = 1;
    into(t, std::make_unique<Ref>(x));
  }
  return t.kids[0]->f(); // expected-error {{'t' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b13() {
  std::variant<int, NodePtr> v;
  {
    int x = 1;
    v = std::make_unique<Ref>(x);
  }
  return std::get<1>(v)->f(); // expected-error {{'v' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int a1() {
  Tree t;
  int x = 1;
  into(t, std::make_unique<Ref>(x));
  Tree u = std::move(t);
  return u.kids[0]->f();
}
int a2(Forest &g) {
  Tree &t = g.at("a");
  into(t, std::make_unique<Node>());
  g.at("b");
  return 0;
}
int a3() {
  std::vector<int> v{1};
  int n = 0;
  {
    Tree t;
    t.kids.push_back(std::make_unique<Ref>(v[0]));
    n = t.kids[0]->f();
  }
  v.push_back(2);
  return n;
}
int a4() {
  std::vector<int> v{1};
  Tree t;
  for (int i = 0; i < 3; ++i) {
    v.push_back(i);
    t.kids.clear();
    t.kids.push_back(std::make_unique<Node>());
  }
  return t.kids[0]->f();
}
int e5() {
  int x = 1;
  Tree t;
  auto put = [&](NodePtr n) { t.kids.push_back(std::move(n)); };
  put(std::make_unique<Ref>(x));
  return t.kids[0]->f();
}
int e6() {
  int x = 1;
  Tree t;
  auto put = [&](NodePtr n) { t.kids.push_back(std::move(n)); };
  put(std::make_unique<Ref>(x));
  put(std::make_unique<Ref>(x));
  return t.kids[0]->f();
}
int e7() {
  int x = 1;
  std::vector<NodePtr> t;
  auto put = [&](NodePtr n) { t.push_back(std::move(n)); };
  put(std::make_unique<Ref>(x));
  return t[0]->f();
}
int e8() {
  std::string x = "a";
  std::vector<std::string_view> t;
  auto put = [&](std::string_view n) { t.push_back(n); };
  put(x);
  put(x);
  return t.size();
}
