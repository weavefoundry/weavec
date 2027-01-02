// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -w %s
// expected-no-diagnostics
//
// RFC 0053 amendment 85: a local callable, or a local that holds some, may be
// given a lambda that captured by reference after it is made: the function sees
// what it holds. A recursive lambda, a table of commands, a list of jobs.
#include <algorithm>
#include <array>
#include <condition_variable>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <queue>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace assigned {
int ok1(int v) {
  std::function<int()> f;
  f = [&v] { return v; };
  return f();
}
int ok2(int v) {
  std::function<int()> f = [] { return 0; };
  if (v > 2)
    f = [&v] { return v; };
  return f();
}
int ok3(int v) {
  std::function<int()> f;
  if (v > 2)
    f = [&v] { return v; };
  else
    f = [v] { return v + 1; };
  return f();
}
int ok4(std::vector<int> &v) {
  std::function<void(int)> sink;
  sink = [&](int x) { v.push_back(x); };
  for (int i = 0; i < 3; ++i)
    sink(i);
  return static_cast<int>(v.size());
}
} // namespace assigned

namespace bodies {
struct Node {
  std::string name;
  int value = 0;
  std::vector<std::unique_ptr<Node>> kids;
};
int ok7(Node &root) {
  std::function<void(Node &, const std::string &)> w =
      [&](Node &n, const std::string &s) {
        n.value += static_cast<int>(s.size() + n.name.size());
        for (auto &k : n.kids)
          w(*k, k->name);
      };
  w(root, root.name);
  return 0;
}
int ok8(const std::vector<int> &v) {
  int best = 0;
  std::vector<int> cur;
  std::function<void(std::size_t)> go = [&](std::size_t i) {
    if (i == v.size()) {
      int s = 0;
      for (int x : cur)
        s += x;
      best = std::max(best, s);
      return;
    }
    go(i + 1);
    cur.push_back(v[i]);
    go(i + 1);
    cur.pop_back();
  };
  go(0);
  return best;
}
} // namespace bodies

namespace containers {
using F = std::function<void()>;
int ok1() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.push_back([&] { v.push_back(1); });
  fs.emplace_back([&] { v.pop_back(); });
  for (auto &f : fs)
    f();
  return v[0];
}
int ok2(std::vector<int> &v) {
  std::map<std::string, F> t;
  t["a"] = [&] { v.push_back(1); };
  t.emplace("b", [&] { v.pop_back(); });
  t["a"]();
  if (auto it = t.find("b"); it != t.end())
    it->second();
  return v[0];
}
void runAll(const std::vector<F> &fs) {
  for (const auto &f : fs)
    f();
}
struct Job {
  std::string name;
  F run;
};
int ok30(bool b) {
  std::vector<int> v{1}, w{2}, x{3};
  F f;
  if (b)
    f = [&] { v.push_back(1); };
  else
    f = [&] { w.push_back(1); };
  int &r = x[0];
  f();
  return r;
}
} // namespace containers

namespace declared_first {
struct Node {
  int value = 0;
  std::vector<std::unique_ptr<Node>> kids;
};
int ok1(int n) {
  std::function<int(int)> fact;
  fact = [&](int k) { return k <= 1 ? 1 : k * fact(k - 1); };
  return fact(n);
}
int ok2(const Node &root) {
  int sum = 0;
  std::function<void(const Node &)> walk;
  walk = [&](const Node &n) {
    sum += n.value;
    for (const auto &k : n.kids)
      walk(*k);
  };
  walk(root);
  return sum;
}
int ok3(const Node &root) {
  int sum = 0;
  std::function<void(const Node &)> walk;
  walk = [&sum, &walk](const Node &n) {
    sum += n.value;
    for (const auto &k : n.kids)
      walk(*k);
  };
  walk(root);
  return sum;
}
bool ok4(int n) {
  std::function<bool(int)> even, odd;
  even = [&](int k) { return k == 0 || odd(k - 1); };
  odd = [&](int k) { return k != 0 && even(k - 1); };
  return even(n);
}
std::vector<int> ok5(const Node &root) {
  std::vector<int> out;
  std::function<void(const Node &)> walk;
  walk = [&](const Node &n) {
    out.push_back(n.value);
    for (const auto &k : n.kids)
      walk(*k);
  };
  walk(root);
  return out;
}
} // namespace declared_first

