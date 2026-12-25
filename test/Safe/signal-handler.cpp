// RFC 0051 §4.3: a safe function does not register code the system runs
// between any two instructions of the program (the table's `handler` rows);
// `signal` with SIG_IGN or SIG_DFL registers nothing. Amendment 24: a handler
// this file defines that only sets a flag is accepted.
// RUN: %weavec_cxx -std=c++20 -fsyntax-only -fweavec-safe -w -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <atomic>
#include <csignal>
#include <cstdio>
#include <weavec.h>

std::atomic<int> stops{0};
std::atomic<bool> stopping{false};
int plain; // expected-error {{[weavec-safe:thread-share]}}

void onStop(int) { stops.fetch_add(1); }
void onEnd(int) {
  stopping = true;
  stops.store(2);
}
void onPlain(int) { plain = 1; }
void onPrint(int) { std::puts("stop"); }
extern void elsewhere(int);

void watch() {
  std::signal(SIGINT, onStop);
  std::signal(SIGTERM, &onEnd);
  std::signal(SIGINT, onPlain); // expected-error {{'signal' registers a handler that runs between any two instructions of the program}}
  std::signal(SIGINT, onPrint); // expected-error {{[weavec-safe:signal-handler]}}
  std::signal(SIGINT, elsewhere); // expected-error {{[weavec-safe:signal-handler]}}
  // The handler of a fault does not return.
  std::signal(SIGSEGV, onStop); // expected-error {{[weavec-safe:signal-handler]}}
}

void actions(bool print) {
  struct sigaction flag {};
  flag.sa_handler = onStop;
  sigemptyset(&flag.sa_mask);
  flag.sa_flags = SA_RESTART;
  sigaction(SIGTERM, &flag, nullptr);
  struct sigaction either {};
  either.sa_handler = onStop;
  if (print)
    either.sa_handler = onPrint;
  sigaction(SIGTERM, &either, nullptr); // expected-error {{'sigaction' registers a handler}}
  struct sigaction copied = either;
  sigaction(SIGTERM, &copied, nullptr); // expected-error {{'sigaction' registers a handler}}
}

void given(const struct sigaction &action) {
  sigaction(SIGTERM, &action, nullptr); // expected-error {{'sigaction' registers a handler}}
}

void quiet() {
  std::signal(SIGPIPE, SIG_IGN);
  std::signal(SIGINT, SIG_DFL);
  struct sigaction old {};
  sigaction(SIGTERM, nullptr, &old);
}

// The accepted form: the handler is registered by code that is not safe.
WEAVEC_GUARDED void install() {
  struct sigaction action {};
  action.sa_handler = onStop;
  sigaction(SIGTERM, &action, nullptr);
}
