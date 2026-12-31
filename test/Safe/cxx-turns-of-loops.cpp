// What was taken from an element of one turn of a loop, beside a change of the
// element of another (RFC 0053 amendment 259).
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec.h>

namespace nodes {
struct Node {
  std::string name;
  std::vector<std::string> tags;
  std::vector<Node> kids;
};
void join(Node &a, const Node &b);
void both(Node &a, Node &b);
void grow(Node &a);
void see(std::string_view s, Node &a);
void append(std::vector<std::string_view> &out, Node &n);
void fill(std::vector<const std::string *> &WEAVEC_ESCAPES out,
          Node &WEAVEC_ESCAPES n);
int g1(std::vector<Node> &v) {
  Node *prev = nullptr;
  for (Node &n : v) {
    if (prev != nullptr)
      both(*prev, n);
    prev = &n;
  }
  return 0;
}
int g2(std::vector<Node> &v) {
  const std::string *longest = nullptr;
  for (Node &n : v) {
    grow(n);
    if (!longest || n.name.size() > longest->size())
      longest = &n.name;
  }
  return longest ? static_cast<int>(longest->size()) : 0;
}
int g3(std::vector<Node> &v) {
  std::string_view first;
  for (Node &n : v) {
    if (first.empty())
      first = n.name;
    else
      see(first, n);
  }
  return static_cast<int>(first.size());
}
int g4(std::vector<Node> &v) {
  std::vector<std::string_view> tags;
  for (Node &n : v) {
    n.tags.push_back("x");
    for (std::string &t : n.tags) {
      t += "y";
      tags.push_back(t);
    }
  }
  return static_cast<int>(tags.size());
}
int g5(std::vector<Node> &v) {
  std::vector<std::string_view> tags;
  for (std::size_t i = 0; i < v.size(); ++i) {
    Node &n = v[i];
    grow(n);
    tags.push_back(n.name);
  }
  return static_cast<int>(tags.size());
}
int g6(std::map<std::string, Node> &v) {
  std::vector<std::string_view> names;
  for (auto &[key, n] : v) {
    grow(n);
    names.push_back(n.name);
  }
  return static_cast<int>(names.size());
}
struct Tree {
  std::vector<Node> all;
  int go() {
    std::string_view best;
    for (Node &n : all) {
      grow(n);
      if (n.name.size() > best.size())
        best = n.name;
    }
    return static_cast<int>(best.size());
  }
};
int b1(std::vector<Node> &v) {
  Node *prev = nullptr;
  for (Node &n : v) {
    prev = &n;
    // expected-error@+1 {{'*prev', which 'both' may change, may be 'n' [weavec-safe:call-alias]}}
    both(*prev, n);
  }
  return 0;
}
int b2(std::vector<Node> &v) {
  std::string_view best;
  for (Node &n : v) {
    best = n.name;
    grow(n);
  }
  // expected-error@+1 {{'best' was taken from 'v' before the call to 'grow', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  return static_cast<int>(best.size());
}
int b3(std::vector<Node> &v) {
  std::vector<std::string_view> tags;
  for (Node &n : v) {
    for (std::string &t : n.tags)
      tags.push_back(t);
    n.tags.push_back("x");
  }
  // expected-error@+1 {{'tags' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(tags.size());
}
int b4(std::vector<Node> &v) {
  std::vector<std::string_view> tags;
  for (Node &n : v) {
    for (int i = 0; i < 2; ++i)
      for (std::string &t : n.tags) {
        t += "y";
        tags.push_back(t);
      }
  }
  // expected-error@+1 {{'tags' points into 'v', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(tags.size());
}
int b5(std::vector<Node> &v) {
  std::string_view best;
  for (Node &n : v) {
    grow(v.front());
    best = n.name;
  }
  return static_cast<int>(best.size());
}
int b6(std::vector<Node> &v) {
  std::string_view best;
  for (Node &n : v) {
    if (best.empty())
      best = n.name;
    else
      grow(v.front());
  }
  // expected-error@+1 {{'best' was taken from 'v' before the call to 'grow', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  return static_cast<int>(best.size());
}
int b7(std::vector<Node> &v) {
  std::string_view best;
  Node *last = nullptr;
  for (Node &n : v) {
    if (last)
      grow(*last);
    best = n.name;
    last = &n;
  }
  return static_cast<int>(best.size());
}
int b8(std::vector<Node> &v) {
  std::string_view best;
  Node *last = nullptr;
  for (Node &n : v) {
    best = n.name;
    if (last)
      grow(*last);
    last = &n;
  }
  if (last)
    grow(*last);
  // expected-error@+1 {{'best' was taken from 'v' before the call to 'grow', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  return static_cast<int>(best.size());
}
int b9(std::vector<Node> &v) {
  std::vector<std::string_view> tags;
  for (std::size_t i = 0; i < v.size(); ++i) {
    Node &n = v[i];
    grow(n);
    tags.push_back(n.name);
    if (i == 3)
      i = 0;
  }
  // expected-error@+1 {{'tags' was taken from 'v' before the call to 'grow', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  return static_cast<int>(tags.size());
}
int b10(std::vector<Node> &v) {
  std::vector<std::string_view> tags;
  for (std::size_t i = 0; i < v.size(); ++i) {
    Node &n = v[i / 2];
    grow(n);
    tags.push_back(n.name);
  }
  // expected-error@+1 {{'tags' was taken from 'v' before the call to 'grow', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  return static_cast<int>(tags.size());
}
int b11(std::vector<Node *> &v) {
  std::vector<std::string_view> tags;
  for (Node *n : v) {
    // expected-error@+1 {{'*n' is reached through a pointer kept in memory, and 'grow' may change what it owns [weavec-safe:owner-path]}}
    grow(*n);
    tags.push_back(n->name);
  }
  return static_cast<int>(tags.size());
}
int b12(std::vector<std::reference_wrapper<Node>> &v) {
  std::vector<std::string_view> tags;
  // expected-error@+1 {{the loop over 'v' continues after the call to 'grow', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  for (auto &n : v) {
    grow(n.get());
    tags.push_back(n.get().name);
  }
  // expected-error@+1 {{'tags' was taken from 'v' before the call to 'grow', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  return static_cast<int>(tags.size());
}
int b13(std::vector<Node> &v) {
  std::string_view best;
  for (int k = 0; k < 2; ++k)
    for (Node &n : v) {
      grow(n);
      if (n.name.size() > best.size())
        best = n.name;
    }
  // expected-error@+1 {{'best' was taken from 'v' before the call to 'grow', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  return static_cast<int>(best.size());
}
int b14(std::vector<Node> &v, Node held) {
  std::string_view best;
  for (Node &n : v) {
    if (best.empty())
      best = n.name;
    std::swap(n, held);
    grow(n);
  }
  // expected-error@+1 {{'best' was taken from 'v' before the call to 'swap', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  return static_cast<int>(best.size());
}
void rec(std::vector<Node> &v,
         std::vector<std::string_view> &WEAVEC_ESCAPES out) {
  // expected-error@+1 {{the loop over 'v' continues after the call to 'rec', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  for (Node &n : v) {
    // expected-error@+1 {{'out' would keep a borrow of the parameter 'v', which is lent for the call only [weavec-safe:escape]}}
    out.push_back(n.name);
    // expected-error@+1 {{'out' keeps a borrow of 'v', which 'rec' may have changed [weavec-safe:stale-borrow]}}
    rec(v, out);
    // expected-error@+1 {{'n' was taken from 'v' before the call to 'rec', which may change what 'v' owns [weavec-safe:stale-borrow]}}
    grow(n);
  }
}

} // namespace nodes

