// RFC 0060: weavec::cell<T>, a value the owners in one thread change. The
// rules treat its views as any library's: a view ends with its cell, a
// reference with the view it came from, and a cell is not for two threads,
// `const` or not.
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe %s
// RUN: not %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -ferror-limit=0 -DREJECTED %s 2>&1 | FileCheck %s
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <variant>
#include <vector>
#include <weavec/cell.h>

struct List;
struct Scope;
using ListPtr = std::shared_ptr<weavec::cell<List>>;
using ScopePtr = std::shared_ptr<weavec::cell<Scope>>;
using Value = std::variant<double, std::string, ListPtr>;
struct List {
  std::vector<Value> items;
};
struct Scope {
  explicit Scope(ScopePtr outer) : outer(std::move(outer)) {}
  std::map<std::string, Value> names;
  ScopePtr outer;
};

Value find(ScopePtr scope, const std::string &name) {
  while (scope != nullptr) {
    const auto here = scope->read();
    if (const auto at = here->names.find(name); at != here->names.end())
      return at->second;
    ScopePtr outer = here->outer;
    scope = std::move(outer);
  }
  return 0.0;
}
void define(const ScopePtr &scope, std::string name, Value value) {
  scope->write()->names.insert_or_assign(std::move(name), std::move(value));
}
void push(const ListPtr &list, Value value) {
  list->write()->items.push_back(std::move(value));
}
void copyAll(const ListPtr &from, const ListPtr &to) {
  const auto items = from->read();
  for (const Value &each : items->items)
    push(to, each);
}
void doubleAll(const ListPtr &list) {
  const auto items = list->write();
  for (Value &each : items->items)
    if (double *number = std::get_if<double>(&each))
      *number *= 2;
}
thread_local weavec::cell<int> uses;
int used() {
  uses.set(uses.get() + 1);
  return uses.get();
}
void give(std::unique_ptr<weavec::cell<int>> counter) {
  std::thread worker([mine = std::move(counter)] { mine->set(1); });
  worker.join();
}

#ifdef REJECTED
using Texts = weavec::cell<std::vector<std::string>>;

std::size_t temporary(const std::shared_ptr<Texts> &texts) {
  const std::string &first = texts->read()->front();
  // CHECK: [[#@LINE+1]]:10: error: 'first' points into a temporary 'reader', which was destroyed at the end of its statement [weavec-safe:stale-borrow]
  return first.size();
}
std::size_t dropped(std::shared_ptr<Texts> texts) {
  const auto view = texts->read();
  texts.reset();
  // CHECK: [[#@LINE+1]]:10: error: 'view' points into 'texts', which 'reset' may have changed [weavec-safe:stale-borrow]
  return view->size();
}
std::size_t grown(const std::shared_ptr<Texts> &texts) {
  const auto view = texts->write();
  const std::string &first = view->front();
  view->push_back("more");
  // CHECK: [[#@LINE+1]]:10: error: 'first' points into 'view', which 'push_back' may have changed [weavec-safe:stale-borrow]
  return first.size();
}
std::string &returned(const std::shared_ptr<Texts> &texts) {
  const auto view = texts->write();
  // CHECK: [[#@LINE+1]]:3: error: what is returned points into 'view', which does not outlive the function [weavec-safe:escape]
  return view->front();
}
void sent(std::shared_ptr<Texts> texts) {
  // CHECK: [[#@LINE+1]]:24: error: {{.*}} [weavec-safe:thread-send]
  std::jthread worker([texts] { texts->write()->clear(); });
}
void sentConst(std::shared_ptr<const Texts> texts) {
  // CHECK: [[#@LINE+1]]:24: error: {{.*}} [weavec-safe:thread-send]
  std::jthread worker([texts] { texts->write()->clear(); });
}
void sentView(const Texts &texts) {
  const auto view = texts.read();
  std::jthread worker([view] { (void)view->size(); });
  // CHECK: [[#@LINE+1]]:22: error: {{.*}} [weavec-safe:thread-lent]
  const auto again = texts.read();
}
// CHECK: [[#@LINE+1]]:13: error: every thread can reach the global 'everyone'{{.*}} [weavec-safe:thread-share]
const Texts everyone;
std::size_t everyones() { return everyone.read()->size(); }
#endif
