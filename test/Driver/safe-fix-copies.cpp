// RFC 0053 amendment 83: a class whose callables capture the object they are
// kept in is not copied: `weavec fix` deletes its copy operations, once for
// all of them. So is not one that keeps views into its own parts (amendment
// 84).
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.cpp
// RUN: cd %t && not env WEAVEC_CACHE_DIR=%t/cache %weavec check f.cpp -- -std=c++20 > %t/check
// RUN: FileCheck %s --input-file=%t/check --check-prefix=ERRORS
// ERRORS: f.cpp:[[@LINE+29]]:25: error: the lambda is kept by 'this->commands_["tick"]' and captures 'this' [weavec-safe:escape]
// ERRORS: note: fix (likely): write 'Clock(const Clock &) = delete; Clock &operator=(const Clock &) = delete;', so that no copy of a 'Clock' keeps a callable that uses another one
// ERRORS: note: also at f.cpp:
// ERRORS: the callable that initializes 'onRing' is kept by it and captures 'this'
// ERRORS: 'this->ids_' would point into 'names_', a part of the same object
// ERRORS: note: fix (likely): write 'Interner(const Interner &) = delete; Interner &operator=(const Interner &) = delete;', so that no copy of a 'Interner' keeps views into another one
// ERRORS: weavec: 4 errors from 3 causes in 1 file
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.cpp -- -std=c++20 | FileCheck %s --check-prefix=FIX
// FIX: 4 errors before, 0 after
// RUN: FileCheck %s --input-file=%t/f.cpp
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %t/f.cpp -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %t/f.cpp -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// OUT: {{^}}ticks 2, rung 1, ids 0 1 0{{$}}
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>

// CHECK-LABEL: class Clock {
class Clock {
public:
  // CHECK: {{^}}  explicit Clock(int first) : ticks_(first) {
  // CHECK: {{^}}  }
  // CHECK-NEXT: {{^}}  Clock(const Clock &) = delete;
  // CHECK-NEXT: {{^}}  Clock &operator=(const Clock &) = delete;
  explicit Clock(int first) : ticks_(first) {
    commands_["tick"] = [this] { ++ticks_; };
    commands_["reset"] = [this] { ticks_ = 0; };
  }
  void run(const std::string &name) { commands_.at(name)(); }
  int ticks() const { return ticks_; }

private:
  int ticks_;
  std::map<std::string, std::function<void()>> commands_;
};
// CHECK: {{^}}struct Bell {
// CHECK-NEXT: {{^}}  Bell() = default;
// CHECK-NEXT: {{^}}  Bell(const Bell &) = delete;
// CHECK-NEXT: {{^}}  Bell &operator=(const Bell &) = delete;
struct Bell {
  int rung = 0;
  std::function<void()> onRing = [this] { ++rung; };
};
// CHECK: {{^}}class Interner {
// CHECK-NEXT: {{^}}public:
// CHECK-NEXT: {{^}}  Interner() = default;
// CHECK-NEXT: {{^}}  Interner(const Interner &) = delete;
// CHECK-NEXT: {{^}}  Interner &operator=(const Interner &) = delete;
class Interner {
public:
  int id(std::string_view name) {
    if (const auto it = ids_.find(name); it != ids_.end())
      return it->second;
    const std::string &kept = names_.emplace_back(name);
    ids_.emplace(kept, static_cast<int>(ids_.size()));
    return ids_.at(name);
  }

private:
  std::deque<std::string> names_;
  std::unordered_map<std::string_view, int> ids_;
};
int main() {
  Clock clock(9);
  for (const char *name : {"reset", "tick", "tick"})
    clock.run(name);
  Bell bell;
  bell.onRing();
  Interner names;
  const int x = names.id("x");
  const int y = names.id("y");
  std::printf("ticks %d, rung %d, ids %d %d %d\n", clock.ticks(), bell.rung, x,
              y, names.id("x"));
}
