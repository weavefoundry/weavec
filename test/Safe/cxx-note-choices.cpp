// RFC 0049 (amendment): a note proposes what can be done: WEAVEC_ALIASED only
// for a class that can have it, `weavec::cell` for what others share, and
// not WEAVEC_GUARDED where the rule has another way.
// RUN: not %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 %s 2>&1 | FileCheck %s
#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>
#include <weavec.h>

// CHECK-NOT: WEAVEC_GUARDED

using Value = std::variant<double, std::string>;
struct Env {
  std::map<std::string, Value> values;
  Env *outer = nullptr;
  void set() { outer->values.clear(); }
  // CHECK: 'this->outer->values' is reached through a pointer kept in memory
  // CHECK-NOT: note: choice
  // CHECK: note: hold it by a 'std::shared_ptr' and put what changes in a 'weavec::cell<...>' (weavec/cell.h); or own it
};
struct Node {
  std::vector<int> values;
  Node *next = nullptr;
  void set() { next->values.clear(); }
  // CHECK: 'this->next->values' is reached through a pointer kept in memory
  // CHECK: note: choice: declare 'Node' WEAVEC_ALIASED if its objects are changed through pointers other objects keep
};
void share(const std::shared_ptr<Env> &env) {
  env->values.clear();
  // CHECK: 'env->values' is reached through a 'std::shared_ptr'
  // CHECK-NOT: note: choice
  // CHECK: note: share it as a 'std::shared_ptr<weavec::cell<Env>>' (weavec/cell.h): 'env->write()->values' changes it and 'env->read()' reads it, which is checked when it runs; or replace the whole object
}
class WEAVEC_ALIASED Kept {
  Value value_;
  // CHECK: 'Kept' is WEAVEC_ALIASED and owns 'value_', whose contents change type in place
  // CHECK: note: keep it in a 'std::shared_ptr<const Value>', in which a change puts a new one; or drop WEAVEC_ALIASED, share the object by 'std::shared_ptr', and put what changes in a 'weavec::cell<...>'
};
class Watched {
  Value value_;

public:
  void join(std::vector<Watched *> &all) { all.push_back(this); }
  // CHECK: 'this' is kept by 'push_back'
  // CHECK: note: fix (certain): declare it 'void join(std::vector<Watched *> &all) WEAVEC_ESCAPES'
};
int *raw() { return new int(1); }
// CHECK: [weavec-safe:raw-owner]
struct Holder {
  std::vector<std::vector<int>> rows;
};
void loop(Holder &holder) {
  for (auto &row : holder.rows) {
    holder.rows.emplace_back();
    row.clear();
  }
  // CHECK: the loop over 'holder.rows' continues after 'emplace_back' may have changed 'holder.rows'
}
thread_local std::vector<int> Scratch;
void scratch() { Scratch.push_back(1); }
// CHECK: 'Scratch' is a global
struct Lines {
  std::vector<std::string> lines;
  std::string name;
};
void both(std::vector<std::string> &lines, Lines &log);
void whole(Lines &log) { both(log.lines, log); }
// CHECK: 'log' holds 'log.lines', which 'both' may change
// CHECK: note: leave out 'log.lines', which 'both' reaches through 'log'; or let 'both' take only the other members it uses, not all of 'log'
