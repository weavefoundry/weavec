// RFC 0053 amendment 84: views an object keeps of its own parts, as the parts
// grow and are replaced, in each build.
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O0 -fweavec-safe %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t && %t | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-checks=verify %s -o %t && %t 2>&1 | FileCheck %s
#include <cstdio>
#include <deque>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class Interner {
public:
  Interner() = default;
  Interner(const Interner &) = delete;
  Interner &operator=(const Interner &) = delete;

  std::size_t id(std::string_view name) {
    if (const auto it = ids_.find(name); it != ids_.end())
      return it->second;
    names_.emplace_back(name);
    boxed_.push_back(std::make_unique<const std::string>(name));
    ids_.emplace(names_.back(), order_.size());
    order_.push_back(*boxed_.back());
    return order_.size() - 1;
  }
  std::string_view name(std::size_t id) const { return order_.at(id); }
  std::size_t size() const { return ids_.size(); }
  void clear() {
    ids_.clear();
    order_.clear();
    names_.clear();
    boxed_.clear();
  }

private:
  std::deque<std::string> names_;
  std::vector<std::unique_ptr<const std::string>> boxed_;
  std::unordered_map<std::string_view, std::size_t> ids_;
  std::vector<std::string_view> order_;
};
class Words {
public:
  explicit Words(std::string text) : text_(std::move(text)), rest_(text_) {}
  Words(const Words &) = delete;
  Words &operator=(const Words &) = delete;
  std::string_view next() {
    const std::string_view word = rest_.substr(0, rest_.find(' '));
    rest_.remove_prefix(std::min(word.size() + 1, rest_.size()));
    return word;
  }
  void load(std::string text) {
    rest_ = {};
    text_ = std::move(text);
    rest_ = text_;
  }

private:
  std::string text_;
  std::string_view rest_;
};

int main() {
  Interner names;
  for (int round = 0; round < 2; ++round) {
    for (int i = 0; i < 10000; ++i)
      (void)names.id("a name that is not short, number " + std::to_string(i));
    // CHECK-COUNT-2: {{^}}10000 77 'a name that is not short, number 77'{{$}}
    const std::string name(names.name(77));
    std::printf("%zu %zu '%.*s'\n", names.size(), names.id(name),
                static_cast<int>(name.size()), name.data());
    names.clear();
  }
  Words words("one two");
  std::string all;
  for (int round = 0; round < 3; ++round) {
    for (std::string_view word = words.next(); !word.empty();
         word = words.next())
      all += std::string(word) + ",";
    words.load("three four, in a text long enough for the heap");
  }
  // CHECK-NEXT: {{^}}one,two,three,four,,in,a,text,long,enough,for,the,heap,three,{{.*}}heap,{{$}}
  // CHECK-NOT: {{.}}
  std::puts(all.c_str());
}