namespace generic {
struct Node {
  std::string name;
  int value = 0;
  std::vector<std::unique_ptr<Node>> kids;
};
int ok1(int n) {
  std::map<int, int> memo;
  auto f = [&](auto &self, int at) -> int {
    if (at < 2)
      return at;
    memo[at] = 1;
    return self(self, at - 1) + self(self, at - 2);
  };
  return f(f, n);
}
int ok2(int n) {
  std::map<int, int> memo;
  auto f = [&](auto &&self, int at) -> int {
    if (at < 2)
      return at;
    memo[at] = 1;
    return self(self, at - 1) + self(self, at - 2);
  };
  return f(f, n);
}
int ok3(int n) {
  std::map<int, int> memo;
  auto f = [&](const auto &self, int at) -> int {
    if (at < 2)
      return at;
    memo[at] = 1;
    return self(self, at - 1) + self(self, at - 2);
  };
  return f(f, n);
}
int ok4(int n) {
  std::map<int, int> memo;
  auto f = [&](auto self, int at) -> int {
    if (at < 2)
      return at;
    memo[at] = 1;
    return self(self, at - 1) + self(self, at - 2);
  };
  return f(f, n);
}
int ok5(int n) {
  auto f = [](auto &self, int at) -> int {
    return at < 2 ? at : self(self, at - 1);
  };
  return f(f, n);
}
int ok6(const Node &root) {
  int sum = 0;
  auto walk = [&](auto &self, const Node &n) -> void {
    sum += n.value;
    for (const auto &k : n.kids)
      self(self, *k);
  };
  walk(walk, root);
  return sum;
}
void ok7(Node &root) {
  auto walk = [&](auto &self, Node &n, const std::string &prefix) -> void {
    n.value = static_cast<int>(prefix.size());
    for (auto &k : n.kids)
      self(self, *k, prefix + n.name);
  };
  walk(walk, root, root.name);
}
void ok8(Node &root) {
  auto set = [](Node &n, const std::string &name) {
    n.value = static_cast<int>(name.size());
  };
  set(root, root.name);
}
void ok9(Node &root) {
  int total = 0;
  auto set = [&total](Node &n, std::string_view name) {
    n.value++;
    total += static_cast<int>(name.size());
  };
  set(root, root.name);
  for (auto &k : root.kids)
    set(*k, k->name);
}
void ok10(Node &root) {
  std::vector<std::string> seen;
  std::function<void(Node &, const std::string &)> walk =
      [&](Node &n, const std::string &path) {
        seen.push_back(path);
        for (auto &k : n.kids) {
          const std::string p = path + "/" + k->name;
          walk(*k, p);
        }
      };
  walk(root, root.name);
}
struct Json {
  std::map<std::string, Json> members;
  std::string text;
};
void ok15(const Json &j, std::string &out) {
  std::function<void(const Json &, int)> print = [&](const Json &v, int depth) {
    out += std::string(static_cast<std::size_t>(depth), ' ') + v.text;
    for (const auto &[key, value] : v.members) {
      out += key;
      print(value, depth + 1);
    }
  };
  print(j, 0);
}
class Tree {
public:
  int sum() const {
    std::function<int(const Node &)> f = [&](const Node &n) {
      int s = n.value * scale_;
      for (const auto &k : n.kids)
        s += f(*k);
      return s;
    };
    return f(root_);
  }
  void bump() {
    std::function<void(Node &)> f = [&](Node &n) {
      ++count_;
      n.value += scale_;
      for (auto &k : n.kids)
        f(*k);
    };
    f(root_);
  }
  void bump2() {
    auto f = [this](auto &self, Node &n) -> void {
      ++count_;
      for (auto &k : n.kids)
        self(self, *k);
    };
    f(f, root_);
  }

private:
  Node root_;
  int scale_ = 1;
  int count_ = 0;
};
} // namespace generic

