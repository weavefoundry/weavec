/*===- rt_test.c - Tests of the WeaveC runtime --------------------*- C -*-===*\
|*
|* Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
|* See LICENSE for license information.
|* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
|*
|*===----------------------------------------------------------------------===*|
|*
|* RFC 0035, section 5, and RFC 0036. One program, linked with the runtime's
|* objects (internal functions included), so `malloc` here is the arena's. Each test is a
|* function; a test that must stop the program runs in a child process and
|* the parent checks how it died. Run without arguments for every test, or
|* with the names of the tests to run.
|*
\*===----------------------------------------------------------------------===*/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif

#define WEAVEC_RT_TEST 1 /* (its code outside the runtime's section) */
#include "../weavec_rt.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif

#if !defined(__APPLE__)
/* (The runtime defines it where the C library does; libSystem has only a
 * variant symbol.) */
void *reallocarray(void *, size_t, size_t);
#endif

/* Sizes no allocator can serve, which the compiler must not see. */
static volatile size_t tooMany = (size_t)-1;

static int failures;
static const char *current;

#define CHECK(condition)                                                       \
  do {                                                                         \
    if (!(condition)) {                                                        \
      fprintf(stderr, "%s:%d: %s: check failed: %s\n", __FILE__, __LINE__,     \
              current, #condition);                                            \
      ++failures;                                                              \
    }                                                                          \
  } while (0)

/* Keeps the compiler from seeing through a pointer: the tests free and
 * index what no correct program would. */
static void *identity(void *p) { return p; }
static void *(*volatile launder)(void *) = identity;
static void *opaque(void *p) { return launder(p); }

static int inArena(const void *p) {
  return (uintptr_t)p - __weavec_rt_heap.base < __weavec_rt_heap.bytes;
}

/* Whether the n bytes at p are addressable. */
static int addressable(const void *p, size_t n) {
  return __weavec_rt_range_ok((uintptr_t)p, n);
}

static unsigned char shadowAt(const void *p) {
  return *weavecRtShadowOf((uintptr_t)p);
}

/* Runs `body` in a child; how it ended: 0 a normal exit, the signal that
 * stopped it otherwise. Its standard error goes to `log` when given. */
static int endOf(void (*body)(void), const char *log) {
  int status = 0;
  const pid_t child = fork();
  if (child == 0) {
    /* The fatal message is expected, and so is the trap: no core dump (a
     * system that hands each one to a crash reporter would take seconds). */
    const struct rlimit none = {0, 0};
    (void)setrlimit(RLIMIT_CORE, &none);
    (void)freopen(log != NULL ? log : "/dev/null", "w", stderr);
    body();
    _exit(0);
  }
  if (child < 0 || waitpid(child, &status, 0) != child)
    return -1;
  return WIFSIGNALED(status) ? WTERMSIG(status) : 0;
}

/* True when `body` died by a trap. */
static int trapsIn(void (*body)(void)) {
  const int end = endOf(body, NULL);
  return end == SIGTRAP || end == SIGILL;
}

/* True when `body` was stopped: a trap, or the C library's abort. */
static int stopsIn(void (*body)(void)) {
  const int end = endOf(body, NULL);
  return end == SIGTRAP || end == SIGILL || end == SIGABRT || end == SIGSEGV ||
         end == SIGBUS;
}

/* The first line `body` printed on standard error. */
static void firstLine(void (*body)(void), char *line, size_t size) {
  char path[] = "/tmp/weavec_rt_test_XXXXXX";
  const int fd = mkstemp(path);
  FILE *file;
  line[0] = 0;
  if (fd < 0)
    return;
  close(fd);
  (void)endOf(body, path);
  file = fopen(path, "r");
  if (file != NULL) {
    if (fgets(line, (int)size, file) == NULL)
      line[0] = 0;
    fclose(file);
  }
  unlink(path);
}

/*===-- The shadow ----------------------------------------------------------===*/

static void testShadowReady(void) {
  void *p = opaque(malloc(1));
  CHECK(weavecRtShadowReady());
  CHECK(__weavec_rt_shadow.bits >= 39 && __weavec_rt_shadow.bits <= 48);
  /* The arena lies inside the window. */
  CHECK(weavecRtInWindow(__weavec_rt_heap.base + __weavec_rt_heap.bytes - 1));
  /* Untracked memory is addressable. */
  {
    char local[64];
    CHECK(addressable(opaque(local), sizeof local));
  }
  free(p);
}

/*===-- The allocator -------------------------------------------------------===*/

static void testClasses(void) {
  size_t size;
  /* Every size around every class boundary: the block is in the arena, its
   * bytes are addressable and zero, and the byte after it is not. */
  for (size = 0; size < 70000; size = size < 600 ? size + 1 : size + size / 7) {
    unsigned char *p = (unsigned char *)opaque(malloc(size));
    size_t i;
    CHECK(p != NULL);
    if (p == NULL)
      return;
    CHECK(inArena(p));
    CHECK(((uintptr_t)p & 15) == 0);
    for (i = 0; i < size; ++i)
      if (p[i] != 0) {
        CHECK(!"a fresh block is zero");
        break;
      }
    memset(p, 0xa5, size);
    CHECK(addressable(p, size));
    CHECK(!addressable(p + size, 1));
    CHECK(!addressable(p, size + 1));
    CHECK(__weavec_rt_size(p) == size);
    free(p);
    CHECK(!addressable(p, 1));
    CHECK(shadowAt(p) == WeavecRtShadowHeapFreed);
  }
}

static void testShadowEncoding(void) {
  /* RFC 0037 section 7: a whole granule holds its object's color, a
   * partial one 1ccc kkkk; colors are never 0, their low bits never 7. */
  unsigned char *p = (unsigned char *)opaque(malloc(20));
  unsigned char *q = (unsigned char *)opaque(malloc(20));
  const unsigned char color = weavecRtColorOfHeap((uintptr_t)p);
  unsigned n;
  CHECK(color != 0 && color < 0x80 && (color & 7) != 7);
  CHECK(shadowAt(p) == color);
  CHECK(shadowAt(p + 16) == weavecRtShadowPartialOf(color, 4));
  CHECK(weavecRtShadowClass(shadowAt(p + 16)) == (color & 7U));
  /* Neighbors differ. */
  CHECK(weavecRtColorOfHeap((uintptr_t)q) != color);
  for (n = 0; n < 111; ++n)
    CHECK(weavecRtColor(n) != weavecRtColor(n + 1) &&
          weavecRtColor(n) != 0 && (weavecRtColor(n) & 7) != 7);
  /* The slot of a 20-byte block is 32 bytes: no granule after it. */
  free(p);
  free(q);
  p = (unsigned char *)opaque(malloc(16));
  CHECK(weavecRtShadowFull(shadowAt(p)) && shadowAt(p) != 0);
  CHECK(shadowAt(p + 16) == WeavecRtShadowHeapTail);
  free(p);
  CHECK(shadowAt(p) == WeavecRtShadowHeapFreed);
}

/* The program's path, for a test that runs in a copy of itself. */
static const char *program;

/* RFC 0036 section 3.4: an address no word of the program holds. */
static const uintptr_t Hidden = 0x5a5a5a5a5a5a5a5aULL;

/* Allocates `n` bytes, writes them, releases them, and returns the
 * address hidden, so that no pointer to the block is left once it returns
 * (its frame is below the stack pointer, which a sweep does not scan). */
static __attribute__((noinline)) uintptr_t releaseHere(size_t n) {
  unsigned char *volatile p = (unsigned char *)malloc(n);
  uintptr_t hidden;
  memset(p, 0xff, n);
  hidden = (uintptr_t)p ^ Hidden;
  free(p);
  CHECK(!addressable(p, 1));
  p = NULL;
  return hidden;
}

/* Releases the block 16 KiB below the caller, where scrubStack clears
 * whatever the allocator's calls left behind. */
static __attribute__((noinline)) uintptr_t releasedBlock(size_t n) {
  volatile unsigned char depth[16384];
  depth[0] = 0;
  return releaseHere(n) + depth[0];
}

/* Clears the stack below the caller, where released frames left copies. */
static __attribute__((noinline)) void scrubStack(void) {
  unsigned char scratch[65536];
  memset(scratch, 0, sizeof scratch);
  /* Keeps the optimizer from removing the stores to a dead array. */
  __asm__ volatile("" : : "r"(scratch) : "memory");
}

static void testReuseIsZero(void) {
  /* A released slot comes back after a sweep, zeroed. */
  unsigned round;
  for (round = 0; round < 16; ++round) {
    unsigned char *p;
    unsigned i;
    (void)releasedBlock(200);
    scrubStack();
    weavecRtSweep();
    p = (unsigned char *)opaque(malloc(200));
    for (i = 0; i < 200; ++i)
      CHECK(p[i] == 0);
    CHECK(addressable(p, 200) && !addressable(p, 201));
    free(p);
  }
}

static void testAlignment(void) {
  size_t alignment;
  for (alignment = 16; alignment <= ((size_t)1 << 22); alignment <<= 1) {
    size_t size;
    for (size = 1; size < 3 * alignment; size = size * 2 + 5) {
      void *p = opaque(aligned_alloc(alignment, size));
      void *q = NULL;
      CHECK(p != NULL);
      CHECK(((uintptr_t)p & (alignment - 1)) == 0);
      CHECK(__weavec_rt_size(p) == size);
      CHECK(addressable(p, size));
      CHECK(posix_memalign(&q, alignment, size) == 0);
      CHECK(((uintptr_t)q & (alignment - 1)) == 0);
      free(p);
      free(q);
    }
  }
  {
    void *q = NULL;
    size_t odd = 24;
    CHECK(posix_memalign(&q, 3, 8) == EINVAL);
    CHECK(aligned_alloc((size_t)(uintptr_t)opaque((void *)odd), 8) == NULL);
  }
}

static void testRealloc(void) {
  char *p = (char *)opaque(malloc(40));
  char *same;
  char *moved;
  memset(p, 'a', 40);
  /* Within the class: the block stays, and the bytes it gains are zero. */
  same = (char *)realloc(p, 36);
  CHECK(same == p);
  CHECK(__weavec_rt_size(p) == 36);
  CHECK(addressable(p, 36) && !addressable(p, 37));
  same = (char *)opaque(realloc(p, 44));
  CHECK(same == p);
  p = same;
  CHECK(p[35] == 'a' && p[36] == 0 && p[43] == 0);
  CHECK(addressable(p, 44) && !addressable(p, 45));
  /* Out of the class: a new block, and the old one is released. */
  moved = (char *)opaque(realloc(p, 5000));
  CHECK(moved != p);
  CHECK(moved[0] == 'a' && moved[35] == 'a' && moved[36] == 0 &&
        moved[4999] == 0);
  CHECK(!addressable(p, 1));
  CHECK(addressable(moved, 5000));
  /* realloc(p, 0) releases and returns an empty block. */
  p = (char *)opaque(realloc(moved, 0));
  CHECK(p != NULL && __weavec_rt_size(p) == 0);
  CHECK(!addressable(moved, 1));
  CHECK(!addressable(p, 1));
  free(p);
  p = (char *)realloc(NULL, 10);
  CHECK(p != NULL && __weavec_rt_size(p) == 10);
  free(p);
  CHECK(opaque(calloc(tooMany, 16)) == NULL);
#if !defined(__APPLE__)
  CHECK(opaque(reallocarray(NULL, tooMany, 16)) == NULL);
#endif
}

/* Allocates blocks of `n` bytes until one is `target` (at most 256): that
 * block, or null; the others are released again. A sweep hands released
 * slots out in address order, so the target need not be the first. Not
 * inlined: its array would sit, uninitialized, in the frame the sweep scans. */
static __attribute__((noinline)) unsigned char *reuse(uintptr_t target,
                                                       size_t n) {
  unsigned char *taken[256];
  unsigned char *found = NULL;
  unsigned count = 0;
  unsigned i;
  while (count < 256 && found == NULL) {
    unsigned char *p = (unsigned char *)opaque(malloc(n));
    if ((uintptr_t)p == target)
      found = p;
    else
      taken[count++] = p;
  }
  for (i = 0; i < count; ++i)
    free(taken[i]);
  return found;
}

static void testSweepRecycles(void) {
  /* A released block nothing points to is reused after a sweep, and its
   * bytes are zero again. (A size class no other test or library call
   * uses: a stale copy of an earlier block's address, left in a frame the
   * scan reads, would keep the slot.) */
  /* Not the class's first slot: its address, the region's start, may lie
   * in data the sweep reads. */
  void *volatile first = opaque(malloc(2700));
  volatile uintptr_t hidden = releasedBlock(2700);
  unsigned char *again;
  unsigned i;
  int zero = 1;
  scrubStack();
  weavecRtSweep();
  again = reuse(hidden ^ Hidden, 2700);
  CHECK(again != NULL);
  if (again == NULL)
    return;
  CHECK(addressable(again, 2700));
  for (i = 0; i < 2700; ++i)
    zero &= again[i] == 0;
  CHECK(zero);
  free(again);
  free(first);
}

static void testQuarantineHolds(void) {
  /* A released block a variable still points to is never reused, however
   * many sweeps run. */
  void *volatile p = opaque(malloc(1000));
  unsigned i;
  free(p);
  for (i = 0; i < 100; ++i) {
    void *q = opaque(malloc(1000));
    CHECK(q != p);
    free(q);
    weavecRtSweep();
  }
  CHECK(!addressable(p, 1));
}

static void *volatile *heapHolder;

static void testSweepFollowsTheHeap(void) {
  /* A pointer stored in a live heap block keeps its target; once it is
   * overwritten, the target is reused. (A size class of its own, as
   * above.) */
  void *volatile first = opaque(malloc(5300));
  volatile uintptr_t hidden = releasedBlock(5300);
  heapHolder = (void *volatile *)malloc(64);
  heapHolder[3] = (void *)(hidden ^ Hidden);
  scrubStack();
  weavecRtSweep();
  {
    void *q = opaque(malloc(5300));
    CHECK((uintptr_t)q != (hidden ^ Hidden));
    CHECK(!addressable(heapHolder[3], 1));
    free(q);
  }
  heapHolder[3] = NULL;
  scrubStack();
  weavecRtSweep();
  {
    unsigned char *q = reuse(hidden ^ Hidden, 5300);
    CHECK(q != NULL);
    free(q);
  }
  free((void *)heapHolder);
  heapHolder = NULL;
  free(first);
}

static void testReleaseKeepsBytes(void) {
  /* RFC 0042 section 9: a release writes nothing in the block (its stack
   * and size are kept beside it), so a typed function holding a pointer to
   * it reads the program's bytes, and a report still names the release. */
  uint64_t *volatile p = (uint64_t *)opaque(malloc(48));
  unsigned i;
  int same = 1;
  for (i = 0; i < 6; ++i)
    p[i] = 0x0123456789abcdefULL + i;
  free((void *)p);
  for (i = 0; i < 6; ++i)
    same &= p[i] == 0x0123456789abcdefULL + i;
  CHECK(same);
  {
    const struct weavecRtHeapObject object =
        weavecRtHeapObjectAt((uintptr_t)p);
    CHECK(object.found && !object.live);
    CHECK(object.size == 48);
  }
}

static void *volatile *releasedHolder;

static void testSweepClearsReleasedBlocks(void) {
  /* RFC 0042 section 9: in a program with typed code, a released block a
   * pointer still refers to is kept and cleared at the sweep, and what it
   * pointed to is reused. (A size class of its own.) */
  void *volatile first = opaque(malloc(6100));
  volatile uintptr_t inner = releasedBlock(6100);
  const unsigned stacks = weavecRtHeapStacks;
  __weavec_rt_typed_program();
  releasedHolder = (void *volatile *)malloc(6100);
  releasedHolder[5] = (void *)(inner ^ Hidden);
  free((void *)releasedHolder);
  scrubStack();
  weavecRtSweep();
  CHECK(releasedHolder[5] == NULL);
  {
    unsigned char *q = reuse(inner ^ Hidden, 6100);
    CHECK(q != NULL);
    CHECK((uintptr_t)q != (uintptr_t)releasedHolder);
    free(q);
  }
  weavecRtTypedProgram = 0;
  weavecRtHeapStacks = stacks;
  releasedHolder = NULL;
  free(first);
}

static void *volatile threadHeld;
static volatile int threadRelease;

static void *holder(void *argument) {
  /* Keeps the block in a local (a register or the stack) until told. */
  void *volatile mine = argument;
  while (!__atomic_load_n(&threadRelease, __ATOMIC_ACQUIRE))
    sched_yield();
  mine = NULL;
  return mine;
}

static uint64_t monotonic(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000000000ULL + (uint64_t)now.tv_nsec;
}

static void testPacing(void) {
  /* RFC 0036 section 3.3: past the soft budget (64 MiB, RFC 0037 section
   * 2.4), a release sweeps only once eight times the last sweep's duration
   * has passed; the hard budget (128 MiB) sweeps at once. */
  enum { Block = 60000, Count = 1300 };
  static void *blocks[Count];
  unsigned long long before;
  unsigned i;
  weavecRtSweep();
  before = weavecRtStats[WeavecRtStatSweeps];
  for (i = 0; i < Count; ++i)
    blocks[i] = opaque(malloc(Block));
  /* As if the last sweep had just taken 1,000 seconds. */
  weavecRtSwept(monotonic(), 1000000000000ULL, 1);
  for (i = 0; i < Count; ++i)
    free(blocks[i]);
  CHECK(weavecRtStats[WeavecRtStatSweeps] == before);
  /* As if it had taken no time: the next release sweeps. */
  weavecRtSwept(monotonic(), 0, 1);
  free(opaque(malloc(Block)));
  CHECK(weavecRtStats[WeavecRtStatSweeps] == before + 1);
  /* RFC 0038 amendment 26: after a sweep that could not mark, nothing is
   * swept until another hard budget is released, however short it was. */
  before = weavecRtStats[WeavecRtStatSweeps];
  for (i = 0; i < Count; ++i)
    blocks[i] = opaque(malloc(Block));
  weavecRtSwept(monotonic(), 0, 0);
  for (i = 0; i < Count; ++i)
    free(blocks[i]);
  CHECK(weavecRtStats[WeavecRtStatSweeps] == before);
  weavecRtSwept(monotonic(), 0, 1);
}

static void testLibraryDataIsScanned(void) {
  /* A block only the C library's own data points to (the buffer stdin was
   * given lives in its FILE, in the library's data; on Darwin, in the
   * dyld shared cache, scanned through the image table) is not reused. */
  enum { Bytes = 7000 };
  char *buffer = (char *)opaque(malloc(Bytes));
  volatile uintptr_t hidden = (uintptr_t)buffer ^ Hidden;
  unsigned char *again;
  CHECK(setvbuf(stdin, buffer, _IOFBF, Bytes) == 0);
  buffer = NULL;
  free((void *)(hidden ^ Hidden));
  scrubStack();
  weavecRtSweep();
  again = reuse(hidden ^ Hidden, Bytes);
  CHECK(again == NULL);
  (void)setvbuf(stdin, NULL, _IONBF, 0);
}

/* Stores the address `hidden` hides at `holder`. Not inlined: the
 * address must not stay in the caller's registers. */
static __attribute__((noinline)) void plant(void *volatile *holder,
                                            uintptr_t hidden) {
  *holder = (void *)(hidden ^ Hidden);
}

/* Whether a block whose only pointer is stored at `holder` survives a
 * sweep; `then` runs after the store and before the sweep, and again with
 * `undo` set after it. */
static int keptByThen(void *volatile *holder, size_t bytes,
                      void (*then)(void *, int undo), void *argument) {
  /* Not the class's first slot, whose address the heap's table holds. */
  void *volatile first = opaque(malloc(bytes));
  volatile uintptr_t hidden = releasedBlock(bytes);
  unsigned char *again;
  plant(holder, hidden);
  if (then != NULL)
    then(argument, 0);
  scrubStack();
  weavecRtSweep();
  again = reuse(hidden ^ Hidden, bytes);
  if (then != NULL)
    then(argument, 1);
  *holder = NULL;
  if (again != NULL)
    free(again);
  free(first);
  return again == NULL;
}

static int keptBy(void *volatile *holder, size_t bytes) {
  return keptByThen(holder, bytes, NULL, NULL);
}

static void testSharedMemoryIsScanned(void) {
  /* A pointer kept only in shared memory keeps its block: a shared
   * anonymous mapping (on Linux "/dev/zero (deleted)" in /proc/self/maps)
   * and, on Linux, POSIX shared memory under /dev/shm. (Size classes of
   * their own, as above.) */
  void *volatile *shared =
      (void *volatile *)mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                             MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  CHECK((void *)shared != MAP_FAILED);
  if ((void *)shared != MAP_FAILED) {
    CHECK(keptBy(shared, 6100));
    (void)munmap((void *)shared, 4096);
  }
#if defined(__linux__)
  {
    char name[64];
    int fd;
    (void)snprintf(name, sizeof name, "/dev/shm/weavec-rt-test-%d",
                   (int)getpid());
    fd = open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd >= 0) {
      void *volatile *posix = NULL;
      (void)unlink(name);
      if (ftruncate(fd, 4096) == 0)
        posix = (void *volatile *)mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                                       MAP_SHARED, fd, 0);
      (void)close(fd);
      CHECK(posix != NULL && (void *)posix != MAP_FAILED);
      if (posix != NULL && (void *)posix != MAP_FAILED) {
        CHECK(keptBy(posix, 6900));
        (void)munmap((void *)posix, 4096);
      }
    }
  }
