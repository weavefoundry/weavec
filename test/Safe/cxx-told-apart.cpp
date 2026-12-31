// Two places that a call is given are two objects where their indexes, keys,
// iterators or addresses were tested, or are written so (RFC 0053, amendment
// 263).
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <algorithm>
#include <array>
#include <deque>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include <weavec.h>

struct Set {
  std::vector<std::string> names;
};
void merge(Set &into, const Set &from) {
  for (const std::string &each : from.names)
    into.names.push_back(each);
}
void mergeAt(Set *into, const Set *from) {
  for (const std::string &each : from->names)
    into->names.push_back(each);
}
struct Tree {
  std::vector<std::string> names;
  std::vector<std::unique_ptr<Tree>> kids;
};
void graft(Tree &into, const Tree &from) {
  for (const std::string &each : from.names) {
    into.kids.clear();
    into.names.push_back(each);
  }
}

// Two indexes, by a test on the way there.
void inBranch(std::vector<Set> &v, std::size_t i, std::size_t j) {
  if (i != j)
    merge(v[i], v[j]);
}
void afterReturn(std::vector<Set> &v, int i, int j) {
  if (i == j)
    return;
  mergeAt(&v[i], &v[j]);
  mergeAt(&v.at(i), &v.at(j));
}
void ordered(std::deque<Set> &v, std::size_t i, std::size_t j) {
  if (i < j)
    merge(v[i], v[j]);
}
void eachPair(std::vector<Set> &v) {
  for (std::size_t i = 0; i < v.size(); ++i) {
    Set &a = v[i];
    for (std::size_t j = i + 1; j < v.size(); ++j) {
      const Set &b = v[j];
      merge(a, b);
    }
  }
}
void swapped(std::vector<Set> &v, std::size_t x, std::size_t y) {
  if (x == y)
    return;
  if (v[x].names.size() < v[y].names.size())
    std::swap(x, y);
  merge(v[x], v[y]);
}
void rows(std::vector<std::vector<Set>> &g, std::size_t r, std::size_t c,
          std::size_t d) {
  if (c != d)
    merge(g[r][c], g[r][d]);
}
void owned(std::vector<std::unique_ptr<Tree>> &v, std::size_t i,
           std::size_t j) {
  if (i != j)
    graft(*v[i], *v[j]);
}

// By how the two are written.
void byConstants(std::array<Set, 4> &v) {
  merge(v[0], v[1]);
  for (int i = 1; i < 4; i++)
    merge(v[0], v[i]);
}
void byEnds(std::vector<Set> &v) {
  while (v.size() > 1) {
    merge(v[v.size() - 2], v.back());
    v.pop_back();
  }
  for (std::size_t i = 0; i + 1 < v.size(); ++i)
    merge(v.front(), v[i + 1]);
}
void byNext(std::vector<Set> &v, std::size_t i) {
  Set &a = v[i];
  merge(a, v[i + 1]);
}

// Keys.
void byKeys(std::map<std::string, Set> &m, const std::string &x,
            const std::string &y) {
  if (x != y)
    merge(m[x], m[y]);
  merge(m["a"], m["b"]);
}

// Iterators.
void byIterators(std::list<Set> &l) {
  for (auto it = l.begin(); it != l.end(); ++it)
    for (auto other = std::next(it); other != l.end(); ++other)
      merge(*it, *other);
}
void neighbors(std::map<std::string, Set> &m) {
  auto it = m.begin();
  if (it == m.end())
    return;
  if (auto next = std::next(it); next != m.end())
    merge(it->second, next->second);
}

// Addresses.
void byAddresses(std::vector<Set> &v) {
  for (Set &a : v)
    for (Set &b : v) {
      if (&a == &b)
        continue;
      merge(a, b);
    }
}

struct Account {
  std::string owner;
  long cents = 0;
  std::vector<std::string> log;
};
class Bank {
public:
  bool transfer(const std::string &a, const std::string &b, long cents) {
    if (a == b)
      return false;
    auto from = named_.find(a);
    auto to = named_.find(b);
    if (from == named_.end() || to == named_.end())
      return false;
    move(from->second, to->second, cents);
    return true;
  }
  bool transfer(std::size_t a, std::size_t b, long cents) {
    if (a >= accounts_.size() || b >= accounts_.size() || a == b)
      return false;
    move(accounts_[a], accounts_[b], cents);
    return true;
  }

private:
  static void move(Account &from, Account &to, long cents) {
    from.cents -= cents;
    to.cents += cents;
    from.log.push_back("to " + to.owner);
    to.log.push_back("from " + from.owner);
  }
  std::vector<Account> accounts_;
  std::unordered_map<std::string, Account> named_;
};

