// RFC 0059 §3: a function that uses the members of a locked class and takes
// no lock is one cause, whatever it uses.
// RUN: not %weavec check %s -- -std=c++20 | FileCheck %s

#include <mutex>
#include <vector>

class Store {
public:
  void add(int value) {
    std::scoped_lock lock(mutex);
    put(value);
  }
  void put(int value) {
    items.push_back(value);
    total += value;
    ++count;
  }

private:
  std::mutex mutex;
  std::vector<int> items;
  int total = 0;
  int count = 0;
};

// CHECK: check-causes.cpp:[[#@LINE-12]]:5: error: 'items' is used without a lock on 'mutex' [weavec-safe:lock-held]
// CHECK: note: also at {{.*}}check-causes.cpp:[[#@LINE-12]]:5, [[#@LINE-11]]:7
// CHECK: weavec: 3 errors from 1 cause in 1 file
