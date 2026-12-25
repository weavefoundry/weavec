// RFC 0039 amendment 20: a function that the C++ library's shared object
// defines is not guarded, so a reference it takes is guarded where it is
// called: a dangling std::string is not read, or written, inside it. (Which
// functions the header compiles into the program depends on the library and
// the level; a report is the same either way.)
// RUN: %weavec_cxx -O0 %s -o %t.0
// RUN: %weavec_cxx -O2 %s -o %t.2
// RUN: %t.0 ok 2>&1 | FileCheck %s --check-prefix=OK
// RUN: %t.2 ok 2>&1 | FileCheck %s --check-prefix=OK
// RUN: not --crash %t.0 getline 2>&1 | FileCheck %s
// RUN: not --crash %t.2 getline 2>&1 | FileCheck %s
// RUN: not --crash %t.0 read 2>&1 | FileCheck %s
// RUN: not --crash %t.2 read 2>&1 | FileCheck %s
// RUN: not --crash %t.0 print 2>&1 | FileCheck %s
// RUN: not --crash %t.2 print 2>&1 | FileCheck %s
// RUN: not --crash %t.0 push 2>&1 | FileCheck %s
// RUN: not --crash %t.2 push 2>&1 | FileCheck %s
// RUN: not --crash %t.0 error 2>&1 | FileCheck %s
// RUN: not --crash %t.2 error 2>&1 | FileCheck %s
// RUN: not --crash %t.0 stream 2>&1 | FileCheck %s
// RUN: not --crash %t.2 stream 2>&1 | FileCheck %s
// The monitors of the guards a fast unit does without, and the guards of a
// program that is right, report nothing.
// RUN: %weavec_cxx -O2 -fweavec-checks=verify %s -o %t.verify
// RUN: %t.verify ok 2>&1 | FileCheck %s --check-prefix=OK
// CHECK: weavec: heap-use-after-free at
// OK-NOT: weavec:
// OK: hello world!
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

int main(int, char **argv) {
  const std::string how = argv[1];
  std::vector<std::string> names{"ada", "grace"};
  if (how == "ok")
    names.reserve(8);
  std::string &first = names.front();
  for (int i = 0; i < 4; ++i)
    names.emplace_back("edsger"); // reallocates
  std::istringstream in("hello world");
  if (how == "getline" || how == "ok")
    std::getline(in, first);
  if (how == "read")
    in >> first;
  if (how == "push" || how == "ok")
    first.push_back('!');
  if (how == "print" || how == "ok")
    std::cout << first << '\n';
  if (how == "error" || how == "ok")
    std::puts(std::runtime_error(first).what());
  if (how == "stream" || how == "ok")
    std::ifstream file(first);
}
