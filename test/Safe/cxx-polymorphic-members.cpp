// RFC 0053 amendment 57: a class with a member that owns polymorphic objects holds
// what they were made from, and nothing by default.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
struct Node {
  virtual ~Node() = default;
  virtual int f() const { return 0; }
};
using NodePtr = std::unique_ptr<Node>;
struct Ref : Node {
  const int &x;
  explicit Ref(const int &a) : x(a) {}
  int f() const override { return x; }
};
struct Tree {
  std::vector<NodePtr> kids;
  int total() const {
    int t = 0;
    for (auto &k : kids)
      t += k->f();
    return t;
  }
};
struct Root {
  NodePtr top;
};
class Scene {
  std::vector<NodePtr> shapes_;

public:
  void add(NodePtr n) { shapes_.push_back(std::move(n)); }
  int total() const {
    int t = 0;
    for (auto &k : shapes_)
      t += k->f();
    return t;
  }
};
Tree wrap(NodePtr l) {
  Tree t;
  t.kids.push_back(std::move(l));
  return t;
}
Root wrap2(NodePtr l) {
  return {std::move(l)};
}
Root wrap3(NodePtr l) {
  return Root{std::move(l)};
}
int b1() {
  Tree p;
  {
    int x = 1;
    p.kids.push_back(std::make_unique<Ref>(x));
  }
  return p.kids[0]->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b2() {
  Tree p;
  {
    int x = 1;
    p = wrap(std::make_unique<Ref>(x));
  }
  return p.kids[0]->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b3() {
  Tree p;
  {
    int x = 1;
    p = wrap(std::make_unique<Ref>(x));
  }
  return p.total(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b4() {
  Root p;
  {
    int x = 1;
    p = Root{std::make_unique<Ref>(x)};
  }
  return p.top->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b5() {
  Root p;
  {
    int x = 1;
    p.top = std::make_unique<Ref>(x);
  }
  return p.top->f(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int b6() {
  Scene p;
  {
    int x = 1;
    p.add(std::make_unique<Ref>(x));
  }
  return p.total(); // expected-error {{'p' points into 'x', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
Tree b7(const int &x) {
  return wrap(std::make_unique<Ref>(x)); // expected-error {{what is returned holds a borrow of 'x', which its type 'Tree' does not show [weavec-safe:escape]}}
}
Tree b8() {
  int x = 0;
  Tree t;
  t.kids.push_back(std::make_unique<Ref>(x));
  return t; // expected-error {{'t' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
}
Root b9() {
  int x = 0;
  return {std::make_unique<Ref>(x)}; // expected-error {{'{std::make_unique<Ref>(x)}' holds a borrow of 'x' and is returned [weavec-safe:escape]}}
}
int a1() {
  int x = 1;
  Scene p;
  p.add(std::make_unique<Ref>(x));
  return p.total();
}
int a2(Scene &s) {
  s.add(std::make_unique<Node>());
  return s.total();
}
Scene a3() {
  Scene s;
  s.add(std::make_unique<Node>());
  for (int i = 0; i < 3; ++i)
    s.add(std::make_unique<Node>());
  return s;
}
void a4(Scene &s, NodePtr n) {
  s.add(std::move(n));
}
void b10(Scene &s) {
  int x = 0;
  s.add(std::make_unique<Ref>(x)); // expected-error {{a borrow of 'x' is stored in 's', which outlives it [weavec-safe:escape]}}
}
struct Shape {
  virtual ~Shape() = default;
  virtual double area() const = 0;
  virtual void scale(double) = 0;
  std::string name;
};
struct Sq final : Shape {
  double a = 1;
  explicit Sq(double x) : a(x) {}
  double area() const override { return a * a; }
  void scale(double k) override { a *= k; }
};
struct Layer {
  std::string name;
  std::vector<std::unique_ptr<Shape>> shapes;
  bool visible = true;
};
class Doc {
  std::vector<Layer> layers_;
  std::map<std::string, Layer> named_;
  std::unique_ptr<Shape> cursor_;
  std::vector<Doc> undo_;

public:
  Layer &layer(const std::string &n) { return named_[n]; }
  Layer &add(std::string n) {
    Layer l;
    l.name = std::move(n);
    layers_.push_back(std::move(l));
    return layers_.back();
  }
  Layer *find(const std::string &n) {
    for (auto &l : layers_)
      if (l.name == n)
        return &l;
    return nullptr;
  }
  double total() const {
    double t = 0;
    for (const auto &l : layers_)
      for (const auto &s : l.shapes)
        if (l.visible)
          t += s->area();
    return t;
  }
  std::optional<Layer> take(const std::string &n) {
    auto it = std::find_if(layers_.begin(), layers_.end(),
                           [&](const Layer &l) { return l.name == n; });
    if (it == layers_.end())
      return std::nullopt;
    Layer out = std::move(*it);
    layers_.erase(it);
    return out;
  }
  void move_all(Doc &other) {
    for (auto &l : other.layers_)
      layers_.push_back(std::move(l));
    other.layers_.clear();
  }
  void set_cursor(std::unique_ptr<Shape> s) { cursor_ = std::move(s); }
  std::unique_ptr<Shape> swap_cursor(std::unique_ptr<Shape> s) {
    std::swap(cursor_, s);
    return s;
  }
  const std::string &longest() const {
    const Layer *best = &layers_[0];
    for (auto &l : layers_)
      if (l.name.size() > best->name.size())
        best = &l;
    return best->name;
  }
  void both() {
    Layer &a = named_["a"];
    Layer &b = named_["b"];
    a.visible = b.visible;
    a.name = b.name;
  }
  void each() {
    for (auto &l : layers_) {
      l.name += "x";
      for (auto &s : l.shapes)
        s->scale(2);
    }
  }
  std::vector<Layer> &layers() { return layers_; }
};
Layer make_layer(const std::string &name, int n) {
  Layer l;
  l.name = name;
  for (int i = 0; i < n; ++i)
    l.shapes.push_back(std::make_unique<Sq>(i));
  return l;
}
Layer rename(Layer l, const std::string &n) {
  l.name = n;
  return l;
}
void add_to(Layer &l, std::unique_ptr<Shape> s) {
  l.shapes.push_back(std::move(s));
}
Doc build(int n) {
  Doc d;
  for (int i = 0; i < n; ++i) {
    Layer &l = d.add("l" + std::to_string(i));
    add_to(l, std::make_unique<Sq>(i));
  }
  return d;
}
std::string first(const Doc &d) {
  return d.longest();
}
