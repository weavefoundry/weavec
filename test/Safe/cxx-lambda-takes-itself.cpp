// Lambdas that call themselves, by a parameter of their own (C++23's `this auto
// self`, or an argument) and by a std::function: they are called as any other
// lambda is (RFC 0053, amendment 256).
//
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <weavec.h>

namespace stores {
struct Out {
  std::string_view s;
  int n = 0;
};
int a() {
  std::string text = "a";
  std::string_view v = text;
  Out o;
  const auto visit = [&](Out &c) -> void { c.s = v; };
  visit(o);
  text.clear();
  // expected-error@+1 {{'o' points into 'text', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(o.s.size());
}
int b() {
  std::string text = "a";
  std::string_view v = text;
  Out o;
  const auto visit = [&](this const auto &self, Out &c) -> void { c.s = v; };
  visit(o);
  text.clear();
  // expected-error@+1 {{'o' points into 'text', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(o.s.size());
}
int c() {
  std::string text = "a";
  std::string_view v = text;
  Out o;
  const auto visit = [v](Out &c) -> void { c.s = v; };
  visit(o);
  text.clear();
  // expected-error@+1 {{'o' points into 'text', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(o.s.size());
}
int d() {
  std::string text = "a";
  std::string_view v = text;
  Out o;
  const auto visit = [v](const auto &self, Out &c, int n) -> void {
    if (n)
      self(self, c, n - 1);
    else
      c.s = v;
  };
  visit(visit, o, 1);
  text.clear();
  // expected-error@+1 {{'o' points into 'text', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(o.s.size());
}
int e() {
  std::string text = "a";
  std::string_view v = text;
  Out o;
  const auto visit = [v](this const auto &self, Out &c, int n) -> void {
    if (n)
      self(c, n - 1);
    else
      c.s = v;
  };
  visit(o, 1);
  text.clear();
  // expected-error@+1 {{'o' points into 'text', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(o.s.size());
}
int f() {
  std::string text = "a";
  Out o;
  const auto visit = [&text](this const auto &self, Out &c, int n) -> void {
    if (n)
      self(c, n - 1);
    else
      c.s = text;
  };
  visit(o, 1);
  text.clear();
  // expected-error@+1 {{'o' points into 'text', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(o.s.size());
}
int g() {
  std::string text = "a";
  Out o, p;
  const auto visit = [&](this const auto &self, Out &c, int n) -> void {
    if (n)
      self(p, n - 1);
    else
      c.s = text;
  };
  visit(o, 1);
  text.clear();
  // expected-error@+1 {{'p' points into 'text', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(p.s.size());
}
int h() {
  std::string text = "a";
  Out o, p;
  const auto visit = [&](const auto &self, Out &c, int n) -> void {
    if (n)
      self(self, p, n - 1);
    else
      c.s = text;
  };
  visit(visit, o, 1);
  text.clear();
  // expected-error@+1 {{'p' points into 'text', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(p.s.size());
}
int i() { // no store of it
  std::string text = "a";
  std::string other = "b";
  Out o;
  const auto visit = [&](this const auto &self, Out &c, int n) -> void {
    if (n > static_cast<int>(text.size()))
      self(c, n - 1);
    else
      c.s = other;
  };
  visit(o, 1);
  text.clear();
  return static_cast<int>(o.s.size());
}
int j() { // returned
  std::string text = "a";
  const auto visit = [&](this const auto &self, int n) -> std::string_view {
    return n ? self(n - 1) : std::string_view(text);
  };
  std::string_view s = visit(3);
  text.clear();
  // expected-error@+1 {{'s' points into 'text', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(s.size());
}
int k() { // changes
  std::string text = "a";
  std::string_view s = text;
  const auto visit = [&](this const auto &self, int n) -> void {
    if (n)
      self(n - 1);
    else
      text.clear();
  };
  visit(3);
  // expected-error@+1 {{'s' was taken from 'text' before the call of 'visit', which changes 'text' [weavec-safe:stale-borrow]}}
  return static_cast<int>(s.size());
}
int l() { // it is given what it changes
  std::string text = "a";
  const auto visit = [&](this const auto &self, std::string_view s,
                         int n) -> std::size_t {
    if (n)
      return self(s, n - 1);
    text.clear();
    return s.size();
  };
  // expected-error@+1 {{'visit' may change 'text', which is passed with it [weavec-safe:call-alias]}}
  return static_cast<int>(visit(text, 3));
}
} // namespace stores

