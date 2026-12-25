// RFC 0046, amendment 36: the future of a task a smart pointer owns shares the
// task's state: it holds what the task captured, and no place in the pointer.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <functional>
#include <future>
#include <memory>
std::future<int> local() {
  std::packaged_task<int()> task([] { return 1; });
  auto result = task.get_future();
  task();
  return result;
}
std::future<int> owned() {
  auto task = std::make_unique<std::packaged_task<int()>>([] { return 1; });
  auto result = task->get_future();
  (*task)();
  return result;
}
std::future<int> shared() {
  const auto task = std::make_shared<std::packaged_task<int()>>([] { return 1; });
  return task->get_future();
}
std::future<int> promised() {
  auto promise = std::make_unique<std::promise<int>>();
  return promise->get_future();
}
std::future<int> captures() {
  int n = 1;
  auto task = std::make_unique<std::packaged_task<int()>>([&] { return ++n; });
  return task->get_future(); // expected-error {{what is returned points into 'n', which does not outlive the function [weavec-safe:escape]}}
}
int outlives() {
  std::future<int> result;
  {
    int n = 1;
    auto task = std::make_unique<std::packaged_task<int()>>([&] { return ++n; });
    result = task->get_future();
    (*task)();
  }
  return result.get(); // expected-error {{'result' points into 'n', whose lifetime has ended [weavec-safe:stale-borrow]}}
}