namespace objects {
struct W {
  virtual ~W() = default;
  virtual void collect(std::vector<W *> &out) WEAVEC_ESCAPES = 0;
  virtual void clear() = 0;
  virtual int size() const = 0;
  int n = 0;
};
using Kids = std::vector<std::unique_ptr<W>>;
struct C : W {
  Kids kids;
  std::map<std::string, std::unique_ptr<W>> named;
  void clear() override { kids.clear(); }
  int size() const override { return static_cast<int>(kids.size()); }
  void collect(std::vector<W *> &out) WEAVEC_ESCAPES override {
    for (auto &k : kids)
      k->collect(out);
  }
  void named_(std::vector<W *> &out) WEAVEC_ESCAPES {
    for (auto &[name, k] : named)
      k->collect(out);
  }
};
int g1(Kids &kids) {
  std::vector<W *> out;
  for (auto &k : kids)
    k->collect(out);
  int n = 0;
  for (W *w : out)
    n += w->n;
  return n;
}
int g2(Kids &kids) {
  std::vector<W *> out;
  for (auto &k : kids) {
    k->clear();
    out.push_back(k.get());
  }
  int n = 0;
  for (W *w : out)
    n += w->n;
  return n;
}
int g3(Kids &kids) {
  W *best = nullptr;
  for (auto &k : kids) {
    k->clear();
    if (!best || k->n > best->n)
      best = k.get();
  }
  return best ? best->n : 0;
}
int g4(std::vector<std::string> &v) {
  std::vector<const char *> out;
  const std::string *best = nullptr;
  for (std::string &s : v) {
    s += "x";
    if (!best || best->size() < s.size())
      best = &s;
  }
  return best ? static_cast<int>(best->size()) : 0;
}
int g5(std::vector<std::vector<std::string>> &v) {
  std::string_view best;
  for (auto &row : v)
    for (std::string &s : row) {
      s += "x";
      if (best.size() < s.size())
        best = s;
    }
  return static_cast<int>(best.size());
}
int g6(std::map<std::string, std::string> &v) {
  std::string_view best;
  for (auto &[k, s] : v) {
    s += k;
    if (best.size() < s.size())
      best = s;
  }
  return static_cast<int>(best.size());
}
int b1(Kids &kids) {
  std::vector<W *> out;
  for (auto &k : kids) {
    k->collect(out);
    k->clear();
  }
  int n = 0;
  // expected-error@+2 {{'out' points into 'kids', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{the loop over 'out' continues after 'clear' may have changed 'kids' [weavec-safe:stale-borrow]}}
  for (W *w : out)
    n += w->n;
  return n;
}
int b2(Kids &kids) {
  std::vector<W *> out;
  for (int i = 0; i < 2; ++i)
    for (auto &k : kids)
      // expected-error@+1 {{'collect' may change 'kids' through 'out', which is passed with 'k' [weavec-safe:call-alias]}}
      k->collect(out);
  int n = 0;
  // expected-error@+2 {{'out' points into 'kids', which 'collect' may have changed [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{the loop over 'out' continues after 'collect' may have changed 'kids' [weavec-safe:stale-borrow]}}
  for (W *w : out)
    n += w->n;
  return n;
}
int b3(Kids &kids) {
  std::vector<W *> out;
  for (auto &k : kids) {
    k->collect(out);
    kids[0]->clear();
  }
  int n = 0;
  // expected-error@+2 {{'out' points into 'kids', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{the loop over 'out' continues after 'clear' may have changed 'kids' [weavec-safe:stale-borrow]}}
  for (W *w : out)
    n += w->n;
  return n;
}
int b4(std::vector<std::string> &v) {
  std::string_view best;
  for (std::string &s : v) {
    if (best.size() < s.size())
      best = s;
    s += "x";
  }
  // expected-error@+1 {{'best' points into 'v', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(best.size());
}
int b5(std::vector<std::string> &v) {
  std::string_view best;
  for (std::string &s : v) {
    best = s;
  }
  for (std::string &s : v)
    s += "y";
  // expected-error@+1 {{'best' points into 'v', which 'operator+=' may have changed [weavec-safe:stale-borrow]}}
  return static_cast<int>(best.size());
}
int b6(std::vector<std::shared_ptr<W>> &v) {
  std::vector<W *> out;
  for (auto &k : v)
    // expected-error@+2 {{'collect' may change 'v' through 'out', which is passed with 'k' [weavec-safe:call-alias]}}
    // expected-error@+1 {{'k' is reached through a 'std::shared_ptr', and 'collect' may change what it owns [weavec-safe:owner-path]}}
    k->collect(out);
  int n = 0;
  // expected-error@+2 {{'out' points into 'v', which 'collect' may have changed [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{the loop over 'out' continues after 'collect' may have changed 'v' [weavec-safe:stale-borrow]}}
  for (W *w : out)
    n += w->n;
  return n;
}
int b8(std::vector<std::string> &v) {
  std::string held;
  std::string_view best;
  for (std::string &s : v) {
    best = s;
    std::swap(s, held);
    s += "q";
    held += "x";
  }
  // expected-error@+1 {{'best' was taken from 'v' before the call to 'swap', which may change what 'v' owns [weavec-safe:stale-borrow]}}
  return static_cast<int>(best.size());
}
int b9(std::vector<std::string *> &v) {
  std::string_view best;
  for (std::string *s : v) {
    // expected-error@+1 {{'*s' is reached through a pointer kept in memory, and 'operator+=' may change what it owns [weavec-safe:owner-path]}}
    *s += "x";
    best = *s;
  }
  return static_cast<int>(best.size());
}

} // namespace objects

