// RFC 0073 §8: what no rule sees of <weavec/task.h> stops the program, in
// every kind of build, and the report names the caller.
// RUN: %weavec_cxx -std=c++20 -g -O0 %s -o %t.o0 && %t.o0 fine
// RUN: not --crash %t.o0 twice 2>&1 | FileCheck %s --check-prefix=TWICE
// RUN: %weavec_cxx -std=c++20 -g -O2 -fweavec-safe %s -o %t.o2 && %t.o2 fine
// RUN: not --crash %t.o2 twice 2>&1 | FileCheck %s --check-prefix=TWICE
// RUN: not --crash %t.o2 empty 2>&1 | FileCheck %s --check-prefix=TWICE
// RUN: not --crash %t.o2 stuck 2>&1 | FileCheck %s --check-prefix=STUCK
#include <optional>
#include <string_view>
#include <utility>
#include <vector>
#include <weavec/task.h>

// TWICE: weavec: library-assertion at {{.*}}: a weavec::task is awaited twice, or was moved away
// TWICE: again(
// STUCK: weavec: library-assertion at {{.*}}: every weavec::task waits for another

static weavec::task<int> one() { co_return 1; }
static weavec::task<int> again(std::vector<weavec::task<int>> &from) {
  weavec::task<int> taken = std::move(from[0]);
  co_return co_await std::move(taken);
}
static weavec::task<int> stuck() {
  const weavec::channel<int> from(1);
  co_return (co_await from.receive()).value_or(2);
}

int main(int argc, char **argv) {
  const std::string_view mode = argc > 1 ? argv[1] : "fine";
  std::vector<weavec::task<int>> tasks;
  tasks.push_back(one());
  if (mode == "stuck")
    return weavec::run(stuck());
  if (mode == "empty") {
    weavec::task<int> taken = std::move(tasks[0]);
    return weavec::run(std::move(taken)) + weavec::run(again(tasks));
  }
  const int first = weavec::run(again(tasks));
  if (mode == "twice")
    return weavec::run(again(tasks));
  return first - 1;
}