namespace jobs {
using F = std::function<void()>;
struct Job {
  std::string name;
  F run;
  int prio = 0;
};
struct Holder {
  Job job;
  std::vector<Job> all;
};
int ok1() {
  int n = 0;
  Job j{"a", [&] { ++n; }};
  j.run();
  return n;
}
int ok2() {
  int n = 0;
  std::vector<Job> jobs{{"a", [&] { ++n; }}, {"b", [&] { --n; }}};
  jobs.push_back({"c", [&] { n *= 2; }});
  for (const Job &j : jobs)
    j.run();
  return n;
}
int ok3() {
  int n = 0;
  const std::map<std::string, Job> t{{"a", {"a", [&] { ++n; }}}};
  if (auto it = t.find("a"); it != t.end())
    it->second.run();
  return n;
}
int ok4() {
  int n = 0;
  Job j;
  j.name = "a";
  j.run = [&] { ++n; };
  j.run();
  return n;
}
int ok5() {
  int n = 0;
  const std::map<std::string, F> t{{"a", [&] { ++n; }}, {"b", [&] { --n; }}};
  t.at("a")();
  return n;
}
int ok6() {
  int n = 0;
  F fs[] = {[&] { ++n; }, [&] { --n; }};
  for (auto &f : fs)
    f();
  return n;
}
int ok7() {
  std::vector<int> v{1};
  std::vector<Job> jobs;
  jobs.push_back({"c", [&] { v.push_back(2); }});
  jobs.back().run();
  int &r = v[0];
  r = 2;
  return r;
}
void take(Job j);
} // namespace jobs

namespace kept {
using F = std::function<void()>;
struct I {
  std::vector<F> t;
  F one;
};
template <class T> void addTo(std::vector<T> &to, T x) {
  to.push_back(std::move(x));
}
int ok33() {
  int hits = 0;
  std::map<std::string, F> t;
  t["up"] = [&] { ++hits; };
  t["down"] = [&] { --hits; };
  for (const std::string &k : {std::string("up"), std::string("down")})
    if (const auto it = t.find(k); it != t.end())
      it->second();
  return hits;
}
int ok34(const std::vector<std::string> &cmds) {
  std::vector<int> stack;
  std::map<std::string, std::function<void(int)>> ops;
  ops["push"] = [&stack](int n) { stack.push_back(n); };
  ops["pop"] = [&stack](int) { stack.pop_back(); };
  for (const auto &c : cmds)
    ops.at(c)(static_cast<int>(c.size()));
  return static_cast<int>(stack.size());
}
int ok35() {
  std::vector<F> todo;
  int n = 0;
  todo.push_back([&n] { ++n; });
  while (!todo.empty()) {
    F t = std::move(todo.back());
    todo.pop_back();
    t();
  }
  return n;
}
} // namespace kept

namespace lent {
using F = std::function<void()>;
int ok91(const std::vector<F> &fs) {
  const F &g = fs[0];
  fs[1]();
  g();
  return 0;
}
int ok92(const std::vector<F> &fs) {
  const F &g = fs[0];
  g();
  g();
  return 0;
}
int ok93(const std::vector<F> &fs) {
  for (std::size_t i = 0; i < fs.size(); ++i)
    fs[i]();
  return 0;
}
int ok94(const std::vector<F> &fs) {
  auto it = fs.begin();
  (*it)();
  ++it;
  return 0;
}
int ok95(std::vector<F> &fs) {
  for (auto &f : fs)
    f();
  return 0;
}
int ok96(const std::map<int, F> &fs) {
  for (auto &[k, f] : fs)
    f();
  return 0;
}
int ok97(std::vector<F> fs) {
  for (auto &f : fs)
    f();
  return 0;
}
class C {
  std::vector<F> fs;
  void ok98() {
    for (auto &f : fs)
      f();
  }
  void ok99() const {
    for (auto &f : fs)
      f();
  }
};
void runAll(const std::vector<F> &fs);
struct J {
  F run;
};
void runJ(const std::vector<J> &fs);
void runP(const F &a, const F &b);
int ok20() {
  std::vector<int> v{1};
  F a = [&] { v.push_back(1); };
  F b = [&v] { v.pop_back(); };
  runP(a, b);
  return 0;
}
int ok21() {
  std::vector<int> v{1};
  std::vector<F> fs;
  fs.push_back([&] { v.push_back(1); });
  fs.push_back([&v] { v.clear(); });
  fs.push_back([&v] { v[0] = 1; });
  runAll(fs);
  return 0;
}
int ok22() {
  std::vector<int> v{1};
  int n = 0;
  auto a = [&] { v.push_back(1); };
  auto b = [&v, &n] { n += v[0]; };
  runP(a, b);
  return n;
}
} // namespace lent