#endif
}

static void testSweepStopsThreads(void) {
  /* A pointer only another thread holds keeps its block. */
  volatile uintptr_t hidden = releasedBlock(48);
  pthread_t thread;
  CHECK(pthread_create(&thread, NULL, holder, (void *)(hidden ^ Hidden)) == 0);
  scrubStack();
  weavecRtSweep();
  {
    unsigned i;
    void *blocks[8];
    for (i = 0; i < 8; ++i) {
      blocks[i] = opaque(malloc(48));
      CHECK((uintptr_t)blocks[i] != (hidden ^ Hidden));
    }
    for (i = 0; i < 8; ++i)
      free(blocks[i]);
  }
  __atomic_store_n(&threadRelease, 1, __ATOMIC_RELEASE);
  CHECK(pthread_join(thread, NULL) == 0);
  threadRelease = 0;
}

static int blockerReady;

static void *blocker(void *argument) {
  /* Blocks every signal it may, as CPython's watchdog thread does. */
  sigset_t every;
  (void)argument;
  sigfillset(&every);
  CHECK(pthread_sigmask(SIG_SETMASK, &every, NULL) == 0);
  __atomic_store_n(&blockerReady, 1, __ATOMIC_RELEASE);
  while (!__atomic_load_n(&threadRelease, __ATOMIC_ACQUIRE))
    sched_yield();
  return NULL;
}

/* A thread that recycling waits on is created before the block is
 * released, on every C library: a new thread starts with copies of its
 * creator's state, which the sweep scans with the thread (RFC 0038,
 * amendment 30). glibc 2.35's pthread_create copies 128 bytes of its frame,
 * a signal mask the kernel filled 8 of, into the thread's descriptor;
 * on 2.39, clone copies the creator's callee-saved registers, which the
 * thread's first frames save. */
static void testSweepStopsBlockingThreads(void) {
  /* RFC 0038 amendment 13: a thread that blocks every signal is still
   * stopped, so the sweep recycles. */
  void *volatile first;
  volatile uintptr_t hidden;
  unsigned char *again;
  pthread_t thread;
  CHECK(pthread_create(&thread, NULL, blocker, NULL) == 0);
  while (!__atomic_load_n(&blockerReady, __ATOMIC_ACQUIRE))
    sched_yield();
  first = opaque(malloc(3300));
  hidden = releasedBlock(3300);
  scrubStack();
  weavecRtSweep();
  again = reuse(hidden ^ Hidden, 3300);
  CHECK(again != NULL);
  free(again);
  free(first);
  __atomic_store_n(&threadRelease, 1, __ATOMIC_RELEASE);
  CHECK(pthread_join(thread, NULL) == 0);
  threadRelease = 0;
}

static volatile int programStops;

static void programHandler(int signal) {
  (void)signal;
  ++programStops;
}

static void *waiter(void *argument) {
  (void)argument;
  __atomic_store_n(&blockerReady, 2, __ATOMIC_RELEASE);
  while (!__atomic_load_n(&threadRelease, __ATOMIC_ACQUIRE))
    sched_yield();
  return NULL;
}

static void testSweepLeavesProgramSignals(void) {
  /* RFC 0038 amendment 21: a program that sets its own handler for the
   * sweep's signal after the runtime chose it (Boehm GC's SIGPWR) never has
   * it run by a sweep, which stops threads with another signal. */
#if defined(__linux__)
  void *volatile first;
  volatile uintptr_t hidden;
  unsigned char *again;
  pthread_t thread;
  sigset_t none;
  sigemptyset(&none);
  CHECK(pthread_sigmask(SIG_BLOCK, &none, NULL) == 0);
  CHECK(signal(SIGPWR, programHandler) != SIG_ERR);
  CHECK(pthread_create(&thread, NULL, waiter, NULL) == 0);
  while (__atomic_load_n(&blockerReady, __ATOMIC_ACQUIRE) != 2)
    sched_yield();
  first = opaque(malloc(5900));
  hidden = releasedBlock(5900);
  scrubStack();
  weavecRtSweep();
  CHECK(programStops == 0);
  again = reuse(hidden ^ Hidden, 5900);
  CHECK(again != NULL);
  free(again);
  free(first);
  __atomic_store_n(&threadRelease, 1, __ATOMIC_RELEASE);
  CHECK(pthread_join(thread, NULL) == 0);
  threadRelease = 0;
  (void)signal(SIGPWR, SIG_DFL);
#endif
}

/* RFC 0037 section 1: the roots v0.17.0 missed. (Size classes of their
 * own, as above.) */

static void makeReadOnly(void *page, int undo) {
  CHECK(mprotect(page, 4096, undo ? PROT_READ | PROT_WRITE : PROT_READ) == 0);
}

static void writeBack(void *page, int undo) {
  if (!undo)
    CHECK(msync(page, 4096, MS_SYNC) == 0);
}

static void testReadOnlyMemoryIsScanned(void) {
  /* Memory the program wrote and then made read-only. */
  void *page = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  CHECK(page != MAP_FAILED);
  if (page == MAP_FAILED)
    return;
  CHECK(keptByThen((void *volatile *)page, 3900, makeReadOnly, page));
  (void)munmap(page, 4096);
}

static void testFileMappingIsScanned(void) {
  /* A shared mapping of a file whose page msync wrote back: clean, and
   * still holding the pointer. */
  char path[] = "/tmp/weavec_rt_test_map_XXXXXX";
  const int fd = mkstemp(path);
  void *page = MAP_FAILED;
  CHECK(fd >= 0);
  if (fd < 0)
    return;
  (void)unlink(path);
  if (ftruncate(fd, 4096) == 0)
    page = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  (void)close(fd);
  CHECK(page != MAP_FAILED);
  if (page == MAP_FAILED)
    return;
  CHECK(keptByThen((void *volatile *)page, 4500, writeBack, page));
  (void)munmap(page, 4096);
}

