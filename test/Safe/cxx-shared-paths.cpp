// RFC 0047 §5.2 (W): an object is reached through a shared
// pointer however the pointer was reached: a member, an element, what
// `std::get` or `std::get_if` gives, an iterator, the result of a function.
// RUN: %weavec_cxx -std=c++23 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>
#include <weavec.h>

struct List;
using Value = std::variant<double, std::string, std::shared_ptr<List>>;
struct List {
  std::vector<Value> items;
};

void getIf(Value &value) {
  if (const auto *list = std::get_if<std::shared_ptr<List>>(&value))
    (*list)->items.push_back(1.0); // expected-error {{is reached through a 'std::shared_ptr', and 'push_back' may change what it owns [weavec-safe:owner-path]}}
}
void get(Value &value) {
  std::get<std::shared_ptr<List>>(value)->items.clear(); // expected-error {{is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
}
void bound(Value &value) {
  auto &items = std::get<std::shared_ptr<List>>(value)->items;
  items.clear(); // expected-error {{'items' is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
}
void element(std::vector<std::shared_ptr<List>> &lists) {
  lists[0]->items.clear(); // expected-error {{is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
}
void each(std::vector<std::shared_ptr<List>> &lists) {
  for (const auto &list : lists)
    list->items.clear(); // expected-error {{'list->items' is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
}
void iterator(std::map<int, std::shared_ptr<List>> &lists) {
  const auto found = lists.find(1);
  if (found != lists.end())
    found->second->items.clear(); // expected-error {{is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
}
void optional(std::optional<std::shared_ptr<List>> &list) {
  if (list)
    (*list)->items.clear(); // expected-error {{is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
}
void pointer(const std::shared_ptr<List> &shared) {
  List *list = shared.get();
  list->items.clear(); // expected-error {{'list->items' is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
}

// A function that hands out what it holds through a shared pointer.
struct Holder {
  std::shared_ptr<List> list = std::make_shared<List>();
  List &get() { return *list; }
};
void result(Holder &holder) {
  holder.get().items.clear(); // expected-error {{is reached through a 'std::shared_ptr', and 'clear' may change what it owns [weavec-safe:owner-path]}}
}

// What the program owns alone, or replaces whole, or changes in an aliased
// class, is changed through any of these.
void alone(std::vector<std::unique_ptr<List>> &lists) {
  for (auto &list : lists)
    list->items.clear();
  lists[0]->items.clear();
}
void replaced(Value &value) {
  if (auto *list = std::get_if<std::shared_ptr<List>>(&value))
    *list = std::make_shared<List>();
}
std::size_t read(const Value &value) {
  const auto *list = std::get_if<std::shared_ptr<List>>(&value);
  return list == nullptr ? 0 : (*list)->items.size();
}
struct WEAVEC_ALIASED Names {
  std::vector<std::string> all;
};
void aliased(std::variant<int, std::shared_ptr<Names>> &value) {
  if (const auto *names = std::get_if<std::shared_ptr<Names>>(&value))
    (*names)->all.push_back("x");
}
Value fresh() {
  auto list = std::make_shared<List>();
  list->items.push_back(1.0);
  return list;
}
