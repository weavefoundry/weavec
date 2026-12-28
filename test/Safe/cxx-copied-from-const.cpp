// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0046 amendment 54: what the library copies out of an object that is only
// read is not written, though it is taken by a reference that is not to 'const'.
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

struct Node {
  long n;
  int id;
  std::string name;
};
using Ptr = std::unique_ptr<Node>;

bool byPair(const Ptr &a, const Ptr &b) {
  return std::pair(a->n, a->name) > std::pair(b->n, b->name);
}
bool byMade(const Ptr &a, const Ptr &b) {
  return std::make_pair(a->n, a->id) < std::make_pair(b->n, b->id);
}
bool byTuple(const Ptr &a, const Ptr &b) {
  return std::tuple(a->n, a->id, a->name) < std::tuple(b->n, b->id, b->name);
}
bool byTie(const Ptr &a, const Ptr &b) {
  return std::tie(a->n, a->id) < std::tie(b->n, b->id);
}
void list(const Ptr &a, std::vector<std::pair<long, std::string>> &out,
          std::map<std::string, int> &ids) {
  out.emplace_back(a->n, a->name);
  ids.try_emplace(a->name, a->id);
  ids.emplace(a->name, a->id);
}
struct Reads {
  long n;
  std::string name;
  Reads(long given, const std::string &text) : n(given), name(text) {}
};
std::unique_ptr<Reads> make(const Ptr &a) {
  return std::make_unique<Reads>(a->n, a->name);
}

// A reference that is kept, and a constructor that writes.
void ties(const Ptr &a) { std::get<0>(std::tie(a->n, a->id)) = 4; } // expected-error {{'a' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
void pairOf(const Ptr &a) {
  std::pair<long &, int &> both(a->n, a->id); // expected-error {{'a' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
  both.first = 4;
}
struct Writes {
  explicit Writes(std::string &text) { text.clear(); }
};
std::unique_ptr<Writes> clears(const Ptr &a) {
  return std::make_unique<Writes>(a->name); // expected-error {{'a' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
}
void clearsAll(const Ptr &a, std::vector<Writes> &out) {
  out.emplace_back(a->name); // expected-error {{'a' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
}
void swaps(const Ptr &a, long &b) { std::swap(a->n, b); } // expected-error {{'a' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
void calls(const Ptr &a) {
  std::invoke([](long &n) { n = 3; }, a->n); // expected-error {{'a' is 'const' here, and what it points to is written [weavec-safe:owner-path]}}
}
