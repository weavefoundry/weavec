// RFC 0053, amendment 264: loops that remove the elements after an iterator,
// in each mode.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && %t | FileCheck %s
#include <algorithm>
#include <cstdio>
#include <iterator>
#include <list>
#include <map>
#include <string>
#include <vector>

struct Span {
  int begin, end;
  std::vector<std::string> labels;
  void absorb(Span &other) {
    end = std::max(end, other.end);
    for (std::string &label : other.labels)
      labels.push_back(std::move(label));
  }
};
static void merge(std::list<Span> &spans) {
  spans.sort([](const Span &a, const Span &b) { return a.begin < b.begin; });
  for (auto it = spans.begin(); it != spans.end(); ++it)
    for (auto next = std::next(it); next != spans.end();) {
      if (next->begin <= it->end) {
        it->absorb(*next);
        next = spans.erase(next);
      } else {
        ++next;
      }
    }
}
static void unique(std::vector<std::string> &words) {
  for (auto i = words.begin(); i != words.end(); ++i)
    for (auto j = i + 1; j != words.end();) {
      if (*i == *j)
        j = words.erase(j);
      else
        ++j;
    }
}
static void fold(std::map<int, std::string> &map) {
  auto first = map.begin();
  if (first == map.end())
    return;
  for (auto next = std::next(first); next != map.end(); next = map.erase(next))
    first->second += next->second;
}

int main() {
  std::list<Span> spans;
  spans.push_back({5, 9, {"the span from five to nine"}});
  spans.push_back({1, 3, {"the span from one to three"}});
  spans.push_back({20, 21, {"far away from all the others"}});
  spans.push_back({2, 5, {"the span that joins the two"}});
  spans.push_back({8, 12, {"the span at the end of them"}});
  merge(spans);
  for (const Span &span : spans)
    std::printf("%d-%d %zu %s\n", span.begin, span.end, span.labels.size(),
                span.labels.back().c_str());
  std::vector<std::string> words;
  for (int i = 0; i < 12; ++i)
    words.push_back("a word with the number " + std::to_string(i * i % 5));
  unique(words);
  for (const std::string &word : words)
    std::printf("%s\n", word.c_str());
  std::map<int, std::string> map;
  for (int i = 0; i < 5; ++i)
    map[i * 7 % 5] = "part " + std::to_string(i) + ", ";
  fold(map);
  std::printf("%zu %s\n", map.size(), map.begin()->second.c_str());
}

// CHECK: 1-12 4 the span at the end of them
// CHECK-NEXT: 20-21 1 far away from all the others
// CHECK-NEXT: a word with the number 0
// CHECK-NEXT: a word with the number 1
// CHECK-NEXT: a word with the number 4
// CHECK-NEXT: 1 part 0, part 3, part 1, part 4, part 2,
