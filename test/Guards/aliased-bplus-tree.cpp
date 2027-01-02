// RFC 0068, amendment 12: a B+ tree in Safe C++. Its nodes are owned by
// std::unique_ptr, its leaves refer to one another, and a node that is full
// gives half of its children to a new one.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t
// RUN: %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe %s -o %t.0
// RUN: %t.0 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.f
// RUN: %t.f | FileCheck %s
#include <algorithm>
#include <cassert>
#include <cstddef>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>
#include <weavec.h>

template <class K, class V, std::size_t Order = 4, class Less = std::less<K>>
class BPlusTree {
  struct Leaf;
  struct Inner;
  using Node = std::variant<std::unique_ptr<Leaf>, std::unique_ptr<Inner>>;
  struct WEAVEC_ALIASED Leaf {
    std::vector<std::pair<K, V>> items;
    Leaf *next = nullptr;
  };
  struct Inner {
    std::vector<K> keys;
    std::vector<Node> kids;
  };
  struct Split {
    K key;
    Node right;
  };

public:
  class iterator {
  public:
    using value_type = std::pair<K, V>;
    using difference_type = std::ptrdiff_t;
    using reference = const value_type &;
    using pointer = const value_type *;
    using iterator_category = std::forward_iterator_tag;
    iterator() = default;
    iterator(const Leaf *leaf, std::size_t at) : leaf_(leaf), at_(at) {
      settle();
    }
    reference operator*() const { return leaf_->items[at_]; }
    pointer operator->() const { return &leaf_->items[at_]; }
    iterator &operator++() {
      ++at_;
      settle();
      return *this;
    }
    iterator operator++(int) {
      iterator old = *this;
      ++*this;
      return old;
    }
    bool operator==(const iterator &) const = default;

  private:
    void settle() {
      while (leaf_ && at_ >= leaf_->items.size()) {
        leaf_ = leaf_->next;
        at_ = 0;
      }
    }
    const Leaf *leaf_ = nullptr;
    std::size_t at_ = 0;
  };

  BPlusTree() : root_(std::make_unique<Leaf>()) {
    first_ = std::get<0>(root_).get();
  }

  bool insert(K key, V value) {
    bool added = false;
    if (std::optional<Split> split =
            insert(root_, std::move(key), std::move(value), added)) {
      auto top = std::make_unique<Inner>();
      top->keys.push_back(std::move(split->key));
      top->kids.push_back(std::move(root_));
      top->kids.push_back(std::move(split->right));
      root_ = std::move(top);
    }
    size_ += added;
    return added;
  }

  const V *find(const K &key) const {
    const Leaf &leaf = leafFor(key);
    auto it = std::lower_bound(
        leaf.items.begin(), leaf.items.end(), key,
        [this](const auto &item, const K &k) { return less_(item.first, k); });
    return it != leaf.items.end() && !less_(key, it->first) ? &it->second
                                                            : nullptr;
  }

  iterator lower_bound(const K &key) const {
    const Leaf &leaf = leafFor(key);
    auto it = std::lower_bound(
        leaf.items.begin(), leaf.items.end(), key,
        [this](const auto &item, const K &k) { return less_(item.first, k); });
    return iterator(&leaf, static_cast<std::size_t>(it - leaf.items.begin()));
  }
  iterator begin() const { return iterator(first_, 0); }
  iterator end() const { return {}; }
  std::size_t size() const { return size_; }

  int depth() const {
    int depth = 1;
    const Node *node = &root_;
    while (const auto *inner = std::get_if<1>(node)) {
      node = &(*inner)->kids.front();
      ++depth;
    }
    return depth;
  }

private:
  std::size_t childFor(const Inner &inner, const K &key) const {
    auto it =
        std::upper_bound(inner.keys.begin(), inner.keys.end(), key, less_);
    return static_cast<std::size_t>(it - inner.keys.begin());
  }

  const Leaf &leafFor(const K &key) const {
    const Node *node = &root_;
    while (const auto *inner = std::get_if<1>(node))
      node = &(*inner)->kids[childFor(**inner, key)];
    return *std::get<0>(*node);
  }

