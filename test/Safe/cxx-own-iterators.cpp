// RFC 0053 amendment 86: an object that keeps iterators into its own lists may
// be moved, also out of the function that made it, and is not copied member by
// member, which would keep iterators into the original.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class Lru {
public:
  void put(int k, std::string v) {
    items_.emplace_front(k, std::move(v));
    where_[k] = items_.begin();
  }

private:
  std::list<std::pair<int, std::string>> items_;
  std::unordered_map<int, std::list<std::pair<int, std::string>>::iterator>
      where_;
};
struct Open {
  std::list<int> l;
  std::list<int>::iterator at;
  std::map<int, std::list<int>::iterator> m;
};
struct Holds {
  Lru lru;
  int n = 0;
};
Holds ok1() {
  Holds h;
  h.lru.put(1, "x");
  return h;
}
Holds ok2() {
  Lru l;
  l.put(1, "x");
  return Holds{std::move(l), 2};
}
std::unique_ptr<Lru> ok3() {
  auto l = std::make_unique<Lru>();
  l->put(1, "x");
  return l;
}
std::vector<Lru> ok4() {
  std::vector<Lru> v;
  Lru l;
  l.put(1, "a");
  v.push_back(std::move(l));
  v.emplace_back();
  return v;
}
std::shared_ptr<Lru> ok5(const std::shared_ptr<Lru> &p) { return p; }
std::optional<Lru> ok6(bool b) {
  Lru l;
  l.put(1, "a");
  if (!b)
    return std::nullopt;
  return l;
}
Open ok7(bool b) {
  Open o;
  for (int i = 0; i < 3; ++i) {
    o.l.push_back(i);
    o.m.emplace(i, std::prev(o.l.end()));
  }
  if (b)
    return o;
  o.at = o.m.at(1);
  return o;
}
void ok8(Open &o) {
  Open p = std::move(o);
  o = std::move(p);
}
Open no1(const Open &o) { return o; } // expected-error {{the copy of a 'Open' keeps iterators into the one it is copied from [weavec-safe:escape]}}
void no2(const Lru &l) {
  Lru m = l; // expected-error {{the copy of a 'Lru' keeps iterators into the one it is copied from [weavec-safe:escape]}}
  m.put(1, "a");
}
void no3(Lru &a, const Lru &b) { a = b; } // expected-error {{the copy of a 'Lru' keeps iterators into the one it is copied from [weavec-safe:escape]}}
void no4(std::vector<Lru> &v, const Lru &b) { v.push_back(b); } // expected-error {{the copy of a 'Lru' keeps iterators into the one it is copied from [weavec-safe:escape]}}
std::vector<Lru> no5(const std::vector<Lru> &v) { return v; } // expected-error {{the copy of a 'Lru' keeps iterators into the one it is copied from [weavec-safe:escape]}}
Holds no6(const Holds &h) { return h; } // expected-error {{the copy of a 'Holds' keeps iterators into the one it is copied from [weavec-safe:escape]}}
void take(Lru l);
void no7(Lru &l) { take(l); } // expected-error {{the copy of a 'Lru' keeps iterators into the one it is copied from [weavec-safe:escape]}}
void no8(Lru &l) {
  auto f = [l]() mutable { l.put(1, "a"); }; // expected-error {{the copy of a 'Lru' keeps iterators into the one it is copied from [weavec-safe:escape]}}
  f();
}
struct Text {
  std::string s;
  std::string_view v;
};
Text no9() {
  Text t;
  t.s = "a";
  t.v = t.s;
  return t; // expected-error {{what is returned points into 't.s', which does not outlive the function [weavec-safe:escape]}}
}
struct Vec {
  std::vector<int> s;
  std::vector<int>::iterator v;
};
Vec no10() {
  Vec t;
  t.s = {1};
  t.v = t.s.begin();
  return t; // expected-error {{what is returned points into 't.s', which does not outlive the function [weavec-safe:escape]}}
}
struct Mixed {
  std::list<std::string> s;
  std::list<std::string>::iterator at;
  std::string_view v;
};
Mixed no11() {
  Mixed t;
  t.s = {"a"};
  t.at = t.s.begin();
  t.v = t.s.front();
  return t; // expected-error {{what is returned points into 't.s', which does not outlive the function [weavec-safe:escape]}}
}
Open no12() {
  Open o;
  std::list<int> other{1};
  o.at = other.begin();
  return o; // expected-error {{what is returned points into 'other', which does not outlive the function [weavec-safe:escape]}}
}
struct Copies {
  std::list<int> l;
  std::list<int>::iterator at;
  Copies() = default;
  Copies(const Copies &o) : l(o.l), at(l.begin()) {}
};
Copies ok13(const Copies &c) { return c; }
Copies no14() {
  Copies c;
  c.l.push_back(1);
  c.at = c.l.begin();
  return c; // expected-error {{what is returned points into 'c.l', which does not outlive the function [weavec-safe:escape]}}
}
void no15() {
  Open o;
  o.l.push_back(1);
  o.at = o.l.begin();
  Open p = std::move(o);
  p.l.clear();
  *p.at = 1; // expected-error {{'p' points into 'p.l', which 'clear' may have changed [weavec-safe:stale-borrow]}}
}
int ok16() {
  Open o;
  o.l.push_back(1);
  o.at = o.l.begin();
  Open p = std::move(o);
  *p.at = 1;
  return *p.at;
}
std::optional<Lru> no17(const std::optional<Lru> &l) {
  std::optional<Lru> x;
  x = l; // expected-error {{the copy of a 'Lru' keeps iterators into the one it is copied from [weavec-safe:escape]}}
  return x;
}
auto no18(const Lru &l) { return std::make_unique<Lru>(l); } // expected-error {{the copy of a 'Lru' keeps iterators into the one it is copied from [weavec-safe:escape]}}
void no19(std::vector<Lru> &v, const Lru &l) { v.emplace_back(l); } // expected-error {{the copy of a 'Lru' keeps iterators into the one it is copied from [weavec-safe:escape]}}
void ok20(std::vector<std::unique_ptr<Lru>> &v) {
  v.push_back(std::make_unique<Lru>());
}
struct Uses {
  explicit Uses(const Lru &l) : n(sizeof(l)) {}
  std::size_t n;
};
auto ok21(const Lru &l) { return std::make_unique<Uses>(l); }
void ok22(std::vector<std::reference_wrapper<const Lru>> &v, const Lru &l);
Open ok32() {
  Open o;
  o.l.push_back(1);
  o.at = o.l.begin();
  return o;
}
Open ok33() {
  Open o;
  o.l.push_back(1);
  o.m[1] = std::prev(o.l.end());
  return o;
}
Open ok34() {
  Open o;
  o.l.push_back(1);
  o.at = o.l.begin();
  Open p = std::move(o);
  return p;
}
Open no35() {
  Open o;
  o.l.push_back(1);
  o.at = o.l.begin();
  Open p = o; // expected-error {{the copy of a 'Open' keeps iterators into the one it is copied from [weavec-safe:escape]}}
  return p; // expected-error {{what is returned points into 'o.l', which does not outlive the function [weavec-safe:escape]}}
}
Open no36(const Open &o) { return o; } // expected-error {{the copy of a 'Open' keeps iterators into the one it is copied from [weavec-safe:escape]}}
