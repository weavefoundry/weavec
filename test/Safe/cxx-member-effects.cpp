// RFC 0053 amendment 51: a call of a member function whose body is in sight ends
// the borrows its body would, and its result is a part of what the body returns:
// one that adds a unique_ptr to a member moves no object another call returned.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
struct User {
  std::string name;
  int id = 0;
};
class Users {
public:
  User *find(int id) {
    for (auto &u : users_)
      if (u->id == id)
        return u.get();
    return nullptr;
  }
  User &add(std::string n) {
    users_.push_back(std::make_unique<User>(User{std::move(n), ++next_}));
    return *users_.back();
  }
  void count() { ++next_; }
  void drop() { users_.pop_back(); }
  void clearNames() {
    for (auto &u : users_)
      u->name.clear();
  }
  int both() {
    User &a = add("a");
    User &b = add("b");
    count();
    a.name += b.name;
    return a.id;
  }
  int bad() {
    User &a = add("a");
    drop();
    return a.id; // expected-error {{'a' points into 'users_', which 'drop' may have changed [weavec-safe:stale-borrow]}}
  }
  const std::string &nameOf(int id) { return find(id)->name; }
  void resetNames() { names_.clear(); }
  std::vector<std::string> &names() { return names_; }

private:
  std::vector<std::unique_ptr<User>> users_;
  int next_ = 0;
  std::vector<std::string> names_;
};
int ok(Users &us) {
  User &a = us.add("x");
  User *f = us.find(1);
  us.add("y");
  us.resetNames();
  us.count();
  us.clearNames();
  return a.id + f->id;
}
int bad1(Users &us) {
  User &a = us.add("x");
  us.drop();
  return a.id; // expected-error {{'a' points into 'us.users_', which 'drop' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t ok2(Users &us) {
  const std::string &n = us.nameOf(1);
  us.clearNames();
  return n.size();
}
std::size_t bad3(Users &us) {
  auto &n = us.names();
  auto &first = n[0];
  us.resetNames();
  return first.size(); // expected-error {{'first' points into 'us.names_', which 'resetNames' may have changed [weavec-safe:stale-borrow]}}
}
std::size_t ok3(Users &us) {
  auto &n = us.names();
  auto &first = n[0];
  us.drop();
  return first.size();
}
class Lazy {
public:
  std::vector<int> &data() {
    if (!data_)
      data_ = std::make_unique<std::vector<int>>();
    return *data_;
  }
  std::string &text() {
    if (text_) {
      return *text_;
    } else {
      text_ = "x";
    }
    return *text_;
  }
  std::vector<int> &worse() {
    if (data_)
      data_ = std::make_unique<std::vector<int>>();
    return *data_;
  }
  int two() {
    auto &a = data();
    auto &b = data();
    auto &t = text();
    auto &u = text();
    return static_cast<int>(a.size() + b.size() + t.size() + u.size());
  }
  std::size_t bad() {
    auto &a = data();
    auto &b = worse();
    return a.size() + b.size(); // expected-error {{'a' points into 'data_', which 'worse' may have changed [weavec-safe:stale-borrow]}}
  }

private:
  std::unique_ptr<std::vector<int>> data_;
  std::optional<std::string> text_;
};
struct Slots {
  std::unordered_map<std::string, std::unique_ptr<User>> m;
  User &get(const std::string &k) {
    auto &slot = m[k];
    if (!slot)
      slot = std::make_unique<User>();
    return *slot;
  }
  User &again(const std::string &k) {
    auto &slot = m[k];
    if (slot)
      slot = std::make_unique<User>();
    return *slot;
  }
  int rec(int n) {
    if (n == 0) {
      m.clear();
      return 0;
    }
    return rec(n - 1);
  }
};
int ok4(Slots &s) {
  User &a = s.get("a");
  User &b = s.get("b");
  return a.id + b.id;
}
int bad4(Slots &s) {
  User &a = s.get("a");
  User &b = s.again("a");
  return a.id + b.id; // expected-error {{'a' points into 's.m', which 'again' may have changed [weavec-safe:stale-borrow]}}
}
int bad5(Slots &s) {
  User &a = s.get("a");
  s.rec(1);
  return a.id; // expected-error {{'a' points into 's.m', which 'rec' may have changed [weavec-safe:stale-borrow]}}
}
struct V {
  virtual ~V() = default;
  virtual void f() {}
  std::vector<int> v;
  int &at() { return v[0]; }
  void g() { f(); }
};
int bad6(V &x) {
  int &a = x.at();
  x.f();
  return a; // expected-error {{'a' points into 'x', which 'f' may have changed [weavec-safe:stale-borrow]}}
}
int bad7(V &x) {
  int &a = x.at();
  x.g();
  return a; // expected-error {{'a' points into 'x', which 'g' may have changed [weavec-safe:stale-borrow]}}
}
struct L {
  std::vector<int> v;
  void add() {
    auto f = [&] { v.push_back(1); };
    f();
  }
  int *last() { return v.empty() ? nullptr : &v.back(); }
};
int bad8(L &l) {
  int *p = l.last();
  l.add();
  return *p; // expected-error {{'p' points into 'l.v', which 'add' may have changed [weavec-safe:stale-borrow]}}
}
struct Move {
  std::vector<int> v;
  std::vector<int> take() { return std::exchange(v, {}); }
  std::vector<int> take2() {
    auto t = std::move(v);
    v = {};
    return t;
  }
};
int bad9(Move &m) {
  int &a = m.v[0];
  auto t = m.take();
  return a; // expected-error {{'a' points into 'm.v', which 'take' may have changed [weavec-safe:stale-borrow]}}
}
int bad10(Move &m) {
  int &a = m.v[0];
  auto t = m.take2();
  return a; // expected-error {{'a' points into 'm.v', which 'take2' may have changed [weavec-safe:stale-borrow]}}
}
void swapWith(std::vector<int> &x);
struct Sw {
  std::vector<int> v;
  void go() { swapWith(v); }
  void self();
  void go2() { self(); }
};
int bad11(Sw &m) {
  int &a = m.v[0];
  m.go();
  return a; // expected-error {{'a' points into 'm.v', which 'go' may have changed [weavec-safe:stale-borrow]}}
}
int bad12(Sw &m) {
  int &a = m.v[0];
  m.go2();
  return a; // expected-error {{'a' points into 'm', which 'go2' may have changed [weavec-safe:stale-borrow]}}
}