namespace walks {
struct Node {
  std::string name;
  std::vector<std::unique_ptr<Node>> kids;
};
std::vector<std::string_view> a(const Node &root) {
  std::vector<std::string_view> found;
  const auto walk = [&](this const auto &self, const Node &n) -> void {
    found.push_back(n.name);
    for (const auto &k : n.kids)
      self(*k);
  };
  walk(root);
  return found;
}
std::vector<std::string_view> b(const Node &root) {
  std::vector<std::string_view> found;
  const auto walk = [&](const auto &self, const Node &n) -> void {
    found.push_back(n.name);
    for (const auto &k : n.kids)
      self(self, *k);
  };
  walk(walk, root);
  return found;
}
std::vector<std::string_view> c(const Node &root) {
  std::vector<std::string_view> found;
  std::function<void(const Node &)> walk = [&](const Node &n) -> void {
    found.push_back(n.name);
    for (const auto &k : n.kids)
      walk(*k);
  };
  walk(root);
  return found;
}
std::vector<std::string_view> d(Node root) {
  std::vector<std::string_view> found;
  const auto walk = [&](this const auto &self, const Node &n) -> void {
    found.push_back(n.name);
    for (const auto &k : n.kids)
      self(*k);
  };
  walk(root);
  // expected-error@+1 {{what is returned points into 'root', which does not outlive the function [weavec-safe:escape]}}
  return found;
}
std::vector<std::string_view> f(const Node &root) {
  std::vector<std::string_view> found;
  const auto walk = [&](this const auto &self, Node n) -> void {
    // expected-error@+1 {{a borrow of 'n.name' is stored in 'found', which outlives it [weavec-safe:escape]}}
    found.push_back(n.name);
    for (const auto &k : n.kids)
      self(Node{k->name, {}});
  };
  walk(Node{root.name, {}});
  return found;
}
std::vector<std::string_view> g(const Node &root) {
  std::vector<std::string_view> found;
  const auto walk = [&](this const auto &self, const Node &n) -> void {
    found.push_back(n.name);
    if (n.name == "x")
      // expected-error@+1 {{a borrow of a temporary 'Node' is stored in 'found', which outlives it [weavec-safe:escape]}}
      self(Node{"y", {}});
  };
  walk(root);
  return found;
}
std::vector<std::string_view> h(const Node &root) {
  std::vector<std::string_view> found;
  const auto walk = [&](const auto &self, const Node &n) -> void {
    found.push_back(n.name);
    if (n.name == "x") {
      Node y;
      // expected-error@+1 {{a borrow of 'y' is stored in 'found', which outlives it [weavec-safe:escape]}}
      self(self, y);
    }
  };
  walk(walk, root);
  return found;
}
std::vector<std::string_view> i(const Node &) {
  std::vector<std::string_view> found;
  std::function<void(const Node &)> walk = [&](const Node &n) -> void {
    found.push_back(n.name);
    if (n.name == "x") {
      Node y;
      // expected-error@+1 {{a borrow of 'y' is stored in 'found', which outlives it [weavec-safe:escape]}}
      walk(y);
    }
  };
  walk(Node{"x", {}});
  // expected-error@+2 {{'found' points into a temporary 'Node', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{what is returned points into a temporary 'Node', which does not outlive the function [weavec-safe:escape]}}
  return found;
}
struct Sink {
  std::vector<std::string_view> names;
  void add(const Node &root) {
    const auto walk = [this](this const auto &self, const Node &n) -> void {
      // expected-error@+1 {{'this->names' would keep a borrow of the parameter 'n.name', which is lent for the call only [weavec-safe:escape]}}
      names.push_back(n.name);
      for (const auto &k : n.kids)
        self(*k);
    };
    walk(root);
  }
  void add2(const Node &root) {
    std::function<void(const Node &)> walk = [&](const Node &n) -> void {
      // expected-error@+1 {{'this->names' would keep a borrow of the parameter 'n.name', which is lent for the call only [weavec-safe:escape]}}
      names.push_back(n.name);
      for (const auto &k : n.kids)
        walk(*k);
    };
    walk(root);
  }
};
std::vector<std::string_view> j(const std::vector<Node> &all) {
  std::vector<std::string_view> found;
  const auto walk = [&](this const auto &self, const Node &n,
                        std::string_view up) -> void {
    found.push_back(up);
    found.push_back(n.name);
    for (const auto &k : n.kids)
      self(*k, n.name);
  };
  for (const Node &n : all)
    walk(n, "");
  return found;
}
std::vector<std::string_view> k(const std::vector<Node> &all) {
  std::vector<std::string_view> found;
  const auto walk = [&](this const auto &self, const Node &n,
                        const std::string &up) -> void {
    // expected-error@+1 {{a borrow of a temporary 'std::string' is stored in 'found', which outlives it [weavec-safe:escape]}}
    found.push_back(up);
    for (const auto &k : n.kids)
      // expected-error@+1 {{a borrow of a temporary 'std::string' is stored in 'found', which outlives it [weavec-safe:escape]}}
      self(*k, up + n.name);
  };
  for (const Node &n : all)
    // expected-error@+1 {{'walk' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
    walk(n, "");
  // expected-error@+2 {{'found' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{what is returned points into a temporary 'std::string', which does not outlive the function [weavec-safe:escape]}}
  return found;
}
} // namespace walks

