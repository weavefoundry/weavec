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
|* Section 5: the parts of arrays that threads were lent (__weavec_rt_parts) are
|* compared: none that one of them changes is another's too. A thread that lends
|* a part of its own on is no other.
|*
|* Section 7: how many of the threads that safe code started run
|* (__weavec_rt_running). Safe code that sets a global which threads read asks
|* that there be none.
|*
\*===----------------------------------------------------------------------===*/

#include "weavec_rt.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

uint32_t __weavec_rt_running;

void __weavec_rt_not_alone(const char *what,
                           const struct __weavec_rt_site *site) {
  char message[320];
  (void)snprintf(message, sizeof message, "%s while another thread runs", what);
  weavecRtFailTyped("use-while-shared", message, 0, site);
}

/* The threads that others started and that did not end. */
static uint32_t others;

void __weavec_rt_alone(const char *what, const struct __weavec_rt_site *site) {
  if (__atomic_load_n(&others, __ATOMIC_ACQUIRE) != 0)
    __weavec_rt_not_alone(what, site);
}

#if defined(__APPLE__)
/* Darwin tells of its own worker threads too, which no code of the program
 * runs on until it asks for it and which end when the system likes: a thread
 * counts if another one made it. */
enum { MaxOthers = 1024 };
static uintptr_t handles[MaxOthers];

static int replaceHandle(uintptr_t from, uintptr_t to) {
  unsigned i;
  for (i = 0; i < MaxOthers; ++i) {
    uintptr_t expected = from;
    if (__atomic_compare_exchange_n(&handles[i], &expected, to, 0,
                                    __ATOMIC_ACQ_REL, __ATOMIC_RELAXED))
      return 1;
  }
  return 0;
}

void weavecRtBegins(uintptr_t handle) {
  if (replaceHandle(0, handle))
    (void)__atomic_add_fetch(&others, 1, __ATOMIC_RELEASE);
}

void weavecRtEnds(uintptr_t handle) {
  if (replaceHandle(handle, 0))
    (void)__atomic_sub_fetch(&others, 1, __ATOMIC_RELEASE);
}
#else
void weavecRtBegins(uintptr_t handle) {
  (void)handle;
  (void)__atomic_add_fetch(&others, 1, __ATOMIC_RELEASE);
}

void weavecRtEnds(uintptr_t handle) {
  (void)handle;
  (void)__atomic_sub_fetch(&others, 1, __ATOMIC_RELEASE);
}
#endif

/* Those that run now. A program with more of them than this is not watched
 * for the rest. */
enum { MaxGiven = 4096 };
enum { MaxParts = 16 };
struct Part {
  const char *name;
  uintptr_t begin;
  uintptr_t end;
  int writes;
};
static struct Given {
  uintptr_t object;
  uintptr_t handle;
  unsigned thread;
  struct weavecRtInherited *records;
  /* The thread that started it, if that is one of these too. */
  unsigned parent;
  uint64_t serial;
  uint64_t parentSerial;
  /* It has parts until it is joined, though it may have ended: that two were
   * lent the same is found whichever ran when. */
  int waiting;
  unsigned count;
  struct Part parts[MaxParts];
} given[MaxGiven];
static uint64_t serials;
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
static __thread struct Part lentParts[MaxParts];
static __thread unsigned lentCount;
static __thread const struct __weavec_rt_site *lentAt;

/* How many entries wait for a join. */
static unsigned waiting;

static void shrink(void) {
  while (used != 0 && given[used - 1].object == 0 && !given[used - 1].waiting)
    --used;
}

/* (What a thread is given that borrows nothing: no object is there.) */
static const uintptr_t Nothing = 1;

void __weavec_rt_lend(const void *object) {
  lent = object == NULL ? Nothing : (uintptr_t)object;
  last = 0;
  starting = 1;
  lentRecords = object == NULL ? NULL : weavecRtCopyRecords();
  (void)__atomic_add_fetch(&pending, 1, __ATOMIC_RELAXED);
}

