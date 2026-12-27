// RFC 0046 amendment 43: functions of the C library that change what others of
// it read, and that nothing takes the place of, are called while no other
// thread runs. The program asks, in C++ and in C.
// RUN: split-file %s %t
// RUN: %weavec_cxx -std=c++20 %cxx_threads -g -O2 -w -fweavec-safe %t/main.cpp -o %t/main -pthread
// RUN: %t/main | FileCheck --check-prefix=ALONE %s
// RUN: not --crash %t/main shared 2>&1 | FileCheck --check-prefix=SHARED %s
// RUN: %weavec_cxx -std=c++20 %cxx_threads -g -O0 -w -fweavec-safe %t/main.cpp -o %t/main0 -pthread
// RUN: %t/main0 | FileCheck --check-prefix=ALONE %s
// RUN: not --crash %t/main0 shared 2>&1 | FileCheck --check-prefix=SHARED %s
// RUN: %weavec_cc -std=gnu23 -g -O2 -w -fweavec-safe %t/main.c -o %t/mainc -pthread
// RUN: %t/mainc | FileCheck --check-prefix=ALONE %s
// RUN: not --crash %t/mainc shared 2>&1 | FileCheck --check-prefix=SHARED %s
// ALONE: 1 2 1
// SHARED: weavec: use-while-shared at {{.*}}main.{{.*}}: 'setenv' is called while another thread runs

//--- main.cpp
#include <atomic>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

static std::string value() {
  const char *found = std::getenv("CALLED_ALONE");
  return found == nullptr ? "none" : found;
}

int main(int argc, char **) {
  std::setlocale(LC_ALL, "C");
  setenv("CALLED_ALONE", "1", 1);
  const std::string first = value();
  std::atomic<int> ran = 0;
  for (int i = 0; i < 20; ++i)
    std::jthread([&ran] { ++ran; }).join();
  setenv("CALLED_ALONE", "2", 1);
  std::printf("%s %s %d\n", first.c_str(), value().c_str(), ran == 20);
  if (argc > 1) {
    std::atomic<bool> stop = false;
    std::jthread waiting([&stop] {
      while (!stop)
        std::this_thread::yield();
    });
    setenv("CALLED_ALONE", "3", 1);
    stop = true;
  }
}

//--- main.c
#include <locale.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <sched.h>
#include <string.h>

static atomic_int ran;
static atomic_bool stop;

static void *count(void *unused) {
  (void)unused;
  ran++;
  return NULL;
}
static void *waits(void *unused) {
  (void)unused;
  while (!stop)
    sched_yield();
  return NULL;
}

int main(int argc, char **argv) {
  (void)argv;
  setlocale(LC_ALL, "C");
  setenv("CALLED_ALONE", "1", 1);
  const char *found = getenv("CALLED_ALONE");
  int first = found != NULL ? atoi(found) : 0;
  for (int i = 0; i < 20; i++) {
    pthread_t thread;
    if (pthread_create(&thread, NULL, count, NULL) == 0)
      pthread_join(thread, NULL);
  }
  setenv("CALLED_ALONE", "2", 1);
  found = getenv("CALLED_ALONE");
  printf("%d %d %d\n", first, found != NULL ? atoi(found) : 0, ran == 20);
  if (argc > 1) {
    pthread_t thread;
    if (pthread_create(&thread, NULL, waits, NULL) != 0)
      return 1;
    setenv("CALLED_ALONE", "3", 1);
    stop = true;
    pthread_join(thread, NULL);
  }
  return 0;
}
