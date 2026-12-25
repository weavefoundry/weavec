// RFC 0053 amendment 61: a temporary owning pointer that a container, a pointer
// or a function took the object from is empty when it is destroyed; moving and
// copying objects of a class with only its own constructors runs nothing.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <list>
#include <memory>
#include <queue>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
struct Node {
  virtual ~Node() = default;
  virtual int f() const { return 0; }
};
using NodePtr = std::unique_ptr<Node>;
struct Ref final : Node {
  const std::string &x;
  explicit Ref(const std::string &a) : x(a) {}
  int f() const override { return static_cast<int>(x.size()); }
};
struct Scene {
  std::vector<NodePtr> v;
  int n = 0;
  void add(NodePtr p) {
    ++n;
    v.push_back(std::move(p));
  }
  void two(NodePtr p) { add(std::move(p)); }
  void loop(NodePtr p) {
    while (n < 3) {
      ++n;
    }
    v.push_back(std::move(p));
  }
  void maybe(NodePtr p) {
    if (n > 3)
      return;
    v.push_back(std::move(p));
  }
  void lose(NodePtr p) { n += p ? 1 : 0; }
  void tries(NodePtr p) {
    try {
      v.push_back(std::move(p));
    } catch (...) {
    }
  }
  void clears(NodePtr p) {
    v.push_back(std::move(p));
    v.clear();
  }
  void resets(NodePtr p) {
    p.reset();
    v.push_back(std::move(p));
  }
  void swaps(NodePtr p) {
    NodePtr q;
    p.swap(q);
    v.push_back(std::move(p));
  }
  void ends(NodePtr p) {
    {
      NodePtr q = std::move(p);
    }
    v.push_back(NodePtr());
  }
};
struct Top {
  NodePtr p;
  explicit Top(NodePtr q) : p(std::move(q)) {}
};
void sink(NodePtr);
// The temporary is empty when it is destroyed: the container, the pointer, or
// the function that hands it on, took the object.
int a1(const std::string &x) {
  std::string_view r = x;
  std::vector<NodePtr> v;
  v.push_back(std::make_unique<Ref>(x));
  return r.size() + v.size();
}

int a2(const std::string &x) {
  std::string_view r = x;
  Scene s;
  s.add(std::make_unique<Ref>(x));
  s.two(std::make_unique<Ref>(x));
  s.loop(std::make_unique<Ref>(x));
  return r.size() + s.n;
}

int a3(const std::string &x) {
  std::string_view r = x;
  NodePtr p;
  p = std::make_unique<Ref>(x);
  return r.size() + p->f();
}

int a5(const std::string &x) {
  std::string_view r = x;
  Top t(std::make_unique<Ref>(x));
  return r.size() + t.p->f();
}

int a6(const std::string &x) {
  std::string_view r = x;
  std::list<NodePtr> v;
  for (int i = 0; i < 3; ++i)
    v.emplace_back(std::make_unique<Ref>(x));
  return r.size() + v.size();
}

int a7(const std::string &x) {
  std::string_view r = x;
  std::vector<std::shared_ptr<Node>> v;
  v.push_back(std::make_shared<Ref>(x));
  v.push_back(std::make_unique<Ref>(x));
  return r.size() + v.size();
}

// Nobody is known to have taken it, or it was taken and destroyed.
int b1(const std::string &x) {
  std::string_view r = x;
  sink(std::make_unique<Ref>(x));
  return r.size(); // expected-error {{'r' points into 'x', which the call to '~unique_ptr' may reach through its object [weavec-safe:stale-borrow]}}
}

int b2(const std::string &x) {
  std::string_view r = x;
  Scene s;
  s.maybe(std::make_unique<Ref>(x));
  return r.size(); // expected-error {{'r' points into 'x', which the call to '~unique_ptr' may reach through its object [weavec-safe:stale-borrow]}}
}

int b3(const std::string &x) {
  std::string_view r = x;
  Scene s;
  s.lose(std::make_unique<Ref>(x));
  return r.size(); // expected-error {{'r' points into 'x', which the call to '~unique_ptr' may reach through its object [weavec-safe:stale-borrow]}}
}

