// RFC 0046, amendment 73: a class that a file only names (`class Impl;`) is
// taken to be safe to send or to share, and the link (and `weavec check`) asks
// it of the file that defines the class.
//
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe -c %t/main.cpp -o %t/main.o
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe -c %t/locked.cpp -o %t/locked.o
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe -c %t/plain.cpp -o %t/plain.o
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe %t/main.o %t/locked.o -o %t/a
// RUN: %t/a | FileCheck %s --check-prefix=OUT
// RUN: not %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe %t/main.o %t/plain.o -o %t/b 2>&1 | FileCheck %s --check-prefix=PLAIN
// RUN: %weavec_cxx -std=c++20 %cxx_threads -fno-weavec -c %t/plain.cpp -o %t/other.o
// RUN: not %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe %t/main.o %t/other.o -o %t/c 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec check main.cpp locked.cpp -- -std=c++20 %cxx_threads
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache not %weavec check main.cpp plain.cpp -- -std=c++20 %cxx_threads 2>&1 | FileCheck %s --check-prefix=CHECK
// RUN: not %weavec_cxx -std=c++20 %cxx_threads -fweavec-safe -fsyntax-only %t/handle.cpp 2>&1 | FileCheck %s --check-prefix=HANDLE
//
// OUT: 2 notes
// PLAIN: main.o: error: 'Store::Impl' is not safe to share [weavec-safe:thread-share]
// PLAIN-NEXT: main.cpp:[[#]]:{{[0-9]+}}: note: threads share a 'Store::Impl' here
// PLAIN-NEXT: plain.cpp:[[#]]:{{[0-9]+}}: note: defined here: its member 'notes' could be changed by two threads with no lock; give the class a 'std::mutex' member, or make the member a 'std::atomic'
// NONE: main.o: error: no file that is checked defines 'Store::Impl', so that it is not known to be safe to share [weavec-safe:thread-share]
// CHECK: 'Store::Impl' is not safe to share [weavec-safe:thread-share]
// (A C library's struct says nothing.)
// HANDLE: handle.cpp:8:{{[0-9]+}}: error: {{.*}} [weavec-safe:thread-{{send|share}}]

//--- store.h
#pragma once
#include <cstddef>
#include <memory>
#include <string>
class Store {
public:
  Store();
  void put(std::string note) const;
  std::size_t size() const;

private:
  class Impl;
  const std::shared_ptr<Impl> impl_;
};

//--- main.cpp
#include "store.h"
#include <cstdio>
#include <thread>
int main() {
  const auto store = std::make_shared<Store>();
  {
    std::jthread one([store] { store->put("one"); });
    store->put("two");
  }
  std::printf("%zu notes\n", store->size());
}

//--- locked.cpp
#include "store.h"
#include <mutex>
#include <utility>
#include <vector>
class Store::Impl {
public:
  void put(std::string note) {
    const std::lock_guard<std::mutex> lock(mutex);
    notes.push_back(std::move(note));
  }
  std::size_t size() const {
    const std::lock_guard<std::mutex> lock(mutex);
    return notes.size();
  }

private:
  mutable std::mutex mutex;
  std::vector<std::string> notes;
};
Store::Store() : impl_(std::make_shared<Impl>()) {}
void Store::put(std::string note) const { impl_->put(std::move(note)); }
std::size_t Store::size() const { return impl_->size(); }

//--- plain.cpp
#include "store.h"
class Store::Impl {
public:
  std::size_t notes = 0;
};
Store::Store() : impl_(std::make_shared<Impl>()) {}
void Store::put(std::string note) const { impl_->notes += !note.empty(); }
std::size_t Store::size() const { return impl_->notes; }

//--- handle.cpp
#include <memory>
#include <thread>
extern "C" {
struct handle;
int handle_use(struct handle *of);
}
void both(const std::shared_ptr<handle> &of) {
  std::jthread one([of] { (void)of.get(); });
}