  std::optional<Split> insert(Node &node, K key, V value, bool &added) {
    if (auto *leaf = std::get_if<0>(&node))
      return insertLeaf(**leaf, std::move(key), std::move(value), added);
    Inner &inner = *std::get<1>(node);
    const std::size_t at = childFor(inner, key);
    std::optional<Split> split =
        insert(inner.kids[at], std::move(key), std::move(value), added);
    if (!split)
      return std::nullopt;
    inner.keys.insert(inner.keys.begin() + static_cast<std::ptrdiff_t>(at),
                      std::move(split->key));
    inner.kids.insert(inner.kids.begin() + static_cast<std::ptrdiff_t>(at) + 1,
                      std::move(split->right));
    if (inner.kids.size() <= Order)
      return std::nullopt;
    const auto middle = static_cast<std::ptrdiff_t>(inner.keys.size() / 2);
    auto right = std::make_unique<Inner>();
    K up = std::move(inner.keys[static_cast<std::size_t>(middle)]);
    right->keys.assign(std::make_move_iterator(inner.keys.begin() + middle + 1),
                       std::make_move_iterator(inner.keys.end()));
    right->kids.assign(std::make_move_iterator(inner.kids.begin() + middle + 1),
                       std::make_move_iterator(inner.kids.end()));
    inner.keys.erase(inner.keys.begin() + middle, inner.keys.end());
    inner.kids.erase(inner.kids.begin() + middle + 1, inner.kids.end());
    return Split{std::move(up), std::move(right)};
  }

  std::optional<Split> insertLeaf(Leaf &leaf, K key, V value, bool &added) {
    auto it = std::lower_bound(
        leaf.items.begin(), leaf.items.end(), key,
        [this](const auto &item, const K &k) { return less_(item.first, k); });
    if (it != leaf.items.end() && !less_(key, it->first)) {
      it->second = std::move(value);
      return std::nullopt;
    }
    leaf.items.emplace(it, std::move(key), std::move(value));
    added = true;
    if (leaf.items.size() <= Order)
      return std::nullopt;
    const auto middle = static_cast<std::ptrdiff_t>(leaf.items.size() / 2);
    auto right = std::make_unique<Leaf>();
    right->items.assign(std::make_move_iterator(leaf.items.begin() + middle),
                        std::make_move_iterator(leaf.items.end()));
    leaf.items.erase(leaf.items.begin() + middle, leaf.items.end());
    right->next = leaf.next;
    leaf.next = right.get();
    K up = right->items.front().first;
    return Split{std::move(up), std::move(right)};
  }

  Node root_;
  Leaf *first_ = nullptr;
  std::size_t size_ = 0;
  [[no_unique_address]] Less less_;
};

int main() {
  BPlusTree<std::string, int> words;
  const char *text[] = {"pear",  "fig",   "apple", "kiwi",  "plum",
                        "lime",  "date",  "fig",   "melon", "grape",
                        "peach", "olive", "nut",   "bean"};
  int n = 0;
  for (const char *word : text)
    if (!words.insert(word, n++))
      std::cout << "again: " << word << '\n';
  for (const auto &[word, at] : words)
    std::cout << word << ':' << at << ' ';
  std::cout << "\n"
            << words.size() << " words, depth " << words.depth() << '\n';
  for (auto it = words.lower_bound("f"); it != words.end() && it->first < "n";
       ++it)
    std::cout << it->first << ' ';
  std::cout << '\n';
  if (const int *at = words.find("plum"))
    std::cout << "plum at " << *at << '\n';
  std::cout << (words.find("quince") ? "found" : "no quince") << '\n';
  BPlusTree<int, int, 8, std::greater<>> numbers;
  for (int i = 0; i < 2000; ++i)
    numbers.insert(i * 7919 % 2003, i);
  long sum = 0;
  int last = 1 << 30;
  bool ordered = true;
  for (const auto &[key, value] : numbers) {
    ordered = ordered && key < last;
    last = key;
    sum += static_cast<long>(key) * value % 97;
  }
  std::cout << numbers.size() << ' ' << numbers.depth() << ' ' << ordered << ' '
            << sum << '\n';
  std::cout << std::count_if(
                   numbers.begin(), numbers.end(),
                   [](const auto &item) { return item.second % 2 == 0; })
            << '\n';
}

// CHECK: again: fig
// CHECK-NEXT: apple:2 bean:13 date:6 fig:7 grape:9 kiwi:3 lime:5 melon:8 nut:12 olive:11 peach:10 pear:0 plum:4
// CHECK-NEXT: 13 words, depth 3
// CHECK-NEXT: fig grape kiwi lime melon
// CHECK-NEXT: plum at 4
// CHECK-NEXT: no quince
// CHECK-NEXT: 2000 5 1 95182
// CHECK-NEXT: 1000
