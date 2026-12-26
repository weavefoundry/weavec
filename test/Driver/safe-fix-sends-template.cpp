// RFC 0053, amendment 107: the parameter of a template takes WEAVEC_SENDS for
// the instantiations whose type hides what a callable captured; it says nothing
// of the others.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.cpp
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.cpp -- -std=c++20 | FileCheck %s --check-prefix=FIX
// FIX: 1 error before, 0 after
// RUN: FileCheck %s --input-file=%t/f.cpp
// RUN: %weavec_cxx -std=c++20 -O2 -fweavec-safe %t/f.cpp %cxx_threads -o %t/f && %t/f | FileCheck %s --check-prefix=OUT
// OUT: {{^}}7 1{{$}}
#include <cstdio>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

template <class T> class Queue {
public:
  // CHECK: {{^}}  void push(T WEAVEC_SENDS item) {
  void push(T item) {
    std::lock_guard lock(mutex_);
    items_.push_back(std::move(item));
  }
  T pop() {
    std::lock_guard lock(mutex_);
    T item = std::move(items_.back());
    items_.pop_back();
    return item;
  }

private:
  std::mutex mutex_;
  std::vector<T> items_;
};

int main() {
  Queue<int> numbers;
  Queue<std::function<int()>> tasks;
  numbers.push(1);
  tasks.push([n = 7] { return n; });
  std::printf("%d %d\n", tasks.pop()(), numbers.pop());
}
