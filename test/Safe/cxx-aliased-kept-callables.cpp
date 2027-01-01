// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0068, amendment 14: a callable that is kept and captures an object of an
// aliased class, or a pointer to one, refers to it as a struct with such a member
// does.

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <weavec.h>
#include <weavec/cell.h>
namespace captures {
class WEAVEC_ALIASED Node;
using Anchor = std::shared_ptr<weavec::cell<Node *>>;
struct Ref {
  Anchor anchor;
};
struct Two {
  Node *node;
  std::string_view text;
};
struct Handle {
  Node *node;
  int id;
};
using Fn = std::function<void()>;
class WEAVEC_ALIASED Node {
public:
  Node() : anchor_(std::make_shared<weavec::cell<Node *>>(this)) {}
  Node(const Node &) = delete;
  virtual ~Node() { anchor_->set(nullptr); }
  Anchor anchor() const { return anchor_; }
  void on(Fn f) {
    handlers.push_back(std::make_shared<const Fn>(std::move(f)));
  }
  void self() {
    on([this] { ++n; });
  }
  void self2(Node &o) {
    o.on([this] { ++n; });
  }
  void self3(std::vector<Fn> &q) {
    q.push_back([this] { ++n; });
  }
  void self4(std::vector<Fn> &q) {
    q.push_back([&] { ++n; });
  }
  void self5(std::vector<Fn> &q, int k) {
    // expected-error@+1 {{the lambda is kept by 'q' and captures 'k' by reference [weavec-safe:escape]}}
    q.push_back([&] { n = k; });
  }
  void self6(std::vector<Fn> &q) {
    // expected-error@+1 {{the lambda is kept by 'q' and captures 'name' by reference [weavec-safe:escape]}}
    q.push_back([&name = name] { name = "x"; });
  }
  void self7(std::vector<Fn> &q) {
    // expected-error@+1 {{the lambda is kept by 'q' and captures 'at', a pointer [weavec-safe:escape]}}
    q.push_back([at = &n] { ++*at; });
  }
  void self8(std::vector<Fn> &q) {
    // expected-error@+1 {{the lambda is kept by 'q' and captures 's', which holds a borrow [weavec-safe:escape]}}
    q.push_back([s = std::string_view(name)] { (void)s; });
  }
  int n = 0;
  std::string name;
  std::vector<std::shared_ptr<const Fn>> handlers;

private:
  Anchor anchor_;
};
struct Increment {
  Node *node;
  void operator()() const { ++node->n; }
};
struct ByRef {
  Node &node;
  void operator()() const { ++node.n; }
};
struct Name {
  const std::string *s;
  void operator()() const { (void)s->size(); }
};
void a1(std::vector<Fn> &q, Node &node) {
  q.push_back([p = &node] { ++p->n; });
}
void a2(std::vector<Fn> &q, Node &node) {
  q.push_back([&node] { ++node.n; });
}
void a3(std::vector<Fn> &q, Node *node) {
  q.push_back([node] { ++node->n; });
}
void a4(std::vector<Fn> &q, Node *node) {
  // expected-error@+1 {{the lambda is kept by 'q' and captures 'node' by reference [weavec-safe:escape]}}
  q.push_back([&node] { ++node->n; });
}
void a5(std::vector<Fn> &q, Node &node) { q.push_back(Increment{&node}); }
void a6(std::vector<Fn> &q, Node &node) { q.push_back(ByRef{node}); }
void a7(std::vector<Fn> &q, Node &node) {
  q.push_back([h = Handle{&node, 3}] { h.node->n = h.id; });
}
void a8(std::vector<Fn> &q, Node &node) {
  q.push_back([ref = Ref{node.anchor()}] {
    if (Node *n = ref.anchor->get())
      ++n->n;
  });
}
void a9(std::vector<Fn> &q, Node &node) {
  // expected-error@+1 {{the lambda is kept by 'q' and captures 't', which holds a borrow [weavec-safe:escape]}}
  q.push_back([t = Two{&node, node.name}] { (void)t; });
}
void b1(std::vector<Fn> &q) {
  Node node;
  // expected-error@+1 {{a borrow of 'node' is stored in 'q', which outlives it [weavec-safe:escape]}}
  q.push_back([p = &node] { ++p->n; });
}
void b2(std::vector<Fn> &q) {
  Node node;
  // expected-error@+1 {{a borrow of 'node' is stored in 'q', which outlives it [weavec-safe:escape]}}
  q.push_back([&node] { ++node.n; });
}
void b3(std::vector<Fn> &q) {
  Node node;
  // expected-error@+1 {{'Increment{&node}' is kept by 'q' and holds a borrow of 'node' [weavec-safe:escape]}}
  q.push_back(Increment{&node});
}
void b4(std::vector<Fn> &q) {
  Node node;
  Node *at = &node;
  // expected-error@+1 {{a borrow of 'node' is stored in 'q', which outlives it [weavec-safe:escape]}}
  q.push_back([at] { ++at->n; });
}
Fn b5() {
  Node node;
  // expected-error@+1 {{what is returned points into 'node', which does not outlive the function [weavec-safe:escape]}}
  return [&node] { ++node.n; };
}
Fn b6(Node &node) {
  return [&node] { ++node.n; };
}
// expected-error@+1 {{'Name{&node.name}' is kept by 'q' and holds a borrow of 'node.name' [weavec-safe:escape]}}
void b7(std::vector<Fn> &q, Node &node) { q.push_back(Name{&node.name}); }
void b8(Node &node) {
  node.on([&node] { ++node.n; });
}
void b9(std::vector<Fn> &q, std::unique_ptr<Node> node) {
  // expected-error@+1 {{a borrow of 'node' is stored in 'q', which outlives it [weavec-safe:escape]}}
  q.push_back([p = node.get()] { ++p->n; });
}
void c1(Node &node) {
  std::thread t([&node] { ++node.n; });
  t.join();
}
void c2(std::vector<Fn> &q, Node &node) {
  q.push_back(std::bind(&Node::self, &node));
}
void c3(std::vector<Fn> &q, Node &node) {
  q.push_back(std::bind_front(&Node::self, &node));
}
struct Holder {
  Fn f;
  Holder(Node &n) : f([&n] { ++n.n; }) {}
};
struct Plain {
  std::vector<Fn> fs;
  void on(Fn f) { fs.push_back(std::move(f)); }
  int k = 0;
  std::string t;
};
void d1(Plain &p, Node &node) {
  // expected-error@+2 {{'[&node, &p] { node.n = p.k; }' points into 'p', which 'on' may change [weavec-safe:call-alias]}}
  // expected-error@+1 {{the lambda is kept by what 'on' keeps and captures 'p' by reference [weavec-safe:escape]}}
  p.on([&node, &p] { node.n = p.k; });
}
void d2(Plain &p, Node &node) {
  p.on([&node] { node.n = 2; });
}
void d3(Plain &p, Node &node) {
  p.on([&node, t = p.t] { node.name = t; });
}
Fn d4(Node &node) {
  const std::string &name = node.name;
  // expected-error@+1 {{the callable that is returned captures 'node.name' by reference, and its type does not show it [weavec-safe:escape]}}
  return [&name] { (void)name.size(); };
}
Fn d5(Node &node) {
  return [&node] {
    node.name = "x";
    node.on([&node] { node.name.clear(); });
  };
}
} // namespace captures
namespace handles {
class WEAVEC_ALIASED Node;
using Anchor = std::shared_ptr<weavec::cell<Node *>>;
struct Ref {
  Anchor anchor;
};
struct Handle {
  Node *node;
  int id;
};
class WEAVEC_ALIASED Node {
public:
  virtual ~Node() = default;
  Anchor anchor() const;
  Ref ref() const;
  Handle handle();
  std::vector<Node *> kids() const;
  int n = 0;
  Node *up = nullptr;
};
void a(std::vector<Ref> &q, Node &node) { q.push_back(Ref{node.anchor()}); }
void b(std::vector<Ref> &q, Node &node) { q.push_back(node.ref()); }
void c(std::vector<Handle> &q, Node &node) { q.push_back(node.handle()); }
void d(std::vector<std::vector<Node *>> &q, Node &node) {
  q.push_back(node.kids());
}
void e(std::vector<Anchor> &q, Node &node) { q.push_back(node.anchor()); }
void f(std::vector<std::function<void()>> &q, Node &node) {
  q.push_back([r = node.ref()] { (void)r; });
}
void g(std::vector<std::function<void()>> &q, Node &node) {
  q.push_back([r = node.handle()] { (void)r; });
}
void h(std::vector<std::function<void()>> &q, Node &node) {
  q.push_back([r = node.kids()] { (void)r; });
}
void i(std::vector<std::function<void()>> &q, Node &node) {
  q.push_back([r = node.up] { (void)r; });
}
} // namespace handles
namespace handlers {
class WEAVEC_ALIASED Node;
using Fn = std::function<void()>;
struct Ref {
  Node *at;
};
class WEAVEC_ALIASED Node {
public:
  virtual ~Node() = default;
  void on(Fn f);
  void ref(Ref r);
  void add(std::unique_ptr<Node> n);
  Node *child();
  std::vector<Ref> refs;
  std::vector<std::shared_ptr<const Fn>> fs;
  int n = 0;
};
void a1() {
  Node ui;
  ui.refs.push_back(Ref{&ui});
}
void a2() {
  Node ui;
  ui.ref(Ref{&ui});
}
void a3() {
  Node ui;
  ui.on([&ui] { ++ui.n; });
}
void a4() {
  Node ui;
  ui.fs.push_back(std::make_shared<const Fn>([&ui] { ++ui.n; }));
}
void b1() {
  auto ui = std::make_unique<Node>();
  ui->refs.push_back(Ref{ui.get()});
}
void b2() {
  auto ui = std::make_unique<Node>();
  ui->ref(Ref{ui.get()});
}
void b3() {
  auto ui = std::make_unique<Node>();
  Node &at = *ui;
  at.on([&at] { ++at.n; });
}
void b4() {
  auto ui = std::make_unique<Node>();
  Node &at = *ui;
  at.ref(Ref{&at});
}
void c1() {
  Node ui;
  auto kid = std::make_unique<Node>();
  kid->ref(Ref{&ui});
  ui.add(std::move(kid));
}
void c2() {
  Node ui;
  auto kid = std::make_unique<Node>();
  kid->on([&ui] { ++ui.n; });
  ui.add(std::move(kid));
}
void c3() {
  Node ui;
  if (Node *k = ui.child())
    k->ref(Ref{&ui});
}
void c4() {
  Node ui;
  if (Node *k = ui.child())
    k->on([&ui] { ++ui.n; });
}
void d1() {
  Node ui;
  Node other;
  ui.ref(Ref{&other});
}
void d2() {
  Node ui;
  Node other;
  ui.on([&other] { ++other.n; });
}
void d3() {
  Node other;
  Node ui;
  ui.ref(Ref{&other});
}
void d4() {
  Node other;
  Node ui;
  ui.on([&other] { ++other.n; });
}
void e1(Node &ui) {
  Node other;
  // expected-error@+1 {{a borrow of 'other' is stored in 'ui', which outlives it [weavec-safe:escape]}}
  ui.ref(Ref{&other});
}
void e2(Node &ui) {
  Node other;
  // expected-error@+1 {{a borrow of 'other' is stored in what 'on' keeps, which outlives it [weavec-safe:escape]}}
  ui.on([&other] { ++other.n; });
}
void e3(Node &ui) {
  auto other = std::make_unique<Node>();
  // expected-error@+1 {{a borrow of 'other' is stored in 'ui', which outlives it [weavec-safe:escape]}}
  ui.ref(Ref{other.get()});
}
void e4(Node &ui) {
  auto other = std::make_unique<Node>();
  // expected-error@+1 {{a borrow of 'other' is stored in what 'on' keeps, which outlives it [weavec-safe:escape]}}
  ui.on([o = other.get()] { ++o->n; });
}
void e5(Node &ui) {
  auto other = std::make_unique<Node>();
  ui.ref(Ref{other.get()});
  ui.add(std::move(other));
}
void e6(Node &ui) {
  auto other = std::make_unique<Node>();
  ui.on([o = other.get()] { ++o->n; });
  ui.add(std::move(other));
}
void e7(Node &ui) {
  auto other = std::make_unique<Node>();
  other->on([o = other.get()] { ++o->n; });
  ui.add(std::move(other));
}
void e8(Node &ui) {
  auto other = std::make_unique<Node>();
  other->ref(Ref{other.get()});
  ui.add(std::move(other));
}
std::unique_ptr<Node> f1() {
  auto other = std::make_unique<Node>();
  other->on([o = other.get()] { ++o->n; });
  return other;
}
std::unique_ptr<Node> f2() {
  auto other = std::make_unique<Node>();
  other->ref(Ref{other.get()});
  return other;
}
std::unique_ptr<Node> f3(Node &ui) {
  auto other = std::make_unique<Node>();
  other->on([&ui] { ++ui.n; });
  return other;
}
void g1(Node &outer) {
  Node ui;
  auto kid = std::make_unique<Node>();
  kid->on([&ui] { ++ui.n; });
  // expected-error@+1 {{a borrow of 'ui' is stored in 'outer', which outlives it [weavec-safe:escape]}}
  outer.add(std::move(kid));
}
void g2(Node &outer) {
  Node ui;
  auto kid = std::make_unique<Node>();
  kid->ref(Ref{&ui});
  // expected-error@+1 {{a borrow of 'ui' is stored in 'outer', which outlives it [weavec-safe:escape]}}
  outer.add(std::move(kid));
}
std::unique_ptr<Node> g3() {
  Node ui;
  auto kid = std::make_unique<Node>();
  kid->on([&ui] { ++ui.n; });
  // expected-error@+1 {{'kid' holds a borrow of 'ui' and is returned [weavec-safe:escape]}}
  return kid;
}
std::unique_ptr<Node> g4() {
  auto ui = std::make_unique<Node>();
  auto kid = std::make_unique<Node>();
  kid->on([u = ui.get()] { ++u->n; });
  // expected-error@+1 {{'kid' holds a borrow of 'ui' and is returned [weavec-safe:escape]}}
  return kid;
}
void g5(std::vector<Fn> &q) {
  auto ui = std::make_unique<Node>();
  // expected-error@+1 {{a borrow of 'ui' is stored in 'q', which outlives it [weavec-safe:escape]}}
  q.push_back([u = ui.get()] { ++u->n; });
}
void g6(Node &outer) {
  int k = 0;
  auto kid = std::make_unique<Node>();
  Node &at = *kid;
  outer.add(std::move(kid));
  // expected-error@+1 {{the lambda is kept by what 'on' keeps and captures 'k' by reference [weavec-safe:escape]}}
  at.on([&at, &k] { at.n = k; });
}
void g7(Node &outer) {
  auto kid = std::make_unique<Node>();
  Node &at = *kid;
  outer.add(std::move(kid));
  at.on([&at, &outer] { at.n = outer.n; });
}
void h1() {
  Node ui;
  {
    Node in;
    ui.on([&in] { ++in.n; });
  }
  // expected-error@+1 {{'ui' points into 'in', whose lifetime has ended [weavec-safe:stale-borrow]}}
  ui.on([] {});
}
void h2() {
  auto kid = std::make_unique<Node>();
  {
    Node in;
    kid->on([&in] { ++in.n; });
  }
  // expected-error@+1 {{'kid' points into 'in', whose lifetime has ended [weavec-safe:stale-borrow]}}
  kid->on([] {});
}
void h3() {
  auto kid = std::make_unique<Node>();
  auto two = std::make_unique<Node>();
  kid->on([t = two.get()] { ++t->n; });
  two = nullptr;
  // expected-error@+1 {{'kid' points into 'two', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
  kid->on([] {});
}
} // namespace handlers
namespace placed {
using Fn = std::function<void()>;
class WEAVEC_ALIASED Node;
struct Ref {
  Node *node;
};
class WEAVEC_ALIASED Node {
public:
  virtual ~Node() = default;
  void on(Fn f);
  void ref(Ref r);
  void add(std::unique_ptr<Node> n);
  int n = 0;
  std::string name;
};
void a1(Node &w) {
  auto l = std::make_unique<Node>();
  auto b = std::make_unique<Node>();
  b->on([&k = *l] { ++k.n; });
  w.add(std::move(l));
  w.add(std::move(b));
}
void a2(Node &w) {
  auto l = std::make_unique<Node>();
  auto b = std::make_unique<Node>();
  b->ref(Ref{l.get()});
  w.add(std::move(l));
  w.add(std::move(b));
}
void a3(Node &w) {
  auto l = std::make_unique<Node>();
  auto b = std::make_unique<Node>();
  b->on([&k = *l] { ++k.n; });
  w.add(std::move(b));
  w.add(std::move(l));
}
void a4(Node &w) {
  auto l = std::make_unique<Node>();
  auto b = std::make_unique<Node>();
  b->on([k = l.get()] { ++k->n; });
  w.add(std::move(l));
  w.add(std::move(b));
}
void a5(Node &w) {
  auto l = std::make_unique<Node>();
  Node &k = *l;
  auto b = std::make_unique<Node>();
  b->on([&k] { ++k.n; });
  w.add(std::move(l));
  w.add(std::move(b));
}
void a6(Node &w) {
  auto l = std::make_unique<Node>();
  Node &k = *l;
  auto b = std::make_unique<Node>();
  w.add(std::move(l));
  b->on([&k] { ++k.n; });
  w.add(std::move(b));
}
std::unique_ptr<Node> a7() {
  auto w = std::make_unique<Node>();
  auto l = std::make_unique<Node>();
  auto b = std::make_unique<Node>();
  b->on([&k = *l] { ++k.n; });
  w->add(std::move(l));
  w->add(std::move(b));
  return w;
}
void a8(Node &w) {
  auto l = std::make_unique<Node>();
  auto b = std::make_unique<Node>();
  b->on([&k = *l] { ++k.n; });
  // expected-error@+1 {{a borrow of 'l' is stored in 'w', which outlives it [weavec-safe:escape]}}
  w.add(std::move(b));
}
void a9(Node &w) {
  auto l = std::make_unique<Node>();
  auto b = std::make_unique<Node>();
  // expected-error@+1 {{the lambda is kept by what 'on' keeps and captures 'k' by reference [weavec-safe:escape]}}
  b->on([&k = l->name] { k = ""; });
  w.add(std::move(l));
  // expected-error@+2 {{'b' points into 'l', which was moved [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{a borrow of 'l' is stored in 'w', which outlives it [weavec-safe:escape]}}
  w.add(std::move(b));
}
void b1(Node &w, bool c) {
  auto l = std::make_unique<Node>();
  auto b = std::make_unique<Node>();
  b->on([&k = *l] { ++k.n; });
  if (c)
    w.add(std::move(l));
  // expected-error@+1 {{a borrow of 'l' is stored in 'w', which outlives it [weavec-safe:escape]}}
  w.add(std::move(b));
}
struct Row {
  std::unique_ptr<Node> l, b;
};
Row b2() {
  Row r{std::make_unique<Node>(), std::make_unique<Node>()};
  r.b->on([&k = *r.l] { ++k.n; });
  return r;
}
void b3(Node &w) {
  Row r{std::make_unique<Node>(), std::make_unique<Node>()};
  r.b->on([&k = *r.l] { ++k.n; });
  w.add(std::move(r.l));
  w.add(std::move(r.b));
}
void b4(Node &w) {
  std::vector<std::unique_ptr<Node>> v;
  v.push_back(std::make_unique<Node>());
  v.push_back(std::make_unique<Node>());
  v[0]->on([&k = *v[1]] { ++k.n; });
  for (auto &e : v)
    w.add(std::move(e));
}
} // namespace placed
