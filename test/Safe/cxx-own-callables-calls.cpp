// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note -w -ferror-limit=0 %s
//
// RFC 0053 amendment 83: a call of a callable that may have captured the object
// it is kept in changes the object, and a copy of one does not outlive it.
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

namespace calls {
struct Command {
  std::string name;
  Task run;
  void go() const { run(); }
  void hid() const;
};
void callIt(const Command &c);
void callAll(const std::vector<Command> &c);
void runNow(const Command &c) { c.run(); }
int size(const Command &c) { return (int)c.name.size(); }
class A {
public:
  PINNED(A) A() {
    cmds["a"] = [this] { items.clear(); };
    list.push_back({"b", [this] { items.clear(); }});
    one = [this] { items.push_back(1); };
  }
  int no1() {
    int &r = items[0];
    cmds["a"]();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'this->cmds["a"]', which may change what 'this->cmds["a"]' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no2() {
    int &r = items[0];
    for (auto &[k, f] : cmds)
      f();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'f', which may change what 'f' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no3() {
    int &r = items[0];
    for (auto &c : list)
      c.run();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'c.run', which may change what 'c.run' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no4() {
    int &r = items[0];
    for (auto &c : list)
      c.go();
    return r; // expected-error {{'r' was taken from 'this object' before the call to 'go', which may call 'c', which may change what 'c' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no5() {
    int &r = items[0];
    list[0].hid();
    return r; // expected-error {{'r' was taken from 'this object' before the call to 'hid', which may call 'this->list[0]', which may change what 'this->list[0]' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no6() {
    int &r = items[0];
    callIt(list[0]); // expected-error {{'this->list[0]' holds a callable that uses 'this object', and 'callIt' may keep a copy of it [weavec-safe:escape]}}
    return r; // expected-error {{'r' was taken from 'this object' before the call to 'callIt', which may call 'this->list[0]', which may change what 'this->list[0]' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no7() {
    int &r = items[0];
    callAll(list); // expected-error {{'this->list' holds a callable that uses 'this object', and 'callAll' may keep a copy of it [weavec-safe:escape]}}
    return r; // expected-error {{'r' was taken from 'this object' before the call to 'callAll', which may call 'this->list', which may change what 'this->list' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no8() {
    int &r = items[0];
    auto f = one;
    f();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'f', which may change what 'f' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no9() {
    int &r = items[0];
    auto &f = one;
    f();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'f', which may change what 'f' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no10() {
    int &r = items[0];
    const Command c = list[0];
    c.run();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'c.run', which may change what 'c.run' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no11() {
    int &r = items[0];
    std::ranges::for_each(list, [](const Command &c) { c.run(); });
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'this->list', which may change what 'this->list' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no12() {
    int &r = items[0];
    std::for_each(list.begin(), list.end(), [](auto &c) { c.go(); });
    return r; // expected-error {{'r' was taken from 'this object' before the call to 'for_each', which may call 'this->list.begin()', which may change what 'this->list.begin()' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no13() {
    int &r = items[0];
    std::for_each(list.begin(), list.end(), runNow);
    return r; // expected-error {{'r' was taken from 'this object' before the call to 'for_each', which may call 'this->list.begin()', which may change what 'this->list.begin()' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no14() {
    int &r = items[0];
    look();
    return r; // expected-error {{'r' was taken from 'this object' before the call to 'look', which may call 'this', which may change what 'this' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  void look() const { cmds.at("a")(); }
  int no15() {
    int &r = items[0];
    auto g = [this] { one(); };
    g();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'g', which changes 'this object' [weavec-safe:stale-borrow]}}
  }
  int no16() {
    int &r = items[0];
    auto g = [this] { look(); };
    g();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'g', which changes 'this object' [weavec-safe:stale-borrow]}}
  }
  int no17() {
    int &r = items[0];
    auto g = [this] { runNow(list[0]); };
    g();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'g', which changes 'this object' [weavec-safe:stale-borrow]}}
  }
  int no18() {
    int &r = items[0];
    auto g = [f = one] { f(); };
    g();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'g', which changes 'this object' [weavec-safe:stale-borrow]}}
  }
  int no19() {
    int &r = items[0];
    auto it = std::find_if(list.begin(), list.end(),
                           [](const Command &c) { return c.name == "b"; });
    it->run();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'it->run', which may change what 'it->run' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no20() {
    int &r = items[0];
    auto it = cmds.find("a");
    it->second();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'it->second', which may change what 'it->second' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no21() {
    int &r = items[0];
    if (Command *c = findCmd("b"))
      c->run();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'c->run', which may change what 'c->run' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  Command *findCmd(const std::string &n) {
    for (auto &c : list)
      if (c.name == n)
        return &c;
    return nullptr;
  }
  int no22() {
    int &r = items[0];
    std::invoke(one);
    return r; // expected-error {{'r' was taken from 'this object' before the call to 'invoke', which may call 'this->one', which may change what 'this->one' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no23() {
    for (int i : items) { // expected-error {{the loop over 'this->items' continues after the call of 'this->one', which may change what 'this->one' holds, 'this object' [weavec-safe:stale-borrow]}}
      one();
      if (i)
        return i;
    }
    return 0;
  }
  Task no24() { return one; } // expected-error {{what is returned is a copy of a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  Task no25() const { return cmds.at("a"); } // expected-error {{what is returned is a copy of a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  Command no26() { return list[0]; } // expected-error {{what is returned is a copy of a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  std::vector<Command> no27() { return list; } // expected-error {{what is returned is a copy of a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  std::vector<Command> no28() { return std::move(list); } // expected-error {{what is returned is a copy of a callable that may use 'this object', in which it is kept [weavec-safe:escape]}} expected-error {{'list' is left moved when the function returns [weavec-safe:owner-moved]}}
  std::vector<Command> no29() {
    auto c = list;
    return c; // expected-error {{what is returned is a copy of a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  }
  Task no30() {
    return [f = one] { f(); }; // expected-error {{what is returned is a copy of a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  }
  std::optional<Command> no31() { return list[0]; } // expected-error {{what is returned is a copy of a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  std::unique_ptr<Command> no32() { return std::make_unique<Command>(list[0]); } // expected-error {{what is returned is a copy of a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  void no33(std::vector<Command> &o) { o = list; } // expected-error {{'o' would keep a copy of a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  void no34(std::vector<Command> &o) { o.push_back(list[0]); } // expected-error {{'o' would keep a copy of a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  void no35(Task &o) { o = one; } // expected-error {{'this->one' is kept by 'o' and holds a borrow of 'this object' [weavec-safe:escape]}}
  void no36(A &o) { o.one = one; } // expected-error {{'this->one' is kept by 'o.one' and holds a borrow of 'this object' [weavec-safe:escape]}}
  void no37(A &o) { std::swap(o.one, one); } // expected-error {{'o.one' may be given a callable that may use 'this object', in which it is kept [weavec-safe:escape]}} expected-error {{'this' is kept by 'o.one', and 'no37' only borrows it [weavec-safe:escape]}} expected-error {{the address of 'o' is kept by 'this->one', and 'no37' only borrows it [weavec-safe:escape]}}
  void no38(A &o) { std::swap(o.list, list); } // expected-error {{'o.list' may be given a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  void no39(A &o) { list.swap(o.list); } // expected-error {{'this->list' would keep a copy of a callable that may use 'o', in which it is kept [weavec-safe:escape]}} expected-error {{'o.list' may be given a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  void no40(A &o) { one = o.one; } // expected-error {{'o.one' is kept by 'this->one' and holds a borrow of 'o' [weavec-safe:escape]}}
  void no41(A &o) { list.push_back(o.list[0]); } // expected-error {{'this->list' would keep a copy of a callable that may use 'o', in which it is kept [weavec-safe:escape]}}
  void no42(A &o) { list.insert(list.end(), o.list.begin(), o.list.end()); } // expected-error {{'this->list' would keep a copy of a callable that may use 'o', in which it is kept [weavec-safe:escape]}} expected-error {{'o.list.begin()' may be given a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  void no43(A &o) { cmds.merge(o.cmds); } // expected-error {{'o.cmds' is kept by 'this->cmds' and holds a borrow of 'o' [weavec-safe:escape]}} expected-error {{'o.cmds' may be given a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  void no44(A &o) { std::ranges::copy(o.list, std::back_inserter(list)); } // expected-error {{'std::back_inserter(this->list)' may be given a callable that may use 'o', in which it is kept [weavec-safe:escape]}}
  void no45(A &o) { std::copy(o.list.begin(), o.list.end(), list.begin()); } // expected-error {{'o.list.begin()' may be given a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  void no46(A &o) { one = std::exchange(o.one, nullptr); } // expected-error {{'std::exchange(o.one, nullptr)' is kept by 'this->one' and holds a borrow of 'o' [weavec-safe:escape]}}
  Task no47() { return std::exchange(one, nullptr); } // expected-error {{what is returned is a copy of a callable that may use 'this object', in which it is kept [weavec-safe:escape]}}
  std::vector<Command> no48() { return std::exchange(list, {}); }
  int no49() { return size(items, one); } // expected-error {{'this->one' may change 'this object', which is passed with it [weavec-safe:call-alias]}}
  int size(std::vector<int> &v, const Task &t) {
    int &r = v[0];
    t();
    return r;
  }
  int no50() { return both(items[0], list[0]); } // expected-error {{'this->list[0]' may change 'this object', which is passed with it [weavec-safe:call-alias]}}
  int both(int &r, const Command &c) {
    c.run();
    return r;
  }
  int no51() { return bothg(items[0], *this); } // expected-error {{'this->items[0]' points into 'this object', which 'bothg' may change through '*this' [weavec-safe:call-alias]}}
  friend int bothg(int &r, const A &a);
  int no52() {
    int &r = items[0];
    auto g = std::bind(one);
    g();
    return r; // expected-error {{'r' was taken from 'this object' before the call to 'bind', which may call 'this->one', which may change what 'this->one' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no53() {
    int &r = items[0];
    std::vector<Task> v{one}; // expected-error {{'this->one' is kept by an element of an array and holds a borrow of 'this object' [weavec-safe:escape]}}
    v[0]();
    return r; // expected-error {{'r' was taken from 'this object' before the call to 'vector', which may call '{this->one}', which may change what '{this->one}' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no54() {
    int &r = items[0];
    auto p = std::ref(one);
    p();
    return r; // expected-error {{'r' was taken from 'this object' before the call to 'ref', which may call 'this->one', which may change what 'this->one' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no55() {
    int &r = items[0];
    const auto &t = cmds;
    t.at("a")();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 't.at("a")', which may change what 't.at("a")' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no56() {
    int &r = items[0];
    auto [n, f] = list[0];
    f();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'f', which may change what 'f' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no57() {
    int &r = items[0];
    Task *f = &one;
    (*f)();
    return r; // expected-error {{'r' was taken from 'this object' before the call of '*f', which may change what '*f' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no58() {
    int &r = items[0];
    auto &[n, f] = list[0];
    f();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'f', which may change what 'f' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no59() {
    int &r = items[0];
    Task f;
    f = one; // expected-error {{'this->one' is kept by 'f' and holds a borrow of 'this object' [weavec-safe:escape]}}
    f();
    return r; // expected-error {{'r' was taken from 'this object' before the call to 'operator=', which may call 'this->one', which may change what 'this->one' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no60() {
    int &r = items[0];
    Command c;
    c = list[0];
    c.run();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'c.run', which may change what 'c.run' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no61() {
    int &r = items[0];
    std::vector<Command> c(list.begin(), list.end());
    c[0].run();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'c[0].run', which may change what 'c[0].run' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no62() {
    int &r = items[0];
    auto v = list;
    for (auto &c : v)
      c.run();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'c.run', which may change what 'c.run' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  std::vector<int> items;
  std::vector<Command> list;
  std::map<std::string, Task> cmds;
  Task one;
};
int bothg(int &r, const A &a) {
  a.look();
  return r;
}
int no100() {
  A a;
  int &r = a.items[0];
  a.one();
  return r; // expected-error {{'r' was taken from 'a' before the call of 'a.one', which may change what 'a.one' holds, 'a' [weavec-safe:stale-borrow]}}
}
int no101() {
  A a;
  int &r = a.items[0];
  a.look();
  return r; // expected-error {{'r' points into 'a', which 'look' may have changed [weavec-safe:stale-borrow]}}
}
int no102(A &a) {
  int &r = a.items[0];
  a.look();
  return r; // expected-error {{'r' points into 'a', which 'look' may have changed [weavec-safe:stale-borrow]}}
}
int no103(const A &a) {
  const int &r = a.items[0];
  a.look();
  return r; // expected-error {{'r' points into 'a', which 'look' may have changed [weavec-safe:stale-borrow]}}
}
int no104(const A &a) {
  const int &r = a.items[0];
  a.one();
  return r; // expected-error {{'r' was taken from 'a' before the call of 'a.one', which may change what 'a.one' holds, 'a' [weavec-safe:stale-borrow]}}
}
Task no105() {
  A a;
  return a.one; // expected-error {{what is returned is a copy of a callable that may use 'a', in which it is kept [weavec-safe:escape]}}
}
Task no106() {
  A a;
  Task f = a.one;
  return f; // expected-error {{what is returned is a copy of a callable that may use 'a', in which it is kept [weavec-safe:escape]}}
}
Command no107() {
  A a;
  return a.list[0]; // expected-error {{what is returned is a copy of a callable that may use 'a', in which it is kept [weavec-safe:escape]}}
}
std::vector<Command> no108() {
  A a;
  return a.list; // expected-error {{what is returned is a copy of a callable that may use 'a', in which it is kept [weavec-safe:escape]}}
}
void no109(std::vector<Command> &o) {
  A a;
  o = a.list; // expected-error {{'o' would keep a copy of a callable that may use 'a', in which it is kept [weavec-safe:escape]}}
}
void no110(std::vector<Command> &o, const A &a) { o = a.list; } // expected-error {{'o' would keep a copy of a callable that may use 'a', in which it is kept [weavec-safe:escape]}}
Task no111(const A &a) { return a.one; } // expected-error {{what is returned is a copy of a callable that may use 'a', in which it is kept [weavec-safe:escape]}}
struct Holder {
  A a;
  std::vector<Task> t;
  std::vector<Command> c;
  void no113() { t.push_back(a.one); } // expected-error {{'this->a.one' is kept by 'this->t' and holds a borrow of 'a' [weavec-safe:escape]}}
  void no114() { c.push_back(a.list[0]); } // expected-error {{a callable that captures 'this' is stored in 'this->c' [weavec-safe:escape]}}
  int no115() {
    int &r = a.items[0];
    a.look();
    return r; // expected-error {{'r' points into 'a', which 'look' may have changed [weavec-safe:stale-borrow]}}
  }
  int no116() const {
    const int &r = a.items[0];
    a.look();
    return r; // expected-error {{'r' points into 'a', which 'look' may have changed [weavec-safe:stale-borrow]}}
  }
  int no117() const {
    const int &r = a.items[0];
    peek();
    return r; // expected-error {{'r' was taken from 'this object' before the call to 'peek', which may call 'this', which may change what 'this' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  void peek() const { a.look(); }
};
int no118(const Holder &h) {
  const int &r = h.a.items[0];
  h.peek();
  return r; // expected-error {{'r' points into 'h.a', which 'peek' may have changed [weavec-safe:stale-borrow]}}
}
struct Ref {
  A &a;
  int no119() {
    int &r = a.items[0];
    a.one();
    return r; // expected-error {{'r' was taken from 'a' before the call of 'this->a.one', which may change what 'this->a.one' holds, 'a' [weavec-safe:stale-borrow]}}
  }
  void go() const { a.look(); }
  int no120() {
    int &r = a.items[0];
    go();
    return r;
  }
};
int no121(A &a) {
  int &r = a.items[0];
  Ref f{a};
  f.go();
  return r; // expected-error {{'r' points into 'a', which the call to 'go' may reach through its object [weavec-safe:stale-borrow]}}
}
struct List {
  std::vector<std::unique_ptr<A>> v;
  int no122() {
    int &r = v[0]->items[0];
    v[0]->one();
    return r; // expected-error {{'r' points into 'v', which 'operator->' may have changed [weavec-safe:stale-borrow]}}
  }
  int no123() {
    int &r = v[0]->items[0];
    for (auto &p : v)
      p->look();
    return r; // expected-error {{'r' points into 'v', which 'operator->' may have changed [weavec-safe:stale-borrow]}}
  }
};
} // namespace calls
namespace objects {
struct A {
  PINNED(A) A() {
    t["a"] = [this] { v.clear(); };
  }
  std::map<std::string, Task> t;
  std::vector<int> v;
  void go() const { t.at("a")(); }
  int sum() const { return (int)v.size(); }
};
struct User {
  std::shared_ptr<A> a;
  A *p;
  std::vector<int> mine;
  int no1() {
    int &r = a->v[0];
    a->go(); // expected-error {{'this->a' is reached through a 'std::shared_ptr', and 'go' may change what it owns [weavec-safe:owner-path]}}
    return r; // expected-error {{'r' points into 'a', which 'operator->' may have changed [weavec-safe:stale-borrow]}}
  }
  int no2() {
    int &r = p->v[0];
    p->go(); // expected-error {{'this->p' is reached through a pointer kept in memory, and 'go' may change what it owns [weavec-safe:owner-path]}}
    return r;
  }
  int no3() {
    for (int i : p->v) {
      p->t.at("a")(); // expected-error {{'this->p->t.at("a")' is reached through a pointer kept in memory, and may change the object it is kept in [weavec-safe:owner-path]}}
      return i;
    }
    return 0;
  }
  int no4() {
    for (int i : a->v) {
      a->t.at("a")(); // expected-error {{'this->a->t.at("a")' is reached through a 'std::shared_ptr', and may change the object it is kept in [weavec-safe:owner-path]}}
      return i;
    }
    return 0;
  }
  int ok5() {
    int &r = mine[0];
    int n = a->sum();
    return r + n;
  }
};
int no6(const std::unique_ptr<A> &a) {
  const int &r = a->v[0];
  a->go();
  return r; // expected-error {{'r' points into 'a', which 'operator->' may have changed [weavec-safe:stale-borrow]}}
}
int ok7(A &a, const std::vector<int> &v) {
  a.go();
  return v[0];
}
int no8() {
  A a;
  return ok7(a, a.v); // expected-error {{'a.v' is a part of 'a', which 'ok7' may change through 'a' [weavec-safe:call-alias]}}
}
int no9(const A &a) {
  auto f = [&a] { a.go(); };
  const int &r = a.v[0];
  f();
  return r; // expected-error {{'r' was taken from 'a' before the call of 'f', which changes 'a' [weavec-safe:stale-borrow]}}
}
struct D : A {
  std::string s;
  void no10() {
    t["b"] = [this] { s.clear(); }; // expected-error {{the lambda is kept by 'this->t["b"]' and captures 'this' [weavec-safe:escape]}}
  }
};
struct E1 {
  PINNED(E1) E1() = default;
  void set(Task f) { t = std::move(f); }
  Task t;
  std::vector<int> v;
  int no11() {
    set([this] { v.clear(); });
    int &r = v[0];
    t();
    return r; // expected-error {{'r' was taken from 'this object' before the call of 'this->t', which may change what 'this->t' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
};
int no12() {
  E1 e;
  std::vector<int> x{1};
  e.set([&x] { x.clear(); });
  int &r = x[0];
  e.t();
  return r; // expected-error {{'r' was taken from 'x' before the call of 'e.t', which may change what 'e.t' holds, 'x' [weavec-safe:stale-borrow]}}
}
E1 &global();
struct F1 {
  PINNED(F1) F1() {
    t = [this] { u.reset(); };
  }
  Task t;
  std::unique_ptr<int> u;
  int no13() {
    int *q = u.get();
    t();
    return *q; // expected-error {{'q' was taken from 'this object' before the call of 'this->t', which may change what 'this->t' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
  int no14() {
    int &q = *u;
    if (t)
      t();
    return q; // expected-error {{'q' was taken from 'this object' before the call of 'this->t', which may change what 'this->t' holds, 'this object' [weavec-safe:stale-borrow]}}
  }
};
struct G1 {
  PINNED(G1) G1() {
    t.push_back([this] { ++n; });
  }
  std::vector<Task> t;
  int n = 0;
  void no15() {
    for (auto &f : t) { // expected-error {{the loop over 'this->t' continues after 'push_back' may have changed 't' [weavec-safe:stale-borrow]}}
      f();
      t.push_back([] {});
    }
  }
  void ok16() {
    for (auto &f : t)
      f();
    t.push_back([] {});
  }
  void ok17() {
    for (std::size_t i = 0; i < t.size(); ++i)
      t[i]();
  }
};
struct H1 {
  PINNED(H1) explicit H1(std::vector<Task> &o) {
    o.push_back([this] { ++n; }); // expected-error {{the lambda is kept by 'o' and captures 'this' [weavec-safe:escape]}}
  }
  int n = 0;
  std::vector<Task> t;
};
struct I1 {
  PINNED(I1) I1() {
    t.push_back([this] { ++n; });
  }
  int n = 0;
  std::vector<Task> t;
  std::vector<Task> &ok20() { return t; }
  const std::vector<Task> &ok21() const { return t; }
};
void no22(std::vector<Task> &o) {
  I1 i;
  o = i.ok20(); // expected-error {{'i.ok20()' is kept by 'o' and holds a borrow of 'i' [weavec-safe:escape]}}
}
std::vector<Task> no23() {
  I1 i;
  return i.ok20(); // expected-error {{what is returned is a copy of a callable that may use 'i', in which it is kept [weavec-safe:escape]}}
}
Task no24() {
  I1 i;
  return i.ok20()[0]; // expected-error {{what is returned is a copy of a callable that may use 'i', in which it is kept [weavec-safe:escape]}}
}
Task no25() {
  I1 i;
  for (auto &f : i.ok21())
    return f; // expected-error {{what is returned is a copy of a callable that may use 'i', in which it is kept [weavec-safe:escape]}}
  return {};
}
Task no26() {
  I1 i;
  const auto &ts = i.ok21();
  Task f = ts[0];
  return f; // expected-error {{what is returned is a copy of a callable that may use 'i', in which it is kept [weavec-safe:escape]}}
}
Task no27() {
  auto i = std::make_unique<I1>();
  return i->t[0]; // expected-error {{what is returned points into 'i', which does not outlive the function [weavec-safe:escape]}}
}
int no28() {
  Task f;
  {
    I1 i;
    f = i.t[0]; // expected-error {{'i.t[0]' is kept by 'f' and holds a borrow of 'i' [weavec-safe:escape]}}
  }
  f(); // expected-error {{'f' points into 'i', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no29() {
  std::vector<Task> f;
  {
    I1 i;
    f = i.t; // expected-error {{'i.t' is kept by 'f' and holds a borrow of 'i' [weavec-safe:escape]}}
  }
  f[0](); // expected-error {{'f' points into 'i', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no30() {
  std::vector<Task> f;
  {
    I1 i;
    for (auto &t : i.t) // expected-error {{the loop over 'i.t' continues after the call to 'push_back', which may call 't', which may change what 't' holds, 'i' [weavec-safe:stale-borrow]}}
      f.push_back(t); // expected-error {{'t' is kept by 'f' and holds a borrow of 'i' [weavec-safe:escape]}}
  }
  f[0](); // expected-error {{'f' was taken from 'i' before the call to 'push_back', which may call 't', which may change what 't' holds, 'i' [weavec-safe:stale-borrow]}}
  return 0;
}
int no31() {
  std::vector<Task> f;
  {
    I1 i;
    f.swap(i.t); // expected-error {{'i.t' is kept by 'f' and holds a borrow of 'i' [weavec-safe:escape]}}
  }
  f[0](); // expected-error {{'f' points into 'i', whose lifetime has ended [weavec-safe:stale-borrow]}}
  return 0;
}
int no32() {
  auto i = std::make_unique<I1>();
  Task f = i->t[0];
  i.reset();
  f(); // expected-error {{'f' points into 'i', which 'reset' may have changed [weavec-safe:stale-borrow]}}
  return 0;
}
} // namespace objects
namespace pointers {
struct A {
  PINNED(A) A() {
    t["a"] = [this] { v.clear(); };
  }
  std::map<std::string, Task> t;
  std::vector<int> v;
};
struct User {
  std::shared_ptr<A> a;
  A *p;
  A &ref;
  void no1() { p->t.at("a")(); } // expected-error {{'this->p->t.at("a")' is reached through a pointer kept in memory, and may change the object it is kept in [weavec-safe:owner-path]}}
  void no2() { a->t.at("a")(); } // expected-error {{'this->a->t.at("a")' is reached through a 'std::shared_ptr', and may change the object it is kept in [weavec-safe:owner-path]}}
  void no3() {
    for (auto &[k, f] : p->t)
      f(); // expected-error {{'f' is reached through a pointer kept in memory, and may change the object it is kept in [weavec-safe:owner-path]}}
  }
  void no4() {
    auto f = p->t.at("a");
    f(); // expected-error {{'f' is reached through a pointer kept in memory, and may change the object it is kept in [weavec-safe:owner-path]}}
  }
  void no5() {
    auto &f = p->t.at("a");
    f(); // expected-error {{'f' is reached through a pointer kept in memory, and may change the object it is kept in [weavec-safe:owner-path]}}
  }
  void no6() {
    A *q = p;
    q->t.at("a")(); // expected-error {{'q->t.at("a")' is reached through a pointer kept in memory, and may change the object it is kept in [weavec-safe:owner-path]}}
  }
  void ok7() { ref.t.at("a")(); }
};
struct Plain {
  std::function<void()> cb;
};
struct Uses {
  Plain *p;
  std::shared_ptr<Plain> s;
  void ok8() {
    p->cb();
    s->cb();
    auto f = p->cb;
    f();
  }
};
void ok9(A &a) { a.t.at("a")(); }
void ok10(const std::unique_ptr<A> &a) { a->t.at("a")(); }
void ok11(A *a) { a->t.at("a")(); }
struct Stores {
  A *p;
  std::vector<Task> k;
  void no13() { k.push_back(p->t.at("a")); } // expected-error {{'this->p->t.at("a")' is reached through a pointer kept in memory, and may change the object it is kept in [weavec-safe:owner-path]}} expected-error {{'this->p->t.at("a")' is kept by 'this->k' and holds a borrow of an object reached through a pointer [weavec-safe:escape]}}
  Task no14() { return p->t.at("a"); } // expected-error {{what is returned is a copy of a callable that may use an object reached through a pointer, in which it is kept [weavec-safe:escape]}}
};
struct Own {
  std::unique_ptr<A> a;
  std::vector<std::unique_ptr<A>> all;
  void ok12() {
    a->t.at("a")();
    for (auto &e : all)
      e->t.at("a")();
  }
};
} // namespace pointers
