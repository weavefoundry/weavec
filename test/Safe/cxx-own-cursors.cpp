// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0053 amendment 181: a class of the program that gives what a member points
// to as an iterator does is a view of what its constructor keeps, where every
// caller sees the constructor's body.
#include <weavec.h>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>
template <typename K, typename V> class FlatMap {
  struct Slot {
    K key;
    V value;
  };
  std::vector<std::optional<Slot>> slots_;

public:
  class const_iterator {
    const std::optional<Slot> *at_ = nullptr;
    const std::optional<Slot> *end_ = nullptr;
    void skip() {
      while (at_ != end_ && !*at_)
        ++at_;
    }

  public:
    const_iterator(const std::vector<std::optional<Slot>> &slots,
                   std::size_t at)
        : at_(slots.data() + at), end_(slots.data() + slots.size()) {
      skip();
    }
    std::pair<const K &, const V &> operator*() const {
      return {(*at_)->key, (*at_)->value};
    }
    const_iterator &operator++() {
      ++at_;
      skip();
      return *this;
    }
    bool operator==(const const_iterator &o) const { return at_ == o.at_; }
  };
  const_iterator begin() const { return {slots_, 0}; }
  const_iterator end() const { return {slots_, slots_.size()}; }
  void add(const K &key, V value) {
    slots_.push_back(Slot{key, std::move(value)});
  }
};
using Map = FlatMap<std::string, std::string>;
std::size_t right(const Map &m) {
  std::size_t n = 0;
  for (auto [k, v] : m)
    n += k.size() + v.size();
  return n;
}
std::size_t again(Map &m) {
  auto it = m.begin();
  std::size_t n = (*it).second.size();
  m.add("b", "c");
  it = m.begin();
  return n + (*it).second.size();
}
void whileWalked(Map &m) {
  for (auto [k, v] : m) // expected-error {{the loop over 'm' continues after 'add' may have changed 'm.slots_' [weavec-safe:stale-borrow]}}
    m.add(k, v); // expected-error {{'k' points into 'm', which 'add' may change [weavec-safe:call-alias]}}
}
std::size_t kept(Map &m) {
  auto it = m.begin();
  m.add("b", "c");
  return (*it).second.size(); // expected-error {{'it' points into 'm.slots_', which 'add' may have changed [weavec-safe:stale-borrow]}}
}
Map::const_iterator returned() {
  Map m;
  m.add("a", "b");
  return m.begin(); // expected-error {{'m.begin()' holds a borrow of 'm.slots_' and is returned [weavec-safe:escape]}}
}
const std::string &inside() {
  Map m;
  m.add("a", "b");
  auto it = m.begin();
  return (*it).second; // expected-error {{what is returned points into 'm.slots_', which does not outlive the function [weavec-safe:escape]}}
}
// Made with no function between.
class Lines {
  const std::string *text_;
  std::size_t at_ = 0;

public:
  explicit Lines(const std::string &text) : text_(&text) {}
  char operator*() const { return (*text_)[at_]; }
  Lines &operator++() {
    ++at_;
    return *this;
  }
};
char direct() {
  std::string s = "abc";
  Lines lines(s);
  s = "defghi"; // (The object that it points to is still there.)
  return *lines;
}
char ofTemporary(const std::string &s) {
  Lines lines(s + "x");
  return *lines; // expected-error {{'lines' points into a temporary 'std::string', which was destroyed at the end of its statement [weavec-safe:stale-borrow]}}
}
char lives(const std::string &s) {
  Lines lines(s);
  ++lines;
  return *lines;
}
