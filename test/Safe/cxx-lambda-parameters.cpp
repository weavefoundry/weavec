// RFC 0052 amendment 22: a lambda that keeps the address of what its parameter
// refers to, in a local it captured, is called where the function sees it: the
// local points into what each call gives.
// (C++20: Clang rejects every call of what libstdc++ 14's std::bind_front
// returns in C++23.)
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <functional>
#include <iterator>
#include <memory>
#include <string>
#include <vector>
struct User {
  std::string name;
  int age = 0;
};
void see(const User &);
int a(std::vector<User> &v) {
  std::vector<std::reference_wrapper<User>> out;
  std::for_each(v.begin(), v.end(), [&](User &e) {
    if (e.age > 1)
      out.push_back(e);
  });
  return out[0].get().age;
}
int b(std::vector<User> &v) {
  std::vector<std::reference_wrapper<User>> out;
  for (auto &e : v)
    out.push_back(e);
  return out[0].get().age;
}
int c(std::vector<User> &v) {
  std::vector<User *> out;
  auto f = [&](User &e) { out.push_back(&e); };
  for (auto &e : v)
    f(e);
  f(v[0]);
  return out[0]->age;
}
int d(std::vector<User> &v) {
  std::vector<const User *> out;
  auto pick = [&out](User &u) -> User & {
    out.push_back(&u);
    return u;
  };
  User &x = pick(v[0]);
  x.age = 2;
  return out[0]->age;
}
int e(std::vector<User> &v) {
  std::vector<std::reference_wrapper<User>> out;
  auto pick = [&out](User &u) -> User & {
    out.push_back(u);
    return u;
  };
  pick(v[0]).age = 3;
  return out[0].get().age;
}
int bad1(std::vector<User> &v) {
  std::vector<User *> out;
  auto f = [&](User &e) { out.push_back(&e); };
  f(v[0]);
  v.clear();
  return out[0]->age; // expected-error {{'out' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int bad2() {
  std::vector<User *> out;
  auto f = [&](User &e) { out.push_back(&e); };
  {
    User u;
    f(u);
  }
  return out[0]->age; // expected-error {{'out' points into 'u', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int bad3(std::vector<User> &v) {
  std::vector<std::reference_wrapper<User>> out;
  auto f = [&](User &e) { out.push_back(e); };
  f(v[0]);
  v.clear();
  return out[0].get().age; // expected-error {{'out' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
struct K {
  std::vector<User *> kept;
  void bad4() {
    User u;
    auto f = [&](User &e) { kept.push_back(&e); }; // expected-error {{the address of 'e' is kept by 'push_back', and 'bad4' only borrows it [weavec-safe:escape]}}
    f(u);
  }
};
int g(std::vector<User> &v) {
  std::vector<std::reference_wrapper<const User>> out(v.begin(), v.end());
  std::ranges::sort(out, {}, [](const User &u) { return u.age; });
  return out.front().get().age;
}
int h(std::vector<User> &v) {
  std::vector<User *> out;
  std::ranges::transform(v, std::back_inserter(out),
                         [](User &u) { return &u; });
  std::ranges::sort(out, {}, &User::age);
  return out[0]->age;
}
struct Holder {
  std::vector<User *> kept;
};
void bad5(std::vector<User *> &out) {
  auto f = [&](User &e) { out.push_back(&e); };
  User u;
  f(u); // expected-error {{a borrow of 'u' is stored in 'out', which outlives it [weavec-safe:escape]}}
}
int bad6() {
  Holder h;
  auto f = [&](User &e) { h.kept.push_back(&e); };
  {
    User u;
    f(u);
  }
  return h.kept[0]->age; // expected-error {{'h' was taken from 'u' before the call to 'operator()', which may change what 'u' owns [weavec-safe:stale-borrow]}}
}
void bad7(Holder &h) {
  auto f = [&](User &e) { h.kept.push_back(&e); };
  User u;
  f(u); // expected-error {{a borrow of 'u' is stored in 'h', which outlives it [weavec-safe:escape]}}
}
void bad8(Holder *h) {
  auto f = [&](User &e) { h->kept.push_back(&e); }; // expected-error {{the address of 'e' is kept by 'push_back', and 'bad8' only borrows it [weavec-safe:escape]}}
  User u;
  f(u); // expected-error {{a borrow of 'u' is stored in what 'h' points to, which outlives it [weavec-safe:escape]}}
}
template <class F>
void run(F f) {
  User u;
  f(u);
}
int bad9() {
  std::vector<User *> out;
  auto f = [&](User &e) { out.push_back(&e); }; // expected-error {{the address of 'e' is kept by 'push_back', and 'bad9' only borrows it [weavec-safe:escape]}}
  run(f); // expected-error {{the lambda keeps what 'run' gives it in 'out', and 'run' may end it before it returns [weavec-safe:escape]}}
  return out[0]->age;
}
int bad10() {
  std::vector<User *> out;
  auto f = [&](auto &e) { out.push_back(&e); };
  run(f); // expected-error {{the lambda keeps what 'run' gives it in 'out', and 'run' may end it before it returns [weavec-safe:escape]}}
  return out[0]->age;
}
int bad11() {
  std::vector<User *> out;
  {
    User u;
    [&](User *e) { out.push_back(e); }(&u);
  }
  return out[0]->age; // expected-error {{'out' points into 'u', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
int a1(std::vector<User> &v) {
  std::vector<std::reference_wrapper<User>> out;
  std::for_each(v.begin(), v.end(), [&](User &e) { out.push_back(e); });
  return out[0].get().age;
}
int a2(std::vector<User> &v) {
  std::vector<User *> out;
  std::for_each(v.begin(), v.end(), [&](User &e) { out.push_back(&e); });
  return out[0]->age;
}
int a3(std::vector<User> &v) {
  std::vector<User *> out;
  std::for_each(v.begin(), v.end(), [&](User &e) {
    if (e.age > 1)
      out.push_back(&e);
  });
  return out[0]->age;
}
int a4(std::vector<User> &v) {
  std::vector<std::reference_wrapper<const User>> out;
  std::for_each(v.begin(), v.end(), [&](const User &e) { out.push_back(e); });
  return out[0].get().age;
}
int a5(std::vector<User> &v) {
  std::vector<std::reference_wrapper<const User>> out;
  std::for_each(v.begin(), v.end(),
                [&](const User &e) { out.push_back(std::cref(e)); });
  return out[0].get().age;
}
int a6(std::vector<User> v, std::vector<User> w) {
  std::vector<User *> out;
  std::for_each(v.begin(), v.end(), [&](User &e) { out.push_back(&e); });
  v.clear();
  return out[0]->age; // expected-error {{'out' points into 'v', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int a7(std::vector<User> v) {
  std::vector<std::reference_wrapper<User>> out;
  std::ranges::for_each(v, [&](User &e) { out.push_back(e); });
  v.push_back({});
  return out[0].get().age; // expected-error {{'out' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
int a8(std::vector<User> v) {
  std::vector<User *> out;
  auto f = std::bind_front([&](User &e) { out.push_back(&e); }); // expected-error {{the address of 'e' is kept by 'push_back', and 'a8' only borrows it [weavec-safe:escape]}}
  {
    User u;
    f(u);
  }
  return out[0]->age;
}
int a9(std::vector<User> v) {
  std::vector<User *> out;
  std::function<void(User &)> f = [&](User &e) { out.push_back(&e); }; // expected-error {{the address of 'e' is kept by 'push_back', and 'a9' only borrows it [weavec-safe:escape]}}
  {
    User u;
    f(u);
  }
  return out[0]->age; // expected-error {{'out' was taken from 'u' before the call to 'operator()', which may change what 'u' owns [weavec-safe:stale-borrow]}}
}
void a10(std::vector<User> &v) {
  std::vector<User *> out;
  auto f =
      std::for_each(v.begin(), v.end(), [&](User &e) { out.push_back(&e); }); // expected-error {{the address of 'e' is kept by 'push_back', and 'a10' only borrows it [weavec-safe:escape]}}
  {
    User u;
    f(u);
  }
  if (!out.empty())
    out[0]->age = 1;
}
void a11(std::vector<User> &v) {
  std::vector<std::vector<User> *> out{&v};
  std::for_each(v.begin(), v.end(), [&](User &e) { out[0]->clear(); }); // expected-error {{the lambda may change 'v', which is passed with it [weavec-safe:call-alias]}} expected-error {{'out[0]' is reached through a pointer kept in memory, and 'clear' may change what it owns [weavec-safe:owner-path]}}
}
void a12(std::vector<User> &v) {
  std::vector<User *> out;
  std::for_each(v.begin(), v.end(), [&](User &e) { out.push_back(&e); });
  out[0]->age = 1;
}
int a13(std::vector<User> &v) {
  std::vector<User *> out;
  {
    User u;
    std::for_each(v.begin(), v.end(), [&](User &e) { out.push_back(&e); })(u); // expected-error {{the address of 'e' is kept by 'push_back', and 'a13' only borrows it [weavec-safe:escape]}}
  }
  return out[0]->age;
}
int a14(std::vector<User> &v) {
  std::vector<User *> out;
  {
    User u;
    auto f = [&](User &e) { out.push_back(&e); }; // expected-error {{the address of 'e' is kept by 'push_back', and 'a14' only borrows it [weavec-safe:escape]}}
    std::move(f)(u);
  }
  return out[0]->age;
}
int a15(std::vector<User> &v) {
  std::vector<User *> out;
  auto f = [&](User &e) { out.push_back(&e); };
  {
    User u;
    std::invoke(f, u);
  }
  return out[0]->age; // expected-error {{'out' was taken from 'u' before the call to 'invoke', which may change what 'u' owns [weavec-safe:stale-borrow]}}
}
int a16(std::vector<User> &v) {
  std::vector<User *> out;
  {
    std::vector<User> w(2);
    std::ranges::for_each(w, [&](User &e) { out.push_back(&e); }); // expected-error {{the address of 'e' is kept by 'push_back', and 'a16' only borrows it [weavec-safe:escape]}}
  }
  return out[0]->age; // expected-error {{'out' points into 'w', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
struct N {
  int v = 0;
  N *next = nullptr;
};
template <class T, class Out>
void odd(T &x, Out &out, int n);
template <class T, class Out>
void even(T &x, Out &out, int n) {
  if (n > 0)
    odd(x, out, n - 1);
}
template <class T, class Out>
void odd(T &x, Out &out, int n) {
  if (n == 1)
    out.push_back(&x);
  else
    even(x, out, n - 1);
}
void keep(N &n, std::vector<N *> &out) {
  even(n, out, 4); // expected-error {{the address of 'n' is kept by 'even', and 'keep' only borrows it [weavec-safe:escape]}}
}
template <class T>
int depth(const T &x, int n) {
  return n == 0 ? x.v : depth(x, n - 1);
}
int fine(N &n) {
  return depth(n, 3);
}
