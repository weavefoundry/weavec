// RFC 0046, amendment 72: a thread that runs a WEAVEC_SENDS parameter's
// callable may be detached: its callers are asked what the callable
// captured.
//
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s

#include <functional>
#include <string>
#include <thread>
#include <utility>
#include <weavec.h>
void s1(std::function<void()> WEAVEC_SENDS job) {
  std::thread thread(std::move(job));
  thread.detach();
}
void s2(std::function<void()> WEAVEC_SENDS job) {
  std::thread thread([&job] { job(); });
  // expected-error@+1 {{the thread 'thread' is detached while it holds a reference to 'job' [weavec-safe:escape]}}
  thread.detach();
}
void s3(std::function<void()> WEAVEC_SENDS job) {
  std::thread thread(std::ref(job));
  // expected-error@+1 {{the thread 'thread' is detached while it holds a reference to 'job' [weavec-safe:escape]}}
  thread.detach();
}
void s4(std::function<void()> WEAVEC_SENDS job) {
  std::thread thread(job);
  thread.detach();
}
void s5(std::function<void()> WEAVEC_SENDS job) {
  std::thread(std::move(job)).detach();
}
void s6(std::function<void()> WEAVEC_SENDS job) {
  std::thread thread;
  thread = std::thread(std::move(job));
  thread.detach();
}
void s7() {
  int n = 0;
  std::function<void()> job = [&n] { ++n; };
  // expected-error@+1 {{'std::move(job)' is a 'std::function<void ()>', which does not say what it captured, and is handed to a thread [weavec-safe:thread-send]}}
  std::thread thread(std::move(job));
  // expected-error@+1 {{the thread 'thread' is detached while it holds a reference to 'n' [weavec-safe:escape]}}
  thread.detach();
}
template <class F> void s8(F &&WEAVEC_SENDS job) {
  std::thread thread(std::forward<F>(job));
  thread.detach();
}
void t8() {
  s8([s = std::string("a")] { (void)s.size(); });
}
void s9(std::function<void()> WEAVEC_SENDS job) {
  std::function<void()> other = std::move(job);
  std::thread thread(std::move(other));
  thread.detach();
}
void c1() {
  int n = 0;
  // expected-error@+2 {{'n' is captured by reference by a callable handed to a WEAVEC_SENDS parameter, which may run it on another thread after this function returns [weavec-safe:thread-send]}}
  // expected-error@+1 {{a borrow of 'n' is stored in what 's1' keeps, which outlives it [weavec-safe:escape]}}
  s1([&n] { ++n; });
}
void c2() {
  int n = 0;
  // expected-error@+2 {{'n' is captured by reference by a callable handed to a WEAVEC_SENDS parameter, which may run it on another thread after this function returns [weavec-safe:thread-send]}}
  // expected-error@+1 {{a borrow of 'n' is stored in what 's1' keeps, which outlives it [weavec-safe:escape]}}
  s1(std::function<void()>([&n] { ++n; }));
}
// expected-error@+1 {{'f' is handed to a WEAVEC_SENDS parameter, and what it captured is not in its type [weavec-safe:thread-send]}}
void c3(std::function<void()> f) { s1(f); }