namespace graphs {
struct M {
  int name;
};
struct WEAVEC_ALIASED Class {
  int name = -1;
  const Class *base = nullptr;
  std::vector<int> faces;
  std::vector<M> own;
  std::vector<const M *> table;
};
struct P {
  std::deque<Class> classes_;
  std::map<int, Class *> by_name_;
  void a() {
    std::set<const Class *> done;
    const auto visit = [&](Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      for (const M &m : c.own)
        c.table.push_back(&m);
    };
    for (Class &c : classes_)
      visit(c);
  }
  void b() {
    std::set<const Class *> done;
    const auto visit = [&](Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      c.base = &base;
    };
    for (Class &c : classes_)
      visit(c);
  }
  void d() {
    std::set<const Class *> done;
    const auto visit = [&](Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      c.table = base.table;
    };
    for (Class &c : classes_)
      visit(c);
  }
  void e() {
    std::set<const Class *> done;
    const auto visit = [&](Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      for (const M &m : c.own) {
        for (const M *&t : c.table)
          if (t->name == m.name)
            t = &m;
      }
    };
    for (Class &c : classes_)
      visit(c);
  }
  void f() {
    std::set<const Class *> done;
    const auto visit = [&](Class &c) -> void {
      if (done.contains(&c))
        return;
      done.insert(&c);
      for (const M &m : c.own)
        c.table.push_back(&m);
    };
    for (Class &c : classes_)
      visit(c);
  }
  void g() {
    std::set<const Class *> done;
    const auto visit = [&](this const auto &self, Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      self(base);
    };
    for (Class &c : classes_)
      visit(c);
  }
};
struct Q {
  std::deque<Class> classes_;
  std::map<int, Class *> by_name_;
  void h() { // itself as an argument
    std::set<const Class *> done;
    const auto visit = [&](const auto &self, Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      self(self, base);
    };
    for (Class &c : classes_)
      visit(visit, c);
  }
};
struct ByArgument {
  std::deque<Class> classes_;
  std::map<int, Class *> by_name_;
  void a() {
    std::set<const Class *> done;
    const auto visit = [&](const auto &self, Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      self(self, base);
      c.base = &base;
    };
    for (Class &c : classes_)
      visit(visit, c);
  }
  void b() {
    std::set<const Class *> done;
    const auto visit = [&](const auto &self, Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      self(self, base);
      c.table = base.table;
    };
    for (Class &c : classes_)
      visit(visit, c);
  }
  void d() {
    std::set<const Class *> done;
    const auto visit = [&](const auto &self, Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      self(self, base);
      for (const M &m : c.own)
        c.table.push_back(&m);
    };
    for (Class &c : classes_)
      visit(visit, c);
  }
  void e() {
    std::set<const Class *> done;
    const auto visit = [&](const auto &self, Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      self(self, base);
      for (const M &m : c.own) {
        const auto it = std::ranges::find(
            c.table, m.name, [](const M *each) { return each->name; });
        if (it != c.table.end())
          *it = &m;
      }
    };
    for (Class &c : classes_)
      visit(visit, c);
  }
  void f() {
    std::set<const Class *> done;
    const auto visit = [&](const auto &self, Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      self(self, base);
      for (const M &m : c.own) {
        const auto it = std::ranges::find(
            c.table, m.name, [](const M *each) { return each->name; });
        if (it == c.table.end())
          return;
      }
    };
    for (Class &c : classes_)
      visit(visit, c);
  }
};
struct ByObject {
  std::deque<Class> classes_;
  std::map<int, Class *> by_name_;
  void a() {
    std::set<const Class *> done;
    const auto visit = [&](this const auto &self, Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      self(base);
      c.base = &base;
    };
    for (Class &c : classes_)
      visit(c);
  }
  void b() {
    std::set<const Class *> done;
    const auto visit = [&](this const auto &self, Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      self(base);
      c.table = base.table;
    };
    for (Class &c : classes_)
      visit(c);
  }
  void d() {
    std::set<const Class *> done;
    const auto visit = [&](this const auto &self, Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      self(base);
      for (const M &m : c.own)
        c.table.push_back(&m);
    };
    for (Class &c : classes_)
      visit(c);
  }
  void e() {
    std::set<const Class *> done;
    const auto visit = [&](this const auto &self, Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      self(base);
      for (const M &m : c.own) {
        const auto it = std::ranges::find(
            c.table, m.name, [](const M *each) { return each->name; });
        if (it != c.table.end())
          *it = &m;
      }
    };
    for (Class &c : classes_)
      visit(c);
  }
  void f() {
    std::set<const Class *> done;
    const auto visit = [&](this const auto &self, Class &c) -> void {
      if (!done.insert(&c).second)
        return;
      Class &base = *by_name_.at(c.faces.front());
      self(base);
      for (const M &m : c.own) {
        const auto it = std::ranges::find(
            c.table, m.name, [](const M *each) { return each->name; });
        if (it == c.table.end())
          return;
      }
    };
    for (Class &c : classes_)
      visit(c);
  }
};
} // namespace graphs
