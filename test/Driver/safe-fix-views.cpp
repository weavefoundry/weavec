// `weavec fix` on classes of views (RFC 0049 §5, D5): a guard, whose objects
// are locals, gets one annotation on its member and none on its users; what
// an override and its base state is written on both, in code that is not
// marked safe too; a destructor keeps nothing.
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: %weavec fix use.cpp file.cpp -- -std=c++20 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=HEADER --input-file=%t/guard.h
// RUN: FileCheck %s --check-prefix=SOURCE --input-file=%t/file.cpp
// RUN: %weavec check use.cpp file.cpp -- -std=c++20 | FileCheck %s --check-prefix=CHECK
// RUN: %weavec check --as-built use.cpp file.cpp -- -std=c++20 | FileCheck %s --check-prefix=BUILT

// FIX: weavec: fix: round 1: 2 edits in 2 files (1 certain, 1 likely); no errors after
// FIX: weavec: fix: marked 3 files WEAVEC_SAFE_FILE

// HEADER: explicit Guard(Lock *lock)
// HEADER: ~Guard() {
// HEADER: Lock *WEAVEC_BORROWED const lock_;

// SOURCE: virtual void keep(int *WEAVEC_ESCAPES p) = 0;
// SOURCE: ~File() { truncate(); }
// SOURCE: void truncate() {

// CHECK: weavec: no errors (2 compiles checked
// BUILT: weavec: no errors (2 compiles checked
// BUILT-NOT: exempt

//--- guard.h
#ifndef GUARD_H
#define GUARD_H
struct Lock {
  int holders = 0;
};
class Guard {
public:
  explicit Guard(Lock *lock) : lock_(lock) { ++lock_->holders; }
  ~Guard() { --lock_->holders; }
  Guard(const Guard &) = delete;
  Guard &operator=(const Guard &) = delete;

private:
  Lock *const lock_;
};
#endif

//--- use.cpp
#include "guard.h"
int holders(Lock *lock) {
  Guard guard(lock);
  return lock->holders;
}

//--- file.cpp
#include "guard.h"
#include <weavec.h>
class Keeper {
public:
  virtual ~Keeper() = default;
  virtual void keep(int *p) = 0;
};
class Last : public Keeper {
public:
  void keep(int *WEAVEC_ESCAPES p) override { kept_ = p; }

private:
  int *kept_ = nullptr;
};
class File {
public:
  ~File() { truncate(); }
  void truncate() {
    Guard guard(&lock_);
    size_ = 0;
  }

private:
  Lock lock_;
  int size_ = 0;
};
void run() {
  File file;
  file.truncate();
}
