/*===- weavec_sweep.c - Reuse after a sweep -------------------------*- C -*-===*\
|*
|* Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
|* See LICENSE for license information.
|* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
|*
|*===----------------------------------------------------------------------===*|
|*
|* RFC 0036, section 3.4. A released heap block waits in its class's
|* quarantine; a sweep moves it to the free list only when no pointer to it
|* is left:
|*
|*   1. stop every other thread (Darwin: thread_suspend; Linux: a signal
|*      whose handler waits), holding every allocator lock;
|*   2. mark, scanning conservatively word by aligned word: each thread's
|*      registers (vector ones too), stack and thread-specific data, every
|*      readable mapping of the process but the runtime's own, code and
|*      shared files the program cannot write (of the dyld shared cache,
|*      only the writable segments of the images the process loaded), and
|*      every live heap block (RFC 0037 section 1); in a program with typed
|*      code, a released block something refers to is cleared (RFC 0042
|*      section 9);
|*   3. recycle what nothing marked, and resume.
|*
|* A sweep that cannot stop every thread, or that finds a thread it did not
|* stop, recycles nothing: safety never depends on it running.
|*
|* The sweep runs on the thread whose release (or allocation) found the
|* quarantine over budget. It calls nothing that takes a lock another
|* thread could hold while stopped: no allocation, no stdio, no dyld.
|*
\*===----------------------------------------------------------------------===*/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif

#include "weavec_rt.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#else
#include <poll.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <linux/futex.h>
#endif

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif

/*===-- Internal mappings ---------------------------------------------------===*/

/* The runtime's own mappings, which hold no program pointer (the shadow,
 * the arena's reservation and metadata, the huge table, the marks). */
enum { InternalSlots = 512 };
static struct {
  uintptr_t low;
  uintptr_t high;
} internalRanges[InternalSlots];
static unsigned internalCount;
static WeavecRtLock internalLock;

void weavecRtInternal(uintptr_t low, uintptr_t high) {
  weavecRtLock(&internalLock);
  if (internalCount < InternalSlots) {
    internalRanges[internalCount].low = low;
    internalRanges[internalCount].high = high;
    ++internalCount;
  }
  weavecRtUnlock(&internalLock);
}

void weavecRtInternalDrop(uintptr_t low) {
  unsigned i;
  weavecRtLock(&internalLock);
  for (i = 0; i < internalCount; ++i)
    if (internalRanges[i].low == low) {
      internalRanges[i] = internalRanges[--internalCount];
      break;
    }
  weavecRtUnlock(&internalLock);
}

/*===-- The stopped world ---------------------------------------------------===*/

/* A stretch of memory to scan, and the stacks: a thread's stack is scanned
 * from its stack pointer (less the red zone below it) to the end of the
 * mapping that holds it; below it only when the mapping is not a thread's
 * own stack (RFC 0037 section 1). */
enum { MaxThreads = 4096 };
/* Words of a stopped thread's registers: general and vector (Darwin). */
enum { Registers = 128 };
#if defined(__x86_64__)
enum { RedZone = 128 };
#else
enum { RedZone = 0 };
#endif

typedef struct {
  /* Two stack pointers for each stopped thread on Linux (the handler's and
   * the interrupted code's) and the sweeping thread's. */
  uintptr_t stacks[2 * MaxThreads + 1];
  unsigned stackCount;
  /* Registers of the stopped threads (Darwin), scanned as words. */
  uintptr_t registers[MaxThreads][Registers];
  unsigned registerCount;
  /* Each thread's thread-specific data (Darwin: its TSD array). */
  uintptr_t tsd[MaxThreads + 1];
  unsigned tsdCount;
} World;

/* The sweep's state, mapped once: too large for a stack. */
static World *world;
static WeavecRtLock sweepLock;

void weavecRtSweepLock(void) { weavecRtLock(&sweepLock); }
void weavecRtSweepUnlock(void) { weavecRtUnlock(&sweepLock); }

static int trySweepLock(void) {
  return __atomic_exchange_n(&sweepLock.held, 1, __ATOMIC_ACQUIRE) == 0;
}

static uint64_t nanoseconds(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000000000ULL + (uint64_t)now.tv_nsec;
}

/* Sorts the internal ranges by their start, for scanExcluding. */
static void sortInternal(void) {
  unsigned i;
  for (i = 1; i < internalCount; ++i) {
    const uintptr_t low = internalRanges[i].low;
    const uintptr_t high = internalRanges[i].high;
    unsigned j = i;
    while (j > 0 && internalRanges[j - 1].low > low) {
      internalRanges[j] = internalRanges[j - 1];
      --j;
    }
    internalRanges[j].low = low;
    internalRanges[j].high = high;
  }
}

/*===-- Mark workers (RFC 0037 section 3) ----------------------------------===*/

/* The mark reads every root and every live heap block once, with no
 * tracing, so it divides without coordination: a large sweep lists its
 * ranges (words of memory, or runs of a region's slots) first, then the
 * sweeping thread and the workers take them one by one. Workers are
 * threads of the runtime's, on stacks of its own, never stopped, with every
 * signal blocked; they call nothing that takes a lock a stopped thread may
 * hold. */
enum {
  MaxWorkers = 7,
  WorkerStack = 256 * 1024,
  MarkChunk = 4 << 20,
  ParallelBytes = 64 << 20,
  WorkSlots = 1 << 16,
  WordsWork = 0xFFFFFFFFu
};

typedef struct {
  uintptr_t low;
  uintptr_t high;
  /* WordsWork: the words of [low, high); else the slots [low, high) of this
   * region. */
  uint32_t region;
} Work;

static Work *work;
static unsigned workCount;
static unsigned workNext;
static int collecting;
static unsigned workersWanted;
static unsigned workerCount;
static int workersFailed;
#if defined(__APPLE__)
static mach_port_t workerThreads[MaxWorkers];
#else
static volatile pid_t workerThreads[MaxWorkers];
#endif
static pthread_mutex_t workLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t workGo = PTHREAD_COND_INITIALIZER;
static pthread_cond_t workDone = PTHREAD_COND_INITIALIZER;
static unsigned workRound;
static unsigned workersFinished;

__attribute__((constructor)) static void readSweepThreads(void) {
  const char *text = getenv("WEAVEC_RT_SWEEP_THREADS");
  const long cores = sysconf(_SC_NPROCESSORS_ONLN);
  workersWanted = cores > 1 ? (unsigned)(cores - 1) : 0;
  if (text != NULL && *text >= '0' && *text <= '9')
    workersWanted = (unsigned)atoi(text);
  if (workersWanted > MaxWorkers)
    workersWanted = MaxWorkers;
}

static void markWork(const Work *item) {
  if (item->region == WordsWork)
    weavecRtMarkWords(item->low, item->high);
  else
    weavecRtMarkSlots(item->region, (uint32_t)item->low,
                      (uint32_t)item->high);
}

/* Lists an item, or marks it at once when the list is full. */
static void addWork(uintptr_t low, uintptr_t high, uint32_t region) {
  if (workCount < WorkSlots) {
    work[workCount].low = low;
    work[workCount].high = high;
    work[workCount].region = region;
    ++workCount;
  } else {
    const Work item = {low, high, region};
    markWork(&item);
  }
}

static void addSlots(unsigned region, uint32_t first, uint32_t last) {
  addWork(first, last, region);
}

/* Marks from the words of [low, high): now, or listed in chunks while a
 * parallel sweep collects its ranges. */
static void markRange(uintptr_t low, uintptr_t high) {
  if (!collecting) {
    weavecRtMarkWords(low, high);
    return;
  }
  while (high - low > MarkChunk) {
    addWork(low, low + MarkChunk, WordsWork);
    low += MarkChunk;
  }
  if (low < high)
    addWork(low, high, WordsWork);
}

static void takeWork(void) {
  for (;;) {
    const unsigned i = __atomic_fetch_add(&workNext, 1, __ATOMIC_RELAXED);
    if (i >= workCount)
      return;
    markWork(&work[i]);
  }
}

static void *markWorker(void *argument) {
  unsigned seen = 0;
#if defined(__APPLE__)
  (void)argument;
#else
  workerThreads[(uintptr_t)argument] = (pid_t)syscall(SYS_gettid);
#endif
  (void)pthread_mutex_lock(&workLock);
  for (;;) {
    while (workRound == seen)
      (void)pthread_cond_wait(&workGo, &workLock);
    seen = workRound;
    (void)pthread_mutex_unlock(&workLock);
    takeWork();
    (void)pthread_mutex_lock(&workLock);
    ++workersFinished;
    (void)pthread_cond_signal(&workDone);
  }
  return NULL;
}

/* Starts the workers a sweep of a large heap wants, before it stops the
 * world (signals are blocked, so the workers start with them blocked). */
