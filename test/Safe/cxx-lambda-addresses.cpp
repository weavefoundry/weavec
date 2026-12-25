// RFC 0052 amendment 19: a lambda that keeps the address of an element in a
// pointer or a list it captured does not change the container; one that writes
// through such a pointer, or through one it captured, does.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <functional>
#include <map>
#include <string>
#include <vector>
struct User {
  int id = 0;
  std::string name;
};
template <class F>
void run(F f) {
  f();
}

int kept1(std::vector<int> v) {
  int *best = nullptr;
  auto find = [&] {
    for (auto &e : v)
      if (e > 1)
        best = &e;
  };
  find();
  find();
  return best ? *best : 0;
}

int kept2(std::vector<User> v) {
  std::vector<User *> out;
  auto find = [&] {
    for (auto &e : v)
      out.push_back(&e);
  };
  find();
  for (User *u : out)
    u->id++;
  return (int)out.size();
}

int kept3(std::vector<User> v) {
  std::vector<User *> out;
  for (auto &e : v)
    out.push_back(&e);
  std::sort(out.begin(), out.end(),
            [](User *a, User *b) { return a->id < b->id; });
  for (User *u : out)
    u->name = "a";
  return (int)out.size();
}

int kept4(std::vector<User> v) {
  const User *best = nullptr;
  std::for_each(v.begin(), v.end(), [&](User &e) {
    if (!best || e.id > best->id)
      best = &e;
  });
  return best ? best->id : 0;
}

int kept5(std::map<std::string, User> m) {
  std::vector<User *> out;
  std::ranges::for_each(m, [&](auto &kv) { out.push_back(&kv.second); });
  return (int)out.size();
}

int kept6(std::vector<User> v) {
  User *best = nullptr;
  run([&] {
    for (auto &e : v)
      if (!best || e.id > best->id)
        best = &e;
  });
  if (best)
    best->name = "x";
  return best ? best->id : 0;
}

int kept8(std::vector<User> v) {
  User *best = nullptr;
  auto at = [&](int i) { best = &v[i]; };
  at(0);
  at(1);
  return best->id;
}

