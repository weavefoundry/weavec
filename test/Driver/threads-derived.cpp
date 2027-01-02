// RFC 0046, amendment 49: a safe unit takes every class derived from one whose
// objects its threads share to be safe to share, and one that another file
// defines and that is not is an error of the link, and of `weavec check`. A
// program with no threads may have it.
//
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe -c %t/counting.cpp -o %t/counting.o
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe -c %t/shared.cpp -o %t/shared.o
// RUN: not %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe %t/shared.o %t/counting.o -o %t/a 2>&1 | FileCheck %s --check-prefix=SHARE
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache not %weavec check shared.cpp counting.cpp -- -std=c++20 %cxx_threads 2>&1 | FileCheck %s --check-prefix=CHECK
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe -c %t/frozen.cpp -o %t/frozen.o
// RUN: not %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe %t/frozen.o %t/counting.o -o %t/a 2>&1 | FileCheck %s --check-prefix=FROZEN
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe -c %t/sent.cpp -o %t/sent.o
// RUN: not %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe %t/sent.o %t/counting.o -o %t/a 2>&1 | FileCheck %s --check-prefix=SEND
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe -c %t/alone.cpp -o %t/alone.o
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe %t/alone.o %t/counting.o -o %t/a
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe -c %t/moved.cpp -o %t/moved.o
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe %t/moved.o %t/counting.o -o %t/a
//
// SHARE: shared.o: error: '(anonymous namespace)::Counting' is derived from 'Handler', and is not safe to share [weavec-safe:thread-share]
// SHARE-NEXT: shared.cpp:3:{{[0-9]+}}: note: threads share a 'Handler' here, which may be of a class derived from it
// SHARE-NEXT: counting.cpp:8:{{[0-9]+}}: note: 'text_' could be changed by two threads with no lock; give the class a 'std::mutex' member, or make the member a 'std::atomic'
// CHECK: '(anonymous namespace)::Counting' is derived from 'Handler', and is not safe to share [weavec-safe:thread-share]
// FROZEN: frozen.o: error: '(anonymous namespace)::Counting' is derived from 'Handler', and is not safe to share [weavec-safe:thread-share]
// FROZEN: counting.cpp:9:{{[0-9]+}}: note: 'peeks_' is changed by its 'const' functions, with no lock
// SEND: sent.o: error: '(anonymous namespace)::Keeping' is derived from 'Task', and is not safe to send [weavec-safe:thread-send]
// SEND-NEXT: sent.cpp:4:{{[0-9]+}}: note: threads are given the owner of a 'Task' here, which may be of a class derived from it
// SEND-NEXT: counting.cpp:{{[0-9:]+}}: note: 'numbers_' leads to what another thread could change at the same time

//--- handler.h
#pragma once
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>
class Handler {
public:
  virtual ~Handler() = default;
  virtual void run() = 0;
  virtual int peek() const = 0;
};
class Task {
public:
  virtual ~Task() = default;
  virtual void run() = 0;
};
std::shared_ptr<Handler> makeCounting();
std::shared_ptr<const Handler> makeConst();
std::unique_ptr<Handler> makeOwned();
std::unique_ptr<Task> makeTask(std::shared_ptr<std::vector<int>> numbers);

//--- counting.cpp
#include "handler.h"
namespace {
class Counting : public Handler {
public:
  void run() override { text_ += 'x'; }
  int peek() const override { return ++peeks_; }
private:
  std::string text_;
  mutable int peeks_ = 0;
};
class Keeping : public Task {
public:
  explicit Keeping(std::shared_ptr<std::vector<int>> numbers)
      : numbers_(std::move(numbers)) {}
  void run() override {}
private:
  std::shared_ptr<std::vector<int>> numbers_;
};
} // namespace
std::shared_ptr<Handler> makeCounting() { return std::make_shared<Counting>(); }
std::shared_ptr<const Handler> makeConst() {
  return std::make_shared<const Counting>();
}
std::unique_ptr<Handler> makeOwned() { return std::make_unique<Counting>(); }
std::unique_ptr<Task> makeTask(std::shared_ptr<std::vector<int>> numbers) {
  return std::make_unique<Keeping>(std::move(numbers));
}

//--- shared.cpp
#include "handler.h"
static void both(const std::shared_ptr<Handler> &handler) {
  std::jthread one([handler] { handler->run(); });
  handler->run();
}
int main() { both(makeCounting()); }

//--- frozen.cpp
#include "handler.h"
int main() {
  const std::shared_ptr<const Handler> handler = makeConst();
  std::jthread one([handler] { (void)handler->peek(); });
  return handler->peek() > 9;
}

//--- sent.cpp
#include "handler.h"
int main() {
  auto numbers = std::make_shared<std::vector<int>>(3);
  std::jthread one([task = makeTask(numbers)] { task->run(); });
}

//--- alone.cpp
#include "handler.h"
int main() {
  const auto handler = makeCounting();
  const std::vector<std::shared_ptr<Handler>> all{handler, handler};
  for (const auto &each : all)
    each->run();
  int number = 0;
  { std::jthread one([&number] { ++number; }); }
  return handler->peek() > 9;
}

//--- moved.cpp
#include "handler.h"
int main() {
  std::jthread one([handler = makeOwned()] { handler->run(); });
}
