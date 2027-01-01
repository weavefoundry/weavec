// RFC 0045 amendment 33: characters that the library makes a string of, in a
// container, a pair or an optional, are a text, checked where safe code gives
// them: an array, a pointer, or one that is inside a pair, a tuple, an optional
// or an object that is converted to it. None of them has a zero here.
// RUN: %weavec_cxx -std=c++20 -O2 -g -w -fweavec-safe %s -o %t
// RUN: %t 2>&1 | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t array 2>&1 | FileCheck %s
// RUN: not --crash %t pointer 2>&1 | FileCheck %s
// RUN: not --crash %t pair 2>&1 | FileCheck %s
// RUN: not --crash %t unique 2>&1 | FileCheck %s
// RUN: not --crash %t assigned 2>&1 | FileCheck %s
// RUN: not --crash %t key 2>&1 | FileCheck %s
// RUN: not --crash %t compared 2>&1 | FileCheck %s
// RUN: not --crash %t erased 2>&1 | FileCheck %s
// RUN: not --crash %t tuple 2>&1 | FileCheck %s
// RUN: not --crash %t applied 2>&1 | FileCheck %s
// RUN: not --crash %t optional 2>&1 | FileCheck %s
// RUN: not --crash %t converted 2>&1 | FileCheck %s
// RUN: %weavec_cxx -std=c++20 -O1 -g -w -fweavec-safe -fweavec-checks=verify %s -o %t.verify
// RUN: %t.verify 2>&1 | FileCheck %s --check-prefix=FINE
// CHECK: weavec: unterminated-string
// FINE-NOT: weavec
// FINE: 3 1 4 yes
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

struct Record {
  char name[4];
  char rest[12];
};
struct Shown {
  const char *text = nullptr;
  operator const char *() const { return text; }
};

static void fill(Record &record) {
  for (char &each : record.name)
    each = 'a';
  for (char &each : record.rest)
    each = 'b';
}

static std::size_t run(std::string_view what, const Record &r) {
  const char *first = r.name;
  if (what == "array") {
    std::vector<std::string> names;
    names.emplace_back(r.name);
    return names[0].size();
  }
  if (what == "pointer") {
    std::vector<std::string> names;
    names.emplace_back(first);
    return names[0].size();
  }
  if (what == "pair") {
    const std::pair<std::string, int> pair{r.name, 1};
    return pair.first.size();
  }
  if (what == "unique")
    return std::make_unique<std::string>(r.name)->size();
  if (what == "assigned") {
    std::optional<std::string> name;
    name = r.name;
    return name->size();
  }
  if (what == "key") {
    std::map<std::string, int> numbers;
    numbers.emplace(r.name, 1);
    return numbers.begin()->first.size();
  }
  if (what == "compared") {
    const std::optional<std::string> name = "a";
    return name == r.name ? 1 : 0;
  }
  if (what == "erased") {
    std::vector<std::string> names{"a", "b"};
    return std::erase(names, r.name);
  }
  if (what == "tuple") {
    const auto given = std::make_tuple(first, 1);
    const std::tuple<std::string, int> made = given;
    return std::get<0>(made).size();
  }
  if (what == "applied") {
    const auto given = std::make_tuple(first);
    return std::make_from_tuple<std::string>(given).size();
  }
  if (what == "optional") {
    const std::optional<const char *> given = first;
    const std::optional<std::string> made = given;
    return made->size();
  }
  if (what == "converted") {
    std::vector<std::string> names;
    names.emplace_back(Shown{first});
    return names[0].size();
  }
  // What is given as a text with a zero, or as bytes, is right.
  const char word[] = "abc";
  std::vector<std::string> names;
  names.emplace_back(word);
  names.emplace_back("d");
  const std::pair<std::string, int> pair{word, 1};
  std::vector<std::string_view> views;
  views.push_back(names[0]);
  std::printf("%zu %zu %zu %s\n", views[0].size(), names[1].size(),
              std::size(r.name), pair.first == word ? "yes" : "no");
  return 0;
}

int main(int argc, char **argv) {
  auto record = std::make_unique<Record>();
  fill(*record);
  std::printf("%zu\n", run(argc > 1 ? argv[1] : "", *record));
}
