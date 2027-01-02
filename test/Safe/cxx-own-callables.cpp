// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note -w %s
//
// RFC 0053 amendment 83: a callable that captures 'this' is kept in a member of
// its own object, where nothing copies or moves it: every way to put one
// there, and to call, copy and replace them. (Each is right.)
// expected-no-diagnostics
#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

using Task = std::function<void()>;
#define PINNED(T)                                                              \
  T(const T &) = delete;                                                       \
  T &operator=(const T &) = delete;

namespace stores {
struct Command {
  std::string name;
  std::function<void()> run;
};
class Game {
public:
  PINNED(Game)
  Game() : init_([this] { a1(); }) {
    commands_.push_back({"a", [this] { a1(); }});
    commands_.emplace_back("b", [this] { a1(); });
    commands_.push_back(Command{"b", [this] { a1(); }});
    add("c", [this] { a1(); });
    add2("c", [this] { a1(); });
    list_ = {{"x", [this] { a1(); }}, {"y", [this] { a1(); }}};
    table_.emplace("z", [this] { a1(); });
    table_.insert({"z", [this] { a1(); }});
    table_.insert_or_assign("z", [this] { a1(); });
    table_.try_emplace("z", [this] { a1(); });
    Command c{"d", [this] { a1(); }};
    commands_.push_back(c);
    commands_.push_back(std::move(c));
    auto f = [this] { a1(); };
    table_["f"] = f;
    one_ = f;
    std::function<void()> g = f;
    table_["g"] = g;
    std::map<std::string, std::function<void()>> t;
    t["x"] = f;
    table_ = std::move(t);
  }

private:
  void add(std::string n, std::function<void()> f) {
    commands_.push_back({n, std::move(f)});
  }
  void add2(std::string n, std::function<void()> f) {
    table_[n] = std::move(f);
  }
  void a1() { ++n_; }
  int n_ = 0;
  std::vector<Command> commands_;
  std::vector<std::pair<std::string, std::function<void()>>> list_;
  std::map<std::string, std::function<void()>> table_;
  std::function<void()> one_ = [this] { a1(); };
  std::function<void()> init_;
};
} // namespace stores
namespace moves {
struct C {
  Task run;
  int k;
};
struct A {
  PINNED(A) A() {
    m["a"] = [this] { x.clear(); };
  }
  std::map<std::string, Task> m;
  std::vector<int> x;
  std::vector<Task> v;
  std::vector<C> c;
  Task one;
  void a() { v.push_back(v[0]); }
  void b() { v[1] = v[0]; }
  void d() { one = v[0]; }
  void e() { c.push_back(c[0]); }
  void f() {
    for (auto &t : m)
      v.push_back(t.second);
  }
  void g() { v = {v[1], v[0]}; }
  void h() { std::swap(v[0], v[1]); }
  void i() {
    auto t = std::move(v[0]);
    v.erase(v.begin());
    v.push_back(std::move(t));
  }
  void j() { m["z"] = m["a"]; }
  void k() {
    m["z"] = m.at("a");
    m.emplace("k", one);
    m.insert({"r", one});
  }
  void l() {
    std::vector<Task> t;
    for (auto &x : v)
      t.push_back(x);
    v = std::move(t);
  }
  void n() {
    std::vector<Task> t = v;
    for (auto &x : t)
      x();
  }
  void o() {
    if (auto it = m.find("a"); it != m.end()) {
      Task t = it->second;
      t();
    }
  }
  void p() {
    std::erase_if(c, [](const C &c) { return c.k == 2; });
  }
  void q() {
    v.erase(
        std::remove_if(v.begin(), v.end(), [](const Task &c) { return !c; }),
        v.end());
  }
  void r() { std::swap(one, v[0]); }
};
} // namespace moves
