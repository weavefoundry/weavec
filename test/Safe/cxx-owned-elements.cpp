// RFC 0052 amendment 17: what a `std::unique_ptr` or a `std::shared_ptr` owns
// stays where it is when the pointer is moved: a borrow of it outlives a
// container's growth and the pointer's move into another place, and ends with
// the element, the container, or what the pointer was moved to.
// RUN: %weavec_cxx -std=c++23 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <weavec.h>

#include <algorithm>
#include <map>
#include <memory>
#include <ranges>
#include <string>
#include <unordered_map>
#include <vector>
struct User {
  long id = 0;
  std::string name;
  virtual ~User() = default;
};
struct Admin : User {};
using Users = std::vector<std::unique_ptr<User>>;
void touch(Users &u);

long kept1(Users us) {
  std::map<long, User *> index;
  for (long i = 0; i < 3; ++i) {
    us.push_back(std::make_unique<User>());
    index[i] = us.back().get();
  }
  return index.at(1)->id;
}

long kept2() {
  Users us;
  User &a = *us.emplace_back(std::make_unique<User>());
  us.reserve(9);
  us.emplace_back(std::make_unique<User>());
  us.insert(us.begin(), std::make_unique<User>());
  a.id = 1;
  return a.id;
}

long kept3() {
  std::map<int, std::unique_ptr<User>> m;
  User &a = *m.emplace(1, std::make_unique<User>()).first->second;
  m.try_emplace(2, std::make_unique<User>());
  m.insert({3, std::make_unique<User>()});
  return a.id;
}

long kept4() {
  Users us;
  std::unordered_map<std::string, User *> byName;
  auto u = std::make_unique<Admin>();
  User *raw = u.get();
  us.push_back(std::move(u));
  byName["a"] = raw;
  us.push_back(std::make_unique<User>());
  return byName.at("a")->id;
}

long kept5(Users us) {
  User *raw = us.front().get();
  auto other = std::move(us);
  other.shrink_to_fit();
  return raw->id;
}

long kept6(std::vector<std::shared_ptr<User>> us) {
  const std::string &n = us.front()->name;
  us.push_back(std::make_shared<User>());
  return n.size();
}

long kept7(Users us) {
  User &a = *us[0];
  std::ranges::sort(us, {}, [](const auto &u) { return u->id; });
  std::sort(us.begin(), us.end(),
            [](const auto &x, const auto &y) { return x->id < y->id; });
  std::reverse(us.begin(), us.end());
  return a.id;
}

long kept8() {
  auto u = std::make_unique<User>();
  User &r = *u;
  std::shared_ptr<User> s = std::move(u);
  return r.id;
}
struct Entry {
  std::string key;
  std::unique_ptr<User> user;
};

long kept9(std::vector<Entry> es) {
  User &a = *es[0].user;
  es.push_back({"a", std::make_unique<User>()});
  return a.id;
}
struct Registry {
  Users users;
  User &add(std::string n) {
    users.push_back(std::make_unique<User>());
    User &u = *users.back();
    users.push_back(std::make_unique<User>());
    u.name = std::move(n);
    return u;
  }
};

long kept10() {
  Users us;
  std::vector<User *> all;
  for (int i = 0; i < 4; ++i)
    all.push_back(us.emplace_back(std::make_unique<User>()).get());
  long n = 0;
  for (User *u : all)
    n += u->id;
  return n;
}

long kept11(Users us) {
  std::unique_ptr<User> u;
  u = std::move(us[0]);
  return u->id;
}

long ended1(Users us) {
  User &a = *us[0];
  us.erase(us.begin());
  return a.id; // expected-error {{'a' points into 'us', which 'erase' may have changed [weavec-safe:stale-borrow]}}
}