static void testStackPoolIsScanned(void) {
  /* A pointer below another thread's stack pointer, in the mapping that
   * holds its stack: a pool of stacks given to pthread_attr_setstack (or a
   * coroutine library's) holds other stacks there. */
  enum { Pool = 1 << 20 };
  char *pool = (char *)mmap(NULL, Pool, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  pthread_attr_t attributes;
  pthread_t thread;
  CHECK((void *)pool != MAP_FAILED);
  if ((void *)pool == MAP_FAILED)
    return;
  CHECK(pthread_attr_init(&attributes) == 0);
  CHECK(pthread_attr_setstack(&attributes, pool + Pool / 2, Pool / 2) == 0);
  CHECK(pthread_create(&thread, &attributes, holder, NULL) == 0);
  CHECK(keptBy((void *volatile *)(pool + 4096), 5900));
  __atomic_store_n(&threadRelease, 1, __ATOMIC_RELEASE);
  CHECK(pthread_join(thread, NULL) == 0);
  threadRelease = 0;
  (void)pthread_attr_destroy(&attributes);
  (void)munmap(pool, Pool);
}

static pthread_key_t specificKey;

/* Not inlined, as plant. */
static __attribute__((noinline)) void setSpecific(uintptr_t hidden) {
  CHECK(pthread_setspecific(specificKey, (void *)(hidden ^ Hidden)) == 0);
}

static void testThreadDataIsScanned(void) {
  /* A pointer held only as this (the main) thread's specific value: on
   * Darwin it lies in libpthread's data in the shared cache. */
  void *volatile first = opaque(malloc(6500));
  volatile uintptr_t hidden;
  unsigned char *again;
  CHECK(pthread_key_create(&specificKey, NULL) == 0);
  hidden = releasedBlock(6500);
  setSpecific(hidden);
  scrubStack();
  weavecRtSweep();
  again = reuse(hidden ^ Hidden, 6500);
  CHECK(again == NULL);
  CHECK(pthread_setspecific(specificKey, NULL) == 0);
  (void)pthread_key_delete(specificKey);
  if (again != NULL)
    free(again);
  free(first);
}

static volatile int vectorReady;

/* Holds the address `argument` hides only in a vector register until told:
 * every general register and the stack hold other values. */
static void *vectorHolder(void *argument) {
  uintptr_t hidden = (uintptr_t)argument;
#if defined(__aarch64__)
  __asm__ volatile("eor %x0, %x0, %x1\n\t"
                   "fmov d16, %x0\n\t"
                   "mov %x0, xzr\n\t"
                   "mov w9, #1\n\t"
                   "stlr w9, [%2]\n\t"
                   "1: ldar w9, [%3]\n\t"
                   "cbz w9, 1b\n\t"
                   "fmov d16, xzr\n\t"
                   : "+r"(hidden)
                   : "r"(Hidden), "r"(&vectorReady), "r"(&threadRelease)
                   : "x9", "v16", "memory");
#elif defined(__x86_64__)
  __asm__ volatile("xorq %1, %0\n\t"
                   "movq %0, %%xmm8\n\t"
                   "xorl %k0, %k0\n\t"
                   "movl $1, (%2)\n\t"
                   "1: pause\n\t"
                   "movl (%3), %%eax\n\t"
                   "testl %%eax, %%eax\n\t"
                   "jz 1b\n\t"
                   "pxor %%xmm8, %%xmm8\n\t"
                   : "+r"(hidden)
                   : "r"(Hidden), "r"(&vectorReady), "r"(&threadRelease)
                   : "eax", "xmm8", "memory");
#else
  __atomic_store_n(&vectorReady, 1, __ATOMIC_RELEASE);
  while (!__atomic_load_n(&threadRelease, __ATOMIC_ACQUIRE))
    sched_yield();
#endif
  return (void *)hidden;
}

static void testVectorRegistersAreScanned(void) {
  volatile uintptr_t hidden = releasedBlock(7300);
  pthread_t thread;
  unsigned char *again;
  vectorReady = 0;
  CHECK(pthread_create(&thread, NULL, vectorHolder, (void *)hidden) == 0);
  while (!__atomic_load_n(&vectorReady, __ATOMIC_ACQUIRE))
    sched_yield();
  scrubStack();
  weavecRtSweep();
  again = reuse(hidden ^ Hidden, 7300);
  CHECK(again == NULL);
  __atomic_store_n(&threadRelease, 1, __ATOMIC_RELEASE);
  CHECK(pthread_join(thread, NULL) == 0);
  threadRelease = 0;
  if (again != NULL)
    free(again);
}

static void allocateInHandler(int signal) {
  (void)signal;
  free(opaque(malloc(64)));
}

static void sweepUnderSignals(void) {
  /* A spinning allocator lock runs out of CPU time instead of hanging. */
  const struct rlimit cpu = {10, 11};
  struct sigaction action;
  struct itimerval every = {{0, 1000}, {0, 1000}};
  unsigned i;
  (void)setrlimit(RLIMIT_CPU, &cpu);
  memset(&action, 0, sizeof action);
  action.sa_handler = allocateInHandler;
  action.sa_flags = SA_RESTART;
  (void)sigaction(SIGALRM, &action, NULL);
  (void)setitimer(ITIMER_REAL, &every, NULL);
  for (i = 0; i < 300; ++i) {
    free(opaque(malloc(1000)));
    weavecRtSweep();
  }
  memset(&every, 0, sizeof every);
  (void)setitimer(ITIMER_REAL, &every, NULL);
}

static void testSignalsDuringSweeps(void) {
  /* A handler that allocates while a sweep holds the allocator's locks
   * (the sweeping thread is the only one the kernel can deliver to). */
  CHECK(endOf(sweepUnderSignals, NULL) == 0);
}

static void doubleFree(void) {
  void *p = opaque(malloc(24));
  free(p);
  free(p);
}

static void interiorFree(void) {
  char *p = (char *)opaque(malloc(24));
  free(opaque(p + 8));
}

static void stackFree(void) {
  char local[16] = {0};
  free(opaque(local));
}

static int aGlobal[8];

static void globalFree(void) { free(opaque(aGlobal)); }

static void reallocDead(void) {
  void *p = opaque(malloc(24));
  free(p);
  (void)opaque(realloc(p, 100));
}

static void wildFree(void) {
  /* Inside the arena, where nothing was ever allocated. */
  free((void *)(__weavec_rt_heap.base + __weavec_rt_heap.bytes - 4096));
}

static void testInvalidReleases(void) {
  char line[256];
  CHECK(trapsIn(doubleFree));
  firstLine(doubleFree, line, sizeof line);
  CHECK(strstr(line, "weavec: double-free at ") == line);
  CHECK(strstr(line, ": free of 0x") != NULL);
  firstLine(interiorFree, line, sizeof line);
  CHECK(strstr(line, "weavec: invalid-free at ") == line);
  CHECK(strstr(line, "-byte heap block at 0x") != NULL);
  CHECK(trapsIn(interiorFree));
  CHECK(trapsIn(reallocDead));
  CHECK(trapsIn(wildFree));
  /* Outside the arena a release goes to the next allocator, which stops
   * the program (glibc aborts; Darwin's zones trap). */
  CHECK(stopsIn(stackFree));
  CHECK(stopsIn(globalFree));
}

static void testHuge(void) {
  const size_t size = ((size_t)1 << 30) + 12345;
  char *p = (char *)opaque(malloc(size));
  char *q;
  CHECK(p != NULL);
  if (p == NULL)
    return;
  CHECK(!inArena(p));
  p[0] = 1;
  p[size - 1] = 2;
  CHECK(addressable(p + size - 64, 64));
  CHECK(!addressable(p + size - 1, 2));
  CHECK(__weavec_rt_size(p) == size);
  q = (char *)opaque(realloc(p, 64));
  CHECK(inArena(q) && q[0] == 1);
  /* The released mapping is a released object, not someone else's. */
  CHECK(!addressable(p, 1));
  free(q);
  p = (char *)opaque(aligned_alloc((size_t)1 << 21, ((size_t)1 << 30) + 1));
  CHECK(p != NULL && ((uintptr_t)p & (((size_t)1 << 21) - 1)) == 0);
  free(p);
  CHECK(opaque(malloc(tooMany / 2)) == NULL);
}

static void testHugeReleasesSweep(void) {
  /* RFC 0036 amendment 10: released huge blocks count toward the
   * quarantine, so a program that frees only huge blocks still sweeps and
   * gives their address space back. */
  const size_t size = ((size_t)1 << 30) + 4096;
  unsigned long long before;
  unsigned i;
  weavecRtSweep();
  before = weavecRtStats[WeavecRtStatSweeps];
  for (i = 0; i < 4; ++i) {
    char *p = (char *)opaque(malloc(size));
    CHECK(p != NULL);
    if (p == NULL)
      return;
    p[0] = 1;
    free(p);
  }
  CHECK(weavecRtStats[WeavecRtStatSweeps] >= before + 4);
}

static void testForeign(void) {
  /* Blocks of another allocator go back to it. */
#if defined(__APPLE__)
  /* (The default zone is the arena's: another zone stands for the
   * system's.) */
  malloc_zone_t *other = malloc_create_zone(0, 0);
  char *system = (char *)malloc_zone_malloc(other, 100);
  char *line = NULL;
  size_t capacity = 0;
  FILE *file;
  CHECK(!inArena(system));
  CHECK(addressable(system, 1000));
  CHECK(malloc_size(system) >= 100);
  system = (char *)realloc(system, 5000);
  CHECK(system != NULL);
  free(system);
  /* The system library reallocates and sizes an arena block through the
   * zone: getline grows the program's own buffer. */
  line = (char *)malloc(2);
  capacity = 2;
  file = fopen("/etc/hosts", "r");
  if (file != NULL) {
    CHECK(getline(&line, &capacity, file) >= 0);
    CHECK(inArena(line));
    fclose(file);
  }
  free(line);
  line = strdup("a string from the system");
  CHECK(inArena(line));
  free(line);
#else
  /* Everything the C library allocates is the arena's: the definition in
   * this executable serves it too. */
  char *copy = strdup("a string from the C library");
  char *line = NULL;
  size_t capacity = 0;
  FILE *file = fopen("/etc/hostname", "r");
  CHECK(inArena(copy));
  CHECK(malloc_usable_size(copy) == strlen(copy) + 1);
  free(copy);
  if (file != NULL) {
    (void)getline(&line, &capacity, file);
    CHECK(line == NULL || inArena(line));
    fclose(file);
  }
  free(line);
#endif
}

/*===-- Guards --------------------------------------------------------------===*/

/* (Set in main: a site's file is relative to the record.) */
static struct __weavec_rt_site trapSite;
static struct __weavec_rt_site reportSite;

static void overflowRead(void) {
  char *p = (char *)opaque(malloc(20));
  __weavec_rt_guard((uintptr_t)p + 16, 8, &trapSite);
}

static void useAfterFree(void) {
  char *p = (char *)opaque(malloc(20));
  free(p);
  __weavec_rt_guard((uintptr_t)p, 4, &trapSite);
}

static void reportedOverflow(void) {
  char *p = (char *)opaque(malloc(20));
  __weavec_rt_range((uintptr_t)p, 21, &reportSite);
  __weavec_rt_range((uintptr_t)p, 21, &reportSite);
  _exit(7);
}

static void nullBase(void) { __weavec_rt_null(64, &trapSite); }

static void nullRead(void) {
  __weavec_rt_guard((uintptr_t)opaque(NULL) + 8, 4, &trapSite);
}

static void nullString(void) {
  (void)__weavec_rt_strlen(opaque(NULL), ~(uint64_t)0, &trapSite);
}

static void testGuards(void) {
  char line[256];
  char *p = (char *)opaque(malloc(20));
  /* Passing guards return. */
  __weavec_rt_guard((uintptr_t)p, 20, &trapSite);
  __weavec_rt_guard((uintptr_t)p + 19, 1, &trapSite);
  __weavec_rt_range((uintptr_t)p, 0, &trapSite);
  free(p);
  CHECK(trapsIn(overflowRead));
  CHECK(trapsIn(useAfterFree));
  CHECK(trapsIn(nullBase));
  /* The lowest page is poisoned: a guard near null fails as one. */
  CHECK(trapsIn(nullRead));
  firstLine(nullRead, line, sizeof line);
  CHECK(strstr(line, "weavec: null-dereference at rt_test.c:1:2") == line);
  firstLine(overflowRead, line, sizeof line);
  CHECK(strstr(line, "weavec: heap-buffer-overflow at rt_test.c:1:2: read "
                     "of 8 bytes") == line);
  firstLine(useAfterFree, line, sizeof line);
  CHECK(strstr(line, "weavec: heap-use-after-free at rt_test.c:1:2") == line);
  /* Report mode: once per site, and the program goes on. */
  CHECK(endOf(reportedOverflow, NULL) == 0);
  firstLine(reportedOverflow, line, sizeof line);
  CHECK(strstr(line, "weavec: heap-buffer-overflow at rt_test.c:3:4") == line);
}

static void unterminated(void) {
  char *p = (char *)opaque(malloc(16));
  memset(p, 'x', 16);
  (void)__weavec_rt_strlen(p, ~(uint64_t)0, &trapSite);
}

static void testStrings(void) {
  char *p = (char *)opaque(malloc(40));
  char local[8] = "abc";
  strcpy(p, "a string of thirty-five characters!");
  CHECK(__weavec_rt_strlen(p, ~(uint64_t)0, &trapSite) == 35);
  CHECK(__weavec_rt_strlen(p, 4, &trapSite) == 4);
  CHECK(__weavec_rt_strlen(p + 30, ~(uint64_t)0, &trapSite) == 5);
  CHECK(__weavec_rt_strlen(opaque(local), ~(uint64_t)0, &trapSite) == 3);
  CHECK(__weavec_rt_strlen("literal", ~(uint64_t)0, &trapSite) == 7);
  free(p);
  CHECK(trapsIn(unterminated));
  /* A null string is the call's to accept, or an access through null. */
  {
    struct __weavec_rt_site nullOk;
    weavecRtSiteSet(&nullOk, "rt_test.c", 5, 6, WeavecRtSiteNullOk);
    CHECK(__weavec_rt_strlen(NULL, ~(uint64_t)0, &nullOk) == 0);
  }
  CHECK(trapsIn(nullString));
}

static void copyTooLong(void) {
  char *p = (char *)opaque(malloc(8));
  (void)__weavec_rt_strcpy(p, "eight chars", (size_t)-1, &trapSite);
}

static void printTooLong(void) {
  char *p = (char *)opaque(malloc(8));
  (void)__weavec_rt_sprintf(&trapSite, (size_t)-1, p, "%d-%d", 12345, 6789);
}

static void compareTooFar(void) {
  char *p = (char *)opaque(malloc(4));
  memcpy(p, "abcd", 4);
  (void)__weavec_rt_strcmp(p, "abcde", &trapSite);
}

static void printUnterminated(void) {
  char out[64];
  char *p = (char *)opaque(malloc(4));
  memcpy(p, "abcd", 4);
  (void)__weavec_rt_snprintf(&trapSite, (size_t)-1, out, sizeof out, "[%s]", p);
}

static void testCheckedCalls(void) {
  char *p = (char *)opaque(malloc(16));
  char *q;
  CHECK(__weavec_rt_strcpy(p, "short", (size_t)-1, &trapSite) == p);
  CHECK(strcmp(p, "short") == 0);
  CHECK(__weavec_rt_strcat(p, "er", (size_t)-1, &trapSite) == p);
  CHECK(strcmp(p, "shorter") == 0);
  q = __weavec_rt_stpcpy(p, "abc", (size_t)-1, &trapSite);
  CHECK(q == p + 3 && *q == 0);
  CHECK(__weavec_rt_sprintf(&trapSite, (size_t)-1, p, "%d", 42) == 2);
  CHECK(strcmp(p, "42") == 0);
  /* A size larger than the buffer is no error when the output fits. */
  CHECK(__weavec_rt_snprintf(&trapSite, (size_t)-1, p, 1000, "%s", "fits") == 4);
  CHECK(strcmp(p, "fits") == 0);
  CHECK(__weavec_rt_snprintf(&trapSite, (size_t)-1, p, 4, "%s", "truncated") == 9);
  CHECK(strcmp(p, "tru") == 0);
  /* A comparison checks only what it read. */
  CHECK(__weavec_rt_strcmp("abc", "abd", &trapSite) < 0);
  CHECK(__weavec_rt_strcmp("abc", "abc", &trapSite) == 0);
  CHECK(__weavec_rt_strncmp("abcx", "abcy", 3, &trapSite) == 0);
  CHECK(__weavec_rt_strncmp("b", "a", 1000, &trapSite) > 0);
  CHECK(__weavec_rt_strcasecmp("Content-Type", "content-type", &trapSite) == 0);
  CHECK(__weavec_rt_strncasecmp("HEADx", "heady", 4, &trapSite) == 0);
  CHECK(__weavec_rt_strcasecmp("a", "B", &trapSite) < 0);
  /* A range check reads the shadow eight granules at a time. */
  {
    char *big = (char *)opaque(malloc(1000));
    CHECK(__weavec_rt_range_ok((uintptr_t)big, 1000));
    CHECK(__weavec_rt_range_ok((uintptr_t)big + 3, 997));
    CHECK(!__weavec_rt_range_ok((uintptr_t)big, 1001));
    CHECK(!__weavec_rt_range_ok((uintptr_t)big + 999, 2));
    free(big);
    CHECK(!__weavec_rt_range_ok((uintptr_t)big, 16));
  }
  free(p);
  CHECK(trapsIn(copyTooLong));
  CHECK(trapsIn(printTooLong));
  CHECK(trapsIn(compareTooFar));
  /* A format's %s arguments are checked, up to their precision. */
  CHECK(trapsIn(printUnterminated));
  {
    char out[16];
    char *word = (char *)opaque(malloc(4));
    memcpy(word, "abcd", 4);
    CHECK(__weavec_rt_snprintf(&trapSite, (size_t)-1, out, sizeof out, "%.4s|%d|%s",
                               word, 7, (const char *)NULL) > 0);
    CHECK(strncmp(out, "abcd|7|", 7) == 0);
    free(word);
  }
}

/*===-- Frames and globals --------------------------------------------------===*/

static unsigned char aTrackedGlobal[64] __attribute__((aligned(32)));

static void testGlobals(void) {
  const struct __weavec_rt_global global = {(uintptr_t)aTrackedGlobal, 20, 64};
  __weavec_rt_globals_register(&global, 1, NULL, 0);
  CHECK(addressable(aTrackedGlobal, 20));
  CHECK(!addressable(aTrackedGlobal, 21));
  CHECK(!addressable(aTrackedGlobal + 40, 1));
  __weavec_rt_globals_unregister(&global, 1, NULL, 0);
  CHECK(addressable(aTrackedGlobal, 64));
}

static void testAllocas(void) {
  unsigned char buffer[128] __attribute__((aligned(32)));
  const uintptr_t at = (uintptr_t)opaque(buffer);
  __weavec_rt_alloca_poison(at, 40);
  CHECK(addressable(buffer, 40));
  CHECK(!addressable(buffer + 40, 1));
  CHECK(!addressable(buffer + 64, 1));
  __weavec_rt_alloca_unpoison(at, at + sizeof buffer);
  CHECK(addressable(buffer, sizeof buffer));
  {
    /* On a stack the thread does not own (a coroutine's), whose bytes an
     * earlier frame left poisoned, the object and its frame are written
     * too. */
    const size_t bytes = (size_t)1 << 20;
    unsigned char *other = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                                MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    const uintptr_t object = (uintptr_t)other + 4096;
    CHECK(other != MAP_FAILED);
    weavecRtShadowSet(object, 1024, WeavecRtShadowStackMid);
    __weavec_rt_alloca_poison(object, 40);
    CHECK(addressable(other + 4096, 40));
    CHECK(!addressable(other + 4096 + 40, 1));
    __weavec_rt_frame_shadow(object, 65536, WeavecRtShadowAddressable);
    CHECK(addressable(other + 4096, 65536));
    __weavec_rt_frame_shadow(object, 65536, WeavecRtShadowStackMid);
    CHECK(!addressable(other + 4096, 1));
    __weavec_rt_frame_shadow(object, 65536, WeavecRtShadowAddressable);
    (void)munmap(other, bytes);
  }
}

static jmp_buf unwound;
static uintptr_t poisoned;

static __attribute__((noinline)) void deep(void) {
  unsigned char frame[64] __attribute__((aligned(32)));
  poisoned = (uintptr_t)opaque(frame);
  weavecRtShadowSet(poisoned, 64, WeavecRtShadowStackMid);
  CHECK(!addressable(frame, 1));
  /* What a guarded program does before a call that does not return. */
  __weavec_rt_unpoison_stack();
  longjmp(unwound, 1);
}

static void testUnpoisonStack(void) {
  if (setjmp(unwound) == 0)
    deep();
  CHECK(addressable((void *)poisoned, 64));
}

/*===-- C++ (RFC 0039) -----------------------------------------------------===*/

/* Section 4 through the runtime's own entry points (on Darwin the archive
 * this test links has no operator new: the shared library's is the one). */
static void *formBlock(unsigned form, size_t size) {
  return opaque(weavecRtAllocForm(size, 0, form));
}
static void newByFree(void) { free(formBlock(WeavecRtFormNew, 32)); }
static void arrayByDelete(void) {
  weavecRtReleaseForm(formBlock(WeavecRtFormNewArray, 32), WeavecRtFormNew, SIZE_MAX, NULL, NULL);
}
static void mallocByDelete(void) {
  weavecRtReleaseForm(opaque(malloc(32)), WeavecRtFormNew, SIZE_MAX, NULL, NULL);
}
static void newByRealloc(void) {
  (void)opaque(realloc(formBlock(WeavecRtFormNewArray, 32), 64));
}
static void hugeArrayByDelete(void) {
  weavecRtReleaseForm(formBlock(WeavecRtFormNewArray, (size_t)300 << 20),
                      WeavecRtFormNew, SIZE_MAX, NULL, NULL);
}
static void sizedWrongly(void) {
  weavecRtReleaseForm(formBlock(WeavecRtFormNew, 48), WeavecRtFormNew, 16, NULL, NULL);
}

static void testNewDeleteForms(void) {
  char line[256];
  void *p = formBlock(WeavecRtFormNew, 24);
  CHECK(inArena(p) && __weavec_rt_size(p) == 24);
  weavecRtReleaseForm(p, WeavecRtFormNew, SIZE_MAX, NULL, NULL);
  weavecRtReleaseForm(formBlock(WeavecRtFormNewArray, 40),
                      WeavecRtFormNewArray, SIZE_MAX, NULL, NULL);
  weavecRtReleaseForm(formBlock(WeavecRtFormNew, 40), WeavecRtFormAny, SIZE_MAX, NULL, NULL);
  p = formBlock(WeavecRtFormMalloc, 8);
  weavecRtSetForm(p, WeavecRtFormNew);
  weavecRtReleaseForm(p, WeavecRtFormNew, SIZE_MAX, NULL, NULL);
  p = formBlock(WeavecRtFormNewArray, (size_t)300 << 20);
  CHECK(p != NULL && !inArena(p));
  weavecRtReleaseForm(p, WeavecRtFormNewArray, (size_t)300 << 20, NULL, NULL);
  CHECK(trapsIn(newByFree));
  CHECK(trapsIn(arrayByDelete));
  CHECK(trapsIn(mallocByDelete));
  CHECK(trapsIn(newByRealloc));
  CHECK(trapsIn(hugeArrayByDelete));
  firstLine(arrayByDelete, line, sizeof line);
  CHECK(strstr(line, "weavec: alloc-release-mismatch at ") == line);
  CHECK(strstr(line, ": operator delete of 0x") != NULL);
  CHECK(strstr(line, ": allocated by operator new[]\n") != NULL);
}

static void testSizedDelete(void) {
  char line[256];
  weavecRtReleaseForm(formBlock(WeavecRtFormNew, 48), WeavecRtFormNew, 48, NULL, NULL);
  CHECK(trapsIn(sizedWrongly));
  firstLine(sizedWrongly, line, sizeof line);
  CHECK(strstr(line, ": size 16 for a 48-byte block\n") != NULL);
}

void __sanitizer_annotate_contiguous_container(const void *begin,
                                               const void *end,
                                               const void *oldEnd,
                                               const void *newEnd);
void __sanitizer_annotate_double_ended_contiguous_container(
    const void *begin, const void *end, const void *oldBegin,
    const void *oldEnd, const void *newBegin, const void *newEnd);
int __sanitizer_verify_contiguous_container(const void *begin,
                                            const void *mid, const void *end);
int __sanitizer_verify_double_ended_contiguous_container(
    const void *begin, const void *liveBegin, const void *liveEnd,
    const void *end);

static void testContainerAnnotations(void) {
  char *p = (char *)opaque(malloc(64));
  char *odd = (char *)opaque(malloc(60));
  char stack[64];
  __sanitizer_annotate_contiguous_container(p, p + 64, p + 64, p + 4);
  CHECK(addressable(p, 4) && !addressable(p + 4, 1));
  CHECK(shadowAt(p + 16) == WeavecRtShadowContainer);
  CHECK(__sanitizer_verify_contiguous_container(p, p + 4, p + 64));
  CHECK(!__sanitizer_verify_contiguous_container(p, p + 20, p + 64));
  __sanitizer_annotate_contiguous_container(p, p + 64, p + 4, p + 40);
  CHECK(addressable(p, 40) && !addressable(p + 40, 1));
  __sanitizer_annotate_contiguous_container(p, p + 64, p + 40, p + 64);
  CHECK(addressable(p, 64));
  free(p);
  CHECK(shadowAt(p) == WeavecRtShadowHeapFreed);
  /* Storage that ends inside a granule the block ends in too. */
  __sanitizer_annotate_contiguous_container(odd, odd + 60, odd + 60, odd);
  CHECK(!addressable(odd + 48, 1));
  __sanitizer_annotate_contiguous_container(odd, odd + 60, odd, odd + 60);
  CHECK(addressable(odd, 60) && !addressable(odd + 60, 1));
  free(odd);
  /* Outside the heap, nothing. */
  __sanitizer_annotate_contiguous_container(stack, stack + 64, stack + 64,
                                            stack);
  CHECK(addressable(stack, 64));
}

static void testDoubleEndedAnnotations(void) {
  char *p = (char *)opaque(malloc(128));
  __sanitizer_annotate_double_ended_contiguous_container(
      p, p + 128, p, p + 128, p + 32, p + 80);
  CHECK(!addressable(p, 1) && !addressable(p + 16, 16));
  CHECK(addressable(p + 32, 48) && !addressable(p + 80, 1));
  CHECK(__sanitizer_verify_double_ended_contiguous_container(p, p + 32, p + 80,
                                                             p + 128));
  /* A front that splits a granule leaves it addressable. */
  __sanitizer_annotate_double_ended_contiguous_container(
      p, p + 128, p + 32, p + 80, p + 40, p + 80);
  CHECK(addressable(p + 32, 48));
  __sanitizer_annotate_double_ended_contiguous_container(
      p, p + 128, p + 40, p + 80, p, p + 128);
  CHECK(addressable(p, 128));
  free(p);
}

static uintptr_t unwoundAt;

static __attribute__((noinline)) void raiseHere(void) {
  unsigned char frame[64] __attribute__((aligned(16)));
  unwoundAt = (uintptr_t)opaque(frame);
  weavecRtShadowSet(unwoundAt, 64, WeavecRtShadowStackMid);
  weavecRtRaising((uintptr_t)__builtin_frame_address(0) - 256);
}

static __attribute__((noinline)) void throwThrough(void) {
  unsigned char padding[256];
  (void)opaque(padding);
  raiseHere();
}

static void testLandedMarksUnwound(void) {
  throwThrough();
  /* A landing pad in this frame: what the throw left below it returned. */
  __weavec_rt_landed();
  CHECK(shadowAt((void *)unwoundAt) == WeavecRtShadowReturned);
  CHECK(shadowAt((void *)(unwoundAt + 48)) == WeavecRtShadowReturned);
  /* Caught: nothing more is marked until the next throw. */
  weavecRtCaught((uintptr_t)__builtin_frame_address(0));
  weavecRtShadowClear(unwoundAt, unwoundAt + 64);
  __weavec_rt_landed();
  CHECK(shadowAt((void *)unwoundAt) == WeavecRtShadowAddressable);
}

/*===-- ASan's interface (RFC 0036 section 5) ------------------------------===*/

void __asan_poison_memory_region(const volatile void *address, size_t size);
void __asan_unpoison_memory_region(const volatile void *address, size_t size);
int __asan_address_is_poisoned(const volatile void *address);
void *__asan_region_is_poisoned(void *address, size_t size);

/* RFC 0039, amendment 16: an access at a root in memory the runtime does
 * not own (another allocator's mapping), whose shadow held a color when the
 * root's was read and holds none now, has no object to be held to. */
static void testStaleRootColor(void) {
  char *page = (char *)mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANON, -1, 0);
  CHECK(page != MAP_FAILED);
  CHECK(!inArena(page));
  CHECK(shadowAt(page) == 0);
  __weavec_rt_jump((uintptr_t)page, 8, (uintptr_t)page, weavecRtColor(24),
                   &trapSite);
  __weavec_rt_jump((uintptr_t)page + 64, 8, (uintptr_t)page,
                   weavecRtColor(24), &trapSite);
  munmap(page, 4096);
}

static void testAsanInterface(void) {
  char *pool = (char *)opaque(malloc(256));
  __asan_poison_memory_region(pool + 64, 128);
  CHECK(__asan_address_is_poisoned(pool + 64));
  CHECK(!__asan_address_is_poisoned(pool + 63));
  CHECK(__asan_region_is_poisoned(pool, 100) == pool + 64);
  CHECK(shadowAt(pool + 64) == WeavecRtShadowUser);
  __asan_unpoison_memory_region(pool + 64, 40);
  CHECK(!__asan_address_is_poisoned(pool + 103));
  CHECK(__asan_address_is_poisoned(pool + 104));
  __asan_unpoison_memory_region(pool + 64, 128);
  CHECK(__asan_region_is_poisoned(pool, 256) == NULL);
  free(pool);
}

/*===-- Number parsing and fortified limits (RFC 0036 section 6) ----------===*/

static void parseUnterminated(void) {
  char *digits = (char *)opaque(malloc(3));
  memcpy(digits, "123", 3);
  (void)__weavec_rt_strtol(digits, NULL, 10, &trapSite);
}

static void copyPastLimit(void) {
  char *p = (char *)opaque(malloc(32));
  (void)__weavec_rt_strcpy(p, "more than eight", 8, &trapSite);
}

static void testParsersAndLimits(void) {
  char *text = (char *)opaque(malloc(3));
  char *end = NULL;
  char line[256];
  memcpy(text, "12,", 3);
  /* strtol reads up to the comma: no terminator needed. */
  CHECK(__weavec_rt_strtol(text, &end, 10, &trapSite) == 12);
  CHECK(end == text + 2);
  CHECK(__weavec_rt_atoi(text, &trapSite) == 12);
  CHECK(__weavec_rt_strtod(text, NULL, &trapSite) == 12.0);
  memcpy(text, " -x", 3);
  CHECK(__weavec_rt_strtol(text, &end, 10, &trapSite) == 0 && end == text);
  free(text);
  CHECK(trapsIn(parseUnterminated));
  firstLine(copyPastLimit, line, sizeof line);
  CHECK(strstr(line, "weavec: intra-object-overflow at rt_test.c:") == line);
}

static void testMappings(void) {
  void *map = __weavec_rt_mmap(NULL, 1 << 16, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0, NULL);
  CHECK(map != MAP_FAILED);
  if (map == MAP_FAILED)
    return;
  weavecRtShadowSet((uintptr_t)map, 1 << 16, WeavecRtShadowStackMid);
  CHECK(!addressable(map, 1));
  CHECK(__weavec_rt_munmap(map, 1 << 16, NULL) == 0);
  CHECK(addressable(map, 1 << 16));
}

/*===-- Array bounds --------------------------------------------------------===*/

struct OutOfBounds {
  const char *file;
  unsigned line;
  unsigned column;
  const void *arrayType;
  const void *indexType;
};

void __ubsan_handle_out_of_bounds(void *data, uintptr_t index);

static void boundsReported(void) {
  static const struct OutOfBounds data = {"array.c", 5, 6, NULL, NULL};
  __ubsan_handle_out_of_bounds((void *)&data, 9);
  _exit(0);
}

