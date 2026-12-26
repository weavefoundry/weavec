/*===- weavec_threads.c - What running threads were given ----------*- C -*-===*\
|*
|* Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
|* See LICENSE for license information.
|* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
|*
|*===----------------------------------------------------------------------===*|
|*
|* RFC 0067, section 6: safe code that starts a thread says which object it
|* lends or shares with it (__weavec_rt_lend, just before the call). While the
|* thread runs, no other thread releases that object. What is given has a mark
|* (RFC 0058), so that only the slow path of a release asks.
|*
|* Section 7: how many of the threads that safe code started run
|* (__weavec_rt_running). Safe code that sets a global which threads read asks
|* that there be none.
|*
\*===----------------------------------------------------------------------===*/

#include "weavec_rt.h"

#include <pthread.h>
#include <stdio.h>

uint32_t __weavec_rt_running;

void __weavec_rt_not_alone(const char *what,
                           const struct __weavec_rt_site *site) {
  char message[320];
  (void)snprintf(message, sizeof message, "%s while another thread runs", what);
  weavecRtFailTyped("use-while-shared", message, 0, site);
}

/* Those that run now. A program with more of them than this is not watched
 * for the rest. */
enum { MaxGiven = 4096 };
static struct Given {
  uintptr_t object;
  uintptr_t handle;
  unsigned thread;
  struct weavecRtInherited *records;
} given[MaxGiven];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned used;
unsigned weavecRtThreadsGiven;

/* What the calling thread is about to lend, and the number it got; `pending`
 * counts the threads that are about to, so that others (Darwin's hook) read
 * no thread-local variable. */
static __thread uintptr_t lent;
static __thread int starting;
static __thread unsigned last;
static __thread struct weavecRtInherited *lentRecords;
static unsigned pending;

/* (What a thread is given that borrows nothing: no object is there.) */
static const uintptr_t Nothing = 1;

void __weavec_rt_lend(const void *object) {
  lent = object == NULL ? Nothing : (uintptr_t)object;
  last = 0;
  starting = 1;
  lentRecords = object == NULL ? NULL : weavecRtCopyRecords();
  (void)__atomic_add_fetch(&pending, 1, __ATOMIC_RELAXED);
}

void __weavec_rt_lent(int status) {
  const unsigned number = last;
  if (starting) {
    starting = 0;
    (void)__atomic_sub_fetch(&pending, 1, __ATOMIC_RELAXED);
    weavecRtDropRecords(lentRecords);
  }
  lent = 0;
  last = 0;
  if (status != 0)
    weavecRtGiveBack(number);
}

void weavecRtThreadsLock(void) {
  (void)pthread_mutex_lock(&lock);
}

void weavecRtThreadsUnlock(int child) {
  if (child) {
    used = 0;
    __atomic_store_n(&__weavec_rt_running, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&weavecRtThreadsGiven, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&pending, (unsigned)starting, __ATOMIC_RELAXED);
  }
  (void)pthread_mutex_unlock(&lock);
}

unsigned weavecRtGivenTo(uintptr_t handle) {
  unsigned found = 0;
  unsigned i;
  if (__atomic_load_n(&weavecRtThreadsGiven, __ATOMIC_ACQUIRE) == 0)
    return 0;
  (void)pthread_mutex_lock(&lock);
  for (i = 0; i < used && found == 0; ++i)
    if (given[i].object != 0 && given[i].handle == handle)
      found = i + 1;
  (void)pthread_mutex_unlock(&lock);
  return found;
}

unsigned weavecRtGive(uintptr_t handle) {
  uintptr_t object;
  unsigned at = 0;
  if (__atomic_load_n(&pending, __ATOMIC_RELAXED) == 0 || !starting)
    return 0;
  starting = 0;
  object = lent;
  lent = 0;
  (void)__atomic_sub_fetch(&pending, 1, __ATOMIC_RELAXED);
  (void)pthread_mutex_lock(&lock);
  while (at < used && given[at].object != 0)
    ++at;
  if (at < MaxGiven) {
    if (at == used)
      ++used;
    given[at].thread = UINT32_MAX;
    given[at].handle = handle;
    given[at].object = object;
    given[at].records = lentRecords;
    (void)__atomic_add_fetch(&weavecRtThreadsGiven, 1, __ATOMIC_RELEASE);
    (void)__atomic_add_fetch(&__weavec_rt_running, 1, __ATOMIC_RELEASE);
  }
  (void)pthread_mutex_unlock(&lock);
  if (at == MaxGiven)
    weavecRtDropRecords(lentRecords);
  last = at < MaxGiven ? at + 1 : 0;
  return last;
}

void weavecRtGiven(unsigned number) {
  if (number == 0)
    return;
  (void)pthread_mutex_lock(&lock);
  given[number - 1].thread = weavecRtThread();
  weavecRtInherit(given[number - 1].records);
  (void)pthread_mutex_unlock(&lock);
}

void weavecRtGiveBack(unsigned number) {
  struct weavecRtInherited *records = NULL;
  if (number == 0)
    return;
  (void)pthread_mutex_lock(&lock);
  if (number <= used && given[number - 1].object != 0) {
    given[number - 1].object = 0;
    records = given[number - 1].records;
    while (used != 0 && given[used - 1].object == 0)
      --used;
    (void)__atomic_sub_fetch(&weavecRtThreadsGiven, 1, __ATOMIC_RELEASE);
    (void)__atomic_sub_fetch(&__weavec_rt_running, 1, __ATOMIC_RELEASE);
  }
  (void)pthread_mutex_unlock(&lock);
  weavecRtDropRecords(records);
}

int weavecRtIsGiven(uintptr_t low, size_t size) {
  const unsigned self = weavecRtThread();
  int found = 0;
  unsigned i;
  (void)pthread_mutex_lock(&lock);
  for (i = 0; i < used && !found; ++i)
    found = given[i].object >= low && given[i].object - low < size &&
            given[i].thread != self;
  (void)pthread_mutex_unlock(&lock);
  return found;
}
