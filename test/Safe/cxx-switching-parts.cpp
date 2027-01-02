// RFC 0045 (amendment 21): what may point into storage that changes type: the
// characters of a short string, not a number beside it (a string gives no one
// its size and capacity).
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note -ferror-limit=0 %s
#include <array>
#include <list>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>
struct Slot { size_t *count = nullptr; const std::string *name = nullptr; };
struct Counts {
  std::unordered_map<std::string, size_t> all;
  std::map<std::string, int> tree;
  std::map<std::string, std::string> names;
  std::unordered_map<std::string, std::vector<int>> lists;
  std::unordered_map<std::string, std::variant<int, std::string>> mixed;
  std::unordered_map<std::string, std::optional<int>> maybe;
  size_t *hot = nullptr;
  int *leaf = nullptr;
  std::string *text = nullptr;
  std::vector<int> *list = nullptr;
  int *number = nullptr;
  const std::string *key = nullptr;
  const char *chars = nullptr;
  Slot slot;
  void a(const std::string &w) { hot = &all[w]; ++*hot; }
  void b(const std::string &w) { leaf = &tree[w]; }
  void c(const std::string &w) { text = &names[w]; }
  void d(const std::string &w) { list = &lists[w]; }
  void e(const std::string &w) { number = &std::get<int>(mixed[w]); } // expected-error {{a pointer into 'mixed', whose contents change type, is stored in 'this->number' [weavec-safe:escape]}}
  void f(const std::string &w) { number = &*maybe[w]; }
  void g(const std::string &w) { if (auto it = all.find(w); it != all.end()) hot = &it->second; }
  void h(const std::string &w) { if (auto it = all.find(w); it != all.end()) key = &it->first; }
  void i(const std::string &w) { text = &std::get<std::string>(mixed[w]); } // expected-error {{a pointer into 'mixed', whose contents change type, is stored in 'this->text' [weavec-safe:escape]}}
  void j() { chars = names.begin()->second.data(); } 
  void k(const std::string &w) { slot.count = &all[w]; }
};