static void startWorkers(void) {
  while (!workersFailed && workerCount < workersWanted &&
         weavecRtLiveBytes() >= ParallelBytes) {
    pthread_attr_t attributes;
    pthread_t thread;
    void *stack = mmap(NULL, WorkerStack, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    int ok = stack != MAP_FAILED && pthread_attr_init(&attributes) == 0;
    if (ok) {
      ok = pthread_attr_setstack(&attributes, stack, WorkerStack) == 0 &&
           pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED) ==
               0;
      /* Its stack holds no program pointer. */
      if (ok)
        weavecRtInternal((uintptr_t)stack, (uintptr_t)stack + WorkerStack);
#if !defined(__APPLE__)
      workerThreads[workerCount] = 0;
#endif
      /* (What the C library allocates for the thread is no leak.) */
      weavecRtStaying(1);
      ok = ok && pthread_create(&thread, &attributes, markWorker,
                                (void *)(uintptr_t)workerCount) == 0;
      weavecRtStaying(0);
      (void)pthread_attr_destroy(&attributes);
    }
    if (!ok) {
      workersFailed = 1;
      return;
    }
#if defined(__APPLE__)
    workerThreads[workerCount] = pthread_mach_thread_np(thread);
#else
    while (__atomic_load_n(&workerThreads[workerCount], __ATOMIC_ACQUIRE) == 0)
      sched_yield();
#endif
    ++workerCount;
  }
}

/* Marks the listed work on the sweeping thread and every worker. */
static void runWork(void) {
  (void)pthread_mutex_lock(&workLock);
  workNext = 0;
  workersFinished = 0;
  ++workRound;
  (void)pthread_cond_broadcast(&workGo);
  (void)pthread_mutex_unlock(&workLock);
  takeWork();
  (void)pthread_mutex_lock(&workLock);
  while (workersFinished < workerCount)
    (void)pthread_cond_wait(&workDone, &workLock);
  (void)pthread_mutex_unlock(&workLock);
}

