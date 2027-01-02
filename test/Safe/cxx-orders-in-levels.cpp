// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053, amendment 234: iterators of lists that are in a map or a vector stay
// with their elements: the object that has both may keep them, and be moved, but
// not copied.
#include <list>
#include <map>
#include <unordered_map>
#include <vector>
#include <utility>
#include <weavec.h>
class Book {
public:
  void add(int id, int price) { rest(bids_, id, price); }
  void add2(int id, int price) { auto &l = bids_[price]; l.push_back(id); where_[id] = std::prev(l.end()); }
  bool cancel(int id, int price) {
    auto at = where_.find(id);
    if (at == where_.end()) return false;
    auto level = bids_.find(price);
    if (level == bids_.end()) return false;
    level->second.erase(at->second);
    where_.erase(at);
    return true;
  }
  void drop(int price) { bids_.erase(price); }
  int get(int id) const { auto at = where_.find(id); return at == where_.end() ? 0 : *at->second; }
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
  void add(int id) { rows_.emplace_back(); rows_.back().push_back(id); last_ = rows_.back().begin(); }
  int last() const { return *last_; }
private:
  std::vector<std::list<int>> rows_;
  std::list<int>::iterator last_;
};
int copies() { Book a; a.add(1, 2); Book b = a; return b.get(1); } // expected-error {{the copy of a 'Book' keeps iterators into the one it is copied from [weavec-safe:escape]}}
int moves() { Book a; a.add(1, 2); Book b = std::move(a); return b.get(1); }
int assigns(Book &x, const Book &y) { x = y; return x.get(1); } // expected-error {{the copy of a 'Book' keeps iterators into the one it is copied from [weavec-safe:escape]}}
int main(int argc, char **) {
  Book b; b.add(1, 5); b.add2(2, 5); b.cancel(1, 5);
  int r = b.get(2) + moves();
  Rows rows; for (int i = 1; i < 9; ++i) rows.add(i);
  r += rows.last();
  if (argc > 1) { b.drop(5); r += b.get(2); }
  return r - 11;
}
