// RFC 0053, amendment 263: what a call does with two objects that a test told
// apart, in each mode.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && %t | FileCheck %s
#include <cstdio>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <numeric>
#include <string>
#include <utility>
#include <vector>
#include <weavec.h>

struct Set {
  std::vector<std::string> names;
};
static void merge(Set &into, Set &from) {
  for (std::string &each : from.names)
    into.names.push_back(std::move(each));
  from.names.clear();
}

class Forest {
public:
  explicit Forest(std::size_t count) : parents_(count), sets_(count) {
    std::iota(parents_.begin(), parents_.end(), std::size_t{0});
    for (std::size_t i = 0; i < count; ++i)
      sets_[i].names.push_back("member number " + std::to_string(i) +
                               " of the forest");
  }
  std::size_t find(std::size_t i) {
    while (parents_[i] != i)
      i = parents_[i] = parents_[parents_[i]];
    return i;
  }
  bool join(std::size_t a, std::size_t b) {
    std::size_t x = find(a), y = find(b);
    if (x == y)
      return false;
    if (sets_[x].names.size() < sets_[y].names.size())
      std::swap(x, y);
    merge(sets_[x], sets_[y]);
    parents_[y] = x;
    return true;
  }
  const Set &at(std::size_t i) { return sets_[find(i)]; }

private:
  std::vector<std::size_t> parents_;
  std::vector<Set> sets_;
};

static void byKeys(std::map<std::string, Set> &m, const std::string &x,
                   const std::string &y) {
  if (x != y)
    merge(m[x], m[y]);
}
static void joinPairs(std::list<Set> &l) {
  for (auto it = l.begin(); it != l.end(); ++it)
    if (auto next = std::next(it); next != l.end() && it->names.size() == 1)
      merge(*next, *it);
}
static void joinRest(std::vector<std::unique_ptr<Set>> &v) {
  for (std::size_t i = 0; i < v.size(); ++i)
    for (std::size_t j = i + 1; j < v.size(); ++j)
      if (v[i]->names.size() == v[j]->names.size())
        merge(*v[i], *v[j]);
}
static void joinEnds(std::vector<Set> &v) {
  while (v.size() > 1) {
    merge(v[v.size() - 2], v.back());
    v.pop_back();
  }
}

struct Edge {
  std::size_t from, to;
  int weight;
};
static int span(std::vector<Set> &v, const std::vector<Edge> &edges) {
  int joined = 0;
  for (const Edge &edge : edges)
    if (edge.from != edge.to && !v[edge.to].names.empty()) {
      merge(v[edge.from], v[edge.to]);
      ++joined;
    }
  return joined;
}

int main() {
  Forest forest(8);
  int joined = 0;
  for (std::size_t i = 0; i < 8; ++i)
    for (std::size_t j = 0; j < 8; j += 2)
      joined += forest.join(i, (i * 3 + j) % 8) ? 1 : 0;
  std::printf("joined %d, %zu in one\n", joined, forest.at(5).names.size());

  std::map<std::string, Set> named;
  named["one"].names = {"a name that is long enough for the heap"};
  named["two"].names = {"another name that is on the heap", "short"};
  byKeys(named, "one", "two");
  byKeys(named, "one", "one");
  for (const auto &[key, set] : named)
    std::printf("%s: %zu\n", key.c_str(), set.names.size());

  std::list<Set> list;
  for (int i = 0; i < 5; ++i)
    list.push_back({{"the list's element number " + std::to_string(i)}});
  joinPairs(list);
  for (const Set &set : list)
    std::printf("%zu ", set.names.size());
  std::puts("");

  std::vector<std::unique_ptr<Set>> owned;
  for (int i = 0; i < 4; ++i)
    owned.push_back(std::make_unique<Set>(
        Set{{"the owned set's element number " + std::to_string(i)}}));
  joinRest(owned);
  for (const auto &set : owned)
    std::printf("%zu ", set->names.size());
  std::puts("");

  std::vector<Set> ends(list.begin(), list.end());
  joinEnds(ends);
  std::printf("%zu %s\n", ends[0].names.size(), ends[0].names.front().c_str());

  std::vector<Set> nodes(4);
  for (std::size_t i = 0; i < nodes.size(); ++i)
    nodes[i].names.push_back("the name of node number " + std::to_string(i));
  std::printf("%d ", span(nodes, {{0, 1, 3}, {1, 1, 2}, {0, 2, 1}, {3, 1, 4}}));
  std::printf("%zu\n", nodes[0].names.size());
}

// CHECK: joined 6, 4 in one
// CHECK-NEXT: one: 3
// CHECK-NEXT: two: 0
// CHECK-NEXT: 0 2 0 2 1 
// CHECK-NEXT: 2 0 2 0 
// CHECK-NEXT: 5 the list's element number 1
// CHECK-NEXT: 2 3