#if defined(__APPLE__)
static int isWorker(mach_port_t thread) {
#else
static int isWorker(pid_t thread) {
#endif
  unsigned i;
  for (i = 0; i < workerCount; ++i)
    if (workerThreads[i] == thread)
      return 1;
  return 0;
}

void weavecRtSweepForkChild(void) {
  workerCount = 0;
  workRound = 0;
  workersFinished = 0;
  (void)pthread_mutex_init(&workLock, NULL);
  (void)pthread_cond_init(&workGo, NULL);
  (void)pthread_cond_init(&workDone, NULL);
}

/* Scans [low, high) but the runtime's own mappings in it (sorted). */
static void scanExcluding(uintptr_t low, uintptr_t high) {
  unsigned i;
  for (i = 0; i < internalCount && low < high; ++i) {
    const uintptr_t a = internalRanges[i].low;
    const uintptr_t b = internalRanges[i].high;
    if (b <= low || a >= high)
      continue;
    if (a > low)
      markRange(low, a);
    low = b;
  }
  if (low < high)
    markRange(low, high);
}

/* The lowest stack pointer of a stopped thread inside [low, high), or 0. */
static uintptr_t stackIn(uintptr_t low, uintptr_t high) {
  uintptr_t sp = 0;
  unsigned i;
  for (i = 0; i < world->stackCount; ++i)
    if (world->stacks[i] >= low && world->stacks[i] < high &&
        (sp == 0 || world->stacks[i] < sp))
      sp = world->stacks[i];
  return sp;
}

/* Scans a thread's own stack mapping from its lowest stack pointer: the
 * bytes below it are dead. Threads whose stacks share one mapping are all
 * scanned from it. */
static void scanStack(uintptr_t low, uintptr_t high) {
  const uintptr_t sp = stackIn(low, high);
  if (sp == 0)
    scanExcluding(low, high);
  else
    scanExcluding(sp - RedZone > low ? sp - RedZone : low, high);
}

/* The first address at or after `address` outside the runtime's own
 * mappings (sorted). */
static uintptr_t skipInternal(uintptr_t address) {
  unsigned i;
  for (i = 0; i < internalCount; ++i)
    if (address >= internalRanges[i].low && address < internalRanges[i].high)
      address = internalRanges[i].high;
  return address;
}

/* Whether `address` lies in one of the runtime's own mappings. */
static int internalAt(uintptr_t address) {
  unsigned i;
  for (i = 0; i < internalCount; ++i)
    if (address >= internalRanges[i].low && address < internalRanges[i].high)
      return 1;
  return 0;
}

#if defined(__APPLE__)

/*===-- Darwin --------------------------------------------------------------===*/

static thread_act_array_t threads;
static mach_msg_type_number_t threadCount;
/* The threads that terminated before they could be suspended: their port
 * is dead (a thread that pthread_join has seen exit may still be listed).
 * Nothing of theirs is a root, and their names stay held until the resume,
 * so that no new thread takes one. */
static unsigned char gone[MaxThreads];

static int stopThreads(void) {
  const thread_t self = mach_thread_self();
  mach_msg_type_number_t i;
  int ok = 1;
  (void)mach_port_deallocate(mach_task_self(), self);
  if (task_threads(mach_task_self(), &threads, &threadCount) != KERN_SUCCESS) {
    threads = NULL;
    threadCount = 0;
    return 0;
  }
  if (threadCount > MaxThreads)
    ok = 0;
  for (i = 0; i < threadCount && ok; ++i) {
    gone[i] = 0;
    if (threads[i] == self || isWorker(threads[i]))
      continue;
    if (thread_suspend(threads[i]) != KERN_SUCCESS) {
      thread_basic_info_data_t basic;
      mach_msg_type_number_t count = THREAD_BASIC_INFO_COUNT;
      /* A thread terminated; anything else (a thread that cannot be
       * suspended) holds up recycling. */
      gone[i] = thread_info(threads[i], THREAD_BASIC_INFO,
                            (thread_info_t)&basic, &count) != KERN_SUCCESS;
      ok = gone[i];
    }
  }
  /* The threads not suspended are not resumed either. */
  for (; i < threadCount; ++i)
    if (threads[i] != self && !isWorker(threads[i])) {
      (void)mach_port_deallocate(mach_task_self(), threads[i]);
      threads[i] = MACH_PORT_NULL;
    }
  if (!ok)
    return 0;
  /* Each thread's thread-specific data, the sweeping thread's too. */
  for (i = 0; i < threadCount; ++i) {
    thread_identifier_info_data_t identity;
    mach_msg_type_number_t count = THREAD_IDENTIFIER_INFO_COUNT;
    if (threads[i] == MACH_PORT_NULL || isWorker(threads[i]) ||
        gone[i])
      continue;
    if (thread_info(threads[i], THREAD_IDENTIFIER_INFO,
                    (thread_info_t)&identity, &count) != KERN_SUCCESS)
      return 0;
    world->tsd[world->tsdCount++] = (uintptr_t)identity.thread_handle;
  }
  /* Each stopped thread's registers, general and vector, and stack
   * pointer: a pointer may live only in a vector register (RFC 0037
   * section 1). */
  for (i = 0; i < threadCount; ++i) {
    uintptr_t *words = world->registers[world->registerCount];
    if (threads[i] == self || threads[i] == MACH_PORT_NULL ||
        isWorker(threads[i]) || gone[i])
      continue;
#if defined(__aarch64__)
    {
      arm_thread_state64_t state;
      arm_neon_state64_t vector;
      mach_msg_type_number_t count = ARM_THREAD_STATE64_COUNT;
      unsigned r;
      if (thread_get_state(threads[i], ARM_THREAD_STATE64,
                           (thread_state_t)&state, &count) != KERN_SUCCESS)
        return 0;
      for (r = 0; r < 29; ++r)
        words[r] = state.__x[r];
      words[29] = (uintptr_t)arm_thread_state64_get_fp(state);
      words[30] = (uintptr_t)arm_thread_state64_get_lr(state);
      world->stacks[world->stackCount] =
          (uintptr_t)arm_thread_state64_get_sp(state);
      count = ARM_NEON_STATE64_COUNT;
      if (thread_get_state(threads[i], ARM_NEON_STATE64,
                           (thread_state_t)&vector, &count) != KERN_SUCCESS)
        return 0;
      memcpy(words + 31, vector.__v, sizeof vector.__v);
    }
#elif defined(__x86_64__)
    {
      x86_thread_state64_t state;
      x86_avx_state64_t vector;
      mach_msg_type_number_t count = x86_THREAD_STATE64_COUNT;
      const size_t general = sizeof state / sizeof(uintptr_t);
      if (thread_get_state(threads[i], x86_THREAD_STATE64,
                           (thread_state_t)&state, &count) != KERN_SUCCESS)
        return 0;
      memcpy(words, &state, general * sizeof(uintptr_t));
      world->stacks[world->stackCount] = state.__rsp;
      count = x86_AVX_STATE64_COUNT;
      if (thread_get_state(threads[i], x86_AVX_STATE64,
                           (thread_state_t)&vector, &count) != KERN_SUCCESS) {
        /* No AVX: the SSE registers. */
        x86_float_state64_t sse;
        count = x86_FLOAT_STATE64_COUNT;
        if (thread_get_state(threads[i], x86_FLOAT_STATE64,
                             (thread_state_t)&sse, &count) != KERN_SUCCESS)
          return 0;
        memcpy(words + general, &sse,
               sizeof sse < (Registers - general) * sizeof(uintptr_t)
                   ? sizeof sse
                   : (Registers - general) * sizeof(uintptr_t));
      } else {
        memcpy(words + general, &vector,
               sizeof vector < (Registers - general) * sizeof(uintptr_t)
                   ? sizeof vector
                   : (Registers - general) * sizeof(uintptr_t));
      }
    }
#else
    return 0;
#endif
    ++world->registerCount;
    ++world->stackCount;
  }
  return 1;
}

static void resumeThreads(void) {
  const thread_t self = mach_thread_self();
  mach_msg_type_number_t i;
  (void)mach_port_deallocate(mach_task_self(), self);
  for (i = 0; i < threadCount; ++i) {
    if (threads[i] == MACH_PORT_NULL)
      continue;
    if (threads[i] != self && !isWorker(threads[i]) && !gone[i])
      (void)thread_resume(threads[i]);
    (void)mach_port_deallocate(mach_task_self(), threads[i]);
  }
  (void)vm_deallocate(mach_task_self(), (vm_address_t)threads,
                      threadCount * sizeof(thread_t));
  threads = NULL;
  threadCount = 0;
}

/* Whether a thread exists that was not stopped, compared by identity (a
 * thread that started while another exited keeps the count); one that
 * exited since is no root. */
static int threadsChanged(void) {
  thread_act_array_t now;
  mach_msg_type_number_t count;
  mach_msg_type_number_t i;
  int changed = 0;
  if (task_threads(mach_task_self(), &now, &count) != KERN_SUCCESS)
    return 1;
  for (i = 0; i < count && !changed; ++i) {
    mach_msg_type_number_t j = 0;
    if (!MACH_PORT_VALID(now[i]))
      continue;
    while (j < threadCount && threads[j] != now[i])
      ++j;
    changed = j == threadCount;
  }
  for (i = 0; i < count; ++i)
    (void)mach_port_deallocate(mach_task_self(), now[i]);
  (void)vm_deallocate(mach_task_self(), (vm_address_t)now,
                      count * sizeof(thread_t));
  return changed;
}

/* The pages of [low, high) the program may have written (mincore); a page
 * never touched, or a private file page never modified, holds nothing it
 * wrote. With `resident`, every resident page: a shared file's page that
 * msync wrote back is clean but holds what the program stored. */
static void scanResident(uintptr_t low, uintptr_t high, int resident) {
  enum { Pages = 4096 };
  const uintptr_t page = (uintptr_t)getpagesize();
  char vector[Pages];
  while (low < high) {
    const uintptr_t chunk =
        high - low > Pages * page ? Pages * page : high - low;
    const uintptr_t count = (chunk + page - 1) / page;
    uintptr_t i;
    uintptr_t run = 0;
    if (mincore((void *)low, (size_t)chunk, vector) != 0) {
      scanExcluding(low, low + chunk);
      low += chunk;
      continue;
    }
    /* Runs of touched pages, one scan each. */
    for (i = 0; i <= count; ++i) {
      /* A page the program may have written: modified, compressed or
       * paged out, or anonymous; not a clean page of a file (the shared
       * cache's data as dyld mapped it). */
      const int touched =
          i < count &&
          ((vector[i] & (MINCORE_MODIFIED | MINCORE_PAGED_OUT)) != 0 ||
           (vector[i] & (MINCORE_INCORE | MINCORE_ANONYMOUS)) ==
               (MINCORE_INCORE | MINCORE_ANONYMOUS) ||
           (resident && (vector[i] & MINCORE_INCORE) != 0));
      if (touched)
        continue;
      if (i > run) {
        const uintptr_t end = low + i * page < low + chunk ? low + i * page
                                                           : low + chunk;
        scanExcluding(low + run * page, end);
      }
      run = i + 1;
    }
    low += chunk;
  }
}

#ifndef VM_MEMORY_VM_RECLAIM
#define VM_MEMORY_VM_RECLAIM 22
#endif

enum { ScanNone, ScanTouched, ScanResident };

/* Which pages of a region may hold what the program wrote (RFC 0037
 * section 1): none of code it cannot write or of the kernel's reclaim ring
 * (the system allocator's free ranges); every resident page of a file
 * mapping it can write (a shared file's page that msync wrote back is
 * clean; the kernel reports a file mapped once as private, so a private
 * one is read so too); otherwise, whatever the protection now (memory made
 * read-only after it was written), the pages written or paged out (an
 * untouched page reads zero, a clean page of a file holds the file, and a
 * shared file mapping the program cannot write through has none). The
 * page counts cost one call per region; mincore then finds the pages, at
 * about a microsecond each. */
static int scanKind(const vm_region_submap_info_data_64_t *info) {
  const int writable = (info->protection & VM_PROT_WRITE) != 0;
  if ((info->protection & VM_PROT_READ) == 0 ||
      ((info->protection & VM_PROT_EXECUTE) != 0 && !writable) ||
      info->share_mode == SM_EMPTY || info->user_tag == VM_MEMORY_VM_RECLAIM)
    return ScanNone;
  if (info->external_pager && writable && info->pages_resident != 0)
    return ScanResident;
  return info->pages_dirtied != 0 || info->pages_swapped_out != 0 ? ScanTouched
                                                                   : ScanNone;
}

/* RFC 0036 section 3.4: the writable segments of the images the process
 * loaded from the dyld shared cache, kept from dyld's callbacks. The sweep
 * scans them instead of the cache's writable mappings, which hold the data
 * of every image in the cache (hundreds of megabytes the process never
 * touched, whose pages mincore would be asked about on every sweep). */
#ifndef MH_DYLIB_IN_CACHE
#define MH_DYLIB_IN_CACHE 0x80000000
#endif
extern const void *_dyld_get_shared_cache_range(size_t *length);

enum { ImageSegmentSlots = 4096 };
static struct {
  const struct mach_header *header;
  uintptr_t low;
  uintptr_t high;
} imageSegments[ImageSegmentSlots];
static unsigned imageSegmentCount;
/* Taken by the callbacks and by the sweep before it stops the threads, so
 * that no stopped thread holds it. */
static WeavecRtLock imageLock;
static uintptr_t cacheLow;
static uintptr_t cacheHigh;

static void addImage(const struct mach_header *header, intptr_t slide) {
  const struct mach_header_64 *image = (const struct mach_header_64 *)header;
  const struct load_command *command;
  uint32_t i;
  if (image->magic != MH_MAGIC_64 || (image->flags & MH_DYLIB_IN_CACHE) == 0)
    return;
  command = (const struct load_command *)(image + 1);
  weavecRtLock(&imageLock);
  for (i = 0; i < image->ncmds; ++i) {
    if (command->cmd == LC_SEGMENT_64) {
      const struct segment_command_64 *segment =
          (const struct segment_command_64 *)command;
      if ((segment->initprot & VM_PROT_WRITE) != 0 && segment->vmsize != 0 &&
          imageSegmentCount < ImageSegmentSlots) {
        imageSegments[imageSegmentCount].header = header;
        imageSegments[imageSegmentCount].low =
            (uintptr_t)(segment->vmaddr + (uint64_t)slide);
        imageSegments[imageSegmentCount].high =
            (uintptr_t)(segment->vmaddr + (uint64_t)slide + segment->vmsize);
        ++imageSegmentCount;
      }
    }
    command = (const struct load_command *)((const char *)command +
                                            command->cmdsize);
  }
  weavecRtUnlock(&imageLock);
}

static void removeImage(const struct mach_header *header, intptr_t slide) {
  unsigned i = 0;
  (void)slide;
  weavecRtLock(&imageLock);
  while (i < imageSegmentCount)
    if (imageSegments[i].header == header)
      imageSegments[i] = imageSegments[--imageSegmentCount];
    else
      ++i;
  weavecRtUnlock(&imageLock);
}

/* dyld calls addImage at once for every image already loaded. */
__attribute__((constructor)) static void watchImages(void) {
  size_t length = 0;
  const void *start = _dyld_get_shared_cache_range(&length);
  if (start == NULL || length == 0)
    return;
  cacheLow = (uintptr_t)start;
  cacheHigh = cacheLow + length;
  _dyld_register_func_for_add_image(addImage);
  _dyld_register_func_for_remove_image(removeImage);
}

static void lockImages(void) { weavecRtLock(&imageLock); }
static void unlockImages(void) { weavecRtUnlock(&imageLock); }

/* Every readable, writable mapping that was touched, but the shared
 * cache's, whose loaded images' writable segments are scanned instead;
 * whether the walk reached the end of the address space. */
static int scanMappings(void) {
  mach_vm_address_t address = 0;
  unsigned i;
  for (;;) {
    kern_return_t result;
    mach_vm_size_t size = 0;
    natural_t depth = 0;
    vm_region_submap_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
    /* The runtime's own reservations (the arena's committed chunks are a
     * region each) are skipped whole, not asked about one by one. */
    address = skipInternal(address);
    if (address >= cacheLow && address < cacheHigh)
      address = cacheHigh;
    result = mach_vm_region_recurse(mach_task_self(), &address, &size, &depth,
                                    (vm_region_recurse_info_t)&info, &count);
    if (result == KERN_INVALID_ADDRESS)
      break;
    if (result != KERN_SUCCESS)
      return 0;
    if (!info.is_submap && (address + size <= cacheLow || address >= cacheHigh)) {
      const int kind = scanKind(&info);
      const uintptr_t low = (uintptr_t)address;
      const uintptr_t high = (uintptr_t)(address + size);
      /* A thread's own stack (libpthread and the kernel tag it) is
       * resident from its stack pointer up, and dead below; any other
       * mapping holding a stack pointer (a coroutine's, a fiber pool's, a
       * stack the program gave pthread_attr_setstack) holds other stacks
       * below it. */
      if (kind != ScanNone && info.user_tag == VM_MEMORY_STACK &&
          stackIn(low, high) != 0)
        scanStack(low, high);
      else if (kind != ScanNone)
        scanResident(low, high, kind == ScanResident);
    }
    address += size;
  }
  for (i = 0; i < imageSegmentCount; ++i)
    scanResident(imageSegments[i].low, imageSegments[i].high, 0);
  /* Thread-specific data outside the stacks and the images' segments (the
   * main thread's lies in libpthread's data in the shared cache): each
   * thread's TSD array, up to the end of the region that holds it. */
  for (i = 0; i < world->tsdCount; ++i) {
    enum { TsdSlots = 1024 };
    mach_vm_address_t at = world->tsd[i];
    mach_vm_size_t size = 0;
    natural_t depth = 0;
    vm_region_submap_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
    uintptr_t high;
    if (world->tsd[i] < cacheLow || world->tsd[i] >= cacheHigh)
      continue;
    while (mach_vm_region_recurse(mach_task_self(), &at, &size, &depth,
                                  (vm_region_recurse_info_t)&info,
                                  &count) == KERN_SUCCESS &&
           info.is_submap) {
      ++depth;
      at = world->tsd[i];
      count = VM_REGION_SUBMAP_INFO_COUNT_64;
    }
    if (at > world->tsd[i] || (info.protection & VM_PROT_READ) == 0)
      continue;
    high = world->tsd[i] + TsdSlots * sizeof(uintptr_t);
    if (high > (uintptr_t)(at + size))
      high = (uintptr_t)(at + size);
    weavecRtMarkWords(world->tsd[i], high);
  }
  return 1;
}

/* RFC 0040 section 7: the resident bytes of writable private memory that
 * neither the runtime nor a thread's stack holds. */
size_t weavecRtUntrackedBytes(void) {
  mach_vm_address_t address = 0;
  size_t total = 0;
  for (;;) {
    mach_vm_size_t size = 0;
    natural_t depth = 0;
    vm_region_submap_info_data_64_t info;
    mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
    if (mach_vm_region_recurse(mach_task_self(), &address, &size, &depth,
                               (vm_region_recurse_info_t)&info,
                               &count) != KERN_SUCCESS)
      break;
    if (!info.is_submap && (info.protection & VM_PROT_WRITE) != 0 &&
        info.share_mode != SM_SHARED && info.user_tag != VM_MEMORY_STACK &&
        (address + size <= cacheLow || address >= cacheHigh) &&
        !internalAt((uintptr_t)address) &&
        !weavecRtHeapObjectAt((uintptr_t)address).found)
      total += (size_t)info.pages_resident * vm_page_size;
    address += size;
  }
  return total;
}

#else

/*===-- Linux ---------------------------------------------------------------===*/

static int stopSignal;
static pid_t stopped[MaxThreads];
static volatile uintptr_t stoppedSp[MaxThreads];
static volatile uintptr_t stoppedInterruptedSp[MaxThreads];
static unsigned stopTargets;
static int stoppedCount;
static int stopGeneration;
/* Whether a stop is in progress: a signal delivered after the sweep resumed
 * the threads is answered at once. */
static int stopping;

static long futex(int *address, int op, int value,
                  const struct timespec *timeout) {
  return syscall(SYS_futex, address, op, value, timeout, NULL, 0);
}

/*===-- Waits that a stop interrupts ---------------------------------------===*/

/* RFC 0036, amendment 11: SA_RESTART restarts read, but poll, epoll_wait,
 * nanosleep, a recv with a timeout and the like fail with EINTR when a handler
 * runs, in a program that handles no signal. So the handler goes on with the
 * wait itself and gives its result. What the thread waits in, and with which
 * arguments, the sweeper reads in /proc before it stops the thread. */
typedef struct WaitCall {
  long number;
  uintptr_t arguments[6];
  uintptr_t sp;
  uintptr_t pc;
} WaitCall;

static WaitCall stoppedCalls[MaxThreads];

/* What `interrupted` leaves in place of -EINTR: no system call returns it. */
enum { WaitAgain = -512, SignalBytes = 8 };

#if defined(__x86_64__) || defined(__aarch64__)

/* One system call, at a place that a nested handler knows. */
long weavecRtWaitCall(long number, const uintptr_t *arguments);
extern const char weavecRtWaitReturn[];
__asm__(".text\n"
        ".hidden weavecRtWaitCall\n"
        ".hidden weavecRtWaitReturn\n"
        ".globl weavecRtWaitCall\n"
        ".globl weavecRtWaitReturn\n"
        ".type weavecRtWaitCall, %function\n"
        ".p2align 4\n"
        "weavecRtWaitCall:\n"
        ".cfi_startproc\n"
#if defined(__x86_64__)
        "movq %rdi, %rax\n"
        "movq %rsi, %r11\n"
        "movq (%r11), %rdi\n"
        "movq 8(%r11), %rsi\n"
        "movq 16(%r11), %rdx\n"
        "movq 24(%r11), %r10\n"
        "movq 32(%r11), %r8\n"
        "movq 40(%r11), %r9\n"
        "syscall\n"
#else
        "mov x8, x0\n"
        "mov x9, x1\n"
        "ldp x0, x1, [x9]\n"
        "ldp x2, x3, [x9, #16]\n"
        "ldp x4, x5, [x9, #32]\n"
        "svc #0\n"
#endif
        "weavecRtWaitReturn:\n"
        "ret\n"
        ".cfi_endproc\n"
        ".size weavecRtWaitCall, .-weavecRtWaitCall\n");

static long waitCall(long number, uintptr_t a, uintptr_t b, uintptr_t c,
                     uintptr_t d, uintptr_t e, uintptr_t f) {
  const uintptr_t arguments[6] = {a, b, c, d, e, f};
  return weavecRtWaitCall(number, arguments);
}

static struct timespec timespecOf(uint64_t length) {
  struct timespec time;
  time.tv_sec = (time_t)(length / 1000000000ULL);
  time.tv_nsec = (long)(length % 1000000000ULL);
  return time;
}

static uint64_t lengthOf(const struct timespec *time) {
  return time->tv_sec < 0
             ? 0
             : (uint64_t)time->tv_sec * 1000000000ULL + (uint64_t)time->tv_nsec;
}

/* What is left until `deadline`; NULL for a wait with none. */
static uintptr_t remaining(const uint64_t *deadline, struct timespec *time) {
  uint64_t now;
  if (deadline == NULL)
    return 0;
  now = nanoseconds();
  *time = timespecOf(*deadline > now ? *deadline - now : 0);
  return (uintptr_t)time;
}

/* ppoll until `deadline`, the thread's signals (`mask`) unblocked meanwhile. */
static long pollAgain(uintptr_t fds, uintptr_t count, const uint64_t *deadline,
                      uintptr_t mask) {
  long result;
  do {
    struct timespec time;
    result = waitCall(SYS_ppoll, fds, count, remaining(deadline, &time), mask,
                      SignalBytes, 0);
  } while (result == WaitAgain);
  return result;
}

/* The same call again. */
static long callAgain(const WaitCall *call) {
  long result;
  do
    result = weavecRtWaitCall(call->number, call->arguments);
  while (result == WaitAgain);
  return result;
}

/* A sleep of `length` more, whose rest goes to `rest` if a signal of the
 * program ends it. */
static long sleepAgain(uint64_t length, struct timespec *rest, uintptr_t mask) {
  const uint64_t deadline = nanoseconds() + length;
  const long result = pollAgain(0, 0, &deadline, mask);
  if (result == -EINTR && rest != NULL)
    (void)remaining(&deadline, rest);
  return result;
}

/* A call on a socket with a timeout: until it is ready, then the call. Any
 * other call on a file restarts by itself. */
static long socketAgain(const WaitCall *call, int writes, uintptr_t mask) {
  struct timeval limit = {0, 0};
  socklen_t length = sizeof limit;
  struct pollfd fd = {(int)call->arguments[0],
                      (short)(writes ? POLLOUT : POLLIN), 0};
  uint64_t deadline;
  long result;
  if (syscall(SYS_getsockopt, fd.fd, SOL_SOCKET,
              writes ? SO_SNDTIMEO : SO_RCVTIMEO, &limit, &length) != 0 ||
      (limit.tv_sec == 0 && limit.tv_usec == 0))
    return -EINTR;
  deadline = nanoseconds() + (uint64_t)limit.tv_sec * 1000000000ULL +
             (uint64_t)limit.tv_usec * 1000ULL;
  result = pollAgain((uintptr_t)&fd, 1, &deadline, mask);
  if (result < 0)
    return result;
  return result == 0 ? -EAGAIN : callAgain(call);
}

/* Goes on with `call`, a wait that the stop interrupted, for a thread whose
 * mask is `mask`. -EINTR leaves it interrupted. */
static long waitOn(WaitCall *call, uint64_t mask) {
  uintptr_t *const arguments = call->arguments;
  const uintptr_t own = (uintptr_t)&mask;
  switch (call->number) {
#ifdef SYS_poll
  case SYS_poll: {
    const int limit = (int)arguments[2];
    const uint64_t deadline =
        nanoseconds() + (uint64_t)(limit > 0 ? limit : 0) * 1000000ULL;
    return pollAgain(arguments[0], arguments[1], limit < 0 ? NULL : &deadline,
                     own);
  }
#endif
  case SYS_ppoll: /* (The kernel stored in the timeout what is left of it.) */
    if (arguments[3] == 0) {
      arguments[3] = own;
      arguments[4] = SignalBytes;
    }
    return callAgain(call);
#ifdef SYS_select
  case SYS_select: /* (As above, and in microseconds.) */
#endif
  case SYS_pselect6: {
    struct {
      uintptr_t set;
      size_t size;
    } given = {own, SignalBytes};
    struct timeval *const kept =
        call->number == SYS_pselect6 ? NULL : (struct timeval *)arguments[4];
    struct timespec time;
    long result;
    if (call->number == SYS_pselect6) {
      if (arguments[5] != 0 && *(const uintptr_t *)arguments[5] != 0)
        return callAgain(call);
    } else if (kept != NULL) {
      time.tv_sec = kept->tv_sec;
      time.tv_nsec = kept->tv_usec * 1000;
      arguments[4] = (uintptr_t)&time;
    }
    arguments[5] = (uintptr_t)&given;
    call->number = SYS_pselect6;
    result = callAgain(call);
    if (kept != NULL) {
      kept->tv_sec = time.tv_sec;
      kept->tv_usec = time.tv_nsec / 1000;
    }
    return result;
  }
#ifdef SYS_epoll_wait
  case SYS_epoll_wait:
    arguments[4] = 0;
    __attribute__((fallthrough));
#endif
  case SYS_epoll_pwait: {
    const int limit = (int)arguments[3];
    const uint64_t deadline =
        nanoseconds() + (uint64_t)(limit > 0 ? limit : 0) * 1000000ULL;
    long result;
    if (arguments[4] == 0) {
      arguments[4] = own;
      arguments[5] = SignalBytes;
    }
    do {
      const uint64_t now = nanoseconds();
      if (limit > 0)
        arguments[3] = deadline > now ? (deadline - now + 999999U) / 1000000U
                                      : 0;
      result = waitCall(SYS_epoll_pwait, arguments[0], arguments[1],
                        arguments[2], arguments[3], arguments[4], arguments[5]);
    } while (result == WaitAgain);
    return result;
  }
#ifdef SYS_epoll_pwait2
  case SYS_epoll_pwait2: {
    const struct timespec *const limit = (const struct timespec *)arguments[3];
    const uint64_t deadline =
        nanoseconds() + (limit != NULL ? lengthOf(limit) : 0);
    long result;
    if (arguments[4] == 0) {
      arguments[4] = own;
      arguments[5] = SignalBytes;
    }
    do {
      struct timespec time;
      result = waitCall(SYS_epoll_pwait2, arguments[0], arguments[1],
                        arguments[2],
                        remaining(limit != NULL ? &deadline : NULL, &time),
                        arguments[4], arguments[5]);
    } while (result == WaitAgain);
    return result;
  }
#endif
  case SYS_nanosleep: /* (The kernel stored what is left, where asked to.) */
    return sleepAgain(
        lengthOf((const struct timespec *)arguments[arguments[1] != 0 ? 1 : 0]),
        (struct timespec *)arguments[1], own);
  case SYS_clock_nanosleep: {
    const struct timespec *const asked = (const struct timespec *)arguments[2];
    if ((arguments[1] & TIMER_ABSTIME) != 0) {
      struct timespec now;
      uint64_t from;
      if (syscall(SYS_clock_gettime, arguments[0], &now) != 0)
        return -EINTR;
      from = lengthOf(&now);
      return sleepAgain(lengthOf(asked) > from ? lengthOf(asked) - from : 0,
                        NULL, own);
    }
    return sleepAgain(
        lengthOf((const struct timespec *)arguments[arguments[3] != 0 ? 3 : 2]),
        (struct timespec *)arguments[3], own);
  }
#ifdef SYS_pause
  case SYS_pause:
#endif
  case SYS_rt_sigsuspend: {
    long result;
    do
      result = waitCall(SYS_rt_sigsuspend,
                        call->number == SYS_rt_sigsuspend ? arguments[0] : own,
                        SignalBytes, 0, 0, 0, 0);
    while (result == WaitAgain);
    return result;
  }
  case SYS_read:
  case SYS_readv:
  case SYS_recvfrom:
  case SYS_recvmsg:
#ifdef SYS_accept
  case SYS_accept:
#endif
  case SYS_accept4:
    return socketAgain(call, 0, own);
  case SYS_write:
  case SYS_writev:
  case SYS_sendto:
  case SYS_sendmsg:
  case SYS_connect:
    return socketAgain(call, 1, own);
  case SYS_futex: /* (sem_timedwait: until a time, not for one.) */
    if (((int)arguments[1] & FUTEX_CMD_MASK) != FUTEX_WAIT_BITSET)
      return -EINTR;
    break;
  case SYS_rt_sigtimedwait:
  case SYS_semtimedop:
#ifdef SYS_semop
  case SYS_semop:
#endif
  case SYS_msgrcv:
  case SYS_msgsnd:
    break;
  default:
    return -EINTR;
  }
  /* These take no mask: a signal that is there already ends the wait, as it
   * would have. */
  {
    const int bounded = call->number == SYS_rt_sigtimedwait ? 2
                        : call->number == SYS_semtimedop    ? 3
                                                            : -1;
    const struct timespec *const limit =
        bounded < 0 ? NULL : (const struct timespec *)arguments[bounded];
    const uint64_t deadline =
        nanoseconds() + (limit != NULL ? lengthOf(limit) : 0);
    uint64_t pending = 0;
    long result;
    (void)syscall(SYS_rt_sigpending, &pending, sizeof pending);
    if ((pending & ~mask) != 0)
      return -EINTR;
    (void)syscall(SYS_rt_sigprocmask, SIG_SETMASK, &mask, NULL, sizeof mask);
    do {
      struct timespec time;
      if (limit != NULL)
        arguments[bounded] = remaining(&deadline, &time);
      result = weavecRtWaitCall(call->number, arguments);
    } while (result == WaitAgain);
    return result;
  }
}

/* The registers of the interrupted code that a system call uses. */
#if defined(__x86_64__)
#define WEAVEC_RT_WAIT_PC(uc) ((uc)->uc_mcontext.gregs[REG_RIP])
#define WEAVEC_RT_WAIT_SP(uc) ((uc)->uc_mcontext.gregs[REG_RSP])
#define WEAVEC_RT_WAIT_RESULT(uc) ((uc)->uc_mcontext.gregs[REG_RAX])
typedef greg_t WaitRegister;
#else
#define WEAVEC_RT_WAIT_PC(uc) ((uc)->uc_mcontext.pc)
#define WEAVEC_RT_WAIT_SP(uc) ((uc)->uc_mcontext.sp)
#define WEAVEC_RT_WAIT_RESULT(uc) ((uc)->uc_mcontext.regs[0])
typedef unsigned long long WaitRegister;
#endif

#if defined(__aarch64__)
/* The first argument of the call at `code`, whose register has the result now:
 * glibc keeps it in a register that calls preserve while it asks how the thread
 * may be canceled, and moves it just before the call. Zero if it is not there:
 * no wait has a first argument that is zero, but by its own choice. */
static int firstArgument(const ucontext_t *uc, const uint32_t *code,
                         uintptr_t *value) {
  uint32_t written = 0; /* (Those that the instructions passed assign.) */
  int i;
  for (i = 1; i <= 8; ++i) {
    const uint32_t each = code[-i];
    const unsigned into = each & 31U;
    /* Other arguments, loaded: ldp xA, xB, [xN, #n], and ldr xA, [xN, #n]. */
    if ((each & 0xffc00000U) == 0xa9400000U ||
        (each & 0xffc00000U) == 0xf9400000U) {
      const unsigned second =
          (each & 0xffc00000U) == 0xa9400000U ? each >> 10 & 31U : into;
      if (into == 0 || into > 8 || second == 0 || second > 8)
        return 0;
      written |= 1U << into | 1U << second;
      continue;
    }
    if (into != 0) {
      /* Only a move or an address into the registers of other arguments. */
      if (into > 8 || ((each & 0x1c000000U) != 0x10000000U &&
                       (each & 0x0e000000U) != 0x0a000000U))
        return 0;
      written |= 1U << into;
      continue;
    }
    if ((each & 0xffe0ffffU) == 0xaa0003e0U) { /* mov x0, xN */
      const unsigned from = each >> 16 & 31U;
      if (from > 28 || (from < 19 && (from == 0 || (written >> from & 1U) != 0)))
        return 0;
      *value = (uintptr_t)uc->uc_mcontext.regs[from];
      return 1;
    }
    if ((each & 0xffe0001fU) == 0xd2800000U) { /* mov x0, #n */
      *value = each >> 5 & 0xffffU;
      return 1;
    }
    return 0;
  }
  return 0;
}
#endif

/* Goes on with the wait that the handler interrupted, if it did one; `call` is
 * what the sweeper saw the thread wait in. */
static void goOn(ucontext_t *uc, WaitCall *call) {
  const uintptr_t pc = (uintptr_t)WEAVEC_RT_WAIT_PC(uc);
  uint64_t mask;
  if ((long)WEAVEC_RT_WAIT_RESULT(uc) != -EINTR)
    return;
  /* (In a wait that an earlier stop goes on with: that handler sees to it.) */
  if (pc == (uintptr_t)weavecRtWaitReturn) {
    WEAVEC_RT_WAIT_RESULT(uc) = (WaitRegister)WaitAgain;
    return;
  }
  if (call->pc != pc || call->sp != (uintptr_t)WEAVEC_RT_WAIT_SP(uc)) {
#if defined(__x86_64__)
    /* It began to wait after the sweeper looked: only the number is gone from
     * the registers, and it is in the instruction before: mov $7, %eax, or
     * xor %eax, %eax, for read. */
    const unsigned char *const code = (const unsigned char *)pc;
    int number = SYS_read;
    if (code[-1] != 0x05 || code[-2] != 0x0f)
      return;
    if (code[-7] == 0xb8)
      memcpy(&number, code - 6, sizeof number);
    else if (code[-3] != 0xc0 || (code[-4] != 0x31 && code[-4] != 0x33))
      return;
    call->number = number;
    call->arguments[0] = (uintptr_t)uc->uc_mcontext.gregs[REG_RDI];
    call->arguments[1] = (uintptr_t)uc->uc_mcontext.gregs[REG_RSI];
    call->arguments[2] = (uintptr_t)uc->uc_mcontext.gregs[REG_RDX];
    call->arguments[3] = (uintptr_t)uc->uc_mcontext.gregs[REG_R10];
    call->arguments[4] = (uintptr_t)uc->uc_mcontext.gregs[REG_R8];
    call->arguments[5] = (uintptr_t)uc->uc_mcontext.gregs[REG_R9];
#else
    /* The same, and only the first argument is gone from the registers. */
    const uint32_t *const code = (const uint32_t *)pc;
    int i;
    if (code[-1] != 0xd4000001U || /* svc #0 */
        !firstArgument(uc, code - 1, &call->arguments[0]))
      return;
    call->number = (long)uc->uc_mcontext.regs[8];
    for (i = 1; i < 6; ++i)
      call->arguments[i] = (uintptr_t)uc->uc_mcontext.regs[i];
#endif
  }
  memcpy(&mask, &uc->uc_sigmask, sizeof mask);
  mask &= ~((uint64_t)1 << (__atomic_load_n(&stopSignal, __ATOMIC_RELAXED) - 1));
  WEAVEC_RT_WAIT_RESULT(uc) = (WaitRegister)waitOn(call, mask);
}

/* What `/proc/self/task/<task>/syscall` says that the thread waits in:
 * "7 0x7f.. 0x1 0x64 0x0 0x0 0x0 0x7ffd.. 0x7f..", or "running". */
static void noteCall(pid_t task, WaitCall *call) {
  char text[256];
  char path[64];
  char *at = text;
  uintptr_t values[8];
  long got;
  int i;
  const int fd = (snprintf(path, sizeof path, "/proc/self/task/%d/syscall",
                           (int)task),
                  open(path, O_RDONLY | O_CLOEXEC));
  call->pc = 0;
  if (fd < 0)
    return;
  got = (long)read(fd, text, sizeof text - 1);
  (void)close(fd);
  if (got <= 0 || text[0] < '0' || text[0] > '9')
    return;
  text[got] = 0;
  call->number = strtol(at, &at, 10);
  for (i = 0; i < 8; ++i)
    values[i] = (uintptr_t)strtoull(at, &at, 16);
  memcpy(call->arguments, values, sizeof call->arguments);
  call->sp = values[6];
  call->pc = values[7];
}

#else
static void goOn(ucontext_t *uc, WaitCall *call) {
  (void)uc;
  (void)call;
}
static void noteCall(pid_t task, WaitCall *call) {
  (void)task;
  (void)call;
}
#endif

static void stopHandler(int signal, siginfo_t *info, void *context) {
  const int saved = errno;
  const pid_t self = (pid_t)syscall(SYS_gettid);
  const int generation = __atomic_load_n(&stopGeneration, __ATOMIC_ACQUIRE);
  volatile uintptr_t here = 0;
  WaitCall call;
  unsigned i;
  (void)signal;
  (void)info;
  for (i = 0; i < stopTargets && stopped[i] != self; ++i)
    ;
  /* (Read before the answer: the next stop writes it again.) */
  if (i < stopTargets)
    call = stoppedCalls[i];
  else
    call.pc = 0;
  /* Only the threads asked count: not the sweeper, nor one sent it by kill. */
  if (!__atomic_load_n(&stopping, __ATOMIC_ACQUIRE) || i == stopTargets) {
    goOn((ucontext_t *)context, &call);
    errno = saved;
    return;
  }
  __builtin_unwind_init();
  stoppedSp[i] = (uintptr_t)&here;
#if defined(__x86_64__)
  stoppedInterruptedSp[i] =
      (uintptr_t)((const ucontext_t *)context)->uc_mcontext.gregs[REG_RSP];
#elif defined(__aarch64__)
  stoppedInterruptedSp[i] =
      (uintptr_t)((const ucontext_t *)context)->uc_mcontext.sp;
#endif
  __atomic_add_fetch(&stoppedCount, 1, __ATOMIC_RELEASE);
  (void)futex(&stoppedCount, FUTEX_WAKE_PRIVATE, 1, NULL);
  while (__atomic_load_n(&stopGeneration, __ATOMIC_ACQUIRE) == generation)
    (void)futex(&stopGeneration, FUTEX_WAIT_PRIVATE, generation, NULL);
  goOn((ucontext_t *)context, &call);
  errno = saved;
}

/* The signal that stops threads: WEAVEC_RT_SWEEP_SIGNAL, SIGPWR, or SIGXCPU
 * when the program handles SIGPWR; 0 when none is free. `again`, after the
 * program took the chosen one, skips a signal it handles even when asked. */
static void chooseSignal(int again) {
  static const int Candidates[2] = {SIGPWR, SIGXCPU};
  const char *text = getenv("WEAVEC_RT_SWEEP_SIGNAL");
  const int asked = text != NULL ? atoi(text) : 0;
  int i;
  __atomic_store_n(&stopSignal, 0, __ATOMIC_RELAXED);
  for (i = asked != 0 ? -1 : 0; i < 2; ++i) {
    const int signal = i < 0 ? asked : Candidates[i];
    struct sigaction old;
    struct sigaction action;
    if (sigaction(signal, NULL, &old) != 0)
      continue;
    if ((i >= 0 || again) &&
        ((old.sa_flags & SA_SIGINFO) != 0 ||
         (old.sa_handler != SIG_DFL && old.sa_handler != SIG_IGN)))
      continue;
    memset(&action, 0, sizeof action);
    action.sa_sigaction = stopHandler;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    sigfillset(&action.sa_mask);
    if (sigaction(signal, &action, NULL) == 0) {
      const uint64_t bit = (uint64_t)1 << (signal - 1);
      __atomic_store_n(&stopSignal, signal, __ATOMIC_RELAXED);
      (void)syscall(SYS_rt_sigprocmask, SIG_UNBLOCK, &bit, NULL, sizeof bit);
      return;
    }
  }
}

static void chooseFirst(void) { chooseSignal(0); }

static int installHandler(void) {
  static pthread_once_t once = PTHREAD_ONCE_INIT;
  (void)pthread_once(&once, chooseFirst);
  return __atomic_load_n(&stopSignal, __ATOMIC_RELAXED) != 0;
}

/* Before each stop: a handler the program set for the signal since it was
 * chosen (Boehm GC's SIGPWR) must not run for a sweep, so another free one
 * is chosen (RFC 0038, amendment 21). Under the sweep's lock. */
static int ownSignal(void) {
  struct sigaction current;
  if (installHandler() && (sigaction(stopSignal, NULL, &current) != 0 ||
                           current.sa_sigaction != stopHandler))
    chooseSignal(1);
  return __atomic_load_n(&stopSignal, __ATOMIC_RELAXED) != 0;
}

/* RFC 0038, amendment 13: masks the program sets leave out the sweep's
 * signal (chosen at the first, before a thread can block it), and the C
 * library's two internal ones as its own functions do. */
static int setMask(int how, const sigset_t *set, sigset_t *old) {
  uint64_t mask = 0;
  if (set != NULL && how != SIG_UNBLOCK) {
    const int signal =
        installHandler() ? __atomic_load_n(&stopSignal, __ATOMIC_RELAXED) : 0;
    mask = (signal != 0 ? (uint64_t)1 << (signal - 1) : 0) | (uint64_t)3 << 31;
    mask = ~mask & *(const uint64_t *)(const void *)set;
    set = (const sigset_t *)(const void *)&mask;
  }
  return (int)syscall(SYS_rt_sigprocmask, how, set, old, sizeof mask);
}

WEAVEC_RT_REPLACEABLE int sigprocmask(int how, const sigset_t *set,
                                      sigset_t *old) {
  return setMask(how, set, old);
}

WEAVEC_RT_REPLACEABLE int pthread_sigmask(int how, const sigset_t *set,
                                          sigset_t *old) {
  return setMask(how, set, old) != 0 ? errno : 0;
}

/* The tasks of the process, by reading /proc/self/task with getdents64
 * (opendir allocates). */
static unsigned listTasks(pid_t *out, unsigned max, int *overflow) {
  char buffer[4096];
  unsigned count = 0;
  const int fd = open("/proc/self/task", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  *overflow = 0;
  if (fd < 0)
    return 0;
  for (;;) {
    const long got = syscall(SYS_getdents64, fd, buffer, sizeof buffer);
    long at = 0;
    if (got <= 0)
      break;
    while (at < got) {
      const unsigned short length = *(unsigned short *)(buffer + at + 16);
      const char *name = buffer + at + 19;
      if (name[0] >= '0' && name[0] <= '9') {
        if (count < max)
          out[count++] = (pid_t)atoi(name);
        else
          *overflow = 1;
      }
      at += length;
    }
  }
  (void)close(fd);
  return count;
}

static pid_t tasks[MaxThreads];
static unsigned taskCount;

static int stopThreads(void) {
  const pid_t self = (pid_t)syscall(SYS_gettid);
  const pid_t process = getpid();
  int overflow;
  unsigned i;
  unsigned sent = 0;
  uint64_t deadline;
  taskCount = listTasks(tasks, MaxThreads, &overflow);
  if (overflow || taskCount == 0)
    return 0;
  if (taskCount == 1 + workerCount)
    return 1;
  if (!ownSignal())
    return 0;
  stopTargets = 0;
  for (i = 0; i < taskCount; ++i)
    if (tasks[i] != self && !isWorker(tasks[i])) {
      stoppedSp[stopTargets] = 0;
      stoppedInterruptedSp[stopTargets] = 0;
      stopped[stopTargets++] = tasks[i];
    }
  __atomic_store_n(&stoppedCount, 0, __ATOMIC_RELEASE);
  __atomic_store_n(&stopping, 1, __ATOMIC_RELEASE);
  for (i = 0; i < stopTargets; ++i) {
    noteCall(stopped[i], &stoppedCalls[i]);
    if (syscall(SYS_tgkill, process, stopped[i], stopSignal) == 0)
      ++sent;
    else
      stopped[i] = 0;
  }
  /* A thread that does not answer within a second (it blocks the signal)
   * holds up recycling; one that has exited (pthread_join may return before
   * it leaves the list, and an exiting thread takes no signal) is no root. */
  deadline = nanoseconds() + 1000000000ULL;
  for (;;) {
    const int now = __atomic_load_n(&stoppedCount, __ATOMIC_ACQUIRE);
    struct timespec wait = {0, 1000000};
    if ((unsigned)now >= sent)
      break;
    if (nanoseconds() > deadline)
      return 0;
    (void)futex(&stoppedCount, FUTEX_WAIT_PRIVATE, now, &wait);
    for (i = 0; i < stopTargets; ++i)
      if (stopped[i] != 0 &&
          __atomic_load_n(&stoppedSp[i], __ATOMIC_ACQUIRE) == 0 &&
          syscall(SYS_tgkill, process, stopped[i], 0) != 0 && errno == ESRCH) {
        stopped[i] = 0;
        --sent;
      }
  }
  for (i = 0; i < stopTargets; ++i) {
    if (stopped[i] == 0 || stoppedSp[i] == 0)
      continue;
    world->stacks[world->stackCount] = stoppedSp[i];
    ++world->stackCount;
    if (stoppedInterruptedSp[i] != 0) {
      world->stacks[world->stackCount] = stoppedInterruptedSp[i];
      ++world->stackCount;
    }
  }
  return 1;
}

static void resumeThreads(void) {
  __atomic_store_n(&stopping, 0, __ATOMIC_RELEASE);
  __atomic_add_fetch(&stopGeneration, 1, __ATOMIC_RELEASE);
  (void)futex(&stopGeneration, FUTEX_WAKE_PRIVATE, 0x7fffffff, NULL);
  /* Every stopped thread has left the handler's wait before the next stop
   * can reuse the table: they leave on the generation, which only grows. */
}

static int threadsChanged(void) {
  pid_t now[MaxThreads];
  int overflow;
  const unsigned count = listTasks(now, MaxThreads, &overflow);
  unsigned i;
  unsigned j;
  /* By identity: a thread that exited since is no root. */
  if (overflow)
    return 1;
  for (i = 0; i < count; ++i) {
    for (j = 0; j < taskCount && tasks[j] != now[i]; ++j) {
    }
    if (j == taskCount)
      return 1;
  }
  return 0;
}

/* Parses a hexadecimal number at *at. */
static uintptr_t hex(const char **at) {
  uintptr_t value = 0;
  for (;;) {
    const char c = **at;
    unsigned digit;
    if (c >= '0' && c <= '9')
      digit = (unsigned)(c - '0');
    else if (c >= 'a' && c <= 'f')
      digit = (unsigned)(c - 'a' + 10);
    else
      return value;
    value = value * 16 + digit;
    ++*at;
  }
}

/* /proc/self/maps, read whole into a buffer of the runtime's own. */
static char *mapsText;
static size_t mapsRoom;

static size_t readMaps(void) {
  size_t used = 0;
  const int fd = open("/proc/self/maps", O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return 0;
  for (;;) {
    long got;
    if (used + 4096 > mapsRoom) {
      const size_t room = mapsRoom == 0 ? (size_t)1 << 20 : mapsRoom * 2;
      char *grown = (char *)mmap(NULL, room, PROT_READ | PROT_WRITE,
                                 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
      if ((void *)grown == MAP_FAILED) {
        (void)close(fd);
        return 0;
      }
      weavecRtInternal((uintptr_t)grown, (uintptr_t)grown + room);
      if (mapsText != NULL) {
        memcpy(grown, mapsText, used);
        weavecRtInternalDrop((uintptr_t)mapsText);
        (void)munmap(mapsText, mapsRoom);
      }
      mapsText = grown;
      mapsRoom = room;
    }
    got = read(fd, mapsText + used, mapsRoom - used - 1);
    if (got < 0 && errno == EINTR)
      continue;
    if (got < 0) {
      (void)close(fd);
      return 0;
    }
    if (got == 0)
      break;
    used += (size_t)got;
  }
  (void)close(fd);
  mapsText[used] = 0;
  return used;
}

/* The resident pages of [low, high) (mincore), for the part of a mapping
 * below a stack pointer that is not a thread's own stack. With `pagemap`
 * (/proc/self/pagemap), for a private mapping the program cannot write,
 * the pages present or swapped that are not a file's: what it wrote
 * before it took the permission away (RFC 0037 section 1), and not the
 * pages of a mapped file, which every sweep would read again. */
static void scanResident(uintptr_t low, uintptr_t high, int pagemap) {
  enum { Pages = 512 };
  const uintptr_t page = (uintptr_t)getpagesize();
  unsigned char vector[Pages];
  uint64_t entries[Pages];
  low &= ~(page - 1);
  /* (Not the runtime's own: its reservations are large.) */
  while ((low = skipInternal(low)) < high) {
    const uintptr_t chunk =
        high - low > Pages * page ? Pages * page : high - low;
    const uintptr_t count = (chunk + page - 1) / page;
    const int mapped =
        pagemap >= 0 && pread(pagemap, entries, count * sizeof *entries,
                              (off_t)(low / page * sizeof *entries)) ==
                            (ssize_t)(count * sizeof *entries);
    uintptr_t i;
    if (!mapped && mincore((void *)low, (size_t)chunk, vector) != 0) {
      scanExcluding(low, low + chunk);
    } else {
      for (i = 0; i < count; ++i)
        /* Bits 63, 62 and 61: present, swapped, a file's page. */
        if (mapped ? (entries[i] >> 61) == 4 || ((entries[i] >> 62) & 1) != 0
                   : (vector[i] & 1) != 0) {
          const uintptr_t end = low + (i + 1) * page;
          scanExcluding(low + i * page, end < high ? end : high);
        }
    }
    low += chunk;
  }
}

/* Every readable mapping but code the program cannot write, a shared
 * mapping it cannot write through, a device's and the kernel's (RFC 0037
 * section 1); whether /proc/self/maps could be read. The main thread's
 * stack ("[stack]") is dead below its stack pointer; a thread's stack that
 * glibc mapped is not named, so below a stack pointer anywhere else the
 * resident pages are read: they may be other stacks of a coroutine pool. */
static int scanMappings(void) {
  const char *at;
  int pagemap;
  if (readMaps() == 0)
    return 0;
  pagemap = open("/proc/self/pagemap", O_RDONLY | O_CLOEXEC);
  at = mapsText;
  while (*at != 0) {
    const uintptr_t low = hex(&at);
    uintptr_t high;
    int readable;
    int writable;
    int executable;
    int shared;
    ++at;
    high = hex(&at);
    ++at;
    readable = at[0] == 'r';
    writable = at[1] == 'w';
    executable = at[2] == 'x';
    shared = at[3] == 's';
    if (readable && (writable || (!executable && !shared))) {
      /* [vvar] and [vsyscall] hold the kernel's data; a device mapping
       * might be readable. Shared memory under /dev is memory: POSIX
       * shared memory (/dev/shm), shared anonymous mappings ("/dev/zero
       * (deleted)") and hugetlbfs. */
      const char *name = at;
      while (*name != 0 && *name != '\n' && *name != '[' && *name != '/')
        ++name;
      if (strncmp(name, "[vvar", 5) == 0 || strncmp(name, "[vsys", 5) == 0) {
        /* The kernel's. */
      } else if (strncmp(name, "/dev/", 5) != 0 ||
                 strncmp(name, "/dev/shm/", 9) == 0 ||
                 strncmp(name, "/dev/zero", 9) == 0 ||
                 strncmp(name, "/dev/hugepages/", 15) == 0) {
        const uintptr_t sp = stackIn(low, high);
        if (!writable) {
          scanResident(low, high, pagemap);
        } else if (sp == 0 || strncmp(name, "[stack]", 7) == 0) {
          scanStack(low, high);
        } else {
          const uintptr_t live = sp - RedZone > low ? sp - RedZone : low;
          scanResident(low, live, -1);
          scanExcluding(live, high);
        }
      }
    }
    while (*at != 0 && *at != '\n')
      ++at;
    if (*at == '\n')
      ++at;
  }
  if (pagemap >= 0)
    (void)close(pagemap);
  return 1;
}

/* RFC 0040 section 7 (above): anonymous writable private mappings and the
 * C library's heap, their resident pages. */
size_t weavecRtUntrackedBytes(void) {
  const char *at;
  size_t total = 0;
  const size_t page = (size_t)sysconf(_SC_PAGESIZE);
  if (readMaps() == 0)
    return 0;
  for (at = mapsText; *at != 0;) {
    const uintptr_t low = hex(&at);
    uintptr_t high;
    const char *name;
    ++at;
    high = hex(&at);
    ++at;
    name = at;
    while (*name != 0 && *name != '\n' && *name != '[' && *name != '/')
      ++name;
    if (at[1] == 'w' && at[3] == 'p' &&
        (*name == '\n' || *name == 0 || strncmp(name, "[heap]", 6) == 0) &&
        !internalAt(low) && !weavecRtHeapObjectAt(low).found) {
      unsigned char resident[4096];
      uintptr_t from;
      for (from = low; from < high; from += sizeof resident * page) {
        const size_t pages = (high - from) / page < sizeof resident
                                 ? (high - from) / page
                                 : sizeof resident;
        size_t i;
        if (mincore((void *)from, pages * page, (void *)resident) != 0)
          break;
        for (i = 0; i < pages; ++i)
          total += (resident[i] & 1) != 0 ? page : 0;
      }
    }
    while (*at != 0 && *at != '\n')
      ++at;
    if (*at == '\n')
      ++at;
  }
  return total;
}

static void lockImages(void) {}
static void unlockImages(void) {}

#endif

/*===-- The sweep -----------------------------------------------------------===*/

static struct weavecRtSweepCounts lastCounts;
unsigned long long weavecRtSweepNanos;
unsigned long long weavecRtSweepLongest;

static int mapWorld(void) {
  void *map;
  if (world != NULL)
    return 1;
  map = mmap(NULL, sizeof(World), PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (map == MAP_FAILED)
    return 0;
  weavecRtInternal((uintptr_t)map, (uintptr_t)map + sizeof(World));
  world = (World *)map;
  map = mmap(NULL, WorkSlots * sizeof(Work), PROT_READ | PROT_WRITE,
             MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (map != MAP_FAILED) {
    weavecRtInternal((uintptr_t)map, (uintptr_t)map + WorkSlots * sizeof(Work));
    work = (Work *)map;
  }
  return 1;
}

void weavecRtSweep(void) {
  uint64_t started;
  struct weavecRtSweepCounts counts = {0, 0, 0};
  int marked = 0;
  sigset_t every;
  sigset_t saved;
  /* The calling thread's callee-saved registers are spilled to this frame,
   * which its stack scan covers: it is scanned from `here`. */
  volatile uintptr_t here = 0;
  __builtin_unwind_init();
  if (weavecRtAllocatorNested())
    return;
  /* The sweeping thread's released slots join the quarantine, and its free
   * ones the free lists, so that what it released is recycled now and
   * slots are reused in address order after. */
  weavecRtFlushThread();
  if (!weavecRtSweepWanted() || !trySweepLock())
    return;
  if (!mapWorld()) {
    weavecRtSweepUnlock();
    return;
  }
  /* While it holds the allocator's locks the sweeping thread is the only
   * one running, so the kernel delivers the process's signals to it: a
   * handler that allocated would wait for itself (RFC 0037 section 1). */
  sigfillset(&every);
  (void)pthread_sigmask(SIG_BLOCK, &every, &saved);
  if (work != NULL)
    startWorkers();
  started = nanoseconds();
  lockImages();
  weavecRtLockAll();
  world->stackCount = 0;
  world->registerCount = 0;
  world->tsdCount = 0;
  if (stopThreads() && weavecRtPrepareMarks()) {
    unsigned i;
    marked = 1;
    world->stacks[world->stackCount] = (uintptr_t)&here;
    ++world->stackCount;
    sortInternal();
    for (i = 0; i < world->registerCount; ++i)
      weavecRtMarkWords((uintptr_t)world->registers[i],
                        (uintptr_t)(world->registers[i] + Registers));
    /* Without every root, nothing is recycled. A large heap is marked by
     * the workers too (RFC 0037 section 3). */
    const int parallel = workerCount != 0 && weavecRtLiveBytes() >= ParallelBytes;
    int scanned;
    if (parallel) {
      workCount = 0;
      collecting = 1;
      scanned = scanMappings();
      collecting = 0;
      weavecRtHeapWork(addSlots, MarkChunk);
      runWork();
      weavecRtMarkHuge();
    } else {
      scanned = scanMappings();
      weavecRtMarkHeap();
    }
    /* RFC 0042 section 9: the released blocks still referred to. */
    weavecRtClearReleased();
    weavecRtRecycle(&counts, scanned && !threadsChanged());
    weavecRtCount(WeavecRtStatSweeps);
    lastCounts = counts;
  }
  resumeThreads();
  weavecRtUnlockAll();
  unlockImages();
  (void)pthread_sigmask(SIG_SETMASK, &saved, NULL);
  {
    const uint64_t ended = nanoseconds();
    const uint64_t took = ended - started;
    weavecRtSweepNanos += took;
    if (took > weavecRtSweepLongest)
      weavecRtSweepLongest = took;
    weavecRtSwept(ended, took, marked);
  }
  /* RFC 0058 section 8: the monitor's findings, written with the threads
   * running (a report symbolizes, which may allocate) and before another
   * sweep can add to them. */
  if (marked)
    weavecRtReportWatched();
  weavecRtSweepUnlock();
}

/* Clears the dead stack below its caller, so that nothing a frame of the
 * check does not write holds an old pointer. */
__attribute__((noinline)) static void clearDeadStack(void) {
  volatile uintptr_t dead[1024];
  size_t i;
  for (i = 0; i < sizeof dead / sizeof dead[0]; ++i)
    dead[i] = 0;
}

/* RFC 0065: the same roots, and a mark that follows them through the live
 * blocks. */
__attribute__((noinline)) static int findLeaks(void) {
  sigset_t every;
  sigset_t saved;
  int checked = 0;
  volatile uintptr_t here = 0;
  __builtin_unwind_init();
  if (weavecRtAllocatorNested())
    return -1;
  weavecRtFlushThread();
  weavecRtSweepLock();
  if (!mapWorld()) {
    weavecRtSweepUnlock();
    return -1;
  }
  sigfillset(&every);
  (void)pthread_sigmask(SIG_BLOCK, &every, &saved);
  lockImages();
  weavecRtLockAll();
  world->stackCount = 0;
  world->registerCount = 0;
  world->tsdCount = 0;
  if (stopThreads() && weavecRtLeaksBegin()) {
    unsigned i;
    world->stacks[world->stackCount] = (uintptr_t)&here;
    ++world->stackCount;
    sortInternal();
    for (i = 0; i < world->registerCount; ++i)
      weavecRtMarkWords((uintptr_t)world->registers[i],
                        (uintptr_t)(world->registers[i] + Registers));
    checked = scanMappings() && !threadsChanged();
    weavecRtLeaksEnd(checked);
  }
  resumeThreads();
  weavecRtUnlockAll();
  unlockImages();
  (void)pthread_sigmask(SIG_SETMASK, &saved, NULL);
  if (checked) {
    size_t count;
    const struct weavecRtLeak *found = weavecRtLeaksFound(&count);
    if (count != 0)
      weavecRtReportLeaks(found, count);
    checked = count != 0;
  } else {
    checked = -1;
  }
  weavecRtSweepUnlock();
  return checked;
}

int weavecRtFindLeaks(void) {
  clearDeadStack();
  return findLeaks();
}

void weavecRtLastSweep(struct weavecRtSweepCounts *out) { *out = lastCounts; }