// The two may be one.
void untested(std::vector<Set> &v, std::size_t i, std::size_t j) {
  // expected-error@+1 {{'v[i]', which 'merge' may change, may be 'v[j]' [weavec-safe:call-alias]}}
  merge(v[i], v[j]);
}
void changedSince(std::vector<Set> &v, std::size_t i, std::size_t j) {
  if (i != j) {
    i = j;
    // expected-error@+1 {{'v[i]', which 'merge' may change, may be 'v[j]' [weavec-safe:call-alias]}}
    merge(v[i], v[j]);
  }
}
void swappedWithAnother(std::vector<Set> &v, std::size_t x, std::size_t y,
                        std::size_t z) {
  if (x == y)
    return;
  std::swap(x, z);
  // expected-error@+1 {{'v[x]', which 'merge' may change, may be 'v[y]' [weavec-safe:call-alias]}}
  merge(v[x], v[y]);
}
void throughReference(std::vector<Set> &v, std::size_t i, std::size_t j) {
  std::size_t &also = i;
  if (i != j) {
    also = j;
    // expected-error@+1 {{'v[i]', which 'merge' may change, may be 'v[j]' [weavec-safe:call-alias]}}
    merge(v[i], v[j]);
  }
}
void inLambda(std::vector<Set> &v, std::size_t i, std::size_t j) {
  // expected-error@+1 {{'v[i]', which 'merge' may change, may be 'v[j]' [weavec-safe:call-alias]}}
  auto later = [&] { merge(v[i], v[j]); };
  if (i != j) {
    i = j;
    later();
  }
}
void sameStart(std::list<Set> &l) {
  for (auto it = l.begin(); it != l.end(); ++it)
    for (auto other = it; other != l.end(); ++other)
      // expected-error@+1 {{'*it', which 'merge' may change, may be '*other' [weavec-safe:call-alias]}}
      merge(*it, *other);
}
void notByItsKeys(std::map<std::string, Set> &m, const std::string &x,
                  const std::string &y) {
  if (&x != &y)
    // expected-error@+1 {{'m[x]', which 'merge' may change, may be 'm[y]' [weavec-safe:call-alias]}}
    merge(m[x], m[y]);
}
struct Shorter {
  bool operator()(const std::string &a, const std::string &b) const {
    return a.size() < b.size();
  }
};
void ownOrder(std::map<std::string, Set, Shorter> &m, const std::string &x,
              const std::string &y) {
  if (x != y)
    // expected-error@+1 {{'m[x]', which 'merge' may change, may be 'm[y]' [weavec-safe:call-alias]}}
    merge(m[x], m[y]);
}
struct Ring {
  std::vector<Set> v;
  Set &operator[](std::size_t i) { return v[i % v.size()]; }
};
void ownIndex(Ring &r, std::size_t i, std::size_t j) {
  if (i != j)
    // expected-error@+1 {{'r[i]', which 'merge' may change, may be 'r[j]' [weavec-safe:call-alias]}}
    merge(r[i], r[j]);
}
void shared(std::vector<std::shared_ptr<Set>> &v, std::size_t i,
            std::size_t j) {
  if (i != j)
    // expected-error@+1 {{'*v[i]' is reached through a 'std::shared_ptr', and 'merge' may change what it owns [weavec-safe:owner-path]}}
    merge(*v[i], *v[j]);
}
// (Two objects, of which one is in the other.)
void inTheTree(Tree &tree) {
  // expected-error@+1 {{the loop over 'tree.kids' continues after the call to 'graft', which may change what 'tree' owns [weavec-safe:stale-borrow]}}
  for (std::unique_ptr<Tree> &kid : tree.kids)
    if (&*kid != &tree)
      // expected-error@+1 {{'*kid' points into 'tree', which 'graft' may change [weavec-safe:call-alias]}}
      graft(tree, *kid);
}
void otherColumns(std::vector<std::vector<Set>> &g, std::size_t r,
                  std::size_t s, std::size_t c) {
  if (r != s)
    // expected-error@+1 {{'g[r][c]', which 'merge' may change, may be 'g[c][s]' [weavec-safe:call-alias]}}
    merge(g[r][c], g[c][s]);
}