int ended1(std::vector<User> v) {
  std::vector<User *> out;
  auto find = [&] {
    for (auto &e : v)
      out.push_back(&e);
  };
  find();
  v.push_back({});
  return out[0]->id; // expected-error {{'out' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}

int ended2(std::vector<User> v) {
  std::vector<User *> out;
  auto find = [&] {
    for (auto &e : v) {
      out.push_back(&e);
    }
    v.clear();
  };
  find();
  return out[0]->id; // expected-error {{'out' was taken from 'v' before the call of 'find', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended3(std::vector<User> v) {
  std::string_view n = v[0].name;
  auto find = [&] {
    for (auto &e : v)
      e.name = "a";
  };
  find();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'find', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended4(std::vector<User> v) {
  std::string_view n = v[0].name;
  auto find = [&] {
    for (auto &e : v) {
      User *p = &e;
      p->name = "a";
    }
  };
  find();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'find', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended5(std::vector<User> v) {
  std::string_view n = v[0].name;
  User *q = nullptr;
  auto find = [&] {
    for (auto &e : v) {
      q = &e;
      q->name = "b";
    }
  };
  find();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'find', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended6() {
  std::vector<User *> out;
  {
    std::vector<User> v(1);
    [&] {
      for (auto &e : v)
        out.push_back(&e);
    }();
  }
  return out[0]->id; // expected-error {{'out' points into 'v', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

int ended7(std::vector<User> v) {
  std::string_view n = v[0].name;
  User *q = nullptr;
  auto get = [&] {
    for (auto &e : v)
      q = &e;
  };
  auto set = [&] { q->name = "x"; };
  get();
  set();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'get', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended8(std::vector<User> v) {
  std::string_view n = v[0].name;
  auto at = [&]() -> User & { return v[0]; };
  at().name = "x";
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'at', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended9(std::vector<User> v) {
  std::string_view n = v[0].name;
  std::vector<User *> out;
  auto get = [&] {
    for (auto &e : v)
      out.push_back(&e);
    for (auto *u : out)
      u->name = "b";
  };
  get();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'get', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended10(std::vector<User> v) {
  std::string_view n = v[0].name;
  auto f = [&] {
    auto change = [&](User *u) { u->name = "z"; };
    for (auto &e : v)
      change(&e);
  };
  f();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}
void sink(User *u);

int ended11(std::vector<User> v) {
  std::string_view n = v[0].name;
  auto f = [&] {
    for (auto &e : v)
      sink(&e);
  };
  f();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended12(std::vector<User> v) {
  std::string_view n = v[0].name;
  auto f = [&] {
    User &e = v[0];
    e.name = "x";
  };
  f();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended13(std::vector<User> v) {
  std::string_view n = v[0].name;
  auto f = [&] {
    User &e = v[0];
    auto g = [&] { e.name = "x"; };
    g();
  };
  f();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended14(std::map<int, User> v) {
  std::string_view n = v[0].name;
  auto f = [&] {
    for (auto &[k, e] : v)
      e.name = "x";
  };
  f();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended15(std::vector<User> v) {
  std::string_view n = v[0].name;
  auto f = [&] {
    for (auto &e : v) {
      auto *p = &e;
      auto *q = p;
      q->name = "x";
    }
  };
  f();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended16(std::vector<User> v) {
  std::string_view n = v[0].name;
  std::vector<User *> out;
  auto f = [&] {
    for (auto &e : v)
      out.emplace_back(&e)->name = "x";
  };
  f();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended17(std::vector<User> v) {
  std::string_view n = v[0].name;
  std::vector<User *> out;
  auto f = [&] {
    for (auto &e : v) {
      out.push_back(&e);
    }
    out[0]->name = "x";
  };
  f();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended18(std::vector<User> v) {
  std::string_view n = v[0].name;
  auto f = [&] {
    for (auto &e : v) {
      std::string &s = e.name;
      s = "x";
    }
  };
  f();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}

int ended19(std::vector<std::vector<int>> v) {
  int &x = v[0][0];
  auto f = [&] {
    for (auto &e : v)
      e.push_back(1);
  };
  f();
  return x; // expected-error {{'x' was taken from 'v' before the call of 'f', which changes 'v' [weavec-safe:stale-borrow]}}
}

int kept11(std::vector<User> v) {
  std::string_view n = v[0].name;
  auto f = [&] {
    for (auto &e : v) {
      e.id++;
      User *p = &e;
      p->id = 2;
    }
  };
  f();
  return (int)n.size();
}

int kept12(std::map<int, User> m) {
  std::vector<User *> out;
  auto f = [&](int k) {
    for (auto &[i, u] : m)
      if (i > k)
        out.push_back(&u);
  };
  f(1);
  f(2);
  return (int)out.size();
}

int pointer1(std::vector<User> v) {
  std::string_view n = v[0].name;
  User *q = nullptr;
  auto get = [&] {
    for (auto &e : v)
      q = &e;
  };
  get();
  q->name = "x";
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'get', which changes 'v' [weavec-safe:stale-borrow]}}
}

int pointer2(std::vector<User> v) {
  std::string_view n = v[0].name;
  User *q = nullptr;
  auto get = [&] { q = &v[0]; };
  get();
  q->name = "x";
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'get', which changes 'v' [weavec-safe:stale-borrow]}}
}

int pointer3(std::vector<User> v) {
  std::string_view n = v[0].name;
  User *q = &v[0];
  auto set = [&] { q->name = "x"; };
  set();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'set', which changes 'v' [weavec-safe:stale-borrow]}}
}

int pointer4(std::vector<User> v) {
  std::string_view n = v[0].name;
  User *q = nullptr;
  auto get = [&] { q = &v[0]; };
  auto set = [&] { q->name = "x"; };
  get();
  set();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'get', which changes 'v' [weavec-safe:stale-borrow]}}
}

int pointer5(std::vector<User> v) {
  std::string_view n = v[0].name;
  User *q = nullptr;
  q = &v[0];
  auto set = [&] { q->name = "x"; };
  set();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'set', which changes 'v' [weavec-safe:stale-borrow]}}
}

int pointer6(std::vector<User> v) {
  std::string_view n = v[0].name;
  User *q = nullptr;
  auto set = [&] { q->name = "x"; };
  q = &v[0];
  set();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'set', which changes 'v' [weavec-safe:stale-borrow]}}
}

int pointer7(std::vector<User> v) {
  std::string_view n = v[0].name;
  User *q = &v[0];
  auto set = [=] { q->name = "x"; };
  set();
  return (int)n.size(); // expected-error {{'n' was taken from 'v' before the call of 'set', which changes 'v' [weavec-safe:stale-borrow]}}
}