void __weavec_rt_lent(int status, uintptr_t handle) {
  const unsigned number = last;
  if (starting) {
    starting = 0;
    (void)__atomic_sub_fetch(&pending, 1, __ATOMIC_RELAXED);
    weavecRtDropRecords(lentRecords);
  }
  lent = 0;
  lentCount = 0;
  last = 0;
  if (number == 0)
    return;
  if (status != 0)
    weavecRtGiveBack(number);
  (void)pthread_mutex_lock(&lock);
  if (given[number - 1].waiting) {
    given[number - 1].handle = handle;
    if (status != 0) {
      given[number - 1].waiting = 0;
      (void)__atomic_sub_fetch(&waiting, 1, __ATOMIC_RELAXED);
      shrink();
    }
  }
  (void)pthread_mutex_unlock(&lock);
}

void __weavec_rt_joined(int status, uintptr_t handle) {
  unsigned i;
  if (status != 0 || __atomic_load_n(&waiting, __ATOMIC_RELAXED) == 0)
    return;
  (void)pthread_mutex_lock(&lock);
  for (i = 0; i < used; ++i)
    if (given[i].waiting && given[i].handle == handle) {
      given[i].waiting = 0;
      (void)__atomic_sub_fetch(&waiting, 1, __ATOMIC_RELAXED);
      break;
    }
  shrink();
  (void)pthread_mutex_unlock(&lock);
}

/* What `part` of the struct at `object` reaches. */
static struct Part partOf(const char *object,
                          const struct __weavec_rt_lent_part *part) {
  struct Part found = {part->name, 0, 0, 0};
  uint64_t count = part->count;
  uint64_t bytes;
  memcpy(&found.begin, object + part->offset, sizeof found.begin);
  found.writes = (part->flags & WeavecRtLentWrites) != 0;
  if (part->flags & WeavecRtLentEnded) {
    memcpy(&found.end, object + count, sizeof found.end);
    if (found.begin == 0 || found.end < found.begin)
      found.end = found.begin;
    return found;
  }
  if (part->width != 0) {
    const char *at = object + count;
    if (part->width == 1)
      count = *(const uint8_t *)at;
    else if (part->width == 2)
      count = *(const uint16_t *)at;
    else if (part->width == 4)
      count = *(const uint32_t *)at;
    else
      memcpy(&count, at, sizeof count);
    if ((part->flags & WeavecRtLentSigned) &&
        (count >> (part->width * 8 - 1)) != 0)
      count = 0;
  }
  if (found.begin == 0 || __builtin_mul_overflow(count, part->size, &bytes) ||
      __builtin_add_overflow(found.begin, bytes, &found.end))
    found.end = found.begin;
  return found;
}

/* The entry of the calling thread, plus one; the lock is held. */
static unsigned entryOf(unsigned thread) {
  unsigned i;
  for (i = 0; i < used; ++i)
    if (given[i].object != 0 && given[i].thread == thread)
      return i + 1;
  return 0;
}

/* Compares `parts`, which the calling thread has, with those of the others: the
 * name of one that `*mine` reaches into; the lock is held. */
static const char *compare(const struct Part *parts, unsigned count,
                           const struct Part **mine) {
  const char *other = NULL;
  unsigned i;
  for (i = 0; i < used && other == NULL; ++i) {
    unsigned above = entryOf(weavecRtThread());
    unsigned a;
    unsigned b;
    if (!given[i].waiting)
      continue;
    /* (This thread, or one that it is a part of the work of.) */
    while (above != 0 && above != i + 1) {
      const struct Given *each = &given[above - 1];
      above = each->parent != 0 && given[each->parent - 1].object != 0 &&
                      given[each->parent - 1].serial == each->parentSerial
                  ? each->parent
                  : 0;
    }
    if (above != 0)
      continue;
    for (a = 0; a < count && other == NULL; ++a)
      for (b = 0; b < given[i].count && other == NULL; ++b) {
        const struct Part *theirs = &given[i].parts[b];
        if ((parts[a].writes || theirs->writes) &&
            parts[a].begin < theirs->end && theirs->begin < parts[a].end) {
          *mine = &parts[a];
          other = theirs->name;
        }
      }
  }
  return other;
}