int b4(const std::string &x) {
  std::string_view r = x;
  Scene s;
  s.tries(std::make_unique<Ref>(x));
  return r.size(); // expected-error {{'r' points into 'x', which the call to '~unique_ptr' may reach through its object [weavec-safe:stale-borrow]}}
}

int b5(const std::string &x) {
  std::string_view r = x;
  std::vector<NodePtr> v;
  try {
    v.push_back(std::make_unique<Ref>(x));
  } catch (...) {
  }
  return r.size(); // expected-error {{'r' points into 'x', which the call to '~unique_ptr' may reach through its object [weavec-safe:stale-borrow]}}
}

int b6(const std::string &x) {
  std::string_view r = x;
  NodePtr(std::make_unique<Ref>(x));
  return r.size(); // expected-error {{'r' points into 'x', which the call to '~unique_ptr' may reach through its object [weavec-safe:stale-borrow]}}
}

int b7(const std::string &x) {
  std::string_view r = x;
  Scene s;
  s.clears(std::make_unique<Ref>(x));
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'clears' may reach through its object [weavec-safe:stale-borrow]}}
}

int b8(const std::string &x) {
  std::string_view r = x;
  Scene s;
  s.resets(std::make_unique<Ref>(x));
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'resets' may reach through its object [weavec-safe:stale-borrow]}}
}

int b9(const std::string &x) {
  std::string_view r = x;
  Scene s;
  s.swaps(std::make_unique<Ref>(x));
  return r.size(); // expected-error {{'r' points into 'x', which the call to 'swaps' may reach through its object [weavec-safe:stale-borrow]}}
}

int b10(const std::string &x) {
  std::string_view r = x;
  Scene s;
  s.ends(std::make_unique<Ref>(x));
  return r.size(); // expected-error {{'r' points into 'x', which the call to '~unique_ptr' may reach through its object [weavec-safe:stale-borrow]}}
}

// What moves or copies objects of a class whose copies, moves and destructor
// the program did not write runs nothing of it, so that a borrow of a global
// stays.
struct P {
  std::string name;
  explicit P(std::string n) : name(std::move(n)) {}
};
struct Any {
  std::string name;
  explicit Any(std::string n) : name(std::move(n)) {}
  template <class T>
  explicit Any(T &&);
};
struct Q {
  std::string name;
  explicit Q(std::string n) : name(std::move(n)) {}
  ~Q();
};
struct L {
  int k;
  explicit L(int n) : k(n) {}
  bool operator<(const L &o) const;
};
static thread_local std::vector<P> mine;

int c1(P &p, P &q) {
  const std::string &f = mine[0].name;
  std::swap(p, q);
  return f.size();
}

int c2(std::vector<P> &v) {
  const std::string &f = mine[0].name;
  std::swap(v[0], v[1]);
  return f.size();
}

int c3(std::vector<P> &v, P p) {
  const std::string &f = mine[0].name;
  v.push_back(p);
  v.push_back(std::move(p));
  return f.size();
}

int d1(Q &p, Q &q) {
  const std::string &f = mine[0].name;
  std::swap(p, q);
  return f.size(); // expected-error {{'f' points into the global 'mine', which the call to 'swap' may change [weavec-safe:stale-borrow]}}
}

int d2(std::vector<P> &v) {
  const std::string &f = mine[0].name;
  v.emplace_back("a");
  return f.size(); // expected-error {{'f' points into the global 'mine', which the call to 'emplace_back' may change [weavec-safe:stale-borrow]}}
}

int d3(std::priority_queue<L> &v, const L &l) {
  const std::string &f = mine[0].name;
  v.push(l);
  return f.size(); // expected-error {{'f' points into the global 'mine', which the call to 'push' may change [weavec-safe:stale-borrow]}}
}

int d4(std::vector<Q> &v, const Q &l) {
  const std::string &f = mine[0].name;
  v.push_back(l);
  return f.size(); // expected-error {{'f' points into the global 'mine', which the call to 'push_back' may change [weavec-safe:stale-borrow]}}
}

int d5(std::vector<Any> &v, Any &p) {
  const std::string &f = mine[0].name;
  v.emplace_back(p);
  return f.size(); // expected-error {{'f' points into the global 'mine', which the call to 'emplace_back' may change [weavec-safe:stale-borrow]}}
}
