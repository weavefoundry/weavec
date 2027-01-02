// RFC 0053, amendment 264: `next = list.erase(next)` leaves `it` where `next`
// is after it, however far it went on, and `*it` and `*next` are two elements.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <deque>
#include <functional>
#include <iterator>
#include <list>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <weavec.h>
using L = std::list<std::string>;
struct Span {
  int begin, end;
  std::vector<std::string> labels;
  void absorb(Span &o) {
    end = std::max(end, o.end);
    for (auto &l : o.labels)
      labels.push_back(std::move(l));
  }
};
void a1(std::list<Span> &s) {
  for (auto it = s.begin(); it != s.end(); ++it)
    for (auto next = std::next(it);
         next != s.end() && next->begin <= it->end;) {
      it->end = next->end;
      next = s.erase(next);
    }
}
void a2(std::list<Span> &s) {
  for (auto it = s.begin(); it != s.end(); ++it)
    for (auto next = std::next(it); next != s.end();) {
      if (next->begin <= it->end) {
        it->absorb(*next);
        next = s.erase(next);
      } else
        ++next;
    }
}
void a3(L &l) {
  for (auto i = l.begin(); i != l.end(); ++i) {
    auto j = i;
    ++j;
    while (j != l.end()) {
      if (*i == *j)
        j = l.erase(j);
      else
        ++j;
    }
  }
}
void a4(std::vector<int> &v) {
  for (auto i = v.begin(); i != v.end(); ++i)
    for (auto j = i + 1; j != v.end();) {
      if (*i == *j)
        j = v.erase(j);
      else
        ++j;
    }
}
void a5(std::vector<std::string> &v) {
  for (auto i = v.begin(); i != v.end(); ++i)
    for (auto j = std::next(i); j != v.end();) {
      if (*i == *j)
        j = v.erase(j);
      else
        ++j;
    }
}
void a6(std::map<int, std::string> &m) {
  auto it = m.begin();
  if (it == m.end())
    return;
  for (auto next = std::next(it); next != m.end(); next = m.erase(next))
    it->second += next->second;
}
void a7(L &l) {
  for (auto it = l.begin(); it != l.end();) {
    auto gone = it++;
    if (it != l.end() && gone->size() > it->size())
      l.erase(gone);
  }
}
void b1(L &l) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = it;
  l.erase(j);
  // expected-error@+1 {{'it' points into 'l', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  it->clear();
}
void b2(L &l) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = std::next(it);
  if (j == l.end())
    return;
  --j;
  l.erase(j);
  // expected-error@+1 {{'it' points into 'l', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  it->clear();
}
void b3(L &l) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = std::next(it);
  if (j == l.end())
    return;
  ++it;
  l.erase(j);
  // expected-error@+1 {{'it' points into 'l', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  it->clear();
}
void b4(L &l) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = std::next(it);
  l.splice(l.end(), l, it);
  // expected-error@+1 {{'j' points into 'l', which 'splice' may have changed [weavec-safe:stale-borrow]}}
  ++j;
  if (j == l.end())
    return;
  l.erase(j);
  // expected-error@+1 {{'it' points into 'l', which 'splice' may have changed [weavec-safe:stale-borrow]}}
  it->clear();
}
void shuffle(L &l);
void b5(L &l) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = std::next(it);
  shuffle(l);
  // expected-error@+1 {{'j' was taken from 'l' before the call to 'shuffle', which may change what 'l' owns [weavec-safe:stale-borrow]}}
  ++j;
  if (j == l.end())
    return;
  l.erase(j);
  // expected-error@+1 {{'it' was taken from 'l' before the call to 'shuffle', which may change what 'l' owns [weavec-safe:stale-borrow]}}
  it->clear();
}
void b6(L &l) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = std::next(it);
  l.reverse();
  ++j;
  if (j == l.end())
    return;
  l.erase(j);
  // expected-error@+1 {{'it' points into 'l', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  it->clear();
}
void b7(L &l) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = std::next(it);
  l.sort();
  while (j != l.end())
    j = l.erase(j);
  // expected-error@+1 {{'it' points into 'l', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  it->clear();
}
void b8(std::vector<int> &v) {
  auto i = v.begin();
  if (i == v.end())
    return;
  auto j = i + 1;
  if (j == v.end())
    return;
  v.erase(i);
  // expected-error@+1 {{'j' points into 'v', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  *j = 1;
}
void b9(std::vector<int> &v) {
  auto i = v.begin();
  if (i == v.end())
    return;
  auto j = i + 1;
  if (j == v.end())
    return;
  v.erase(j);
  *i = 1;
  // expected-error@+1 {{'j' points into 'v', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  *j = 2;
}
void c1(std::deque<int> &v) {
  auto i = v.begin();
  if (i == v.end())
    return;
  auto j = i + 1;
  if (j == v.end())
    return;
  v.erase(j);
  // expected-error@+1 {{'i' points into 'v', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  *i = 1;
}
void c2(std::vector<int> &v) {
  auto i = v.begin();
  if (i == v.end())
    return;
  auto j = i + 0;
  v.erase(j);
  // expected-error@+1 {{'i' points into 'v', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  *i = 1;
}
void c3(std::vector<int> &v) {
  auto i = v.begin();
  if (i == v.end())
    return;
  auto j = i + 1;
  j -= 1;
  v.erase(j);
  // expected-error@+1 {{'i' points into 'v', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  *i = 1;
}
void c4(L &l, bool b) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = it;
  if (b)
    ++j;
  if (j == l.end())
    return;
  l.erase(j);
  // expected-error@+1 {{'it' points into 'l', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  it->clear();
}
void c5(L &l, bool b) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = it;
  if (b)
    ++j;
  if (j == l.end())
    return;
  ++it;
  if (it == l.end())
    return;
  l.erase(j);
  // expected-error@+1 {{'it' points into 'l', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  it->clear();
}
void c6(L &l, L &o) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = std::next(it);
  std::swap(l, o);
  // expected-error@+1 {{'j' was taken from 'l' before the call to 'swap', which may change what 'l' owns [weavec-safe:stale-borrow]}}
  ++j;
  if (j == l.end())
    return;
  o.erase(j);
  // expected-error@+1 {{'it' was taken from 'l' before the call to 'swap', which may change what 'l' owns [weavec-safe:stale-borrow]}}
  it->clear();
}
void c7(L &l) {
  auto f = [&l] { l.reverse(); };
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = std::next(it);
  f();
  ++j;
  if (j == l.end())
    return;
  l.erase(j);
  // expected-error@+1 {{'it' points into 'l', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  it->clear();
}
struct H {
  L l;
  void turn() { l.reverse(); }
  void go() {
    auto it = l.begin();
    if (it == l.end())
      return;
    auto j = std::next(it);
    turn();
    ++j;
    if (j == l.end())
      return;
    l.erase(j);
    // expected-error@+1 {{'it' points into 'l', which 'erase' may have changed [weavec-safe:stale-borrow]}}
    it->clear();
  }
};
void c8(L &l) {
  auto it = l.end();
  if (it == l.begin())
    return;
  --it;
  auto p = it;
  if (p == l.begin())
    return;
  --p;
  l.erase(p);
  it->clear();
}
void c9(L &l) {
  auto it = l.end();
  if (it == l.begin())
    return;
  --it;
  auto p = it;
  if (p == l.begin())
    return;
  --p;
  ++p;
  l.erase(p);
  // expected-error@+1 {{'it' points into 'l', which 'erase' may have changed [weavec-safe:stale-borrow]}}
  it->clear();
}
void d1(std::vector<int> &v) {
  auto i = v.begin();
  if (i == v.end())
    return;
  auto j = i + 1;
  v.push_back(3);
  // expected-error@+1 {{'j' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  if (j == v.end())
    return;
  v.erase(j);
  // expected-error@+1 {{'i' points into 'v', which 'push_back' may have changed [weavec-safe:stale-borrow]}}
  *i = 1;
}
void d2(L &l) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = std::next(it);
  std::reverse(l.begin(), l.end());
  if (j == l.end())
    return;
  ++j;
  if (j == l.end())
    return;
  l.erase(j);
  it->clear();
}
#include <ranges>
void d3(std::vector<std::reference_wrapper<Span>> &v) {
  auto it = v.begin();
  if (it == v.end())
    return;
  auto j = std::next(it);
  if (j == v.end())
    return;
  // expected-error@+1 {{'it->get()', which 'absorb' may change, may be '*j' [weavec-safe:call-alias]}}
  it->get().absorb(*j);
}
void d4(std::list<Span> &l, Span &one) {
  auto r = l | std::views::transform([&](Span &) -> Span & { return one; });
  auto it = r.begin();
  if (it == r.end())
    return;
  auto j = std::next(it);
  if (j == r.end())
    return;
  // expected-error@+3 {{'j' was taken from 'l' before the call to 'operator*', which may call 'it', which may change what 'it' holds, 'l' [weavec-safe:stale-borrow]}}
  // expected-error@+2 {{'*it' points into 'l', which 'operator*' may change before it is used [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{'*j' points into 'one', which 'absorb' may change through '*it' [weavec-safe:call-alias]}}
  (*it).absorb(*j);
}
void d5(std::list<Span> &l) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = std::next(it);
  if (j == l.end())
    return;
  ++j;
  if (j == l.end())
    return;
  it->absorb(*j);
}
void d6(std::list<Span> &l) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = std::next(it);
  if (j == l.end())
    return;
  ++j;
  if (j == l.end())
    return;
  l.splice(l.begin(), l, j);
  // expected-error@+1 {{'it' points into 'l', which 'splice' may have changed [weavec-safe:stale-borrow]}}
  ++it;
  // expected-error@+2 {{'j' points into 'l', which 'splice' may have changed [weavec-safe:stale-borrow]}}
  // expected-error@+1 {{'it', which 'absorb' may change, may be '*j' [weavec-safe:call-alias]}}
  it->absorb(*j);
}
void d7(std::list<Span *> &l) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = std::next(it);
  if (j == l.end())
    return;
  // expected-error@+1 {{'*it' is reached through a pointer kept in memory, and 'absorb' may change what it owns [weavec-safe:owner-path]}}
  (*it)->absorb(**j);
}
void d8(std::multiset<int> &l) {
  auto it = l.begin();
  if (it == l.end())
    return;
  auto j = std::prev(l.end());
  if (j != it)
    l.erase(j);
}
