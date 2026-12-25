// RFC 0053, amendment 73: a container that keeps its elements in place when it
// grows (a hash table, whose own iterators a rehash ends) keeps what iterates
// inside an element, and a reference to a polymorphic object it owns.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <deque>
#include <iterator>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <typeindex>
#include <unordered_map>
#include <vector>
void use(int);
struct Element {
  std::vector<int> d;
  std::deque<int> q;
  std::unordered_map<int, int> m;
  std::string s;
};
using Table = std::unordered_map<int, Element>;
using Owners = std::unordered_map<int, std::unique_ptr<Element>>;
using Lists = std::unordered_map<int, std::vector<int>>;
void inElements(Table &t, Owners &o, Lists &l) {
  for (int x : t[1].d) {
    t[2];
    use(x);
  }
  for (int x : o[1]->d) {
    o[2];
    use(x);
  }
  auto a = l[1].begin();
  l[2];
  use(*a);
  auto b = t[1].m.begin();
  auto c = std::next(t[1].q.begin());
  std::string_view s = t[1].s;
  t[2];
  use(b->first + *c + static_cast<int>(s.size()));
}
void own(Table &t) {
  auto it = t.begin();
  t[2];
  use(it->first); // expected-error {{'it' points into 't', which 'operator[]' may have changed [weavec-safe:stale-borrow]}}
}
void loop(Table &t) {
  for (auto &[key, value] : t) { // expected-error {{the loop over 't' continues after 'operator[]' may have changed 't' [weavec-safe:stale-borrow]}}
    t[key + 1];
    use(value.d[0]);
  }
}
void inner(Table &t) {
  auto it = t[1].m.begin();
  t[1].m[5];
  use(it->first); // expected-error {{'it' points into 't', which 'operator[]' may have changed [weavec-safe:stale-borrow]}}
}
void erased(Table &t) {
  auto it = t[1].d.begin();
  t.erase(1);
  use(*it); // expected-error {{'it' points into 't', which 'erase' may have changed [weavec-safe:stale-borrow]}}
}
// A joined view's iterator keeps one of the table's too.
void joined(Lists &l) {
  for (int x : l | std::views::values | std::views::join) { // expected-error {{the loop over 'l | std::views::values | std::views::...' continues after 'operator[]' may have changed 'l' [weavec-safe:stale-borrow]}}
    l[2];
    use(x);
  }
}
void joinedIterator(Lists &l) {
  auto view = l | std::views::values | std::views::join | std::views::common;
  auto it = view.begin();
  l[2];
  ++it; // expected-error {{'it' points into 'l', which 'operator[]' may have changed [weavec-safe:stale-borrow]}}
  use(*it);
}
void counted(Lists &l) {
  auto view = l | std::views::values | std::views::join;
  auto it = std::counted_iterator(view.begin(), 2);
  l[2];
  ++it; // expected-error {{'it' points into 'l', which 'operator[]' may have changed [weavec-safe:stale-borrow]}}
  use(*it);
}
struct Both {
  Table::iterator outer;
  std::vector<int>::iterator inner;
};
Both first(Table &t);
void both(Table &t) {
  Both b = first(t);
  t[4];
  use(*b.inner); // expected-error {{'b' points into 't', which 'operator[]' may have changed [weavec-safe:stale-borrow]}}
}

// Pools by type, each made when it is first asked for.
struct Base {
  virtual ~Base() = default;
  virtual void remove(int) = 0;
};
template <class T> struct Pool : Base {
  std::vector<T> values;
  std::vector<int> ids;
  void remove(int) override { values.pop_back(); }
  T *get(int i) { return &values[i]; }
  const std::vector<int> &all() const { return ids; }
};
class Registry {
  std::unordered_map<std::type_index, std::unique_ptr<Base>> pools_;

  template <class T> Pool<T> &pool() {
    auto &slot = pools_[typeid(T)];
    if (!slot)
      slot = std::make_unique<Pool<T>>();
    return static_cast<Pool<T> &>(*slot);
  }
  template <class T> Pool<T> &fresh() {
    auto &slot = pools_[typeid(T)];
    slot = std::make_unique<Pool<T>>();
    return static_cast<Pool<T> &>(*slot);
  }

public:
  void pairs() {
    auto &first = pool<int>();
    for (int i : first.all())
      pool<char>().get(i);
    first.remove(1);
  }
  void replaced() {
    auto &first = pool<int>();
    fresh<int>();
    first.remove(1); // expected-error {{'first' points into 'pools_', which 'fresh' may have changed [weavec-safe:stale-borrow]}}
  }
  void cleared() {
    auto &first = pool<int>();
    pools_.clear();
    first.remove(1); // expected-error {{'first' points into 'pools_', which 'clear' may have changed [weavec-safe:stale-borrow]}}
  }
};
