// RUN: %weavec_cxx -std=c++20 %cxx_threads -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0073 §7: no coroutine crosses to another thread.
#include <map>
#include <string>
#include <thread>
#include <vector>
#include <weavec/task.h>
using weavec::run;
using weavec::task;
struct Store { std::vector<std::string> names; };
task<int> adds(Store &s);
void t4(Store &s) { auto t = adds(s); std::jthread j([t = std::move(t)]() mutable { run(std::move(t)); }); } // expected-error {{'t' is a coroutine ('weavec::task<int>'), which does not say what it keeps, and is handed to a thread [weavec-safe:thread-send]}}
task<int> num(int x);
void t5() { std::jthread j([t = num(1)]() mutable { run(std::move(t)); }); } // expected-error {{'t' is a coroutine ('task<int>'), which does not say what it keeps, and is handed to a thread [weavec-safe:thread-send]}}
void t6() { std::jthread j([](task<int> t) { run(std::move(t)); }, num(1)); } // expected-error {{'num(1)' is a coroutine ('task<int>'), which does not say what it keeps, and is handed to a thread [weavec-safe:thread-send]}}