namespace collected {
struct W {
  virtual ~W() = default;
  virtual void collect(std::vector<W *> &out) WEAVEC_ESCAPES = 0;
  int n = 0;
};
struct P {
  int n = 0;
  std::vector<int> v;
  void collect(std::vector<P *> &out) WEAVEC_ESCAPES;
};
struct Q {
  int n = 0;
  std::vector<int> v;
  void collect(std::vector<int *> &out) WEAVEC_ESCAPES;
};
int g1(std::vector<std::unique_ptr<W>> &kids) {
  std::vector<W *> out;
  for (auto &k : kids)
    k->collect(out);
  return (int)out.size();
}
int g2(std::vector<P> &kids) {
  std::vector<P *> out;
  for (auto &k : kids)
    k.collect(out);
  return (int)out.size();
}
int g3(std::vector<Q> &kids) {
  std::vector<int *> out;
  for (auto &k : kids)
    k.collect(out);
  return (int)out.size();
}
int g4(std::vector<std::unique_ptr<P>> &kids) {
  std::vector<P *> out;
  for (auto &k : kids)
    k->collect(out);
  return (int)out.size();
}
struct K {
  std::vector<std::unique_ptr<W>> kids;
  int go() {
    std::vector<W *> out;
    for (auto &k : kids)
      k->collect(out);
    return (int)out.size();
  }
};
int g5(K &c) {
  std::vector<W *> out;
  for (auto &k : c.kids)
    k->collect(out);
  return (int)out.size();
}

} // namespace collected
