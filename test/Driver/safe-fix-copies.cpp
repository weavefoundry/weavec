// RFC 0053 amendment 83: a class whose callables capture the object they are
// kept in is not copied: `weavec fix` deletes its copy operations, once for
// all of them.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.cpp
// RUN: cd %t && not env WEAVEC_CACHE_DIR=%t/cache %weavec check f.cpp -- -std=c++20 > %t/check
// RUN: FileCheck %s --input-file=%t/check --check-prefix=ERRORS
// ERRORS: f.cpp:[[@LINE+24]]:25: error: the lambda is kept by 'this->commands_["tick"]' and captures 'this' [weavec-safe:escape]
// ERRORS: note: fix (likely): write 'Clock(const Clock &) = delete; Clock &operator=(const Clock &) = delete;', so that no copy of a 'Clock' keeps a callable that uses another one
// ERRORS: note: also at f.cpp:
// ERRORS: the callable that initializes 'onRing' is kept by it and captures 'this'
// ERRORS: weavec: 3 errors from 2 causes in 1 file
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.cpp -- -std=c++20 | FileCheck %s --check-prefix=FIX
// FIX: 3 errors before, 0 after
// RUN: FileCheck %s --input-file=%t/f.cpp
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %t/f.cpp -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe -fweavec-safe-checks=full %t/f.cpp -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// OUT: {{^}}ticks 2, rung 1{{$}}
#include <cstdio>
#include <functional>
#include <map>
#include <string>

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
int main() {
  Clock clock(9);
  for (const char *name : {"reset", "tick", "tick"})
    clock.run(name);
  Bell bell;
  bell.onRing();
  std::printf("ticks %d, rung %d\n", clock.ticks(), bell.rung);
}
