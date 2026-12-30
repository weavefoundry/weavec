// RFC 0049, amendment 33: `State *current_` beside the map that owns the states:
// what it points to is the object's own, and is no borrow of the machine's
// caller's, so the fix is WEAVEC_ESCAPES on what 'enter' is given.
// RUN: not %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe %s 2>&1 | FileCheck %s
// CHECK: 'enter' only borrows it [weavec-safe:escape]
// CHECK: note: fix (certain): declare it 'State &WEAVEC_ESCAPES target'
// CHECK-NOT: WEAVEC_BORROWED
#include <map>
#include <memory>
#include <string>
#include <weavec.h>
struct State {
  std::string name;
  int runs = 0;
};
class Machine {
public:
  void add(const std::string &n) { states_[n] = std::make_unique<State>(); }
  void enter(State &target) { current_ = &target; }
  void start(const std::string &n) {
    if (auto at = states_.find(n); at != states_.end())
      enter(*at->second);
  }

private:
  std::map<std::string, std::unique_ptr<State>> states_;
  State *current_ = nullptr;
};
int main() {
  Machine m;
  m.add("a");
  m.start("a");
  return 0;
}
