// RFC 0046 amendment 29: a queue of tasks another thread runs takes them by
// a WEAVEC_SENDS parameter: the fix writes it on every declaration. A class
// template's parameter of its own type is an element's: it is kept, not only
// called.
// RUN: not %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -fdiagnostics-parseable-fixits %s 2>&1 | FileCheck %s
#include <deque>
#include <functional>
#include <mutex>

class Tasks {
public:
  void push(std::function<void()> task);
  void add(int priority, std::function<void()> task) {
    std::lock_guard lock(mutex);
    tasks.push_back(std::move(task));
  }

private:
  std::mutex mutex;
  std::deque<std::function<void()>> tasks;
};

void Tasks::push(std::function<void()> task) {
  std::lock_guard lock(mutex);
  tasks.push_back(task);
}

template <class T>
class Queue {
public:
  void push(T value) {
    std::lock_guard lock(mutex);
    items.push_back(std::move(value));
  }

private:
  std::mutex mutex;
  std::deque<T> items;
};

// Nothing in it says that a thread runs what it holds.
template <class T>
struct Row {
  std::deque<T> items;
  void push(T value) { items.push_back(std::move(value)); }
};

int main() {
  Queue<std::function<void()>> queue;
  queue.push([] {});
  Row<std::function<void()>> row;
  row.push([] {});
}

// CHECK: :[[#@LINE-40]]:21: error: 'std::move(task)' is stored in 'this->tasks', which another thread may run, and what it captured is not in its type [weavec-safe:thread-send]
// CHECK: note: fix (certain): declare it 'std::function<void ()> WEAVEC_SENDS task'
// CHECK: fix-it:"{{.*}}fix-sends.cpp":{13:47-13:47}:" WEAVEC_SENDS"
// CHECK: :[[#@LINE-33]]:19: error: 'task' is stored in 'this->tasks', which another thread may run
// CHECK-DAG: fix-it:"{{.*}}fix-sends.cpp":{23:39-23:39}:" WEAVEC_SENDS"
// CHECK-DAG: fix-it:"{{.*}}fix-sends.cpp":{12:34-12:34}:" WEAVEC_SENDS"
// CHECK: :[[#@LINE-28]]:21: error: 'std::move(value)' is stored in 'this->items', which another thread may run
// CHECK: fix-it:"{{.*}}fix-sends.cpp":{31:14-31:14}:" WEAVEC_SENDS"
// CHECK-NOT: error:
// CHECK: note: 3 of 3 errors carry a fix
