// RFC 0059 §6, amendment 18: the files of a command line may be of two programs
// (a library's tests beside the program that uses it). Each is compared as its
// own link would be: by the file of its `main` and those that define what they
// use, in C++ too, where a function is known by its symbol.
//
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: not %weavec check --no-cache pool.cpp main.cpp other.cpp -- -std=c++20 | FileCheck %s --implicit-check-not=error:
// RUN: %weavec check --no-cache pool.cpp other.cpp third.cpp -- -std=c++20 | FileCheck %s --check-prefix=OK

// CHECK: error: {{.*}}[weavec-safe:thread-send]
// CHECK: weavec: 1 error from 1 cause
// OK: weavec: no errors

//--- job.h
#pragma once
#include <memory>
struct Job {
  virtual ~Job() = default;
  virtual void run() = 0;
};
namespace pool {
void start(std::unique_ptr<Job> job);
}
//--- pool.cpp
#include "job.h"
#include <thread>
#include <utility>
void pool::start(std::unique_ptr<Job> job) {
  std::thread thread([job = std::move(job)] { job->run(); });
  thread.join();
}
//--- main.cpp
#include "job.h"
namespace {
struct Counting : Job {
  void run() override {}
  std::shared_ptr<int> count = std::make_shared<int>(0);
};
}
int main() { pool::start(std::make_unique<Counting>()); }
//--- other.cpp
#include "job.h"
struct Plain final : Job {
  void run() override {}
};
int main() { pool::start(std::make_unique<Plain>()); }
//--- third.cpp
// (It uses nothing of the pool: what it derives crosses to no thread.)
#include "job.h"
struct Mine final : Job {
  void run() override {}
  std::shared_ptr<int> count = std::make_shared<int>(0);
};
int main() { Mine().run(); }