long ended2(Users us) {
  User &a = *us[0];
  us.clear();
  return a.id; // expected-error {{'a' points into 'us', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}

long ended3(Users us) {
  User &a = *us[0];
  us.pop_back();
  return a.id; // expected-error {{'a' points into 'us', which 'pop_back' may have changed [weavec-safe:stale-borrow]}}
}

long ended4(Users us) {
  User &a = *us[0];
  us[1] = nullptr;
  return a.id; // expected-error {{'a' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long ended5(Users us) {
  User &a = *us[0];
  us[0].reset();
  return a.id; // expected-error {{'a' points into 'us', which 'reset' may have changed [weavec-safe:stale-borrow]}}
}

long ended6(Users us) {
  User &a = *us[0];
  us.resize(1);
  return a.id; // expected-error {{'a' points into 'us', which 'resize' may have changed [weavec-safe:stale-borrow]}}
}

long ended7(Users us) {
  User &a = *us[0];
  touch(us);
  return a.id; // expected-error {{'a' was taken from 'us' before the call to 'touch', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended8(Users us) {
  auto &a = us[0];
  us.push_back(nullptr);
  return a->id; // expected-error {{'a' points into 'us', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}

long ended9(Users us) {
  auto it = us.begin();
  us.push_back(nullptr);
  return (*it)->id; // expected-error {{'it' points into 'us', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}

long ended11() {
  std::vector<std::string> v(2);
  const char &a = v[0][0];
  v.push_back({});
  return a; // expected-error {{'a' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}

long ended12() {
  User *raw = nullptr;
  {
    Users us;
    auto u = std::make_unique<User>();
    raw = u.get();
    us.push_back(std::move(u));
  }
  return raw->id; // expected-error {{'raw' points into 'us', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

long ended13() {
  Users us;
  auto u = std::make_unique<User>();
  User *raw = u.get();
  us.push_back(std::move(u));
  us.clear();
  return raw->id; // expected-error {{'raw' points into 'us', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}

long ended14() {
  auto u = std::make_unique<User>();
  User *raw = u.get();
  {
    auto v = std::move(u);
  }
  return raw->id; // expected-error {{'raw' points into 'v', whose lifetime has ended [weavec-safe:stale-borrow]}}
}

long ended15() {
  std::map<int, std::unique_ptr<User>> m;
  auto u = std::make_unique<User>();
  User *raw = u.get();
  m.emplace(1, std::move(u));
  return raw->id; // expected-error {{'raw' points into 'u', which was moved [weavec-safe:stale-borrow]}}
}
struct Clone {
  std::unique_ptr<User> u = std::make_unique<User>();
  Clone() = default;
  Clone(const Clone &) : u(std::make_unique<User>()) {}
  Clone &operator=(const Clone &) = default;
};

long ended16(std::vector<Clone> cs) {
  User &a = *cs[0].u;
  cs.push_back({});
  return a.id; // expected-error {{'a' points into 'cs', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
struct Del {
  int *count;
  std::string tag;
  void operator()(User *u) const { std::default_delete<User>()(u); }
};

long ended19(Users us) {
  Users other;
  other.push_back(std::make_unique<User>());
  User &o = *other[0];
  User &a = *us[0];
  other = std::move(us);
  a.id = 1;
  return o.id; // expected-error {{'o' points into 'other', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long ended20(Users us) {
  User &a = *us[0];
  Users o = std::move(us);
  o.pop_back();
  return a.id; // expected-error {{'a' points into 'o', which 'pop_back' may have changed [weavec-safe:stale-borrow]}}
}

long ended22(std::vector<std::unique_ptr<Users>> uu) {
  User &a = *(*uu[0])[0];
  uu.push_back({});
  a.id = 1;
  uu[0]->push_back(nullptr);
  a.id = 2;
  uu[0]->clear();
  return a.id; // expected-error {{'a' points into 'uu', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
void eat(std::unique_ptr<User> u);

long ended23() {
  auto u = std::make_unique<User>();
  User &r = *u;
  eat(std::move(u));
  return r.id; // expected-error {{'r' points into 'u', which was moved [weavec-safe:stale-borrow]}}
}

long ended24(Users us) {
  User &a = *us[0];
  auto e = std::remove_if(us.begin(), us.end(), [](auto &u) { return !u; });
  return a.id; // expected-error {{'a' was taken from 'us' before the call to 'remove_if', which may change what 'us' owns [weavec-safe:stale-borrow]}}
}

long ended25(Users a, Users b) {
  User &x = *a[0];
  a.swap(b);
  b.clear();
  return x.id; // expected-error {{'x' points into 'a', which 'swap' may have changed [weavec-safe:stale-borrow]}}
}

long ended26(Users us, bool c) {
  auto u = std::make_unique<User>();
  User &r = *u;
  if (c)
    us.push_back(std::move(u));
  us.clear();
  return r.id; // expected-error {{'r' points into 'us', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}

long ended27(Users us) {
  User &a = *us[0];
  for (auto &u : us) { // expected-error {{the loop over 'us' continues after 'push_back' may have changed 'us' [weavec-safe:stale-borrow]}}
    us.push_back(nullptr);
    a.id++;
  }
  return a.id;
}

long ended17(Users us) {
  std::string_view n = us[0]->name;
  us.push_back(nullptr);
  us[0]->name = "x";
  return n.size(); // expected-error {{'n' points into 'us', which 'operator=' may have changed [weavec-safe:stale-borrow]}}
}

long ended18(std::vector<std::unique_ptr<User, Del>> us) {
  const std::string &t = us[0].get_deleter().tag;
  us.push_back({});
  return t.size(); // expected-error {{'t' points into 'us', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
}
