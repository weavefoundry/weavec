// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

// RFC 0053, amendment 124, and RFC 0068, amendment 2: a class that keeps
// iterators into its own list (an LRU cache) borrows nothing else by them.

#include <list>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

#include <weavec.h>

class WEAVEC_ALIASED File {
public:
  int read() { return ++reads_; }

private:
  int reads_ = 0;
};

class Pool {
public:
  explicit Pool(File &file) : file_(&file) {}
  Pool(File &file, std::list<int>::iterator first) : file_(&file) { by_id_.emplace(0, first); }
  int get() const { return file_->read(); }
  int first() const { return *by_id_.at(0); }

private:
  File *file_;
  std::list<int> frames_;
  std::unordered_map<int, std::list<int>::iterator> by_id_;
};

// The pool refers to a member beside it, of an aliased class.
class WEAVEC_ALIASED Storage {
public:
  Storage() : pool_(file_) {}
  Storage(const Storage &) = delete;
  Storage &operator=(const Storage &) = delete;

private:
  File file_;
  Pool pool_;
};

// A tree with a pointer to the storage keeps no key that it is given.
class Tree {
public:
  explicit Tree(Storage &storage) : storage_(&storage) {}
  bool insert(std::span<const std::byte> key);

private:
  Storage *storage_;
};
std::vector<std::byte> make_key(int x);
struct Table {
  Tree tree;
  void add(int x) { tree.insert(make_key(x)); }
};

// But the pool may keep an iterator into a list that is not its own.
int other_list(File &file) {
  std::optional<Pool> pool;
  {
    std::list<int> frames{1};
    pool.emplace(file, frames.begin());
  }
  return pool->first(); // expected-error {{'pool' points into 'frames', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
class Beside {
public:
  Beside() : frames_{1}, pool_(file_, frames_.begin()) {} // expected-error {{'pool_' would point into 'file_', a part of the same object [weavec-safe:escape]}} expected-error {{'this' is kept by 'Pool', and 'Beside' only borrows it [weavec-safe:escape]}}

private:
  File file_;
  std::list<int> frames_;
  Pool pool_;
};