static void testArrayBounds(void) {
  char line[256];
  firstLine(boundsReported, line, sizeof line);
  CHECK(strstr(line, "weavec: index-out-of-bounds at array.c:5:6: index 9") ==
        line);
}

/*===-- Threads and processes -----------------------------------------------===*/

static void *worker(void *argument) {
  unsigned seed = (unsigned)(uintptr_t)argument;
  void *held[64] = {0};
  unsigned round;
  for (round = 0; round < 20000; ++round) {
    const unsigned slot = (seed = seed * 1103515245u + 12345u) >> 16 & 63;
    const size_t size = (seed >> 8) % 3000;
    if (held[slot] != NULL) {
      if (!addressable(held[slot], __weavec_rt_size(held[slot])))
        return (void *)1;
      free(held[slot]);
    }
    held[slot] = malloc(size);
    if (held[slot] == NULL || __weavec_rt_size(held[slot]) != size)
      return (void *)1;
    memset(held[slot], (int)slot, size);
  }
  for (round = 0; round < 64; ++round)
    free(held[round]);
  return NULL;
}

static void testThreads(void) {
  enum { Threads = 8 };
  pthread_t threads[Threads];
  unsigned i;
  for (i = 0; i < Threads; ++i)
    CHECK(pthread_create(&threads[i], NULL, worker,
                         (void *)(uintptr_t)(i + 1)) == 0);
  for (i = 0; i < Threads; ++i) {
    void *result = (void *)1;
    CHECK(pthread_join(threads[i], &result) == 0);
    CHECK(result == NULL);
  }
}

static void *releaseAndExit(void *argument) {
  /* The block waits in this thread's cache (RFC 0037 section 2.1) until
   * the thread exits. The thread clears its own stack too: glibc keeps a
   * joined thread's stack mapped for the next thread, and the sweep scans
   * it, so a copy the release left there would keep the block. */
  *(volatile uintptr_t *)argument = releasedBlock(7700);
  scrubStack();
  return NULL;
}

/* RFC 0045 section 3: typed blocks and their pools. */
static struct __weavec_rt_site typedRelease = {0, 0, 0, WeavecRtSiteTyped};
static struct __weavec_rt_type poolA = {0x0123456789abcdefULL, 0};
static struct __weavec_rt_type poolB = {0x0fedcba987654321ULL, 0};

static void typedDoubleRelease(void) {
  void *p = __weavec_rt_alloc_typed(72, WeavecRtFormMalloc, &poolA);
  __weavec_rt_free_at(p, &typedRelease);
  __weavec_rt_free_at(opaque(p), &typedRelease);
}

/* RFC 0048 section 3: a string in a live heap block is taken at once, up
 * to the byte after the block, which is zero; one anywhere else is scanned
 * against the shadow, and a released block's stops. */
static void releasedString(void) {
  char *p = (char *)opaque(malloc(16));
  free(p);
  __weavec_rt_string_entry(p, NULL);
}

static void testStringEntry(void) {
  char *p = (char *)opaque(malloc(24));
  CHECK(weavecRtInLiveBlock((uintptr_t)p));
  CHECK(weavecRtInLiveBlock((uintptr_t)p + 24));
  memset(p, 'x', 24);
  __weavec_rt_string_entry(p, NULL);
  __weavec_rt_string_entry(p + 23, NULL);
  CHECK(p[24] == 0);
  free(p);
  CHECK(!weavecRtInLiveBlock((uintptr_t)p));
  CHECK(stopsIn(releasedString));
}

/* RFC 0048 section 8: a pool keeps more free slots of one type than the
 * 128 Ki each pool had, none of them moved to the quarantine. */
static struct __weavec_rt_type poolMany = {0x0fedcba987654321ULL, 0};
static void testPoolKeepsMany(void) {
  enum { Many = 200000 };
  void **blocks = (void **)malloc(Many * sizeof(void *));
  size_t count = 0;
  size_t bytes = 0;
  size_t before = 0;
  unsigned i;
  CHECK(blocks != NULL);
  weavecRtPoolStats(&count, &before);
  for (i = 0; i < Many; ++i)
    blocks[i] = __weavec_rt_alloc_typed(16, WeavecRtFormMalloc, &poolMany);
  for (i = 0; i < Many; ++i)
    __weavec_rt_free_at(blocks[i], &typedRelease);
  weavecRtPoolStats(&count, &bytes);
  CHECK(bytes - before >= (size_t)Many * 16 * 9 / 10);
  free(blocks);
}

static void testPoolReusesByType(void) {
  /* A typed block safe code released is the next block of its type and
   * class, at once and zeroed; no other type and no untyped allocation gets
   * it, and a second release of it is a double free. */
  unsigned char *p = (unsigned char *)opaque(
      __weavec_rt_alloc_typed(72, WeavecRtFormMalloc, &poolA));
  unsigned char *q;
  unsigned i;
  int zero = 1;
  CHECK(inArena(p));
  memset(p, 0xab, 72);
  __weavec_rt_free_at(p, &typedRelease);
  CHECK(!addressable(p, 1));
  CHECK(shadowAt(p) == WeavecRtShadowHeapFreed);
  q = (unsigned char *)opaque(malloc(72));
  CHECK(q != p);
  free(q);
  q = (unsigned char *)opaque(
      __weavec_rt_alloc_typed(72, WeavecRtFormMalloc, &poolB));
  CHECK(q != p);
  __weavec_rt_free_at(q, &typedRelease);
  q = (unsigned char *)opaque(
      __weavec_rt_alloc_typed(70, WeavecRtFormMalloc, &poolA));
  CHECK(q == p);
  CHECK(addressable(q, 70) && !addressable(q, 71));
  for (i = 0; i < 72; ++i)
    zero &= q[i] == 0;
  CHECK(zero);
  __weavec_rt_free_at(q, &typedRelease);
  CHECK(stopsIn(typedDoubleRelease));
}

/* RFC 0050 section 3.1 (D3): in a fast program a slot that safe code
 * released into its pool keeps its object's shadow, so that the next object
 * of its size writes none; its word still says released, so a second
 * release is a double free. RFC 0055 section 2 (D2): a program with a
 * verify or a checked unit marks it released. */
static struct __weavec_rt_type poolC = {0x0fedcba987654321ULL, 0};

static void shadowedDoubleRelease(void) {
  void *p;
  weavecRtFastProgram = 1;
  p = __weavec_rt_alloc_typed(40, WeavecRtFormMalloc, &poolC);
  __weavec_rt_free_at(p, &typedRelease);
  __weavec_rt_free_at(opaque(p), &typedRelease);
}

static void testPoolKeepsShadow(void) {
  const int fast = weavecRtFastProgram;
  const int tests = weavecRtTestsReleased;
  unsigned char *p;
  unsigned char *q;
  weavecRtFastProgram = 1;
  weavecRtTestsReleased = 0;
  p = (unsigned char *)opaque(
      __weavec_rt_alloc_typed(40, WeavecRtFormMalloc, &poolC));
  CHECK(inArena(p));
  memset(p, 0xab, 40);
  __weavec_rt_free_at(p, &typedRelease);
  /* Addressable, and zero: the object it held, empty. */
  CHECK(addressable(p, 40) && !addressable(p, 41));
  CHECK(p[0] == 0 && p[39] == 0);
  q = (unsigned char *)opaque(
      __weavec_rt_alloc_typed(40, WeavecRtFormMalloc, &poolC));
  CHECK(q == p);
  CHECK(addressable(q, 40) && !addressable(q, 41));
  /* Another size in the same class takes its own shadow. */
  __weavec_rt_free_at(q, &typedRelease);
  q = (unsigned char *)opaque(
      __weavec_rt_alloc_typed(36, WeavecRtFormMalloc, &poolC));
  CHECK(q == p);
  CHECK(addressable(q, 36) && !addressable(q, 37));
  /* A program with a verify or a checked unit marks it released. */
  __weavec_rt_tests_released();
  __weavec_rt_free_at(q, &typedRelease);
  CHECK(!addressable(p, 1));
  weavecRtTestsReleased = tests;
  weavecRtFastProgram = fast;
  CHECK(stopsIn(shadowedDoubleRelease));
}

static void testPoolUntypedRelease(void) {
  /* A typed block released by code that is not safe goes to the
   * quarantine: no allocation of its type reuses it before a sweep. */
  void *p = opaque(__weavec_rt_alloc_typed(88, WeavecRtFormMalloc, &poolA));
  void *q;
  free(p);
  q = opaque(__weavec_rt_alloc_typed(88, WeavecRtFormMalloc, &poolA));
  CHECK(q != p);
  CHECK(!addressable(p, 1));
  __weavec_rt_free_at(q, &typedRelease);
}

static void *volatile *pooledHolder;

static void testPoolSlotsAreScanned(void) {
  /* A block is zeroed when it enters its pool; what a stale pointer writes
   * into it afterwards is kept by the sweep, which a stale pointer may read
   * until the block is reused. (A class of its own for the target.) */
  void *volatile first = opaque(malloc(7300));
  volatile uintptr_t hidden = releasedBlock(7300);
  pooledHolder = (void *volatile *)__weavec_rt_alloc_typed(
      96, WeavecRtFormMalloc, &poolB);
  pooledHolder[2] = (void *)0x1234;
  __weavec_rt_free_at((void *)pooledHolder, &typedRelease);
  CHECK(pooledHolder[2] == NULL);
  pooledHolder[2] = (void *)(hidden ^ Hidden);
  scrubStack();
  weavecRtSweep();
  {
    void *q = opaque(malloc(7300));
    CHECK((uintptr_t)q != (hidden ^ Hidden));
    free(q);
  }
  pooledHolder = NULL;
  free(first);
}

static void testPoolNew(void) {
  /* C++'s typed new: its form is new's, and a typed sized delete returns
   * it to its pool. (Darwin's archive, which this test links, leaves the
   * allocation functions to the C++ library.) */
  void *q;
#if !defined(__APPLE__)
  void *p = __weavec_rt_new_typed(40, &poolB, 0);
  CHECK(p != NULL && inArena(p));
  __weavec_rt_delete_sized_at(p, 40, &typedRelease);
  q = __weavec_rt_new_typed(40, &poolB, 0);
  CHECK(q == p);
  __weavec_rt_delete_sized_at(q, 40, &typedRelease);
#endif
  q = __weavec_rt_alloc_typed(24, WeavecRtFormMalloc, &poolA);
  q = __weavec_rt_realloc_at(q, 4000, &typedRelease);
  CHECK(q != NULL && addressable(q, 4000));
  __weavec_rt_free_at(q, &typedRelease);
  q = __weavec_rt_calloc_typed(tooMany, 2, &poolA);
  CHECK(q == NULL);
}

/* RFC 0055 sections 4 and 5: the short paths, on in a fast program that
 * keeps its pooled slots' shadow, records no heap stacks and counts
 * nothing. The state a test changes it puts back. */
static int comparePointers(const void *a, const void *b) {
  const uintptr_t x = (uintptr_t) * (void *const *)a;
  const uintptr_t y = (uintptr_t) * (void *const *)b;
  return x < y ? -1 : x > y;
}
static struct __weavec_rt_type poolD = {0x00d0d0d0d0d0d0d1ULL, 0};
static struct __weavec_rt_type poolE = {0x00e0e0e0e0e0e0e1ULL, 0};
typedef struct {
  int fast, tests;
  unsigned stacks;
} ShortPaths;
static ShortPaths shortPathsOn(void) {
  const ShortPaths saved = {weavecRtFastProgram, weavecRtTestsReleased,
                            weavecRtHeapStacks};
  weavecRtFastProgram = 1;
  weavecRtTestsReleased = 0;
  weavecRtHeapStacks = 0;
  return saved;
}
static void shortPathsBack(ShortPaths saved) {
  weavecRtFastProgram = saved.fast;
  weavecRtTestsReleased = saved.tests;
  weavecRtHeapStacks = saved.stacks;
}

