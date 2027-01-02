// RFC 0067 amendment 26: the flag that a signal handler may set is safe to
// share; another 'volatile' variable is not.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <csignal>

static volatile std::sig_atomic_t quit = 0;
extern "C" void on_signal(int) { quit = 1; }

static volatile long count = 0; // expected-error {{every thread can reach the global 'count', and 'long' is not safe to share [weavec-safe:thread-share]}}

int run() {
  std::signal(SIGTERM, on_signal);
  count = 1;
  return quit;
}