static void overlap(const char *mine, const char *other,
                    const struct __weavec_rt_site *site) {
  char message[320];
  (void)snprintf(message, sizeof message,
                 "'%s' reaches into what another thread was given as '%s'", mine,
                 other);
  weavecRtFailTyped("overlap-while-shared", message, 0, site);
}

void __weavec_rt_parts(const void *object,
                       const struct __weavec_rt_lent_part *parts, uint32_t count,
                       uint32_t starts, const struct __weavec_rt_site *site) {
  struct Part reach[MaxParts];
  unsigned made = 0;
  unsigned i;
  lentCount = 0;
  for (i = 0; i < count && made < MaxParts; ++i) {
    reach[made] = partOf(object, &parts[i]);
    if (reach[made].begin < reach[made].end)
      ++made;
  }
  if (made == 0)
    return;
  if (starts) {
    memcpy(lentParts, reach, made * sizeof reach[0]);
    lentCount = made;
    lentAt = site;
    return;
  }
  if (__atomic_load_n(&waiting, __ATOMIC_ACQUIRE) != 0) {
    const struct Part *mine = NULL;
    const char *other;
    (void)pthread_mutex_lock(&lock);
    other = compare(reach, made, &mine);
    (void)pthread_mutex_unlock(&lock);
    if (other != NULL)
      overlap(mine->name, other, site);
  }
}

void weavecRtThreadsLock(void) {
  (void)pthread_mutex_lock(&lock);
}

void weavecRtThreadsUnlock(int child) {
  if (child) {
    used = 0;
    __atomic_store_n(&others, 0, __ATOMIC_RELEASE);
#if defined(__APPLE__)
    memset(handles, 0, sizeof handles);
#endif
    __atomic_store_n(&waiting, 0, __ATOMIC_RELAXED);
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
  if (lentCount != 0) {
    const struct Part *mine = NULL;
    const char *other = compare(lentParts, lentCount, &mine);
    if (other != NULL) {
      (void)pthread_mutex_unlock(&lock);
      overlap(mine->name, other, lentAt);
      (void)pthread_mutex_lock(&lock);
    }
  }
  while (at < used && (given[at].object != 0 || given[at].waiting))
    ++at;
  if (at == MaxGiven)
    for (at = 0; at < MaxGiven && given[at].object != 0;)
      ++at;
  if (at < MaxGiven) {
    if (at == used)
      ++used;
    given[at].thread = UINT32_MAX;
    given[at].handle = handle;
    given[at].object = object;
    given[at].records = lentRecords;
    given[at].serial = ++serials;
    given[at].parent = entryOf(weavecRtThread());
    if (given[at].parent == at + 1)
      given[at].parent = 0;
    given[at].parentSerial =
        given[at].parent == 0 ? 0 : given[given[at].parent - 1].serial;
    if ((lentCount != 0) != (given[at].waiting != 0))
      (void)__atomic_add_fetch(&waiting, lentCount != 0 ? 1U : ~0U,
                               __ATOMIC_RELAXED);
    given[at].waiting = lentCount != 0;
    given[at].count = lentCount;
    memcpy(given[at].parts, lentParts, lentCount * sizeof lentParts[0]);
    (void)__atomic_add_fetch(&weavecRtThreadsGiven, 1, __ATOMIC_RELEASE);
    (void)__atomic_add_fetch(&__weavec_rt_running, 1, __ATOMIC_RELEASE);
  }
  (void)pthread_mutex_unlock(&lock);
  if (at == MaxGiven)
    weavecRtDropRecords(lentRecords);
  lentCount = 0;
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
    shrink();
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