static void givenTwice(void) {
  void *p;
  (void)shortPathsOn();
  p = __weavec_rt_take(40, &poolD, WeavecRtFormMalloc);
  __weavec_rt_give(p, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  __weavec_rt_give(opaque(p), SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
}

static void givenAsAnother(void) {
  void *p;
  (void)shortPathsOn();
  p = __weavec_rt_take(40, &poolD, WeavecRtFormMalloc);
  __weavec_rt_give(p, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  /* (Taken as `new` from the entry, given as `free`.) */
  p = __weavec_rt_take(40, &poolD, WeavecRtFormNew);
  __weavec_rt_give(p, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
}

static void testEntriesOnAndOff(void) {
  /* On: a released slot is the next take of its type, its shadow kept and
   * its object zeroed; the same block taken and given many times is one
   * slot. A second release, and a release of another form, stop. Off (a
   * checked unit in the program): the slot's shadow says released. */
  const ShortPaths saved = shortPathsOn();
  unsigned char *p =
      (unsigned char *)opaque(__weavec_rt_take(40, &poolD, WeavecRtFormMalloc));
  unsigned char *q;
  unsigned i;
  CHECK(p != NULL && inArena(p));
  memset(p, 0x5a, 40);
  __weavec_rt_give(p, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  CHECK(addressable(p, 40) && !addressable(p, 41));
  CHECK(p[0] == 0 && p[39] == 0);
  for (i = 0; i < 1000; ++i) {
    q = (unsigned char *)opaque(
        __weavec_rt_take(40, &poolD, WeavecRtFormMalloc));
    CHECK(q == p);
    __weavec_rt_give(q, 40, WeavecRtFormMalloc, &typedRelease);
  }
  CHECK(stopsIn(givenTwice));
  CHECK(stopsIn(givenAsAnother));
  __weavec_rt_tests_released();
  q = (unsigned char *)opaque(__weavec_rt_take(40, &poolD, WeavecRtFormMalloc));
  __weavec_rt_give(q, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  CHECK(!addressable(q, 1));
  shortPathsBack(saved);
}

/* RFC 0058: the mark a store makes, as GuardRefs.cpp makes it: the byte of
 * the pointer's granule in the map, inside the window. */
static void markAt(const void *p) {
  const uintptr_t at = (uintptr_t)p - __weavec_rt_heap.base;
  if (__weavec_rt_heap.marks != 0 && at < __weavec_rt_heap.marked)
    ((unsigned char *)__weavec_rt_heap.marks)[at >> 4] = 1;
}
static void unmarkAt(const void *p) {
  const uintptr_t at = (uintptr_t)p - __weavec_rt_heap.base;
  if (__weavec_rt_heap.marks != 0 && at < __weavec_rt_heap.marked)
    ((unsigned char *)__weavec_rt_heap.marks)[at >> 4] = 0;
}

static struct __weavec_rt_type poolMarks = {0x0058005800580051ULL, 0};
static struct __weavec_rt_type poolMarksLarge = {0x0058005800580052ULL, 0};

static void testMarksReferencedWaits(void) {
  /* RFC 0058 section 7: a typed block with a mark (a pointer into its
   * middle was stored) is not the next block of its type: its release
   * zeroes it and sends it through the quarantine, and counts it. One with
   * no mark is, at once. */
  const ShortPaths saved = shortPathsOn();
  const int stats = weavecRtStatsOn;
  unsigned long long before;
  unsigned char *p =
      (unsigned char *)opaque(__weavec_rt_take(40, &poolMarks, WeavecRtFormMalloc));
  unsigned char *q;
  CHECK(p != NULL && inArena(p));
  CHECK(__weavec_rt_heap.marks != 0 && __weavec_rt_heap.marked != 0);
  CHECK(!weavecRtReferenced((uintptr_t)p, 40));
  markAt(p + 24);
  CHECK(weavecRtReferenced((uintptr_t)p, 40));
  weavecRtStatsOn = 1;
  before = weavecRtStats[WeavecRtStatReferenced];
  memset(p, 0x5a, 40);
  __weavec_rt_give(p, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  CHECK(weavecRtStats[WeavecRtStatReferenced] == before + 1);
  weavecRtStatsOn = stats;
  CHECK(!addressable(p, 1));
  q = (unsigned char *)opaque(__weavec_rt_take(40, &poolMarks, WeavecRtFormMalloc));
  CHECK(q != p);
  __weavec_rt_give(q, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  CHECK(opaque(__weavec_rt_take(40, &poolMarks, WeavecRtFormMalloc)) == q);
  __weavec_rt_give(q, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  /* The release through the checked entry tests the same bytes. */
  p = (unsigned char *)opaque(
      __weavec_rt_alloc_typed(40, WeavecRtFormMalloc, &poolMarks));
  markAt(p);
  __weavec_rt_free_at(p, &typedRelease);
  CHECK(opaque(__weavec_rt_take(40, &poolMarks, WeavecRtFormMalloc)) != p);
  shortPathsBack(saved);
}

static struct __weavec_rt_type poolHeld = {0x0058005800580053ULL, 0, NULL, 0,
                                           0x30};

static void giveHeld(void *p) {
  __weavec_rt_give(p, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
}

static void *takeHeld(void) {
  return opaque(__weavec_rt_take(40, &poolHeld, WeavecRtFormMalloc));
}

/* Whether a block released now is the next of its type. */
static int reusedNow(void) {
  void *p = takeHeld();
  void *q;
  memset(p, 0x5a, 40);
  giveHeld(p);
  if (((unsigned char *)p)[0] != 0 || ((unsigned char *)p)[39] != 0)
    return -1;
  q = takeHeld();
  giveHeld(q);
  return q == p;
}

static void *lookElsewhere(void *result) {
  *(int *)result = reusedNow();
  return NULL;
}

static void testHeldTypes(void) {
  /* RFC 0062 section 4: a typed block that holds a type the thread's callers
   * borrow is zeroed and waits for a sweep; any other is reused at once. */
  const ShortPaths saved = shortPathsOn();
  const uint64_t before = __weavec_rt_held.types;
  /* The globals lead to a struct that owns another, which other units
   * define. */
  static const struct __weavec_rt_lead leads[] = {
      {0, {0, 0, 0, 0}, {0, 0, 1ULL << 40, 0}, {0, 0, 0, 0}},
      {1ULL << 40,
       {1ULL << 41, 1ULL << 41, 0, 0},
       {1ULL << 40, 0, 1ULL << 41, 0},
       {0, 0, 0, 1ULL << 41}},
      {1ULL << 41,
       {0x20, 0, 0, 0},
       {(1ULL << 41) | 0x22, 0, 0, 0},
       {0x100, 0, 0, 0}},
  };
  pthread_t thread;
  int elsewhere = 0;
  CHECK(before == 0 && __weavec_rt_held.globals == 0);
  CHECK(reusedNow() == 1);
  __weavec_rt_held.types = 0x40;
  CHECK(reusedNow() == 1);
  __weavec_rt_held.types = 0x50;
  CHECK(reusedNow() == 0);
  /* (Another thread's callers are others.) */
  CHECK(pthread_create(&thread, NULL, lookElsewhere, &elsewhere) == 0);
  CHECK(pthread_join(thread, NULL) == 0);
  CHECK(elsewhere == 1);
  __weavec_rt_held.types = before;
  CHECK(reusedNow() == 1);
  /* What a global leads to counts for those a caller holds from globals. */
  __weavec_rt_held.globals = 0x20;
  CHECK(reusedNow() == 1);
  __weavec_rt_add_leads(leads, 3);
  CHECK(__weavec_rt_leads.owned[40] == ((1ULL << 41) | 0x20));
  CHECK(__weavec_rt_leads.below[40] == ((1ULL << 40) | (1ULL << 41) | 0x22));
  CHECK(__weavec_rt_leads.beyond[40] == 0x100);
  CHECK(reusedNow() == 0);
  __weavec_rt_held.globals = 0;
  CHECK(reusedNow() == 1);
  shortPathsBack(saved);
}

static void testHeldRelease(void) {
  /* The same through the checked entry, and for a block that `realloc`
   * moves, which keeps what its pool says it holds. */
  const ShortPaths saved = shortPathsOn();
  void *p = opaque(__weavec_rt_alloc_typed(40, WeavecRtFormMalloc, &poolHeld));
  void *q;
  __weavec_rt_held.types = 0x10;
  __weavec_rt_free_at(p, &typedRelease);
  CHECK(takeHeld() != p);
  __weavec_rt_held.types = 0;
  p = takeHeld();
  q = opaque(weavecRtReallocTyped(p, 400, NULL, &typedRelease));
  CHECK(q != NULL && q != p);
  __weavec_rt_held.types = 0x10;
  __weavec_rt_give(q, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  __weavec_rt_held.types = 0;
  CHECK(opaque(__weavec_rt_take(400, &poolHeld, WeavecRtFormMalloc)) != q);
  shortPathsBack(saved);
}

static void testAliasedWaits(void) {
  /* RFC 0068 section 1: a block of a type that other objects keep pointers to
   * is never pooled at its release: it waits, zeroed, for a sweep. (Its slot's
   * pool has a name that is no index of an entry.) */
  static struct __weavec_rt_type waiting = {0x0058005800580054ULL, 0, NULL, 0,
                                            WeavecRtHoldsAliased};
  const ShortPaths saved = shortPathsOn();
  unsigned char *blocks[64];
  unsigned i;
  unsigned k;
  for (i = 0; i < 64; ++i) {
    blocks[i] = (unsigned char *)opaque(
        __weavec_rt_take(40, &waiting, WeavecRtFormMalloc));
    CHECK(blocks[i] != NULL && inArena(blocks[i]));
    memset(blocks[i], 0x5a, 40);
  }
  for (i = 0; i < 64; ++i) {
    __weavec_rt_give(blocks[i], SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
    for (k = 0; k < 40; ++k)
      CHECK(*(volatile unsigned char *)(blocks[i] + k) == 0);
  }
  for (i = 0; i < 64; ++i) {
    const void *next =
        opaque(__weavec_rt_take(40, &waiting, WeavecRtFormMalloc));
    for (k = 0; k < 64; ++k)
      CHECK(next != blocks[k]);
  }
  shortPathsBack(saved);
}

static void testMarksLargeBlocks(void) {
  /* A block of more than eight granules is tested in words: a mark in any
   * granule of it, the last included, and none past its end. */
  const ShortPaths saved = shortPathsOn();
  unsigned char *p = (unsigned char *)opaque(
      __weavec_rt_take(1000, &poolMarksLarge, WeavecRtFormMalloc));
  CHECK(p != NULL && inArena(p));
  CHECK(!weavecRtReferenced((uintptr_t)p, 1000));
  markAt(p + 50 * 16);
  CHECK(weavecRtReferenced((uintptr_t)p, 1000));
  unmarkAt(p + 50 * 16);
  markAt(p + 999);
  CHECK(weavecRtReferenced((uintptr_t)p, 1000));
  unmarkAt(p + 999);
  CHECK(!weavecRtReferenced((uintptr_t)p, 1000));
  markAt(p + 3);
  CHECK(weavecRtReferenced((uintptr_t)p, 1000));
  unmarkAt(p + 3);
  __weavec_rt_give(p, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  CHECK(opaque(__weavec_rt_take(1000, &poolMarksLarge, WeavecRtFormMalloc)) == p);
  __weavec_rt_give(p, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  shortPathsBack(saved);
}

static __attribute__((noinline)) uintptr_t referencedRelease(void) {
  unsigned char *p =
      (unsigned char *)opaque(__weavec_rt_take(40, &poolMarks, WeavecRtFormMalloc));
  const uintptr_t hidden = (uintptr_t)p ^ Hidden;
  markAt(p);
  __weavec_rt_give(p, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  return hidden;
}

static void testMarksClearedBySweep(void) {
  /* A referenced block a sweep recycles loses its mark with it: the next
   * object in its slot starts unreferenced. (A sweep may find a stale copy
   * of the pointer and keep the block; one of the rounds recycles it. The
   * hidden address is volatile, so that the optimizer does not keep the
   * address it computes from it in a register across the sweep.) */
  const ShortPaths saved = shortPathsOn();
  unsigned round;
  int cleared = 0;
  for (round = 0; round < 16 && !cleared; ++round) {
    const volatile uintptr_t hidden = referencedRelease();
    CHECK(weavecRtReferenced(hidden ^ Hidden, 40));
    scrubStack();
    weavecRtSweep();
    cleared = !weavecRtReferenced(hidden ^ Hidden, 40);
  }
  CHECK(cleared);
  shortPathsBack(saved);
}

static void testEntriesRefillAndFlush(void) {
  /* More slots of one pool than an entry holds go to the pool's shared
   * list and come back: every block of the second round is one of the
   * first's, and no two takes give one slot. */
  enum { Many = 5000 };
  const ShortPaths saved = shortPathsOn();
  void **first = (void **)malloc(Many * sizeof(void *));
  void **second = (void **)malloc(Many * sizeof(void *));
  unsigned i;
  unsigned found = 0;
  CHECK(first != NULL && second != NULL);
  for (i = 0; i < Many; ++i)
    first[i] = __weavec_rt_take(56, &poolE, WeavecRtFormMalloc);
  for (i = 0; i < Many; ++i)
    __weavec_rt_give(first[i], 56, WeavecRtFormMalloc, &typedRelease);
  for (i = 0; i < Many; ++i)
    second[i] = __weavec_rt_take(56, &poolE, WeavecRtFormMalloc);
  qsort(first, Many, sizeof(void *), comparePointers);
  qsort(second, Many, sizeof(void *), comparePointers);
  for (i = 0; i < Many; ++i) {
    found += first[i] == second[i];
    if (i != 0)
      CHECK(second[i] != second[i - 1]);
  }
  CHECK(found == Many);
  for (i = 0; i < Many; ++i)
    __weavec_rt_give(second[i], SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  free(first);
  free(second);
  shortPathsBack(saved);
}

static struct __weavec_rt_type poolF = {0x00f0f0f0f0f0f0f1ULL, 0};

static void testEntriesOddRoom(void) {
  /* An entry whose room is odd (a class of 3072 bytes holds 85 slots of
   * 256 KiB) loses no slot when it is flushed full: every block of the
   * second round is one of the first's. */
  enum { Many = 1000 };
  const ShortPaths saved = shortPathsOn();
  void **first = (void **)malloc(Many * sizeof(void *));
  void **second = (void **)malloc(Many * sizeof(void *));
  unsigned i;
  unsigned found = 0;
  CHECK(first != NULL && second != NULL);
  for (i = 0; i < Many; ++i)
    first[i] = __weavec_rt_take(3000, &poolF, WeavecRtFormMalloc);
  for (i = 0; i < Many; ++i)
    __weavec_rt_give(first[i], 3000, WeavecRtFormMalloc, &typedRelease);
  for (i = 0; i < Many; ++i)
    second[i] = __weavec_rt_take(3000, &poolF, WeavecRtFormMalloc);
  qsort(first, Many, sizeof(void *), comparePointers);
  qsort(second, Many, sizeof(void *), comparePointers);
  for (i = 0; i < Many; ++i)
    found += first[i] == second[i];
  CHECK(found == Many);
  for (i = 0; i < Many; ++i)
    __weavec_rt_give(second[i], SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  free(first);
  free(second);
  shortPathsBack(saved);
}

static void testReallocKeepsType(void) {
  /* RFC 0055 section 3 (D3): a pooled block that grows into another class
   * comes from its own type's pool, whatever the site names; the old slot
   * goes back to its pool. A null block takes the site's type. */
  const ShortPaths saved = shortPathsOn();
  unsigned char *p =
      (unsigned char *)opaque(__weavec_rt_take(24, &poolD, WeavecRtFormMalloc));
  unsigned char *q;
  unsigned char *r;
  memset(p, 7, 24);
  q = (unsigned char *)opaque(
      __weavec_rt_realloc_typed(p, 3000, &poolE, &typedRelease));
  CHECK(q != NULL && q != p && q[0] == 7 && q[23] == 7 && q[24] == 0);
  CHECK(addressable(q, 3000));
  r = (unsigned char *)opaque(__weavec_rt_take(24, &poolD, WeavecRtFormMalloc));
  CHECK(r == p);
  __weavec_rt_give(q, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  /* The block of 3000 bytes is poolD's, not poolE's. */
  q = (unsigned char *)opaque(
      __weavec_rt_take(3000, &poolE, WeavecRtFormMalloc));
  r = (unsigned char *)opaque(__weavec_rt_realloc_typed(r, 3000, &poolD,
                                                        &typedRelease));
  CHECK(r != q);
  __weavec_rt_give(q, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  __weavec_rt_give(r, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  q = (unsigned char *)opaque(
      __weavec_rt_realloc_typed(NULL, 40, &poolE, &typedRelease));
  __weavec_rt_give(q, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  r = (unsigned char *)opaque(__weavec_rt_take(40, &poolE, WeavecRtFormMalloc));
  CHECK(r == q);
  __weavec_rt_give(r, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  shortPathsBack(saved);
}

static void testTypedStrings(void) {
  /* RFC 0045 amendment 23: the typed `strdup` and `strndup` give blocks of
   * their pool, of the string's size and its zero. */
  const ShortPaths saved = shortPathsOn();
  char *p = (char *)opaque(__weavec_rt_strdup_typed("a longer string", &poolD));
  char *q;
  CHECK(p != NULL && strcmp(p, "a longer string") == 0);
  CHECK(addressable(p, 16) && !addressable(p, 17));
  __weavec_rt_give(p, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  q = (char *)opaque(__weavec_rt_strndup_typed("a longer string!", 15, &poolD));
  CHECK(q == p && strcmp(q, "a longer string") == 0 && !addressable(q, 17));
  __weavec_rt_give(q, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  q = (char *)opaque(__weavec_rt_strndup_typed("ab", SIZE_MAX, &poolD));
  CHECK(q != NULL && strcmp(q, "ab") == 0 && !addressable(q, 4));
  __weavec_rt_give(q, SIZE_MAX, WeavecRtFormMalloc, &typedRelease);
  shortPathsBack(saved);
}

/* RFC 0055 section 4, G8: blocks one thread takes and another gives back
 * move through the pool's shared list; none is handed out twice. */
enum { Crossing = 4096 };
static void *crossing[Crossing];
static void *giveAll(void *unused) {
  unsigned i;
  (void)unused;
  for (i = 0; i < Crossing; ++i)
    __weavec_rt_give(crossing[i], 72, WeavecRtFormMalloc, &typedRelease);
  return NULL;
}
static volatile int churning;
static void *churn(void *unused) {
  (void)unused;
  while (churning) {
    void *p = __weavec_rt_take(72, &poolE, WeavecRtFormMalloc);
    memset(p, 1, 72);
    __weavec_rt_give(p, 72, WeavecRtFormMalloc, &typedRelease);
  }
  return NULL;
}

static void testEntriesAcrossThreads(void) {
  const ShortPaths saved = shortPathsOn();
  unsigned round;
  pthread_t thread;
  for (round = 0; round < 20; ++round) {
    unsigned i;
    for (i = 0; i < Crossing; ++i)
      crossing[i] = __weavec_rt_take(72, &poolE, WeavecRtFormMalloc);
    CHECK(pthread_create(&thread, NULL, giveAll, NULL) == 0);
    CHECK(pthread_join(thread, NULL) == 0);
    qsort(crossing, Crossing, sizeof(void *), comparePointers);
    for (i = 1; i < Crossing; ++i)
      CHECK(crossing[i] != crossing[i - 1]);
  }
  /* A sweep that stops a thread on its short paths leaves its slots be. */
  churning = 1;
  CHECK(pthread_create(&thread, NULL, churn, NULL) == 0);
  for (round = 0; round < 20; ++round)
    weavecRtSweep();
  churning = 0;
  CHECK(pthread_join(thread, NULL) == 0);
  shortPathsBack(saved);
}

/* RFC 0055 amendment 16: the mappings of threads that ended serve those that
 * start, more at once than are kept; each starts with no slot of another's,
 * and two that live at once share none. */
enum { AtOnce = 40, Held = 50 };
/* (macOS has no `pthread_barrier_t`.) */
static pthread_mutex_t gate = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t everyone = PTHREAD_COND_INITIALIZER;
static unsigned arrived;
static void *heldBlocks[AtOnce * Held];
static void *holdSome(void *which) {
  void **mine = &heldBlocks[(uintptr_t)which * Held];
  unsigned i;
  for (i = 0; i < Held; ++i) {
    mine[i] = __weavec_rt_take(72, &poolE, WeavecRtFormMalloc);
    memset(mine[i], (int)(uintptr_t)which + 1, 72);
  }
  (void)pthread_mutex_lock(&gate);
  if (++arrived == AtOnce)
    (void)pthread_cond_broadcast(&everyone);
  while (arrived < AtOnce)
    (void)pthread_cond_wait(&everyone, &gate);
  (void)pthread_mutex_unlock(&gate);
  for (i = 0; i < Held; ++i)
    if (*(unsigned char *)mine[i] != (unsigned char)((uintptr_t)which + 1))
      return mine[i];
  for (i = 0; i < Held; ++i)
    __weavec_rt_give(mine[i], 72, WeavecRtFormMalloc, &typedRelease);
  return NULL;
}

static void testEntriesOfEndedThreads(void) {
  const ShortPaths saved = shortPathsOn();
  pthread_t threads[AtOnce];
  unsigned round;
  uintptr_t i;
  for (round = 0; round < 5; ++round) {
    arrived = 0;
    for (i = 0; i < AtOnce; ++i)
      CHECK(pthread_create(&threads[i], NULL, holdSome, (void *)i) == 0);
    for (i = 0; i < AtOnce; ++i) {
      void *wrong = NULL;
      CHECK(pthread_join(threads[i], &wrong) == 0 && wrong == NULL);
    }
    qsort(heldBlocks, AtOnce * Held, sizeof(void *), comparePointers);
    for (i = 1; i < AtOnce * Held; ++i)
      CHECK(heldBlocks[i] != heldBlocks[i - 1]);
  }
  shortPathsBack(saved);
}

static void testThreadCaches(void) {
  /* A block another thread released is recycled once that thread has
   * exited (its cache moved to the quarantine), and a double free of a
   * cached block traps. */
  void *volatile first = opaque(malloc(7700));
  volatile uintptr_t hidden = 0;
  pthread_t thread;
  unsigned char *again;
  CHECK(pthread_create(&thread, NULL, releaseAndExit, (void *)&hidden) == 0);
  CHECK(pthread_join(thread, NULL) == 0);
  scrubStack();
  weavecRtSweep();
  again = reuse(hidden ^ Hidden, 7700);
  CHECK(again != NULL);
  if (again != NULL)
    free(again);
  free(first);
  CHECK(trapsIn(doubleFree));
}

/* RFC 0038 section 4: a program that saves the runtime's SIGSEGV handler,
 * installs its own, and restores the saved one in it before raising the
 * signal again (Python's faulthandler) dies of the signal. The alarm ends
 * a handler that would raise it forever. */
static struct sigaction savedFault;

static void restoreAndRaise(int signal) {
  (void)sigaction(SIGSEGV, &savedFault, NULL);
  (void)raise(signal);
}

static void raiseRestored(void) {
  struct sigaction mine;
  (void)alarm(10);
  memset(&mine, 0, sizeof mine);
  mine.sa_handler = restoreAndRaise;
  sigemptyset(&mine.sa_mask);
  (void)sigaction(SIGSEGV, &mine, &savedFault);
  (void)raise(SIGSEGV);
}

static void testFaultHandlerRestored(void) {
  CHECK(endOf(raiseRestored, NULL) == SIGSEGV);
}

static void testFork(void) {
  void *p = opaque(malloc(100));
  int status = 0;
  const pid_t child = fork();
  if (child == 0) {
    void *q = malloc(100);
    free(p);
    free(q);
    _exit(q != NULL ? 0 : 1);
  }
  CHECK(child > 0);
  CHECK(waitpid(child, &status, 0) == child);
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
  CHECK(addressable(p, 100));
  free(p);
}

/*===-- main ----------------------------------------------------------------===*/

/*===-- Stacks (RFC 0040 sections 1 to 3) ---------------------------------===*/

static __attribute__((noinline)) unsigned unwindHere(uintptr_t *frames) {
  /* (Not a tail call: the frame must outlive the walk.) */
  volatile unsigned count =
      weavecRtUnwind(frames, 8, (uintptr_t)__builtin_frame_address(0), 0);
  return count;
}

static void testUnwinder(void) {
  uintptr_t frames[8];
  uintptr_t record[4];
  CHECK(unwindHere(frames) >= 2);
  /* A frame pointer off the thread's stack, or a record that does not go
   * up the stack, ends the walk. */
  CHECK(weavecRtUnwind(frames, 8, (uintptr_t)aTrackedGlobal, 0) == 0);
  record[0] = (uintptr_t)record;
  record[1] = (uintptr_t)testUnwinder + 4;
  CHECK(weavecRtUnwind(frames, 8, (uintptr_t)record, 0) == 1);
  record[0] = (uintptr_t)record + 1;
  CHECK(weavecRtUnwind(frames, 8, (uintptr_t)record, 0) == 1);
  /* A faulting instruction is the first frame as it is. */
  CHECK(weavecRtUnwind(frames, 8, (uintptr_t)record, 0x1234) == 2 &&
        frames[0] == 0x1234);
}

static uint32_t storedIds[8][2];

static void *storeStacks(void *argument) {
  const uintptr_t index = (uintptr_t)argument;
  const uintptr_t shared[3] = {0x1000, 0x2000, 0x3000};
  uintptr_t own[3] = {0x1000, 0x2000, 0x3000 + index};
  storedIds[index][0] = weavecRtStackStore(shared, 3, 99);
  storedIds[index][1] = weavecRtStackStore(own, 3, 99);
  return NULL;
}

static void testStackStore(void) {
  pthread_t threads[8];
  uintptr_t frames[4];
  unsigned thread = 0;
  unsigned i;
  for (i = 0; i < 8; ++i)
    pthread_create(&threads[i], NULL, storeStacks, (void *)(uintptr_t)i);
  for (i = 0; i < 8; ++i)
    pthread_join(threads[i], NULL);
  for (i = 0; i < 8; ++i) {
    CHECK(storedIds[i][0] != 0 && storedIds[i][0] == storedIds[0][0]);
    CHECK(storedIds[i][1] != 0 && (i == 0 || storedIds[i][1] != storedIds[0][1]));
  }
  CHECK(weavecRtStackGet(storedIds[3][1], frames, 4, &thread) == 3);
  CHECK(frames[2] == 0x3003 && thread == 99);
  CHECK(weavecRtStackGet(0, frames, 4, &thread) == 0);
  CHECK(weavecRtStackStore(frames, 0, 0) == 0);
}

static void testHeapStacks(void) {
  char *p = (char *)opaque(malloc(40));
  struct weavecRtHeapObject object = weavecRtHeapObjectAt((uintptr_t)p);
  const uint32_t allocated = object.allocated;
  uintptr_t frames[16];
  unsigned thread = 0;
  CHECK(object.found && object.live && allocated != 0);
  CHECK(weavecRtStackGet(allocated, frames, 16, &thread) != 0 &&
        thread == weavecRtThread());
  free(p);
  object = weavecRtHeapObjectAt((uintptr_t)p);
  CHECK(!object.live && object.allocated == allocated && object.released != 0);
  /* A huge block keeps its own. */
  p = (char *)opaque(malloc((size_t)300 << 20));
  object = weavecRtHeapObjectAt((uintptr_t)p);
  CHECK(object.found && object.allocated != 0);
  free(p);
  object = weavecRtHeapObjectAt((uintptr_t)p);
  CHECK(!object.live && object.released != 0);
}

/*===-- RFC 0054: which type is at an address -----------------------------===*/

/* Two structs, the second beginning with the first, and a third of the same
 * size that does not; their layouts as a unit gives them. */
struct TestLayout1 {
  struct __weavec_rt_layout head;
  struct __weavec_rt_part parts[1];
};
static char shapeName[] = "struct shape";
static char circleName[] = "struct circle";
static char squareName[] = "struct square";
static char longName[] = "long";
static struct __weavec_rt_layout shapeLayout;
static struct TestLayout1 circleLayout;
static struct TestLayout1 squareLayout;
static struct __weavec_rt_layout longLayout;
/* A struct whose second word is a pointer. */
static struct TestLayout1 holderLayout;
static struct __weavec_rt_type holderType = {0x6105, 0, &holderLayout.head, 0};

static void makeLayouts(void) {
  static int made;
  if (made)
    return;
  made = 1;
  shapeLayout.identity = 0x5101;
  shapeLayout.size = 4;
  shapeLayout.flags = WeavecRtLayoutPlain;
  shapeLayout.name = (int64_t)((intptr_t)shapeName - (intptr_t)&shapeLayout.name);
  circleLayout.head.identity = 0x5102;
  circleLayout.head.size = 16;
  circleLayout.head.count = 1;
  circleLayout.head.name =
      (int64_t)((intptr_t)circleName - (intptr_t)&circleLayout.head.name);
  circleLayout.parts[0].identity = 0x5101;
  circleLayout.parts[0].elements = 1;
  squareLayout = circleLayout;
  squareLayout.head.identity = 0x5103;
  squareLayout.head.name =
      (int64_t)((intptr_t)squareName - (intptr_t)&squareLayout.head.name);
  longLayout.identity = 0x5104;
  longLayout.size = 8;
  longLayout.flags = WeavecRtLayoutPlain | WeavecRtLayoutScalar;
  longLayout.name = (int64_t)((intptr_t)longName - (intptr_t)&longLayout.name);
  holderLayout.head.identity = 0x5105;
  holderLayout.head.size = 16;
  holderLayout.head.count = 1;
  holderLayout.parts[0].offset = 8;
  holderLayout.parts[0].elements = 1;
  holderLayout.parts[0].flags = WeavecRtPartPointer;
}

static struct __weavec_rt_type circleType = {0x6102, 0, &circleLayout.head, 0};
static struct __weavec_rt_type squareType = {0x6103, 0, &squareLayout.head, 0};
static void *volatile castBlock;

static void castCircle(void) {
  __weavec_rt_cast(castBlock, &circleLayout.head, &trapSite);
}
static void castLong(void) { __weavec_rt_cast(castBlock, &longLayout, &trapSite); }

static void testTypeAtHeap(void) {
  /* A block records the type its allocation names: a conversion to it, or
   * to the struct it begins with, passes; one to another type stops, and
   * its report names the block's type. */
  char line[512];
  makeLayouts();
  castBlock = opaque(malloc(16));
  __weavec_rt_note_type(castBlock, &circleType);
  __weavec_rt_cast(castBlock, &circleLayout.head, &trapSite);
  __weavec_rt_cast(castBlock, &shapeLayout, &trapSite);
  free(castBlock);
  castBlock = opaque(malloc(16));
  __weavec_rt_note_type(castBlock, &squareType);
  CHECK(trapsIn(castCircle));
  firstLine(castCircle, line, sizeof line);
  CHECK(strstr(line, "weavec: bad-cast at rt_test.c:1:2: 0x") != NULL);
  CHECK(strstr(line, "is not a 'struct circle'") != NULL);
  free(castBlock);
  /* A scalar views a struct's bytes where no pointer is. */
  castBlock = opaque(malloc(16));
  __weavec_rt_note_type(castBlock, &holderType);
  __weavec_rt_cast(castBlock, &longLayout, &trapSite);
  castBlock = (char *)castBlock + 8;
  CHECK(trapsIn(castLong));
  free((char *)castBlock - 8);
}

static void testTypeAtArray(void) {
  /* A block holds an array of its type: each element's start is one. */
  makeLayouts();
  castBlock = opaque(malloc(64));
  __weavec_rt_note_type(castBlock, &circleType);
  __weavec_rt_cast((char *)castBlock + 32, &circleLayout.head, &trapSite);
  free(castBlock);
}

/* `struct cell { struct circle c; char *p; }` (24 bytes) and `struct row {
 * struct cell cells[2]; }`, flattened as a unit gives them: the circle in
 * each cell has the cell's stride. */
struct TestLayout4 {
  struct __weavec_rt_layout head;
  struct __weavec_rt_part parts[4];
};
static char cellName[] = "struct cell";
static char rowName[] = "struct row";
static struct TestLayout4 cellLayout;
static struct TestLayout4 rowLayout;
static struct __weavec_rt_type rowType = {0x6107, 0, &rowLayout.head, 0};

static void makeRowLayouts(void) {
  static int made;
  if (made)
    return;
  made = 1;
  cellLayout.head.identity = 0x5106;
  cellLayout.head.size = 24;
  cellLayout.head.count = 3;
  cellLayout.head.name =
      (int64_t)((intptr_t)cellName - (intptr_t)&cellLayout.head.name);
  cellLayout.parts[0].identity = 0x5102;
  cellLayout.parts[0].elements = 1;
  cellLayout.parts[1].identity = 0x5101;
  cellLayout.parts[1].elements = 1;
  cellLayout.parts[2].offset = 16;
  cellLayout.parts[2].elements = 1;
  cellLayout.parts[2].flags = WeavecRtPartPointer;
  rowLayout.head.identity = 0x5107;
  rowLayout.head.size = 48;
  rowLayout.head.count = 4;
  rowLayout.head.name =
      (int64_t)((intptr_t)rowName - (intptr_t)&rowLayout.head.name);
  rowLayout.parts[0].identity = 0x5106;
  rowLayout.parts[0].stride = 24;
  rowLayout.parts[0].elements = 2;
  rowLayout.parts[1].identity = 0x5102;
  rowLayout.parts[1].stride = 24;
  rowLayout.parts[1].elements = 2;
  rowLayout.parts[2].identity = 0x5101;
  rowLayout.parts[2].stride = 24;
  rowLayout.parts[2].elements = 2;
  rowLayout.parts[3].offset = 16;
  rowLayout.parts[3].stride = 24;
  rowLayout.parts[3].elements = 2;
  rowLayout.parts[3].flags = WeavecRtPartPointer;
}

/* `struct tally { long xs[4]; char *p; }`: an array member of a scalar
 * beside a pointer. */
static char tallyName[] = "struct tally";
static struct TestLayout4 tallyLayout;
static struct __weavec_rt_type tallyType = {0x6108, 0, &tallyLayout.head, 0};

static void makeTallyLayout(void) {
  static int made;
  if (made)
    return;
  made = 1;
  tallyLayout.head.identity = 0x5108;
  tallyLayout.head.size = 40;
  tallyLayout.head.count = 2;
  tallyLayout.head.name =
      (int64_t)((intptr_t)tallyName - (intptr_t)&tallyLayout.head.name);
  tallyLayout.parts[0].identity = 0x5104;
  tallyLayout.parts[0].stride = 8;
  tallyLayout.parts[0].elements = 4;
  tallyLayout.parts[1].offset = 32;
  tallyLayout.parts[1].elements = 1;
  tallyLayout.parts[1].flags = WeavecRtPartPointer;
}

static void testTypeAtRun(void) {
  /* Amendment 22: a conversion is told the bytes of objects of its type that
   * follow one another from the pointer, to the end of an array of the type;
   * one object of a member, and of memory with no record. */
  long local[4];
  makeLayouts();
  castBlock = opaque(malloc(64));
  __weavec_rt_note_type(castBlock, &circleType);
  CHECK(__weavec_rt_cast(castBlock, &circleLayout.head, &trapSite) == 64);
  CHECK(__weavec_rt_cast((char *)castBlock + 32, &circleLayout.head,
                         &trapSite) == 32);
  CHECK(__weavec_rt_cast(castBlock, &shapeLayout, &trapSite) == 4);
  free(castBlock);
  /* A header with data after it: one object. */
  castBlock = opaque(malloc(24));
  __weavec_rt_note_type(castBlock, &circleType);
  CHECK(__weavec_rt_cast(castBlock, &circleLayout.head, &trapSite) == 16);
  free(castBlock);
  /* A block with no type takes the conversion's, as an array when its size
   * is a multiple of the type's. */
  castBlock = opaque(malloc(48));
  CHECK(__weavec_rt_cast(castBlock, &squareLayout.head, &trapSite) == 48);
  CHECK(__weavec_rt_cast((char *)castBlock + 16, &squareLayout.head,
                         &trapSite) == 32);
  free(castBlock);
  castBlock = opaque(malloc(40));
  CHECK(__weavec_rt_cast(castBlock, &squareLayout.head, &trapSite) == 16);
  free(castBlock);
  /* A plain scalar: whole elements to the block's end. */
  castBlock = opaque(malloc(24));
  CHECK(__weavec_rt_cast(castBlock, &longLayout, &trapSite) == 24);
  CHECK(__weavec_rt_cast((char *)castBlock + 8, &longLayout, &trapSite) ==
        16);
  free(castBlock);
  /* A scalar in a struct beside a pointer: one. */
  castBlock = opaque(malloc(32));
  __weavec_rt_note_type(castBlock, &holderType);
  CHECK(__weavec_rt_cast(castBlock, &longLayout, &trapSite) == 8);
  free(castBlock);
  /* No record: believed, one object. */
  CHECK(__weavec_rt_cast(opaque(local), &circleLayout.head, &trapSite) == 16);
  /* An array member of cells, each a circle and a pointer: the cells follow
   * one another, the circles in them do not (one object). */
  makeRowLayouts();
  castBlock = opaque(malloc(48));
  __weavec_rt_note_type(castBlock, &rowType);
  CHECK(__weavec_rt_cast(castBlock, &cellLayout.head, &trapSite) == 48);
  CHECK(__weavec_rt_cast((char *)castBlock + 24, &cellLayout.head,
                         &trapSite) == 24);
  CHECK(__weavec_rt_cast(castBlock, &circleLayout.head, &trapSite) == 16);
  CHECK(__weavec_rt_cast((char *)castBlock + 24, &circleLayout.head,
                         &trapSite) == 16);
  free(castBlock);
  /* A scalar array member beside a pointer: to its last element. */
  makeTallyLayout();
  castBlock = opaque(malloc(40));
  __weavec_rt_note_type(castBlock, &tallyType);
  CHECK(__weavec_rt_cast(castBlock, &longLayout, &trapSite) == 32);
  CHECK(__weavec_rt_cast((char *)castBlock + 16, &longLayout, &trapSite) ==
        16);
  free(castBlock);
}

static void castMiddle(void) {
  __weavec_rt_cast((char *)castBlock + 8, &circleLayout.head, &trapSite);
}

static void testTypeAtUntyped(void) {
  /* D5: a block with no type takes its first checked conversion's at its
   * start; a later one of another type stops. Elsewhere in it, believed. */
  makeLayouts();
  castBlock = opaque(malloc(16));
  __weavec_rt_cast(castBlock, &squareLayout.head, &trapSite);
  CHECK(trapsIn(castCircle));
  free(castBlock);
  castBlock = opaque(malloc(32));
  CHECK(!trapsIn(castMiddle));
  free(castBlock);
}

static void testFrameRecords(void) {
  /* A recorded local answers for its scope, every element of an array of
   * it; a popped one is no longer asked. */
  long storage[4]; /* two 16-byte objects */
  uint32_t depth;
  makeLayouts();
  depth = __weavec_rt_frame_push(storage, &squareLayout.head, sizeof storage);
  castBlock = &storage[2];
  CHECK(trapsIn(castCircle));
  __weavec_rt_cast(&storage[2], &squareLayout.head, &trapSite);
  __weavec_rt_frame_pop(depth);
  /* Unrecorded: believed. */
  __weavec_rt_cast(&storage[2], &circleLayout.head, &trapSite);
  /* Amendment 52: what the code that records a local itself relies on. */
  CHECK(__weavec_rt_held.recorded == depth);
  CHECK(__weavec_rt_held.locals[(int)depth - 1].address -
            (uintptr_t)__builtin_frame_address(0) <
        WeavecRtNearby);
  __weavec_rt_held.locals[depth].address = (uintptr_t)storage;
  __weavec_rt_held.locals[depth].size = sizeof storage;
  __weavec_rt_held.locals[depth].layout = &squareLayout.head;
  __weavec_rt_held.recorded = depth + 1;
  CHECK(trapsIn(castCircle));
  __weavec_rt_frame_pop(depth);
}

/* RFC 0035 amendment 17: a long range is looked for in the heap first. */
static void testLongRanges(void) {
  static const size_t sizes[] = {4096, (size_t)8 << 20};
  unsigned i;
  /* (The second time round the program has poisoned bytes itself.) */
  for (i = 0; i < 4; ++i) {
    const size_t size = sizes[i % 2];
    char *const block = (char *)__weavec_rt_alloc(size, 16);
    const uintptr_t at = (uintptr_t)block;
    CHECK(block != NULL);
    CHECK(__weavec_rt_range_ok(at, size));
    CHECK(__weavec_rt_range_ok(at + 100, size - 100));
    CHECK(!__weavec_rt_range_ok(at, size + 1));
    CHECK(!__weavec_rt_range_ok(at + 100, size - 99));
    CHECK(!__weavec_rt_range_ok(at - 16, size));
    if (i >= 2) {
      __asan_poison_memory_region(block + 2048, 16);
      CHECK(!__weavec_rt_range_ok(at, size));
      __asan_unpoison_memory_region(block + 2048, 16);
      CHECK(__weavec_rt_range_ok(at, size));
    }
    __weavec_rt_free(block);
    CHECK(!__weavec_rt_range_ok(at, size));
  }
}

static uint64_t memberTag = 1;
static struct __weavec_rt_member memberRecord;
static char memberName[] = "text";
static char tagName[] = "kind";
static void unionFails(void) {
  memberRecord.member =
      (int64_t)((intptr_t)memberName - (intptr_t)&memberRecord.member);
  memberRecord.tag = (int64_t)((intptr_t)tagName - (intptr_t)&memberRecord.tag);
  __weavec_rt_union_fail(memberTag, &memberRecord, &trapSite);
}

static void testUnionMember(void) {
  char line[512];
  firstLine(unionFails, line, sizeof line);
  CHECK(strcmp(line, "weavec: union-member at rt_test.c:1:2: 'text' read "
                     "while 'kind' is 1\n") == 0);
}

/* RFC 0054 amendment 35: what a call was lent of a union. */
static char lentPlaces[4096][32];
static void lentChanges(void) {
  (void)__weavec_rt_lend_union(lentPlaces[7] + 8, &trapSite);
  __weavec_rt_lent_check(lentPlaces[7], 8, &trapSite);
  __weavec_rt_lent_check(lentPlaces[8], sizeof lentPlaces[8], &trapSite);
  __weavec_rt_lent_check(lentPlaces[7], 16, &trapSite);
}
static void lentOneOfMany(void) {
  int i;
  for (i = 0; i < 4096; ++i)
    CHECK(__weavec_rt_lend_union(lentPlaces[i], &trapSite) == (uint64_t)i);
  __weavec_rt_lent_check(lentPlaces[100], 32, &trapSite);
}
static void lentRest(void) {
  (void)__weavec_rt_lend_union(lentPlaces[4000], &trapSite);
  __weavec_rt_lent_check(lentPlaces[3], UINT64_MAX, &trapSite);
}

static void testLentUnions(void) {
  const char *const expected =
      "weavec: union-member at rt_test.c:1:2: a union changes while the call "
      "at rt_test.c:1 uses a member of it\n";
  char line[512];
  int i;
  firstLine(lentChanges, line, sizeof line);
  CHECK(strcmp(line, expected) == 0);
  firstLine(lentOneOfMany, line, sizeof line);
  CHECK(strcmp(line, expected) == 0);
  firstLine(lentRest, line, sizeof line);
  CHECK(strcmp(line, expected) == 0);
  /* Given back, one after the other, with checks at every depth. */
  for (i = 0; i < 2048; ++i)
    (void)__weavec_rt_lend_union(lentPlaces[i], &trapSite);
  while (i-- != 0) {
    __weavec_rt_held.lent = (uint64_t)i;
    __weavec_rt_lent_check(lentPlaces[i], 32, &trapSite);
    __weavec_rt_lent_check(lentPlaces[i + 1], 32, &trapSite);
  }
  CHECK(__weavec_rt_held.lent == 0);
}

/*===-- RFC 0056: the bound of a pointer with no declaration --------------===*/

/* Everything `body` printed on standard error. */
static void outputOf(void (*body)(void), char *text, size_t size) {
  char path[] = "/tmp/weavec_rt_test_XXXXXX";
  const int fd = mkstemp(path);
  FILE *file;
  text[0] = 0;
  if (fd < 0)
    return;
  close(fd);
  (void)endOf(body, path);
  file = fopen(path, "r");
  if (file != NULL) {
    text[fread(text, 1, size - 1, file)] = 0;
    fclose(file);
  }
  unlink(path);
}

static char byteName[] = "char";
static struct __weavec_rt_layout byteLayout;
/* `struct packet { long n; long data[]; }` and `struct old { long n; long
 * data[1]; }`: a flexible array member, and the form older code gives one. */
static char packetName[] = "struct packet";
static char oldName[] = "struct old";
static struct TestLayout1 packetLayout;
static struct TestLayout1 oldLayout;
static struct __weavec_rt_type packetType = {0x6109, 0, &packetLayout.head, 0};
static struct __weavec_rt_type oldType = {0x610a, 0, &oldLayout.head, 0};
static struct __weavec_rt_question aQuestion;
static char questionFunction[] = "third";
static char questionDeclaration[] = "p";

static void makeBoundLayouts(void) {
  static int made;
  makeLayouts();
  makeRowLayouts();
  makeTallyLayout();
  if (made)
    return;
  made = 1;
  byteLayout.identity = 0x5109;
  byteLayout.size = 1;
  byteLayout.flags = WeavecRtLayoutPlain | WeavecRtLayoutScalar;
  byteLayout.name = (int64_t)((intptr_t)byteName - (intptr_t)&byteLayout.name);
  packetLayout.head.identity = 0x510a;
  packetLayout.head.size = 8;
  packetLayout.head.flags = WeavecRtLayoutPlain;
  packetLayout.head.count = 1;
  packetLayout.head.name =
      (int64_t)((intptr_t)packetName - (intptr_t)&packetLayout.head.name);
  packetLayout.parts[0].identity = 0x5104;
  packetLayout.parts[0].offset = 8;
  packetLayout.parts[0].stride = 8;
  packetLayout.parts[0].elements = 0;
  packetLayout.parts[0].flags = WeavecRtPartTrailing;
  oldLayout = packetLayout;
  oldLayout.head.identity = 0x510b;
  oldLayout.head.size = 16;
  oldLayout.head.name =
      (int64_t)((intptr_t)oldName - (intptr_t)&oldLayout.head.name);
  oldLayout.parts[0].elements = 1;
  weavecRtSiteSet(&aQuestion.site, "rt_test.c", 5, 6, 0);
  aQuestion.function =
      (int64_t)((intptr_t)questionFunction - (intptr_t)&aQuestion.function);
  aQuestion.declaration = (int64_t)((intptr_t)questionDeclaration -
                                    (intptr_t)&aQuestion.declaration);
}

/* Whether the bound of `pointer` for elements of `element` is the `size`
 * bytes at `low`. */
static int boundIs(const void *pointer,
                   const struct __weavec_rt_layout *element, const void *low,
                   size_t size) {
  struct __weavec_rt_question question;
  struct __weavec_rt_bounds bounds;
  memset(&question, 0, sizeof question);
  bounds = __weavec_rt_bound(pointer, element, &question);
  if (bounds.low != (uintptr_t)low || bounds.high - bounds.low != size)
    fprintf(stderr, "rt_test: the bound of %p is %zu bytes at %p\n", pointer,
            (size_t)(bounds.high - bounds.low), (void *)bounds.low);
  return bounds.low == (uintptr_t)low && bounds.high - bounds.low == size;
}

static void testBoundHeap(void) {
  /* Section 3: a block that is an array of the element's type is the run,
   * from any element and from one past the last; a block with no type is
   * whole elements on the pointer's alignment; a released block and null
   * are empty. */
  char *block;
  struct __weavec_rt_bounds bounds;
  makeBoundLayouts();
  block = (char *)opaque(malloc(64));
  __weavec_rt_note_type(block, &circleType);
  CHECK(boundIs(block, &circleLayout.head, block, 64));
  CHECK(boundIs(block + 32, &circleLayout.head, block, 64));
  CHECK(boundIs(block + 64, &circleLayout.head, block, 64));
  /* A pointer inside an element is at no object of the type. */
  CHECK(boundIs(block + 8, &circleLayout.head, block + 8, 0));
  /* The struct each element begins with: one object, where it is. */
  CHECK(boundIs(block + 16, &shapeLayout, block + 16, 4));
  free(block);
  CHECK(boundIs(block, &circleLayout.head, block, 0));
  CHECK(boundIs(block + 16, &circleLayout.head, block + 16, 0));
  /* A block whose size is a multiple of its type's may be one object and
   * its data: scalars past the first object, at no member that is an array
   * or a record, run to the block's end and never into the first object. */
  block = (char *)opaque(malloc(48));
  __weavec_rt_note_type(block, &holderType);
  CHECK(boundIs(block + 16, &longLayout, block + 16, 32));
  CHECK(boundIs(block + 24, &longLayout, block + 16, 32));
  CHECK(boundIs(block + 48, &longLayout, block + 16, 32));
  CHECK(boundIs(block + 16, &holderLayout.head, block, 48));
  free(block);
  block = (char *)opaque(malloc(24));
  CHECK(boundIs(block, &longLayout, block, 24));
  CHECK(boundIs(block + 16, &longLayout, block, 24));
  CHECK(boundIs(block + 24, &longLayout, block, 24));
  CHECK(boundIs(block + 4, &longLayout, block + 4, 16));
  CHECK(boundIs(block + 5, &byteLayout, block, 24));
  free(block);
  /* A huge block. */
  block = (char *)opaque(malloc((size_t)40 << 20));
  CHECK(boundIs(block + 4096, &longLayout, block, (size_t)40 << 20));
  free(block);
  bounds = __weavec_rt_bound(NULL, &longLayout, &aQuestion);
  CHECK(bounds.low == 0 && bounds.high == 0);
}

static void testBoundShortPath(void) {
  /* Section 7: a question remembers the type of a block it was given the
   * whole of, and the next block of that type is answered from its slot
   * alone, with the same answer. */
  struct __weavec_rt_question question;
  struct __weavec_rt_bounds bounds;
  char *first;
  char *second;
  makeBoundLayouts();
  memset(&question, 0, sizeof question);
  first = (char *)opaque(malloc(48));
  second = (char *)opaque(malloc(80));
  __weavec_rt_note_type(first, &circleType);
  __weavec_rt_note_type(second, &circleType);
  bounds = __weavec_rt_bound(first + 16, &circleLayout.head, &question);
  CHECK(bounds.low == (uintptr_t)first && bounds.high == (uintptr_t)first + 48);
  CHECK(question.type != 0 &&
        (question.flags & WeavecRtQuestionResolved) != 0);
  bounds = __weavec_rt_bound(second + 64, &circleLayout.head, &question);
  CHECK(bounds.low == (uintptr_t)second &&
        bounds.high == (uintptr_t)second + 80);
  /* Not on an element's boundary: the general path's answer. */
  bounds = __weavec_rt_bound(second + 8, &circleLayout.head, &question);
  CHECK(bounds.low == (uintptr_t)second + 8 && bounds.high == bounds.low);
  /* A block of another type is not believed to be of this one. */
  free(first);
  first = (char *)opaque(malloc(48));
  __weavec_rt_note_type(first, &rowType);
  bounds = __weavec_rt_bound(first, &circleLayout.head, &question);
  CHECK(bounds.low == (uintptr_t)first && bounds.high == (uintptr_t)first + 16);
  free(first);
  free(second);
  /* A released block is empty on either path. */
  bounds = __weavec_rt_bound(second, &circleLayout.head, &question);
  CHECK(bounds.high == bounds.low);
  /* A type whose last member is one element, after a plain header, is not
   * remembered: a larger block of it is one object and its trailing
   * elements, not an array of it, on either path. */
  memset(&question, 0, sizeof question);
  first = (char *)opaque(malloc(16));
  second = (char *)opaque(malloc(32));
  __weavec_rt_note_type(first, &oldType);
  __weavec_rt_note_type(second, &oldType);
  bounds = __weavec_rt_bound(first, &oldLayout.head, &question);
  CHECK(bounds.low == (uintptr_t)first && bounds.high == (uintptr_t)first + 16);
  CHECK(question.type == 0);
  bounds = __weavec_rt_bound(second, &oldLayout.head, &question);
  CHECK(bounds.low == (uintptr_t)second &&
        bounds.high == (uintptr_t)second + 16);
  free(first);
  free(second);
}

static void testBoundEmptyElement(void) {
  /* An element of no bytes (a GNU C empty struct) has no run, and asking
   * for it does not divide by its size. */
  static struct __weavec_rt_layout emptyLayout;
  struct __weavec_rt_question question;
  struct __weavec_rt_bounds bounds;
  char *block;
  makeBoundLayouts();
  emptyLayout.identity = 0x510d;
  emptyLayout.size = 0;
  emptyLayout.flags = WeavecRtLayoutPlain;
  memset(&question, 0, sizeof question);
  block = (char *)opaque(malloc(32));
  bounds = __weavec_rt_bound(block + 16, &emptyLayout, &question);
  CHECK(bounds.low == (uintptr_t)block + 16 && bounds.high == bounds.low);
  bounds = __weavec_rt_bound(block + 16, &emptyLayout, &question);
  CHECK(bounds.low == (uintptr_t)block + 16 && bounds.high == bounds.low);
  free(block);
}

static void testBoundMembers(void) {
  /* (B2): a pointer into an array member runs to the member's last
   * element, from any element and from one past the last; a record nested
   * in each element of an array member is one object. */
  char *block;
  makeBoundLayouts();
  block = (char *)opaque(malloc(40));
  __weavec_rt_note_type(block, &tallyType);
  CHECK(boundIs(block, &longLayout, block, 32));
  CHECK(boundIs(block + 16, &longLayout, block, 32));
  CHECK(boundIs(block + 32, &longLayout, block, 32));
  /* A byte in the array is one byte: the struct holds a pointer, which no
   * view of bytes may cover. */
  CHECK(boundIs(block + 3, &byteLayout, block + 3, 1));
  CHECK(boundIs(block + 33, &byteLayout, block + 33, 0));
  free(block);
  block = (char *)opaque(malloc(48));
  __weavec_rt_note_type(block, &rowType);
  CHECK(boundIs(block + 24, &cellLayout.head, block, 48));
  CHECK(boundIs(block + 24, &circleLayout.head, block + 24, 16));
  free(block);
  /* An array of the struct: the member of the element the pointer is in. */
  block = (char *)opaque(malloc(80));
  __weavec_rt_note_type(block, &tallyType);
  CHECK(boundIs(block + 48, &longLayout, block + 40, 32));
  CHECK(boundIs(block + 40, &tallyLayout.head, block, 80));
  free(block);
}

static void testBoundParts(void) {
  /* A question keeps its last answer that was a part of one object: the same
   * offset of the next object of the type has it, and no other offset, no
   * block of several such objects, no other type and no released block. */
  struct __weavec_rt_question question;
  struct __weavec_rt_bounds bounds;
  char *blocks[2];
  char *several;
  char *other;
  unsigned i;
  makeBoundLayouts();
  memset(&question, 0, sizeof question);
  several = (char *)opaque(malloc(80));
  other = (char *)opaque(malloc(48));
  __weavec_rt_note_type(several, &tallyType);
  __weavec_rt_note_type(other, &rowType);
  for (i = 0; i < 2; ++i) {
    blocks[i] = (char *)opaque(malloc(40));
    __weavec_rt_note_type(blocks[i], &tallyType);
    bounds = __weavec_rt_bound(blocks[i] + 16, &longLayout, &question);
    CHECK(bounds.low == (uintptr_t)blocks[i] &&
          bounds.high == (uintptr_t)blocks[i] + 32);
    CHECK(question.part != 0);
  }
  bounds = __weavec_rt_bound(blocks[0] + 20, &longLayout, &question);
  CHECK(bounds.high - bounds.low != 32);
  bounds = __weavec_rt_bound(blocks[0] + 24, &longLayout, &question);
  CHECK(bounds.low == (uintptr_t)blocks[0] &&
        bounds.high == (uintptr_t)blocks[0] + 32);
  bounds = __weavec_rt_bound(several + 64, &longLayout, &question);
  CHECK(bounds.low == (uintptr_t)several + 40 &&
        bounds.high == (uintptr_t)several + 72);
  bounds = __weavec_rt_bound(other + 24, &longLayout, &question);
  CHECK(bounds.low >= (uintptr_t)other + 24 &&
        bounds.high <= (uintptr_t)other + 48);
  free(blocks[0]);
  bounds = __weavec_rt_bound(blocks[0] + 24, &longLayout, &question);
  CHECK(bounds.high == bounds.low);
  free(blocks[1]);
  free(several);
  free(other);
}

static void testBoundTrailing(void) {
  /* A flexible array member, or a last member that is an array, in a block
   * larger than its type runs from its first element to the block's end;
   * the data after a header runs from the header's end. Where what comes
   * before holds no pointer, the run starts at the block's start: the data
   * reads its header back (sds's `s[-1]`); where it holds one, never into
   * the header. */
  char *block;
  makeBoundLayouts();
  block = (char *)opaque(malloc(40));
  __weavec_rt_note_type(block, &packetType);
  CHECK(boundIs(block + 8, &longLayout, block, 40));
  CHECK(boundIs(block + 24, &longLayout, block, 40));
  CHECK(boundIs(block + 40, &longLayout, block, 40));
  /* The member before it is one object. */
  CHECK(boundIs(block, &longLayout, block, 8));
  CHECK(boundIs(block, &packetLayout.head, block, 8));
  free(block);
  block = (char *)opaque(malloc(48));
  __weavec_rt_note_type(block, &oldType);
  CHECK(boundIs(block + 8, &longLayout, block, 48));
  CHECK(boundIs(block + 32, &longLayout, block, 48));
  free(block);
  /* An array member of more than one element in a block that is a multiple
   * of its type is the member of one of an array of the type. */
  block = (char *)opaque(malloc(80));
  __weavec_rt_note_type(block, &tallyType);
  CHECK(boundIs(block + 8, &longLayout, block, 32));
  free(block);
  /* A header and its data: `(char *)(circle + 1)`. */
  block = (char *)opaque(malloc(40));
  __weavec_rt_note_type(block, &circleType);
  CHECK(boundIs(block + 16, &longLayout, block, 40));
  CHECK(boundIs(block + 21, &byteLayout, block, 40));
  CHECK(boundIs(block + 40, &byteLayout, block, 40));
  CHECK(boundIs(block, &circleLayout.head, block, 16));
  free(block);
  /* A header that holds a pointer: its data never reaches into it. */
  block = (char *)opaque(malloc(40));
  __weavec_rt_note_type(block, &holderType);
  CHECK(boundIs(block + 16, &longLayout, block + 16, 24));
  CHECK(boundIs(block + 21, &byteLayout, block + 16, 24));
  CHECK(boundIs(block + 40, &byteLayout, block + 16, 24));
  free(block);
}

static char extentText[24] = "a constant of the unit";
static long extentWords[4];
static struct __weavec_rt_extent someExtents[2];
static long aTypedGlobal[8] __attribute__((aligned(32)));

static void testBoundDefined(void) {
  /* Section 3.1: an object a unit defines with no redzone has its extent,
   * while its unit is loaded; a registered global its layout. */
  struct TestGlobal {
    struct __weavec_rt_global global;
  } typed;
  makeBoundLayouts();
  someExtents[0].address =
      (int64_t)((intptr_t)extentText - (intptr_t)&someExtents[0]);
  someExtents[0].size = sizeof extentText;
  someExtents[1].address =
      (int64_t)((intptr_t)extentWords - (intptr_t)&someExtents[1]);
  someExtents[1].size = sizeof extentWords;
  CHECK(boundIs(extentText + 4, &byteLayout, extentText + 4,
                strlen(extentText) - 3));
  __weavec_rt_extents_register(someExtents, 2);
  CHECK(boundIs(extentText + 4, &byteLayout, extentText, sizeof extentText));
  CHECK(boundIs(extentText + sizeof extentText, &byteLayout, extentText,
                sizeof extentText));
  CHECK(boundIs(&extentWords[2], &longLayout, extentWords,
                sizeof extentWords));
  __weavec_rt_extents_unregister(someExtents, 2);
  CHECK(boundIs(&extentWords[2], &longLayout, &extentWords[2], 8));
  /* A global of two tallies with no pointer of its own to hide: the array
   * member of the one the pointer is in. */
  memset(&typed, 0, sizeof typed);
  typed.global.address = (uintptr_t)aTypedGlobal;
  typed.global.size = sizeof aTypedGlobal;
  typed.global.padded = sizeof aTypedGlobal;
  __weavec_rt_globals_register(&typed.global, 1, NULL, 0);
  CHECK(boundIs(&aTypedGlobal[3], &longLayout, aTypedGlobal,
                sizeof aTypedGlobal));
  CHECK(boundIs(&aTypedGlobal[8], &longLayout, aTypedGlobal,
                sizeof aTypedGlobal));
  __weavec_rt_globals_unregister(&typed.global, 1, NULL, 0);
  CHECK(boundIs(&aTypedGlobal[3], &longLayout, &aTypedGlobal[3], 8));
}

static void testBoundArguments(void) {
  /* The program's arguments and environment are recorded when it starts:
   * each string, and the two vectors. */
  extern char **environ;
  char **vector = environ;
  size_t count = 0;
  static struct __weavec_rt_layout pointerLayout;
  makeBoundLayouts();
  pointerLayout.identity = 0x510c;
  pointerLayout.size = sizeof(char *);
  pointerLayout.flags = WeavecRtLayoutScalar;
  if (vector == NULL || vector[0] == NULL)
    return;
  while (vector[count] != NULL)
    ++count;
  CHECK(boundIs(vector[0] + 1, &byteLayout, vector[0],
                strlen(vector[0]) + 1));
  /* (A program that called setenv has another vector: its own block.) */
  if (!inArena(vector))
    CHECK(boundIs(&vector[1], &pointerLayout, vector,
                  (count + 1) * sizeof(char *)));
}

static void testBoundLocals(void) {
  /* Section 4: a recorded local answers with its layout for its scope; a
   * local with no record, and memory of another allocator, is one
   * object. */
  long storage[5]; /* a tally */
  uint32_t depth;
  char *mapped;
  makeBoundLayouts();
  CHECK(boundIs(opaque(&storage[1]), &longLayout, &storage[1], 8));
  depth = __weavec_rt_frame_push(storage, &tallyLayout.head, sizeof storage);
  CHECK(boundIs(opaque(&storage[1]), &longLayout, storage, 32));
  CHECK(boundIs(opaque(&storage[4]), &longLayout, storage, 32));
  CHECK(boundIs(opaque(storage), &tallyLayout.head, storage, 40));
  __weavec_rt_frame_pop(depth);
  CHECK(boundIs(opaque(&storage[1]), &longLayout, &storage[1], 8));
  /* Two recorded locals, one ending where the other begins, the lower one
   * recorded last: a pointer to the upper one's start is in that one, not
   * one past the other. */
  depth = __weavec_rt_frame_push(&storage[2], &longLayout, 16);
  (void)__weavec_rt_frame_push(storage, &longLayout, 16);
  CHECK(boundIs(opaque(&storage[2]), &longLayout, &storage[2], 16));
  CHECK(boundIs(opaque(&storage[1]), &longLayout, storage, 16));
  CHECK(boundIs(opaque(&storage[4]), &longLayout, &storage[2], 16));
  __weavec_rt_frame_pop(depth);
  mapped = (char *)mmap(NULL, 4096, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  CHECK(mapped != MAP_FAILED);
  CHECK(boundIs(mapped + 16, &longLayout, mapped + 16, 8));
  (void)munmap(mapped, 4096);
}

/* A guarded frame's descriptor: one 24-byte local at offset 64. */
static const struct {
  struct __weavec_rt_frame head;
  struct __weavec_rt_frame_object object[1];
} guardedFrame = {{0, 1, 128}, {{64, 24, 0}}};
static const struct {
  struct __weavec_rt_frame head;
  struct __weavec_rt_frame_object object[1];
} staleFrame = {{0, 1, 128}, {{32, 64, 0}}};

/* Two locals that share bytes (RFC 0036 section 2), the one out of scope
 * listed first: smaller than the one in scope, and larger. */
static const struct {
  struct __weavec_rt_frame head;
  struct __weavec_rt_frame_object object[2];
} sharedSmall = {{0, 2, 128}, {{64, 16, 0}, {64, 40, 0}}};
static const struct {
  struct __weavec_rt_frame head;
  struct __weavec_rt_frame_object object[2];
} sharedLarge = {{0, 2, 128}, {{64, 48, 0}, {64, 16, 0}}};

static void testBoundSharedFrames(void) {
  /* Of the locals of a guarded frame that hold the address, the one in
   * scope gives the bound. */
  unsigned char memory[256] __attribute__((aligned(32)));
  const uintptr_t base = (uintptr_t)opaque(memory);
  const struct __weavec_rt_frame *frames[2] = {&sharedSmall.head,
                                               &sharedLarge.head};
  uintptr_t *words = (uintptr_t *)memory;
  makeBoundLayouts();
  __weavec_rt_globals_register(NULL, 0, frames, 2);
  weavecRtShadowSet(base, 64, WeavecRtShadowStackLeft);
  words[0] = WeavecRtFrameMagic;
  /* The larger is in scope: 40 bytes, then the right redzone. */
  words[1] = (uintptr_t)&sharedSmall.head;
  weavecRtShadowSet(base + 64, 192, WeavecRtShadowStackRight);
  weavecRtShadowObject(base + 64, 40, WeavecRtShadowStackRight, 0);
  CHECK(boundIs(opaque(memory + 72), &byteLayout, memory + 64, 40));
  CHECK(boundIs(opaque(memory + 100), &byteLayout, memory + 64, 40));
  /* The smaller is in scope: 16 bytes, then the larger's poison. */
  words[1] = (uintptr_t)&sharedLarge.head;
  weavecRtShadowSet(base + 64, 192, WeavecRtShadowStackRight);
  weavecRtShadowSet(base + 80, 32, WeavecRtShadowStackScope);
  weavecRtShadowObject(base + 64, 16, WeavecRtShadowStackScope, 0);
  CHECK(boundIs(opaque(memory + 72), &byteLayout, memory + 64, 16));
  weavecRtShadowSet(base, 256, WeavecRtShadowAddressable);
  __weavec_rt_globals_unregister(NULL, 0, frames, 2);
}

static void testBoundGuardedFrames(void) {
  /* Section 3: a local of a guarded frame answers from the frame's
   * descriptor, found at the lowest frame word of its 64-byte left redzone
   * (whose upper half may hold the word of a frame that began there
   * before), and a dynamic object from the words its redzone begins with. */
  unsigned char memory[256] __attribute__((aligned(32)));
  const uintptr_t base = (uintptr_t)opaque(memory);
  const struct __weavec_rt_frame *frames[2] = {&guardedFrame.head,
                                               &staleFrame.head};
  uintptr_t *words = (uintptr_t *)memory;
  makeBoundLayouts();
  __weavec_rt_globals_register(NULL, 0, frames, 2);
  weavecRtShadowSet(base, 64, WeavecRtShadowStackLeft);
  weavecRtShadowSet(base + 64, 32, WeavecRtShadowAddressable);
  weavecRtShadowSet(base + 96, 160, WeavecRtShadowStackRight);
  words[0] = WeavecRtFrameMagic;
  words[1] = (uintptr_t)&guardedFrame.head;
  words[4] = WeavecRtFrameMagic;
  words[5] = (uintptr_t)&staleFrame.head;
  CHECK(boundIs(opaque(memory + 72), &longLayout, memory + 64, 24));
  CHECK(boundIs(opaque(memory + 64), &byteLayout, memory + 64, 24));
  weavecRtShadowSet(base, 256, WeavecRtShadowAddressable);
  __weavec_rt_globals_unregister(NULL, 0, frames, 2);
  /* A variable-length array of 13 bytes. */
  __weavec_rt_alloca_poison(base + 32, 13);
  CHECK(boundIs(opaque(memory + 32), &byteLayout, memory + 32, 13));
  CHECK(boundIs(opaque(memory + 44), &byteLayout, memory + 32, 13));
  __weavec_rt_alloca_unpoison(base, base + sizeof memory);
  /* Bytes of no record are a string: another compiler's local. */
  memory[44] = 'a';
  memory[45] = 0;
  CHECK(boundIs(opaque(memory + 44), &byteLayout, memory + 44, 2));
}

static char *volatile foundBlock;
static void foundInBlock(void) {
  __weavec_rt_found_fail((uintptr_t)foundBlock + 24, 4, (uintptr_t)foundBlock,
                         (uintptr_t)foundBlock + 24, &trapSite, &aQuestion);
}
static void foundNowhere(void) {
  static long nowhere[2];
  __weavec_rt_found_fail((uintptr_t)nowhere + 8, 8, (uintptr_t)nowhere,
                         (uintptr_t)nowhere + 8, &trapSite, &aQuestion);
}
static void foundReleased(void) {
  __weavec_rt_found_fail((uintptr_t)foundBlock, 1, (uintptr_t)foundBlock,
                         (uintptr_t)foundBlock, &trapSite, &aQuestion);
}

static void testBoundForeignString(void) {
  /* Bytes with no record: a string reaches to its zero byte, across pages;
   * what does not end before memory that is not mapped is one byte, and
   * any other element is one object. */
  const size_t page = (size_t)sysconf(_SC_PAGESIZE);
  char *base = (char *)mmap(NULL, 3 * page, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  makeBoundLayouts();
  CHECK(base != MAP_FAILED);
  /* (Not unmapped: the runtime may map a table there.) */
  CHECK(mprotect(base + 2 * page, page, PROT_NONE) == 0);
  memset(base, 'x', 2 * page);
  CHECK(boundIs(base + 7, &byteLayout, base + 7, 1));
  base[page + 9] = 0;
  CHECK(boundIs(base + 7, &byteLayout, base + 7, page + 3));
  CHECK(boundIs(base + 8, &packetLayout.head, base + 8, 8));
  CHECK(munmap(base, 3 * page) == 0);
}

static void testBoundMappings(void) {
  /* What the program maps: whole, cut by an unmap in the middle, and one
   * range where pages were mapped again inside what it reserved. */
  const size_t page = (size_t)sysconf(_SC_PAGESIZE);
  char *base = (char *)__weavec_rt_mmap(NULL, 5 * page, PROT_READ | PROT_WRITE,
                                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0,
                                        &trapSite);
  makeBoundLayouts();
  CHECK(base != MAP_FAILED);
  CHECK(boundIs(base + 7, &byteLayout, base, 5 * page));
  CHECK(boundIs(base + 9, &packetLayout.head, base + 1, 5 * page - 8));
  CHECK(__weavec_rt_mmap(base + page, page, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0,
                         &trapSite) == base + page);
  CHECK(boundIs(base + page, &byteLayout, base, 5 * page));
  CHECK(__weavec_rt_munmap(base + 2 * page, page, &trapSite) == 0);
  CHECK(boundIs(base + 7, &byteLayout, base, 2 * page));
  CHECK(boundIs(base + 3 * page, &byteLayout, base + 3 * page, 2 * page));
  CHECK(__weavec_rt_munmap(base, 2 * page, &trapSite) == 0);
  CHECK(__weavec_rt_munmap(base + 3 * page, 2 * page, &trapSite) == 0);
}

static void testBoundReports(void) {
  /* The three forms of a found bound's report: the object the records
   * gave, memory with no record and the declaration to bound, a released
   * block. */
  char text[4096];
  makeBoundLayouts();
  foundBlock = (char *)opaque(malloc(24));
  CHECK(trapsIn(foundInBlock));
  outputOf(foundInBlock, text, sizeof text);
  CHECK(strstr(text, "weavec: pointer-out-of-bounds at rt_test.c:1:2: read "
                     "of 4 bytes at 0x") == text);
  CHECK(strstr(text, " is 0 bytes after the 24-byte bounds of the pointer "
                     "at 0x") != NULL);
  CHECK(strstr(text, "weavec: the bounds were found: 0x") != NULL);
  CHECK(strstr(text, "the 24-byte heap object at 0x") != NULL);
  outputOf(foundNowhere, text, sizeof text);
  CHECK(strstr(text, "weavec: the pointer has no declared bound and 0x") !=
        NULL);
  CHECK(strstr(text, " has no record (memory WeaveC did not allocate or "
                     "define): one object, or one string; declare the bound of 'p'\n") !=
        NULL);
  free(foundBlock);
  outputOf(foundReleased, text, sizeof text);
  CHECK(strstr(text, "weavec: the bounds were found: the block was "
                     "released\n") != NULL);
}

/*===-- RFC 0057: the monitor of foreign calls -----------------------------===*/

static char *volatile watchedBlock;
static char watchedFunction[] = "lib_fill";
/* What a foreign function does between the two calls: writes `past` bytes
 * after the `bytes` its contract gives argument 1. */
static void foreignCall(char *block, uint64_t bytes, unsigned past) {
  volatile char *out = block;
  unsigned i;
  (void)__weavec_rt_foreign_before(block, bytes, &trapSite, watchedFunction, 1);
  for (i = 0; i < past; ++i)
    out[bytes + i] = 'y';
  __weavec_rt_foreign_after(block, 1, 1);
}
static void foreignWritesPast(void) { foreignCall(watchedBlock, 24, 1); }
static void foreignWritesFar(void) { foreignCall(watchedBlock, 32, 3); }
static void foreignNestedPast(void) {
  /* The callee called back, and the code it reached made a call of its
   * own that kept its contract; the outer one did not. */
  volatile char *out = watchedBlock;
  char *inner = (char *)opaque(malloc(40));
  (void)__weavec_rt_foreign_before(watchedBlock, 24, &trapSite, watchedFunction, 1);
  foreignCall(inner, 40, 0);
  out[24] = 'y';
  __weavec_rt_foreign_after(watchedBlock, 1, 1);
}
/* Nine calls that never came back (each left by a `longjmp`): the ninth
 * finds the stack of watches full and empties it, putting back the bytes
 * of the eight, and is watched itself. */
static void foreignNine(char *blocks[9]) {
  unsigned i;
  for (i = 0; i < 9; ++i) {
    blocks[i] = (char *)opaque(malloc(24));
    memset(blocks[i] + 24, 0, 8);
    (void)__weavec_rt_foreign_before(blocks[i], 24, &trapSite, watchedFunction, 1);
  }
}
static void foreignAfterFull(void) {
  char *blocks[9];
  volatile char *out;
  foreignNine(blocks);
  out = blocks[8];
  out[24] = 'y';
  __weavec_rt_foreign_after(blocks[8], 1, 1);
}
static void foreignAfterStale(void) {
  /* A call that never came back, and then the call under it returns: the
   * stale watch is dropped with no report though its bytes changed (the
   * memory may be another object's by then), and the bytes stay. */
  char *stale = (char *)opaque(malloc(24));
  volatile char *out = stale;
  (void)__weavec_rt_foreign_before(watchedBlock, 24, &trapSite, watchedFunction, 1);
  (void)__weavec_rt_foreign_before(stale, 24, &trapSite, watchedFunction, 2);
  out[24] = 'y';
  __weavec_rt_foreign_after(watchedBlock, 1, 1);
  if (out[24] != 'y')
    abort();
  /* Nothing is left of either: an `after` with no watch does nothing. */
  __weavec_rt_foreign_after(stale, 2, 1);
  free(stale);
}

/* A callback grows the watched block in its slot while the call runs: the
 * bytes `before` watched are the block's now, and its own. */
static void foreignCallbackGrows(void) {
  char *block = (char *)opaque(malloc(40));
  volatile char *out;
  (void)__weavec_rt_foreign_before(block, 40, &trapSite, watchedFunction, 1);
  if ((char *)realloc(block, 44) != block)
    abort();
  out = block;
  out[40] = 'z';
  __weavec_rt_foreign_after(block, 1, 1);
  if (out[40] != 'z' || out[41] != 0)
    abort();
  free(block);
}
/* A callback releases the watched block while the call runs. */
static void foreignCallbackReleases(void) {
  char *block = (char *)opaque(malloc(40));
  unsigned char saved[8];
  memcpy(saved, block + 40, sizeof saved);
  (void)__weavec_rt_foreign_before(block, 40, &trapSite, watchedFunction, 1);
  free(block);
  __weavec_rt_foreign_after(block, 1, 1);
  /* (The pattern is taken back out of the released slot.) */
  if (memcmp(saved, block + 40, sizeof saved) != 0)
    abort();
}

static void testForeignWatchChanges(void) {
  /* A watch of no bytes stays in its slot: the slot after a `malloc(0)`
   * block, whose shadow is a tail too when it was never handed out, is not
   * touched. */
  char *empty = (char *)opaque(malloc(0));
  const uintptr_t end = weavecRtHeapSlotEnd((uintptr_t)empty);
  unsigned char next[32];
  CHECK(end > (uintptr_t)empty);
  memcpy(next, (const void *)end, sizeof next);
  (void)__weavec_rt_foreign_before(empty, 0, &trapSite, watchedFunction, 1);
  CHECK(memcmp(next, (const void *)end, sizeof next) == 0);
  __weavec_rt_foreign_after(empty, 1, 1);
  CHECK(memcmp(next, (const void *)end, sizeof next) == 0);
  free(empty);
  /* Bytes that stopped being a redzone during the call are not compared:
   * no report, and the program's bytes stay. */
  CHECK(!stopsIn(foreignCallbackGrows));
  CHECK(!stopsIn(foreignCallbackReleases));
}

static void testForeignWatch(void) {
  /* A call that keeps its contract leaves the bytes after the block, and
   * the block's shadow, as they were; one that writes the byte after what
   * the contract gives stops when it returns, at the call. */
  char text[4096];
  unsigned char before[8];
  char *block = (char *)opaque(malloc(24));
  watchedBlock = block;
  memcpy(before, block + 24, sizeof before);
  CHECK(weavecRtShadowBytes(shadowAt(block + 16)) == 8);
  foreignCall(block, 24, 0);
  CHECK(memcmp(before, block + 24, sizeof before) == 0);
  CHECK(weavecRtShadowBytes(shadowAt(block + 16)) == 8);
  CHECK(shadowAt(block + 32) == WeavecRtShadowHeapTail);
  CHECK(trapsIn(foreignWritesPast));
  outputOf(foreignWritesPast, text, sizeof text);
  CHECK(strstr(text, "weavec: foreign-overflow at rt_test.c:1:2: 'lib_fill' "
                     "wrote past the 24 bytes its contract gives argument 1, "
                     "at 0x") == text);
  CHECK(strstr(text, " is 0 bytes after the 24-byte heap object at 0x") !=
        NULL);
  CHECK(strstr(text, "weavec: the contract is a row of the library table\n") !=
        NULL);
  CHECK(strstr(text, "weavec: summary: foreign-overflow at rt_test.c:1:2") !=
        NULL);
  free(block);
  /* A block that ends on a granule: the redzone that follows is watched. */
  block = (char *)opaque(malloc(32));
  watchedBlock = block;
  foreignCall(block, 32, 0);
  CHECK(trapsIn(foreignWritesFar));
  /* A count that ends inside the object watches nothing: the bytes after
   * it are the program's, and a write to them is no report. */
  foreignCall(block, 8, 4);
  CHECK(block[8] == 'y' && block[11] == 'y');
  /* Nothing to watch: a null pointer, memory with no shadow record. */
  (void)__weavec_rt_foreign_before(NULL, 8, &trapSite, watchedFunction, 1);
  __weavec_rt_foreign_after(NULL, 1, 1);
  free(block);
}

static void testForeignWatchNested(void) {
  char *block = (char *)opaque(malloc(24));
  watchedBlock = block;
  char *blocks[9];
  unsigned char zeros[8] = {0};
  unsigned i;
  CHECK(trapsIn(foreignNestedPast));
  CHECK(trapsIn(foreignAfterFull));
  CHECK(!trapsIn(foreignAfterStale));
  foreignNine(blocks);
  for (i = 0; i < 8; ++i)
    CHECK(memcmp(blocks[i] + 24, zeros, sizeof zeros) == 0);
  CHECK(memcmp(blocks[8] + 24, zeros, sizeof zeros) != 0);
  __weavec_rt_foreign_after(blocks[8], 1, 1);
  CHECK(memcmp(blocks[8] + 24, zeros, sizeof zeros) == 0);
  __weavec_rt_foreign_after(blocks[0], 1, 1);
  for (i = 0; i < 9; ++i)
    free(blocks[i]);
  /* The same pointer watched twice, as when a call is inlined into a
   * watched one: each `after` takes the newest. */
  memset(block + 24, 0, 8);
  (void)__weavec_rt_foreign_before(block, 24, &trapSite, watchedFunction, 1);
  (void)__weavec_rt_foreign_before(block, 24, &trapSite, watchedFunction, 1);
  __weavec_rt_foreign_after(block, 1, 1);
  CHECK((unsigned char)block[24] == 0xA5);
  __weavec_rt_foreign_after(block, 1, 1);
  CHECK(memcmp(block + 24, zeros, sizeof zeros) == 0);
  free(block);
}

static const struct {
  const char *name;
  void (*run)(void);
} Tests[] = {
    {"shadow-ready", testShadowReady},
    {"classes", testClasses},
    {"shadow-encoding", testShadowEncoding},
    {"reuse-is-zero", testReuseIsZero},
    {"alignment", testAlignment},
    {"realloc", testRealloc},
    {"sweep-recycles", testSweepRecycles},
    {"quarantine-holds", testQuarantineHolds},
    {"sweep-follows-the-heap", testSweepFollowsTheHeap},
    {"release-keeps-bytes", testReleaseKeepsBytes},
    {"sweep-clears-released-blocks", testSweepClearsReleasedBlocks},
    {"sweep-stops-threads", testSweepStopsThreads},
    {"sweep-stops-blocking-threads", testSweepStopsBlockingThreads},
    {"sweep-leaves-program-signals", testSweepLeavesProgramSignals},
    {"pacing", testPacing},
    {"library-data-is-scanned", testLibraryDataIsScanned},
    {"shared-memory-is-scanned", testSharedMemoryIsScanned},
    {"read-only-memory-is-scanned", testReadOnlyMemoryIsScanned},
    {"file-mapping-is-scanned", testFileMappingIsScanned},
    {"stack-pool-is-scanned", testStackPoolIsScanned},
    {"thread-data-is-scanned", testThreadDataIsScanned},
    {"vector-registers-are-scanned", testVectorRegistersAreScanned},
    {"signals-during-sweeps", testSignalsDuringSweeps},
    {"invalid-releases", testInvalidReleases},
    {"huge", testHuge},
    {"huge-releases-sweep", testHugeReleasesSweep},
    {"foreign", testForeign},
    {"guards", testGuards},
    {"strings", testStrings},
    {"checked-calls", testCheckedCalls},
    {"globals", testGlobals},
    {"allocas", testAllocas},
    {"unpoison-stack", testUnpoisonStack},
    {"asan-interface", testAsanInterface},
    {"stale-root-color", testStaleRootColor},
    {"new-delete-forms", testNewDeleteForms},
    {"sized-delete", testSizedDelete},
    {"container-annotations", testContainerAnnotations},
    {"double-ended-annotations", testDoubleEndedAnnotations},
    {"landed-marks-unwound", testLandedMarksUnwound},
    {"parsers-and-limits", testParsersAndLimits},
    {"mappings", testMappings},
    {"array-bounds", testArrayBounds},
    {"threads", testThreads},
    {"thread-caches", testThreadCaches},
    {"pool-reuses-by-type", testPoolReusesByType},
    {"string-entry", testStringEntry},
    {"pool-keeps-many", testPoolKeepsMany},
    {"pool-keeps-shadow", testPoolKeepsShadow},
    {"pool-untyped-release", testPoolUntypedRelease},
    {"pool-slots-are-scanned", testPoolSlotsAreScanned},
    {"pool-new", testPoolNew},
    {"entries-on-and-off", testEntriesOnAndOff},
    {"entries-refill-and-flush", testEntriesRefillAndFlush},
    {"entries-odd-room", testEntriesOddRoom},
    {"entries-across-threads", testEntriesAcrossThreads},
    {"entries-of-ended-threads", testEntriesOfEndedThreads},
    {"realloc-keeps-type", testReallocKeepsType},
    {"typed-strings", testTypedStrings},
    {"marks-referenced-waits", testMarksReferencedWaits},
    {"marks-large-blocks", testMarksLargeBlocks},
    {"held-types", testHeldTypes},
    {"held-release", testHeldRelease},
    {"aliased-waits", testAliasedWaits},
    {"marks-cleared-by-sweep", testMarksClearedBySweep},
    {"fork", testFork},
    {"fault-handler-restored", testFaultHandlerRestored},
    {"unwinder", testUnwinder},
    {"stack-store", testStackStore},
    {"heap-stacks", testHeapStacks},
    {"type-at-heap", testTypeAtHeap},
    {"type-at-array", testTypeAtArray},
    {"type-at-run", testTypeAtRun},
    {"type-at-untyped", testTypeAtUntyped},
    {"frame-records", testFrameRecords},
    {"union-member", testUnionMember},
    {"lent-unions", testLentUnions},
    {"bound-heap", testBoundHeap},
    {"bound-short-path", testBoundShortPath},
    {"bound-members", testBoundMembers},
    {"bound-parts", testBoundParts},
    {"bound-trailing", testBoundTrailing},
    {"bound-defined", testBoundDefined},
    {"bound-arguments", testBoundArguments},
    {"bound-locals", testBoundLocals},
    {"bound-guarded-frames", testBoundGuardedFrames},
    {"bound-shared-frames", testBoundSharedFrames},
    {"bound-empty-element", testBoundEmptyElement},
    {"bound-foreign-string", testBoundForeignString},
    {"bound-mappings", testBoundMappings},
    {"bound-reports", testBoundReports},
    {"foreign-watch", testForeignWatch},
    {"foreign-watch-nested", testForeignWatchNested},
    {"foreign-watch-changes", testForeignWatchChanges},
    {"long-ranges", testLongRanges},
};

int main(int argc, char **argv) {
  unsigned i;
  unsigned ran = 0;
  program = argv[0];
  /* The reports of the tests' children name no frames (RFC 0040 section
   * 4: the runtime reads WEAVEC_RT_SYMBOLIZE before main). */
  if (getenv("WEAVEC_RT_SYMBOLIZE") == NULL) {
    setenv("WEAVEC_RT_SYMBOLIZE", "0", 1);
    execv(argv[0], argv);
  }
  weavecRtSiteSet(&trapSite, "rt_test.c", 1, 2, 0);
  weavecRtSiteSet(&reportSite, "rt_test.c", 3, 4, WeavecRtSiteReport);
  for (i = 0; i < sizeof Tests / sizeof Tests[0]; ++i) {
    int selected = argc < 2;
    int a;
    for (a = 1; a < argc; ++a)
      selected |= strcmp(argv[a], Tests[i].name) == 0;
    if (!selected)
      continue;
    current = Tests[i].name;
    Tests[i].run();
    ++ran;
  }
  if (ran == 0) {
    fprintf(stderr, "rt_test: no such test\n");
    return 2;
  }
  if (failures != 0) {
    fprintf(stderr, "rt_test: %d check%s failed\n", failures,
            failures == 1 ? "" : "s");
    return 1;
  }
  printf("rt_test: %u tests passed\n", ran);
  return 0;
}
