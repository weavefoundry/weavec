// RFC 0059 §2 to §5: `weavec check` checks the units of a compile database
// against the rules, with each unit's own flags, without building them. An
// error of a header is printed once, whatever reads it; the errors of one
// cause are one, with the places they are at; an error of the language comes
// first; and a unit nothing of which changed is not compiled again.
//
// RUN: rm -rf %t && split-file %s %t && cd %t && mkdir -p build/debug
// RUN: sed "s|DIR|%/t|g" db.json > build/debug/compile_commands.json
// RUN: env WEAVEC_CACHE_DIR=%t/cache not %weavec check > first.txt
// RUN: FileCheck %s --input-file=first.txt
// RUN: env WEAVEC_CACHE_DIR=%t/cache not %weavec check --format=json > first.json
// RUN: FileCheck %s --input-file=first.json --check-prefix=JSON
// RUN: ls build | count 1
//
// A path selects the units it is or contains, a header those that read it.
// RUN: env WEAVEC_CACHE_DIR=%t/cache not %weavec check src/list.cpp | FileCheck %s --check-prefix=ONE
// RUN: cd src && env WEAVEC_CACHE_DIR=%t/cache %weavec check ../include/only.h | FileCheck %s --check-prefix=HEADER
//
// The limit; an unknown option; a path that is not there.
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache not %weavec check --limit=1 | FileCheck %s --check-prefix=LIMIT
// RUN: not %weavec check --quick 2>&1 | FileCheck %s --check-prefix=UNKNOWN
// RUN: not %weavec check src/none.cpp 2>&1 | FileCheck %s --check-prefix=NONE
//
// Repaired, with the file the build does not know said.
// RUN: cp fixed.h include/list.h && cp fixed.cpp src/list.cpp && cp main-fixed.cpp src/main.cpp && rm src/late.cpp
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec check | FileCheck %s --check-prefix=CLEAN
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec check | FileCheck %s --check-prefix=CACHED
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec check --no-cache | FileCheck %s --check-prefix=CLEAN
// RUN: touch include/list.h
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec check | FileCheck %s --check-prefix=CACHED
// RUN: cp list-more.h include/list.h
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec check | FileCheck %s --check-prefix=CLEAN

// CHECK: src/main.cpp:5:10: error: use of undeclared identifier 'missing'
// CHECK-NEXT: {{^}}    5 |   return missing + missing;
// CHECK-NEXT: {{^}}      |          ^
// CHECK-NEXT: {{^}}note: also at src/main.cpp:5:20
// CHECK-EMPTY:
// CHECK-NEXT: include/list.h:8:17: error: 'delete' releases a block by hand [weavec-safe:raw-owner]
// CHECK-NEXT: {{^}}    8 |   void drop() { delete raw; }
// CHECK-NOT: include/list.h:8
// CHECK: src/list.cpp:5:3: error: 'first' points into 'names', which 'push_back' may have changed [weavec-safe:stale-borrow]
// CHECK: src/list.cpp:4:9: note:
// CHECK: weavec: 4 errors from 3 causes in 3 files (4 compiles checked; {{[0-9.]+}} s)
// CHECK-NEXT: weavec: 'weavec explain raw-owner c++' has the rule and examples
// CHECK-NEXT: weavec: not checked, because no compile command has them (configure the build again?): src/unlisted.cpp

// JSON: {"also":[{"column":20,"file":"src/main.cpp","line":5}],"column":10,"file":"src/main.cpp","fixes":[],"kind":"error","line":5,"message":"use of undeclared identifier 'missing'","notes":[],"rule":null}
// JSON-NEXT: "file":"include/list.h"{{.*}}"function":"List::drop","kind":"error","line":8,{{.*}}"rule":"raw-owner"}
// JSON-NEXT: "rule":"stale-borrow"}
// JSON-NEXT: {"cached":3,"causes":3,"checked":1,{{.*}}"exempt":0,"failed":3,"files":4,"fixable":0,"kind":"summary",{{.*}}"schema":1,"shown":3,"unlisted":["src/unlisted.cpp"]}

// ONE-NOT: src/main.cpp
// ONE: src/list.cpp:5:3: error:
// ONE: (1 compile checked, 1 unchanged;
// HEADER: no errors (1 compile checked, 1 unchanged;

// LIMIT: src/main.cpp:5:10: error:
// LIMIT-NOT: error:
// LIMIT: weavec: 2 more causes (--limit=0 prints all)
// UNKNOWN: weavec: check: unknown option '--quick' ('weavec check --help' lists the options)
// NONE: weavec: check: 'src/none.cpp' does not exist

// CLEAN: weavec: no errors (3 compiles checked{{(, 1 unchanged)?}}; {{[0-9.]+}} s)
// CLEAN-NEXT: weavec: not checked, because no compile command has them (configure the build again?): src/unlisted.cpp
// CLEAN-NEXT: weavec: not checked, because they are gone: src/late.cpp
// CACHED: weavec: no errors (3 compiles checked, 3 unchanged;

//--- db.json
[
  {"directory": "DIR/build/debug", "file": "DIR/src/main.cpp",
   "command": "weavec-c++ -std=c++20 -fweavec-safe -IDIR/include -DNAME=\\\"main\\\" -c DIR/src/main.cpp -o main.o"},
  {"directory": "DIR/build/debug", "file": "../../src/list.cpp",
   "arguments": ["ccache", "weavec-c++", "-std=c++20", "-fweavec-safe", "-IDIR/include", "-MD", "-MF", "list.d", "-c", "../../src/list.cpp", "-o", "list.o"]},
  {"directory": "DIR/build/debug", "file": "../../src/list.cpp",
   "arguments": ["weavec-c++", "-std=c++20", "-fweavec-safe", "-IDIR/include", "-c", "../../src/list.cpp", "-o", "other.o"]},
  {"directory": "DIR/build/debug", "file": "../../src/plain.c",
   "command": "weavec-cc -fweavec-safe -IDIR/include -c ../../src/plain.c"},
  {"directory": "DIR/build/debug", "file": "../../src/late.cpp",
   "command": "weavec-c++ -std=c++20 -fweavec-safe -c ../../src/late.cpp"},
  {"directory": "DIR/build/debug", "file": "../../src/start.s",
   "command": "weavec-cc -c ../../src/start.s"}
]
//--- include/list.h
#pragma once
#include <string>
#include <vector>
struct List {
  std::vector<std::string> names;
  void grow();
  int *raw = nullptr;
  void drop() { delete raw; }
};
//--- include/only.h
#define ONLY 1
//--- src/list.cpp
#include "list.h"
void List::grow() {
  std::string &first = names.front();
  names.push_back("more");
  first.clear();
  first.clear();
}
//--- src/main.cpp
#include "list.h"
int main() {
  List list;
  list.grow();
  return missing + missing;
}
//--- src/plain.c
#include "only.h"
int plain(void) { return ONLY; }
//--- src/late.cpp
int late() { return 1; }
//--- src/unlisted.cpp
int unlisted() { return 1; }
//--- src/start.s
//--- fixed.h
#pragma once
#include <string>
#include <vector>
struct List {
  std::vector<std::string> names;
  void grow();
};
//--- list-more.h
#pragma once
#include <string>
#include <vector>
struct List {
  std::vector<std::string> names;
  void grow();
  int size() const { return static_cast<int>(names.size()); }
};
//--- fixed.cpp
#include "list.h"
void List::grow() {
  names.push_back("more");
  names.front().clear();
}
//--- main-fixed.cpp
#include "list.h"
int main() {
  List list;
  list.names.push_back(NAME);
  list.grow();
  return 0;
}
