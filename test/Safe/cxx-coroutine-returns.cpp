// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
//
// RFC 0051 and RFC 0073: a coroutine that gives a value and may flow off its end
// is an error, as a function is.
#include <string>
#include <weavec/task.h>
using weavec::task;
void use(int n);
task<int> none(int n) {
  co_await weavec::yield();
  use(n);
} // expected-error {{non-void coroutine does not return a value}}
task<int> some(int n) {
  if (n > 0)
    co_return n;
  use(n);
} // expected-error {{non-void coroutine does not return a value in all control paths}}
task<int> all(int n) {
  if (n > 0)
    co_return n;
  co_return 0;
}
task<void> nothing(int n) {
  co_await weavec::yield();
  use(n);
}