namespace recursion {
struct Node {
  int value = 0;
  std::vector<std::unique_ptr<Node>> kids;
  std::vector<int> seen;
};
int ok1(const Node &root) {
  int sum = 0;
  std::function<void(const Node &)> walk = [&](const Node &n) {
    sum += n.value;
    for (const auto &k : n.kids)
      walk(*k);
  };
  walk(root);
  return sum;
}
void ok2(Node &root) {
  std::function<void(Node &)> walk = [&walk](Node &n) {
    n.value++;
    for (auto &k : n.kids)
      walk(*k);
  };
  walk(root);
}
int ok3(int n) {
  std::function<int(int)> fact = [&fact](int k) {
    return k <= 1 ? 1 : k * fact(k - 1);
  };
  return fact(n);
}
std::vector<int> ok4(const Node &root) {
  std::vector<int> out;
  std::function<void(const Node &)> walk = [&](const Node &n) {
    out.push_back(n.value);
    for (const auto &k : n.kids)
      walk(*k);
  };
  walk(root);
  return out;
}
int ok5(const std::map<int, std::vector<int>> &g) {
  std::map<int, int> memo;
  std::function<int(int)> depth = [&](int at) -> int {
    if (auto it = memo.find(at); it != memo.end())
      return it->second;
    int best = 0;
    if (auto it = g.find(at); it != g.end())
      for (int next : it->second)
        best = std::max(best, 1 + depth(next));
    return memo[at] = best;
  };
  return depth(0);
}
int ok6(const std::map<int, std::vector<int>> &g) {
  std::map<int, int> memo;
  auto depth = [&](auto &self, int at) -> int {
    if (auto it = memo.find(at); it != memo.end())
      return it->second;
    int best = 0;
    if (auto it = g.find(at); it != g.end())
      for (int next : it->second)
        best = std::max(best, 1 + self(self, next));
    return memo[at] = best;
  };
  return depth(depth, 0);
}
void ok7(std::vector<std::string> &out) {
  std::string cur;
  std::function<void(int)> go = [&](int n) {
    if (n == 0) {
      out.push_back(cur);
      return;
    }
    for (char c : {'a', 'b'}) {
      cur.push_back(c);
      go(n - 1);
      cur.pop_back();
    }
  };
  go(3);
}
} // namespace recursion

namespace unknown {
struct Node {
  std::string name;
  int value = 0;
  std::vector<std::unique_ptr<Node>> kids;
};
void ok2(const std::function<void(const Node &, const std::string &)> &w,
         const Node &root) {
  w(root, root.name);
}
void ok3(const std::function<void(Node &, int)> &w, Node &root) {
  w(root, root.value);
}
void ok4(const std::function<void(Node &, std::string)> &w, Node &root) {
  w(root, root.name);
}
void ok5(const std::function<bool(const std::string &, const std::string &)> &w,
         Node &a, Node &b) {
  if (w(a.name, b.name))
    a.value = 1;
}
void ok6(const std::function<bool(const std::string &, const std::string &)> &w,
         Node &a) {
  if (w(a.name, a.name))
    a.value = 1;
}
void ok8(const std::function<void(int &, int &)> &w, std::vector<int> &v) {
  w(v[1], v[0]);
}
void ok9(const std::function<void(const std::vector<int> &, int &)> &w,
         std::vector<int> &v) {
  w(v, v[0]);
}
} // namespace unknown
