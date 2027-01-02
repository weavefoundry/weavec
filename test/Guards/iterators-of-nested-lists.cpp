// RFC 0053, amendment 234: an object keeps iterators of the lists in its map.
// They are good when the map changes and when the object is moved; the one whose
// list was erased is found when it is read.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t
// RUN: not --crash %t stale 2>&1 | FileCheck %s
// CHECK: weavec: heap-use-after-free at {{.*}}iterators-of-nested-lists.cpp:
#include <list>
#include <map>
#include <unordered_map>
#include <utility>
#include <vector>
#include <weavec.h>
class Book {
public:
  void add(int id, int price) { rest(bids_, id, price); }
  void drop(int price) { bids_.erase(price); }
  int get(int id) const {
    auto at = where_.find(id);
    return at == where_.end() ? 0 : *at->second;
  }

private:
  using Levels = std::map<int, std::list<int>>;
  void rest(Levels &WEAVEC_ESCAPES levels, int id, int price) {
    auto &level = levels[price];
    level.push_back(id);
    where_[id] = std::prev(level.end());
  }
  Levels bids_;
  std::unordered_map<int, std::list<int>::iterator> where_;
};
class Rows {
public:
  void add(int id) {
    rows_.emplace_back();
    rows_.back().push_back(id);
    where_.push_back(rows_.back().begin());
  }
  int sum() const {
    int all = 0;
    for (const auto &at : where_)
      all += *at;
    return all;
  }

private:
  std::vector<std::list<int>> rows_;
  std::vector<std::list<int>::iterator> where_;
};
int main(int argc, char **) {
  Book first;
  for (int id = 1; id < 20; ++id)
    first.add(id, id % 5);
  Book book = std::move(first);
  int sum = 0;
  for (int id = 1; id < 20; ++id)
    sum += book.get(id);
  Rows rows;
  for (int id = 1; id < 20; ++id)
    rows.add(id);
  if (argc > 1) {
    book.drop(2);
    sum += book.get(7);
  }
  return sum == 190 && rows.sum() == 190 ? 0 : 1;
}
