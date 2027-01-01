/*===- weavec_alloc.c - The size-class arena allocator -------------*- C -*-===*\
|*
|* Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
|* See LICENSE for license information.
|* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
|*
|*===----------------------------------------------------------------------===*|
|*
|* RFC 0032, section 2. Every heap object of the image lives in a slot of a
|* size-class region of one reserved arena, so the object a pointer points
|* into, its requested size and whether it is live follow from the pointer
|* by arithmetic and one load:
|*
|*   region = (p - arena) >> shift
|*   slot   = offset in the region / class size   (a multiplication)
|*   word   = metadata[region][slot]              (size << 2 | state)
|*
|* RFC 0035, section 5.1: the shadow (one byte per 16-byte granule, see
|* weavec_rt.h) says which bytes are addressable. An allocation marks its
|* object addressable and the rest of its slot not (0xFA); a release marks
|* the whole slot released (0xFD). The allocator writes it whenever a slot
|* word changes.
|*
|* A request takes a slot of the smallest class strictly larger than it, so
|* at least one byte after every object belongs to no object. Slot words,
|* the free lists and the quarantine queues live in the metadata, never in
|* freed memory. RFC 0036 section 3: a released slot waits in its class's
|* quarantine until a sweep (weavec_sweep.c) finds no pointer to it; only
|* then does it join the free list. Requests no class can hold are mapped on
|* their own and kept in a table; a released one stays reserved, without
|* access, until a sweep finds no pointer to it either.
|*
|* The allocator needs nothing from the C library's allocator, so it can
|* replace it: it maps its own memory and takes its own locks.
|*
\*===----------------------------------------------------------------------===*/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif

#include "weavec_rt.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#else
#include <dlfcn.h>
#endif

#ifndef MAP_ANONYMOUS
#define MAP_ANONYMOUS MAP_ANON
#endif
#ifndef MAP_NORESERVE
#define MAP_NORESERVE 0
#endif

/* The bytes every guard reads until the shadow exists (`mask` is 0): zero,
 * so every guard passes or asks the runtime, which knows. Wide enough for
 * the widest shadow load a guard makes. */
static unsigned char scratchShadow[64] __attribute__((aligned(16)));

struct __weavec_rt_shadow_t __weavec_rt_shadow = {(uintptr_t)scratchShadow, 0,
                                                  64};

/* Until the arena exists `bytes` is 0, so every pointer is outside it. */
struct __weavec_rt_heap_t __weavec_rt_heap = {0, 0, 0, 0, 0,
                                              0, 0, 0, {{0, 0, 0, 0}}};

/*===-- State ---------------------------------------------------------------===*/

/* What one region needs besides the public table; guarded by `lock`. Each
 * on its own cache line, so that threads in different classes do not share
 * one (RFC 0037 section 2.2). */
typedef struct {
  WeavecRtLock lock;
  /* Slots handed out so far from the region's start. */
  uint32_t bump;
  /* Slot index + 1 of the first free slot; 0 for none. */
  uint32_t freeHead;
  /* The quarantine queue: slot index + 1 of its oldest and newest slot. */
  uint32_t deadHead;
  uint32_t deadTail;
  /* The sweep's marks, one bit per slot, mapped on the first sweep. */
  uint64_t *marks;
  /* Bytes of the region, and of its metadata, that are accessible. */
  uintptr_t committed;
  uintptr_t metaCommitted;
} __attribute__((aligned(128))) RegionState;

static RegionState regionState[WeavecRtRegionCount];

/* RFC 0037 section 2.3: a class's regions, its own first and then the
 * spares it took, linked by `regionNext` (NoRegion ends the list); the
 * region allocations try first; the bytes released into the class since
 * the last sweep. */
enum { NoRegion = 0xFF };
static uint8_t regionNext[WeavecRtRegionCount];
static uint8_t regionClass[WeavecRtRegionCount];
static uint8_t classActive[WeavecRtClassCount];
static size_t classGained[WeavecRtClassCount];
static WeavecRtLock spareLock;

/* RFC 0037 section 2.1: each thread's caches of free slots to allocate and
 * of released slots on their way to the quarantine, per small class. A
 * slot address's low bit says it was used before (its bytes are not known
 * to be zero). A released slot in a cache is quarantined: its word says
 * released, with the value `CachedDead`, so a second release of it is a
 * double free and a sweep never recycles it. */
enum {
  CachedClasses = 40,
  CacheSlots = 32,
  CacheBytes = 32 * 1024,
  /* A thread's changes to the shared counters, folded in at this size. */
  FoldBytes = 256 * 1024,
  CachedDead = (1 << 30) - 1
};

typedef struct {
  uint32_t count;
  uint32_t limit;
  uint64_t slots[CacheSlots];
} SlotCache;

/* A cached slot: its region and index, the low bit set for a slot used
 * before, and the top bit set so that the sweep, which reads the cache's
 * memory, never takes one for a pointer. */
static inline uint64_t slotEntry(unsigned region, uint32_t slot, int used) {
  return (uint64_t)1 << 63 | (uint64_t)region << 32 | (uint64_t)slot << 1 |
         (uint64_t)(used != 0);
}
static inline unsigned entryRegion(uint64_t entry) {
  return (unsigned)(entry >> 32) & 0xFF;
}
static inline uint32_t entrySlot(uint64_t entry) {
  return (uint32_t)(entry >> 1) & 0x7FFFFFFF;
}
/* RFC 0050 section 3.1: a pooled slot whose shadow still says live for an
 * object of `size` bytes records it, plus one, in bits 40 to 62 (0: its
 * shadow says released). */
enum { EntryShadowShift = 40, EntryShadowLimit = (1 << 23) - 1 };
static inline size_t entryShadow(uint64_t entry) {
  return (size_t)(entry >> EntryShadowShift) & EntryShadowLimit;
}

/* RFC 0045 section 3, RFC 0055 section 4: the pools (their index + 1, so
 * that 0 names none), and a thread's free slots of each, in an entry at
 * the pool's index: `count` slots in `slots`, room for `capacity`. A free
 * slot is named by its address, its word and its shared form (the size + 1
 * of the object whose shadow it keeps among it). An entry that is
 * off has both counts 0: a take finds it empty and a give full, so that
 * both go the slow way. Entry 0 is always off (a site whose record names
 * no pool yet). The entries and the slots are in no heap slot (H4). */
enum { PoolLimit = 4096, PoolCacheSlots = 128, PoolCacheBytes = 256 * 1024 };
typedef struct {
  uintptr_t base;
  uint32_t *word;
  /* The slot as the pools' shared lists keep it: slotEntry, with the size
   * + 1 of the object whose shadow it keeps (entryShadow; 0: released). */
  uint64_t shared;
} PoolSlot;
typedef struct {
  uint32_t count;
  uint32_t capacity;
  PoolSlot *slots;
} PoolEntry;

typedef struct ThreadCache {
  /* RFC 0055 section 4: the thread's entries (the shared table of off
   * entries while it has none of its own); while its short paths are off
   * (`entriesOn` 0) the slow paths count each pool's slots in `held`
   * instead, so that the entries stay off. */
  PoolEntry *entries;
  uint32_t *held;
  PoolSlot *poolSlots;
  unsigned entriesOn;
  /* The highest pool it has used: those above it are as they were mapped. */
  unsigned usedPools;
  /* Its block of the entries' reservation, + 1 (0: none). */
  unsigned entryBlock;
  struct ThreadCache *next;
  SlotCache alloc[CachedClasses];
  SlotCache release[CachedClasses];
  /* The bytes this thread moved into the pools (negative: out of them)
   * since it last folded them into the shared count. */
  intptr_t pooledDelta;
  /* What this thread added to the live heap since it last folded it into
   * the shared count. */
  intptr_t liveDelta;
  /* The thread's calls into the allocator in progress, and the allocator
   * locks it holds: a signal handler that allocates while the thread is
   * inside the allocator must not touch the cache, sweep, or wait for a lock
   * the thread holds (RFC 0037 amendment 11). Releases it could not make
   * wait here until the outer call returns. */
  unsigned depth;
  unsigned locks;
  unsigned deferredCount;
  void *deferred[16];
  unsigned char deferredForm[16];
  /* RFC 0040 section 3: the thread's stack, for its captures (0: not read
   * yet). */
  uintptr_t stackLow;
  uintptr_t stackHigh;
  unsigned thread;
  /* RFC 0065 section 3: how many `__lsan_disable` the thread is in. (Not a
   * thread-local variable: Darwin allocates those at their first use.) */
  unsigned staying;
} ThreadCache;

/* A thread whose cache has gone (its key's destructor ran) uses none. */
#define CacheGone ((ThreadCache *)1)

static pthread_key_t cacheKey;
static int cacheKeyReady;
static unsigned cachedClasses;
static ThreadCache *caches;
static WeavecRtLock cacheListLock;

/* The calling thread's value of the cache's key: on Darwin read from its
 * TSD array directly, as libpthread's inline accessor does (the call costs
 * as much as the rest of a small allocation's fast path); elsewhere from a
 * thread-local copy of it in the static block (RFC 0050 section 3.2), set
 * where the key is. */
#if !defined(__APPLE__)
static __thread void *cacheCopy __attribute__((tls_model("initial-exec")));
#endif
static inline int setCacheValue(void *value) {
#if !defined(__APPLE__)
  cacheCopy = value;
#endif
  return pthread_setspecific(cacheKey, value);
}
static inline void *cacheValue(void) {
#if defined(__APPLE__) && defined(__aarch64__)
  uintptr_t tsd;
  __asm__("mrs %0, tpidrro_el0" : "=r"(tsd));
  return ((void *const *)(tsd & ~(uintptr_t)7))[cacheKey];
#elif defined(__APPLE__) && defined(__x86_64__)
  void *value;
  __asm__("movq %%gs:(,%1,8), %0" : "=r"(value) : "r"((uintptr_t)cacheKey));
  return value;
#else
  return cacheCopy;
#endif
}

/* The calling thread's cache if it has one; none is made. */
static inline ThreadCache *ownCache(void) {
  ThreadCache *cache;
  if (!__atomic_load_n(&cacheKeyReady, __ATOMIC_RELAXED))
    return NULL;
  cache = (ThreadCache *)cacheValue();
  return cache != CacheGone ? cache : NULL;
}

/* An allocator lock, counted in the thread's cache (see `locks`). */
static inline void take(WeavecRtLock *lock) {
  ThreadCache *self = ownCache();
  if (self != NULL)
    ++self->locks;
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  weavecRtLock(lock);
}

static inline void give(WeavecRtLock *lock) {
  ThreadCache *self = ownCache();
  weavecRtUnlock(lock);
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  if (self != NULL)
    --self->locks;
}

/* A block mapped on its own (section 2.3). */
typedef struct {
  uintptr_t base;
  size_t size;
  uintptr_t map;
  size_t mapBytes;
  /* 0 while live; else the order of its release. */
  unsigned long long dead;
  /* A pointer to the released block was found by the running sweep. */
  int marked;
  /* RFC 0039 section 4: what allocated it. */
  unsigned form;
  /* RFC 0040 section 3: its allocation's and release's stacks. */
  uint32_t allocated;
  uint32_t released;
  /* RFC 0054 section 1.2: its type's index + 1 (0: none). */
  uint32_t type;
  /* RFC 0036 amendment 12: what the program mapped and unmapped. */
  int mapping;
  /* RFC 0035 amendment 19: the program poisoned bytes of it. */
  int poisoned;
} HugeBlock;

/* What a released huge block counts for in the quarantine: its size. One that
 * was a mapping holds address space alone, and is counted for less. */
static size_t heldFor(const HugeBlock *block) {
  enum { MappingShare = 16, LeastShare = 16384 };
  if (!block->mapping)
    return block->size;
  return block->size / MappingShare > LeastShare ? block->size / MappingShare
                                                 : LeastShare;
}

static WeavecRtLock initLock;
static WeavecRtLock hugeLock;
static HugeBlock *hugeBlocks;
static size_t hugeCount;
static size_t hugeCapacity;
/* The lowest and highest address a huge block has had: a quick rejection. */
static uintptr_t hugeLow = ~(uintptr_t)0;
static uintptr_t hugeHigh;
/* Released huge blocks stay reserved, without access, until a sweep finds
 * no pointer to them: a stale pointer then finds a dead block, and nothing
 * else can be mapped there. */
static size_t hugeDeadCount;
/* Their bytes, which count toward the quarantine's for when a sweep runs
 * (RFC 0036 amendment 10): they hold address space and, on Linux, a
 * mapping each. */
static size_t hugeDeadBytes;
static unsigned long long hugeReleases;

static size_t pageBytes;
/* RFC 0036 section 3.3: the configured quarantine (`Q`), the bytes it
 * holds, what the last sweep left in it (pointers still reach them), and
 * the bytes of live blocks. */
static size_t quarantineBudget = (size_t)64 << 20;
static size_t quarantineBytes;
static size_t retainedBytes;
static size_t liveBytes;
/* WEAVEC_RT_STATS=1: the most the live heap and the quarantine held. */
static size_t peakLive;
static size_t peakQuarantine;
/* The pacing of section 3.3: when the last sweep ended and how long it
 * took, and the released bytes at which the time is looked at next. */
static uint64_t lastSweepEnd;
static uint64_t lastSweepTook;
static size_t nextPacingCheck;

enum { DataChunk = 1 << 20, MetaChunk = 64 * 1024 };

/*===-- Classes -------------------------------------------------------------===*/

/* The class whose slots are the smallest that are strictly larger than
 * `size`; the class count when there is none. */
static unsigned classFor(size_t size) {
  const size_t need = size + 1;
  if (need <= 128)
    return (unsigned)((need - 1) / 16);
  if (need > ((size_t)1 << WeavecRtMaxClassShift))
    return WeavecRtClassCount;
  {
    /* Sizes are m << k with m in 5..8 and k >= 5. */
    const unsigned k = (unsigned)(63 - __builtin_clzll((unsigned long long)(need - 1))) - 2;
    const unsigned m = (unsigned)((need - 1) >> k) + 1;
    return WeavecRtSmallClasses + 4 * (k - 5) + (m - 5);
  }
}

/* The power-of-two class of exactly `bytes` (a power of two, at least 16). */
static unsigned powerClass(size_t bytes) {
  return classFor(bytes - 1);
}

static void buildClasses(unsigned shift) {
  unsigned index;
  unsigned count = 0;
  for (index = 0; index < WeavecRtClassCount; ++index) {
    struct __weavec_rt_class *entry = &__weavec_rt_heap.table[index];
    unsigned m;
    unsigned k;
    if (index < WeavecRtSmallClasses) {
      m = index + 1;
      k = 4;
    } else {
      m = 5 + (index - WeavecRtSmallClasses) % 4;
      k = 5 + (index - WeavecRtSmallClasses) / 4;
    }
    /* Normalize so that m is odd or small: the divisor of the slot index. */
    while (m % 2 == 0 && m > 1) {
      m /= 2;
      ++k;
    }
    entry->size = (uint32_t)m << k;
    entry->shift = k;
    entry->magic = m == 1 ? 0 : (uint32_t)((((uint64_t)1 << 32) + m - 1) / m);
    /* A class larger than a quarter of its region is not created. */
    if ((uint64_t)entry->size > ((uint64_t)1 << (shift - 2)))
      break;
    entry->capacity = (uint32_t)(((uint64_t)1 << shift) / entry->size);
    ++count;
  }
  __weavec_rt_heap.classes = count;
}

static inline uint32_t *slotWords(unsigned region) {
  return (uint32_t *)(__weavec_rt_heap.meta +
                      ((uintptr_t)region << (__weavec_rt_heap.shift - 2)));
}

/* RFC 0040 section 3: each slot's allocation stack, parallel to the slot
 * words (null when the table could not be mapped). RFC 0042 section 9: a
 * released block's release stack and size, two words per slot in a table of
 * their own, so that a released block keeps the program's bytes. */
static uint32_t *allocStacks;
static uint32_t *releaseRecords;
/* RFC 0045 section 3: each slot's pool + 1, parallel to the slot words; 0
 * for a slot no typed allocation holds. RFC 0068 section 1: with PoolWaits, if
 * a slot of the pool goes through the quarantine whenever it is released. */
static uint32_t *slotPools;
#define PoolWaits 0x80000000U
/* RFC 0054 section 1.2: each slot's type, its index + 1 in the table of
 * types (weavec_types.c); 0 for a slot whose object has no record of its
 * type. A slot made live again by an allocation that names no type loses
 * it; a released block keeps it until then. */
static uint32_t *slotTypes;

static inline uint32_t *allocStackOf(unsigned region, uint32_t slot) {
  return (uint32_t *)((uintptr_t)allocStacks +
                      ((uintptr_t)region << (__weavec_rt_heap.shift - 2))) +
         slot;
}

static inline uint32_t *poolOf(unsigned region, uint32_t slot) {
  return (uint32_t *)((uintptr_t)slotPools +
                      ((uintptr_t)region << (__weavec_rt_heap.shift - 2))) +
         slot;
}

static inline uint32_t *typeOf(unsigned region, uint32_t slot) {
  return (uint32_t *)((uintptr_t)slotTypes +
                      ((uintptr_t)region << (__weavec_rt_heap.shift - 2))) +
         slot;
}

static inline uint32_t *releaseRecordOf(unsigned region, uint32_t slot) {
  return (uint32_t *)((uintptr_t)releaseRecords +
                      ((uintptr_t)region << (__weavec_rt_heap.shift - 1))) +
         2 * (uintptr_t)slot;
}

static inline uintptr_t regionStart(unsigned region) {
  return __weavec_rt_heap.base + ((uintptr_t)region << __weavec_rt_heap.shift);
}

/*===-- Marks (RFC 0058 section 2) ----------------------------------------===*/

/* The marks of the arena address `base`. */
static inline unsigned char *marksOf(uintptr_t base) {
  return (unsigned char *)__weavec_rt_heap.marks +
         ((base - __weavec_rt_heap.base) >> 4);
}

/* RFC 0058 section 7: whether a pointer to the block of `size` bytes at the
 * slot start `base` was stored as a reference: a byte of the map set for a
 * granule of the block or the one past its end (a pointer one past the end
 * marks it, and a slot is larger than its block, so that granule is the
 * slot's). The map is read a word at a time, in line: a block of up to 112
 * bytes is one load, and the release's short path makes no call (which
 * would cost it a frame of saved registers). The map has a page more than
 * the arena's granules, so the last word read is in it. The map exists
 * (mapped): the short paths are on only when it does. */
static inline __attribute__((always_inline)) int
referencedMapped(uintptr_t base, size_t size) {
  const unsigned char *at = marksOf(base);
  size_t n = (size >> 4) + 1;
  uint64_t word;
  if (__builtin_expect(n > 8, 0)) {
    uint64_t any = 0;
    /* (Not vectorized: a loop of vector registers costs the short path
     * its shrink-wrapped frame.) */
#pragma clang loop vectorize(disable) interleave(disable) unroll(disable)
    for (; n > 8; n -= 8, at += 8) {
      __builtin_memcpy(&word, at, sizeof word);
      any |= word;
    }
    if (any != 0)
      return 1;
  }
  __builtin_memcpy(&word, at, sizeof word);
  /* (The first n bytes of the word: its low ones, or its high ones.) */
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
  return (word >> ((64 - 8 * n) & 63)) != 0;
#else
  return (word << ((64 - 8 * n) & 63)) != 0;
#endif
}

/* The same, where the map may be missing: then every block is
 * referenced. */
static inline __attribute__((always_inline)) int referenced(uintptr_t base,
                                                            size_t size) {
  return __builtin_expect(__weavec_rt_heap.marks == 0, 0) ||
         referencedMapped(base, size);
}

/* The marks of the slot of `bytes` at `base`, cleared: it is recycled. */
static void clearMarks(uintptr_t base, size_t bytes) {
  if (__weavec_rt_heap.marks != 0)
    memset(marksOf(base), 0, bytes >> 4);
}

/* The block of `old` bytes at `base` shrinks to `size` in its slot: its
 * release tests the marks of the bytes it keeps, so a mark of the bytes it
 * drops (a reference into them) becomes its first granule's (amendment
 * 19). */
static void keepMarks(uintptr_t base, size_t size, size_t old) {
  const size_t last = old >> 4;
  size_t at;
  unsigned char any = 0;
  if (__weavec_rt_heap.marks == 0)
    return;
  for (at = (size >> 4) + 1; at <= last; ++at)
    any |= marksOf(base)[at];
  if (any != 0)
    *marksOf(base) = 1;
}

int weavecRtReferenced(uintptr_t base, size_t size) {
  return __weavec_rt_heap.marks != 0 && referenced(base, size);
}

/*===-- The shadow (RFC 0034, section 2) -----------------------------------===*/

/* Whether a core dump includes [p, p + bytes). The shadow and the arena's
 * reservations are terabytes a dump would otherwise walk page by page (and,
 * piped to a crash handler, write out as zeros): a trapping program would
 * not end. What the arena has committed is dumped. */
static void dumpable(void *p, size_t bytes, int dump) {
#if defined(MADV_DONTDUMP)
  (void)madvise(p, bytes, dump ? MADV_DODUMP : MADV_DONTDUMP);
#else
  (void)p;
  (void)bytes;
  (void)dump;
#endif
}

/* RFC 0035, section 2.2: the window the shadow covers. On Linux the user
 * address space, whose width the stack's address gives (it lies near the
 * top); on Darwin 2^42 bytes, because the kernel's cost of a reservation
 * grows with its size (about 1.7 ms per TiB to map and unmap, per process),
 * and user mappings, the arena's included, lie below 2^41. */
static unsigned windowBits(void) {
#if defined(__APPLE__)
  return 42;
#else
  const uintptr_t stack = (uintptr_t)__builtin_frame_address(0);
  unsigned bits = 64 - (unsigned)__builtin_clzll((unsigned long long)stack);
  if (bits < 39)
    bits = 39;
  return bits;
#endif
}

/* Reserves the shadow of the window, without backing: pages no one wrote
 * read 0, addressable. */
static void reserveShadow(void) {
  const unsigned bits = windowBits();
  const uintptr_t bytes = (uintptr_t)1 << (bits - 4);
  /* (Room for the widest load past the last byte.) */
  void *map = mmap(NULL, bytes + 64, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (map == MAP_FAILED) {
    static const char Message[] =
        "weavec: warning: the shadow memory could not be reserved; memory "
        "accesses are not checked\n";
    const long written = (long)write(2, Message, sizeof Message - 1);
    (void)written;
    return;
  }
  dumpable(map, bytes + 64, 0);
  weavecRtInternal((uintptr_t)map, (uintptr_t)map + bytes + 64);
  __weavec_rt_shadow.bits = bits;
  __atomic_store_n(&__weavec_rt_shadow.base, (uintptr_t)map, __ATOMIC_RELEASE);
  /* An access near null fails its guard even when the optimizer moved
   * the access itself to the other arm of the pointer's select. */
  memset(map, WeavecRtShadowNull, WeavecRtNullPage >> 4);
  /* Published last: until then every guard passes. */
  __atomic_store_n(&__weavec_rt_shadow.mask, bytes - 1, __ATOMIC_RELEASE);
}

/* Writes `n` shadow bytes of `value`: a small object's few bytes with
 * stores (each release and allocation writes them), larger runs with
 * memset. */
static inline void fill(unsigned char *at, unsigned char value, size_t n) {
  if (n > 16) {
    memset(at, value, n);
    return;
  }
  if (n >= 8) {
    const uint64_t pattern = 0x0101010101010101ULL * value;
    memcpy(at, &pattern, sizeof pattern);
    memcpy(at + n - 8, &pattern, sizeof pattern);
  } else if (n >= 4) {
    const uint32_t pattern = 0x01010101U * value;
    memcpy(at, &pattern, sizeof pattern);
    memcpy(at + n - 4, &pattern, sizeof pattern);
  } else if (n != 0) {
    at[0] = value;
    at[n - 1] = value;
    at[n / 2] = value;
  }
}

void weavecRtShadowSet(uintptr_t base, size_t size, unsigned char value) {
  if (!weavecRtShadowReady() || size == 0 || !weavecRtInWindow(base))
    return;
  fill(weavecRtShadowOf(base), value, (size + 15) >> 4);
}

void weavecRtShadowObject(uintptr_t base, size_t size, unsigned char tail,
                          unsigned char color) {
  const size_t whole = size >> 4;
  const unsigned rest = (unsigned)(size & 15);
  if (!weavecRtShadowReady() || !weavecRtInWindow(base))
    return;
  /* A huge block's shadow is mapped afresh rather than written, so that
   * the pages of a block nothing touches cost nothing: it is uncolored
   * (RFC 0037 section 7.2). */
  if (whole >= 4 * pageBytes) {
    color = 0;
    weavecRtShadowClear(base, base + (whole << 4));
  } else if (whole != 0) {
    fill(weavecRtShadowOf(base), color, whole);
  }
  /* A partial last granule says how many of its bytes are the object's; an
   * empty object's granule is all tail. */
  if (rest != 0)
    *weavecRtShadowOf(base + (whole << 4)) =
        weavecRtShadowPartialOf(color, rest);
  else if (size == 0)
    *weavecRtShadowOf(base) = tail;
}

void weavecRtShadowClear(uintptr_t low, uintptr_t high) {
  unsigned char *start;
  size_t bytes;
  uintptr_t first;
  uintptr_t last;
  if (!weavecRtShadowReady() || high <= low || !weavecRtInWindow(low) ||
      !weavecRtInWindow(high - 1))
    return;
  start = weavecRtShadowOf(low);
  bytes = (size_t)(((high + 15) >> 4) - (low >> 4));
  first = ((uintptr_t)start + pageBytes - 1) & ~(uintptr_t)(pageBytes - 1);
  last = ((uintptr_t)start + bytes) & ~(uintptr_t)(pageBytes - 1);
  /* Whole pages are mapped afresh, so that a thread's 64 MiB stack costs
   * pages, not bytes. */
  if (bytes < 4 * pageBytes || last <= first ||
      mmap((void *)first, last - first, PROT_READ | PROT_WRITE,
           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1,
           0) == MAP_FAILED) {
    memset(start, WeavecRtShadowAddressable, bytes);
    return;
  }
  dumpable((void *)first, last - first, 0);
  memset(start, WeavecRtShadowAddressable, first - (uintptr_t)start);
  memset((void *)last, WeavecRtShadowAddressable,
         (uintptr_t)start + bytes - last);
}

/* The most of a slot's tail, and of slots not handed out yet, that is
 * poisoned: a large slot's shadow is not all written, and an access that
 * far past an object's end is beyond any redzone ASan keeps. */
enum { TailLimit = 64 * 1024 };

/* Zeroes a recycled block. The whole pages of a large one are mapped afresh
 * rather than written, so that the pages a release gave back stay given
 * back until the program touches them. */
static void zeroFill(uintptr_t base, size_t size) {
  const uintptr_t first = (base + pageBytes - 1) & ~(uintptr_t)(pageBytes - 1);
  const uintptr_t last = (base + size) & ~(uintptr_t)(pageBytes - 1);
  if (size < 16 * pageBytes || last <= first ||
      mmap((void *)first, last - first, PROT_READ | PROT_WRITE,
           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED) {
    memset((void *)base, 0, size);
    return;
  }
  memset((void *)base, 0, first - base);
  memset((void *)last, 0, base + size - last);
}

/* A live object of `size` bytes at the start of `slot` bytes: the object
 * addressable, the rest of the slot (up to TailLimit bytes of it) not. */
static void shadowLive(uintptr_t base, size_t size, size_t slot) {
  const size_t used = (size + 15) & ~(size_t)15;
  weavecRtShadowObject(base, size, WeavecRtShadowHeapTail,
                       weavecRtColorOfHeap(base));
  if (slot > used)
    weavecRtShadowSet(base + used,
                      slot - used < TailLimit ? slot - used : TailLimit,
                      WeavecRtShadowHeapTail);
}

/* A released slot of `slot` bytes. */
static void shadowDead(uintptr_t base, size_t slot) {
  weavecRtShadowSet(base, slot, WeavecRtShadowHeapFreed);
}

static inline uint32_t loadWord(const uint32_t *word) {
  return __atomic_load_n(word, __ATOMIC_RELAXED);
}

static inline void storeWord(uint32_t *word, uint32_t value) {
  __atomic_store_n(word, value, __ATOMIC_RELAXED);
}

/*===-- Initialization ------------------------------------------------------===*/

static void forkPrepare(void);
static void forkParent(void);
static void forkChild(void);
static void dropCache(void *value);
#if defined(__APPLE__)
static void registerZone(void);
static void promoteZone(void);
#else
extern int pthread_atfork(void (*)(void), void (*)(void), void (*)(void))
    __attribute__((weak));
#endif

void weavecRtExcluded(void *p, size_t bytes) {
  dumpable(p, bytes, 0);
  weavecRtInternal((uintptr_t)p, (uintptr_t)p + bytes);
}

/* Reserves the arena with regions of 2^shift bytes; 0 when the address
 * space is not available. */
static int reserve(unsigned shift) {
  uintptr_t data;
  uintptr_t meta;
  uintptr_t total;
  uintptr_t align;
  uintptr_t start;
  void *map;
  unsigned region;
  buildClasses(shift);
  data = (uintptr_t)WeavecRtRegionCount << shift;
  meta = (uintptr_t)WeavecRtRegionCount << (shift - 2);
  align = (uintptr_t)1 << shift;
  /* One alignment more than the regions need: a granule before the first
   * region is the arena's too (its guard). */
  total = data + meta + 2 * align;
  map = mmap(NULL, total, PROT_NONE,
             MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (map == MAP_FAILED)
    return 0;
  dumpable(map, total, 0);
  /* The sweep scans the arena's live slots, not the reservation. */
  weavecRtInternal((uintptr_t)map, (uintptr_t)map + total);
  /* (`base` is the address of the first slot, and no pointer to it.) */
  weavecRtInternal((uintptr_t)&__weavec_rt_heap,
                   (uintptr_t)&__weavec_rt_heap + sizeof __weavec_rt_heap);
  /* Regions start at multiples of their size, so that the slots of a
   * power-of-two class are aligned to it. */
  start = ((uintptr_t)map + WeavecRtShadowGranule + align - 1) & ~(align - 1);
  /* A guard reads a slot word without asking how far its region has got:
   * the words are readable from the start, and zero (never allocated)
   * until written. */
  if (mprotect((void *)(start + data), meta, PROT_READ) != 0) {
    (void)munmap(map, total);
    return 0;
  }
  /* Each class starts with the region of its index; the rest are spares,
   * whose one slot until a class takes one is never allocated. */
  for (region = 0; region < WeavecRtRegionCount; ++region) {
    regionNext[region] = NoRegion;
    regionClass[region] =
        region < __weavec_rt_heap.classes ? (uint8_t)region : NoRegion;
    if (region >= __weavec_rt_heap.classes) {
      __weavec_rt_heap.table[region].size = (uint32_t)1 << (shift - 1);
      __weavec_rt_heap.table[region].shift = shift;
      __weavec_rt_heap.table[region].magic = 0;
      __weavec_rt_heap.table[region].capacity = 0;
    }
  }
  for (region = 0; region < __weavec_rt_heap.classes; ++region)
    classActive[region] = (uint8_t)region;
  __weavec_rt_heap.regions = __weavec_rt_heap.classes;
  __weavec_rt_heap.shift = shift;
  {
    void *stacks = mmap(NULL, meta, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (stacks != MAP_FAILED) {
      weavecRtExcluded(stacks, meta);
      allocStacks = (uint32_t *)stacks;
    }
    stacks = mmap(NULL, 2 * meta, PROT_READ | PROT_WRITE,
                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (stacks != MAP_FAILED) {
      weavecRtExcluded(stacks, 2 * meta);
      releaseRecords = (uint32_t *)stacks;
    }
    stacks = mmap(NULL, meta, PROT_READ | PROT_WRITE,
                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (stacks != MAP_FAILED) {
      weavecRtExcluded(stacks, meta);
      slotPools = (uint32_t *)stacks;
    }
    stacks = mmap(NULL, meta, PROT_READ | PROT_WRITE,
                  MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (stacks != MAP_FAILED) {
      weavecRtExcluded(stacks, meta);
      slotTypes = (uint32_t *)stacks;
    }
  }
  /* RFC 0058 section 2: the map of marks, a byte for each granule of the
   * arena and one page more (the release reads a word at a time), zero
   * until a store marks it; not the sweep's to scan. */
  {
    const size_t markBytes = (data >> 4) + pageBytes;
    void *marks = mmap(NULL, markBytes, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (marks != MAP_FAILED) {
      dumpable(marks, markBytes, 0);
      weavecRtExcluded(marks, markBytes);
      __weavec_rt_heap.marks = (uintptr_t)marks;
    }
  }
  __weavec_rt_heap.meta = start + data;
  __atomic_store_n(&__weavec_rt_heap.base, start, __ATOMIC_RELEASE);
  /* Published last: until then every pointer is outside the arena. */
  __atomic_store_n(&__weavec_rt_heap.bytes, data, __ATOMIC_RELEASE);
  return 1;
}

int weavecRtUnrecorded;

int weavecRtInitialize(void) {
  static int tried; /* once: a failed reservation is not tried again */
  int ok;
  if (__atomic_load_n(&__weavec_rt_heap.bytes, __ATOMIC_ACQUIRE) != 0)
    return 1;
  weavecRtLock(&initLock);
  ok = __weavec_rt_heap.bytes != 0;
  if (!ok && !tried) {
    const long page = sysconf(_SC_PAGESIZE);
    tried = 1;
    pageBytes = page > 0 ? (size_t)page : 4096;
    reserveShadow();
    /* Regions of 2 GiB (1 GiB when that much cannot be reserved): a full
     * region's class takes a spare, and the reservation costs start-up time
     * with its size. */
    ok = reserve(31) || reserve(30);
    if (ok) {
      unsigned index;
      cachedClasses = 0;
      for (index = 0; index < __weavec_rt_heap.classes &&
                      index < CachedClasses &&
                      __weavec_rt_heap.table[index].size <= CacheBytes;
           ++index)
        cachedClasses = index + 1;
      if (pthread_key_create(&cacheKey, dropCache) == 0)
        __atomic_store_n(&cacheKeyReady, 1, __ATOMIC_RELEASE);
    }
    if (ok && weavecRtShadowReady() &&
        !weavecRtInWindow(__weavec_rt_heap.base + __weavec_rt_heap.bytes - 1)) {
      static const char Message[] =
          "weavec: warning: the heap lies outside the shadow's window; heap "
          "accesses are not checked\n";
      const long written = (long)write(2, Message, sizeof Message - 1);
      (void)written;
    }
    if (ok) {
#if defined(__APPLE__)
      registerZone();
      promoteZone();
#else
      if (pthread_atfork != NULL)
        (void)pthread_atfork(forkPrepare, forkParent, forkChild);
#endif
    }
  }
  if (!ok || !weavecRtShadowReady())
    __atomic_store_n(&weavecRtUnrecorded, 1, __ATOMIC_RELAXED);
  weavecRtUnlock(&initLock);
  return ok;
}

/* Before the program's own code: a function reads the shadow descriptor
 * once on entry, so `main` would otherwise keep the empty one, and pass
 * every guard, when its first allocation reserves the shadow. The library
 * is every guarded image's dependency, so this runs before their
 * constructors; on Darwin it also promotes the zone, so that the C
 * library's allocations in the program's first statements are in it. */
__attribute__((constructor(101))) static void initializeEarly(void) {
  (void)weavecRtInitialize();
}

/*===-- Slots ---------------------------------------------------------------===*/

/* Makes [committed, end) of a range accessible, in chunks; `limit` is the
 * range's size. */
static int commit(uintptr_t start, uintptr_t *committed, uintptr_t end,
                  uintptr_t chunk, uintptr_t limit) {
  uintptr_t target;
  if (end <= *committed)
    return 1;
  if (chunk < pageBytes)
    chunk = pageBytes;
  target = (end + chunk - 1) / chunk * chunk;
  if (target > limit)
    target = limit;
  if (mprotect((void *)(start + *committed), target - *committed,
               PROT_READ | PROT_WRITE) != 0)
    return 0;
  dumpable((void *)(start + *committed), target - *committed, 1);
  *committed = target;
  return 1;
}

/* The slot of an arena address: its region, index and base. */
typedef struct {
  unsigned region;
  uint32_t slot;
  uintptr_t base;
} SlotRef;

static inline int inArena(uintptr_t address) {
  return address - __weavec_rt_heap.base < __weavec_rt_heap.bytes;
}

static inline SlotRef slotOf(uintptr_t address) {
  const uintptr_t offset = address - __weavec_rt_heap.base;
  const unsigned region = (unsigned)(offset >> __weavec_rt_heap.shift);
  const struct __weavec_rt_class *entry = &__weavec_rt_heap.table[region];
  const uint64_t in = offset & (((uintptr_t)1 << __weavec_rt_heap.shift) - 1);
  const uint64_t units = in >> entry->shift;
  SlotRef ref;
  ref.region = region;
  ref.slot =
      entry->magic == 0 ? (uint32_t)units : (uint32_t)((units * entry->magic) >> 32);
  ref.base = regionStart(region) + (uintptr_t)ref.slot * entry->size;
  return ref;
}

/* RFC 0037 section 7.2: a slot's color, from its index and its region's:
 * neighbors in a region differ, and so do any two slots fewer than 111
 * apart. */
unsigned char weavecRtColorOfHeap(uintptr_t address) {
  SlotRef ref;
  if (!inArena(address))
    return 0;
  ref = slotOf(address);
  return weavecRtColor((uint64_t)ref.slot + (uint64_t)ref.region * 41);
}

/* The word of a slot; "never allocated" for one the region has not
 * reached. */
static inline uint32_t wordOf(SlotRef ref) {
  return loadWord(&slotWords(ref.region)[ref.slot]);
}

/* Takes a slot of `region` off its free list, or a fresh one; false when
 * the region is exhausted or memory is. The class's lock is held.
 * `recycled` says the slot was used before, so its bytes are not known to
 * be zero. */
static int popSlot(unsigned region, uint32_t *taken, int *recycled) {
  const struct __weavec_rt_class *entry = &__weavec_rt_heap.table[region];
  RegionState *state = &regionState[region];
  uint32_t *words = slotWords(region);
  uint32_t slot;
  *recycled = 0;
  if (state->freeHead != 0) {
    slot = state->freeHead - 1;
    state->freeHead = weavecRtWordValue(loadWord(&words[slot]));
    *recycled = 1;
  } else {
    const uintptr_t limit = (uintptr_t)1 << __weavec_rt_heap.shift;
    const uintptr_t before = state->committed;
    slot = state->bump;
    if (slot >= entry->capacity ||
        !commit(regionStart(region), &state->committed,
                ((uintptr_t)slot + 1) * entry->size, DataChunk, limit) ||
        !commit((uintptr_t)words, &state->metaCommitted,
                ((uintptr_t)slot + 1) * sizeof(uint32_t), MetaChunk,
                limit >> 2))
      return 0;
    /* RFC 0035 section 5.1: slots the region has not handed out yet are
     * no object's, so an index that jumps past an object's slot into them
     * fails; each is written again when it is allocated. */
    if (state->committed > before)
      weavecRtShadowSet(regionStart(region) + before,
                        entry->size <= TailLimit
                            ? (size_t)(state->committed - before)
                            : TailLimit,
                        WeavecRtShadowHeapTail);
    /* The granule before the region (the previous region's last, or the
     * arena's guard) too: a read just before the first slot fails as an
     * overflow instead of reaching memory nothing has committed. A slot
     * allocated there later keeps its last byte poisoned (its slack). */
    if (before == 0)
      weavecRtShadowSet(regionStart(region) - WeavecRtShadowGranule,
                        WeavecRtShadowGranule, WeavecRtShadowHeapTail);
    __atomic_store_n(&state->bump, slot + 1, __ATOMIC_RELAXED);
  }
  *taken = slot;
  return 1;
}

/* Pops up to `want` slots of `region` into `slots` (slotEntry); how
 * many. */
static unsigned popRegion(unsigned region, uint64_t *slots, unsigned want) {
  RegionState *state = &regionState[region];
  unsigned got = 0;
  take(&state->lock);
  while (got < want) {
    uint32_t slot;
    int recycled;
    if (!popSlot(region, &slot, &recycled))
      break;
    slots[got++] = slotEntry(region, slot, recycled);
  }
  give(&state->lock);
  return got;
}

/* Gives class `c` a spare region and makes it the one its allocations try
 * first; false when none is left (RFC 0037 section 2.3). */
static int takeSpare(unsigned c) {
  unsigned region;
  unsigned last = c;
  take(&spareLock);
  region = __weavec_rt_heap.regions;
  if (region >= WeavecRtRegionCount) {
    give(&spareLock);
    return 0;
  }
  __weavec_rt_heap.table[region] = __weavec_rt_heap.table[c];
  regionClass[region] = (uint8_t)c;
  while (regionNext[last] != NoRegion)
    last = regionNext[last];
  __atomic_store_n(&__weavec_rt_heap.regions, region + 1, __ATOMIC_RELEASE);
  __atomic_store_n(&regionNext[last], (uint8_t)region, __ATOMIC_RELEASE);
  __atomic_store_n(&classActive[c], (uint8_t)region, __ATOMIC_RELEASE);
  give(&spareLock);
  return 1;
}

/* Pops up to `want` (at least one) slots of class `c`: from the region its
 * allocations try first, then from another of its regions; when every one
 * is full, after a sweep if a quarter of a region was released into the
 * class since the last one, else from a spare (RFC 0037 section 2.3). How
 * many; 0 when memory is exhausted. */
static unsigned popClass(unsigned c, uint64_t *slots, unsigned want) {
  const struct __weavec_rt_class *entry = &__weavec_rt_heap.table[c];
  int swept = 0;
  for (;;) {
    unsigned region = __atomic_load_n(&classActive[c], __ATOMIC_ACQUIRE);
    unsigned got = popRegion(region, slots, want);
    if (got != 0)
      return got;
    for (region = c; region != NoRegion;
         region = __atomic_load_n(&regionNext[region], __ATOMIC_ACQUIRE)) {
      got = popRegion(region, slots, want);
      if (got != 0) {
        __atomic_store_n(&classActive[c], (uint8_t)region, __ATOMIC_RELEASE);
        return got;
      }
    }
    if (!swept && __atomic_load_n(&classGained[c], __ATOMIC_RELAXED) >=
                      (size_t)entry->capacity * entry->size / 4) {
      swept = 1;
      weavecRtSweep();
      continue;
    }
    if (takeSpare(c))
      continue;
    /* No spare is left: the last chance is what a sweep recycles. */
    if (swept)
      return 0;
    swept = 1;
    weavecRtSweep();
  }
}

/* Adds `bytes` (negative: takes them) to the live heap's count. */
static void addLive(intptr_t bytes) {
  const size_t live =
      __atomic_add_fetch(&liveBytes, (size_t)bytes, __ATOMIC_RELAXED);
  if ((intptr_t)live > (intptr_t)peakLive)
    peakLive = live;
}

/* The live heap's bytes; a thread's folded release may briefly arrive
 * before another's allocation. */
static size_t liveNow(void) {
  const intptr_t live = (intptr_t)__atomic_load_n(&liveBytes, __ATOMIC_RELAXED);
  return live > 0 ? (size_t)live : 0;
}

/* Makes the slot `taken` (slotEntry) live with an object of `size`
 * bytes. */
static inline uint32_t liveWord(size_t size, unsigned form) {
  return ((uint32_t)size << WeavecRtLiveShift) | (form << WeavecRtWordShift) |
         WeavecRtLive;
}

static void *makeLive(uint64_t taken, size_t size, size_t slotBytes,
                      unsigned form, uint32_t stack) {
  const unsigned region = entryRegion(taken);
  /* (RFC 0050 section 3.1: a pooled slot whose shadow already says live for
   * this size keeps it.) */
  const int shadowed = entryShadow(taken) == size + 1;
  const uint32_t slot = entrySlot(taken);
  const uintptr_t base = regionStart(region) + (uintptr_t)slot * slotBytes;
  storeWord(&slotWords(region)[slot], liveWord(size, form));
  if (allocStacks != NULL)
    *allocStackOf(region, slot) = stack;
  /* (A typed allocation names its type after this.) */
  if (slotTypes != NULL)
    *typeOf(region, slot) = 0;
  /* RFC 0042 section 8: the slot's bytes after the object stay zero too,
   * so that a string in the object ends there at the latest. */
  if ((taken & 1) != 0)
    zeroFill(base, size < slotBytes ? size + 1 : size);
  if (!shadowed)
    shadowLive(base, size, slotBytes);
  return (void *)base;
}

/* A slot of class `c` for an object of `size` bytes, live, without a
 * thread cache; null when memory is exhausted. */
static void *takeSlot(unsigned c, size_t size, unsigned form,
                      uint32_t stack) {
  const size_t slotBytes = __weavec_rt_heap.table[c].size;
  uint64_t taken;
  if (popClass(c, &taken, 1) == 0)
    return NULL;
  addLive((intptr_t)slotBytes);
  return makeLive(taken, size, slotBytes, form, stack);
}

/*===-- Thread caches (RFC 0037 section 2.1) --------------------------------===*/

static unsigned cacheLimit(unsigned c) {
  const size_t fit = CacheBytes / __weavec_rt_heap.table[c].size;
  return fit == 0 ? 1 : fit < CacheSlots ? (unsigned)fit : CacheSlots;
}


/* The calling thread's cache, made on its first use; null when it has none
 * (it is exiting, or the cache cannot be mapped). */
static ThreadCache *makeCache(void);
/* RFC 0055 section 4: a cache's entries, and their return. */
static void takeEntries(ThreadCache *cache);
static void giveEntries(ThreadCache *cache);

static inline ThreadCache *threadCache(void) {
  ThreadCache *cache;
  /* Set once, before any thread but the initializing one can allocate. */
  if (__builtin_expect(!__atomic_load_n(&cacheKeyReady, __ATOMIC_RELAXED), 0))
    return NULL;
  cache = (ThreadCache *)cacheValue();
  if (__builtin_expect(cache != NULL && cache != CacheGone, 1))
    return cache;
  return cache == CacheGone ? NULL : makeCache();
}

static struct weavecRtKept keptCaches;

/* Gives back a cache whose slots were flushed, zeroed for the next thread. */
static void dropMaps(ThreadCache *cache) {
  giveEntries(cache);
  memset(cache, 0, sizeof *cache);
  weavecRtUnmapKept(&keptCaches, cache, sizeof *cache);
}

/* A new cache for the calling thread. */
static __attribute__((noinline)) ThreadCache *makeCache(void) {
  ThreadCache *cache;
  unsigned c;
  cache = (ThreadCache *)weavecRtMapKept(&keptCaches, sizeof(ThreadCache));
  if (cache == NULL)
    return NULL;
  for (c = 0; c < cachedClasses; ++c)
    cache->alloc[c].limit = cache->release[c].limit = cacheLimit(c);
  takeEntries(cache);
  if (setCacheValue(cache) != 0) {
    (void)setCacheValue(NULL);
    dropMaps(cache);
    return NULL;
  }
  take(&cacheListLock);
  cache->next = caches;
  caches = cache;
  give(&cacheListLock);
  /* RFC 0051 section 3.3: where a full stack is reported from. */
  weavecRtAltStack();
  return cache;
}

/* Folds a thread's change of the live heap into the shared count. */
static void foldLive(ThreadCache *cache) {
  if (cache->liveDelta != 0)
    addLive(cache->liveDelta);
  cache->liveDelta = 0;
}

/* Moves class `c`'s released slots from the cache to their regions'
 * quarantines, holding a region's lock across a run of its slots. With
 * `check`, a slot that is not one (a cache a fork copied mid-push) is
 * left. */
static void flushReleases(ThreadCache *cache, unsigned c, int check) {
  SlotCache *released = &cache->release[c];
  const size_t slotBytes = __weavec_rt_heap.table[c].size;
  const uint32_t claimed =
      ((uint32_t)CachedDead << WeavecRtWordShift) | WeavecRtDead;
  RegionState *held = NULL;
  size_t bytes = 0;
  unsigned i;
  for (i = 0; i < released->count; ++i) {
    const unsigned region = entryRegion(released->slots[i]);
    const uint32_t slot = entrySlot(released->slots[i]);
    RegionState *state = &regionState[region];
    uint32_t *words = slotWords(region);
    if (check && (region >= __weavec_rt_heap.regions ||
                  regionClass[region] != c || slot >= state->bump ||
                  loadWord(&words[slot]) != claimed))
      continue;
    if (state != held) {
      if (held != NULL)
        give(&held->lock);
      take(&state->lock);
      held = state;
    }
    storeWord(&words[slot], WeavecRtDead);
    if (state->deadTail != 0)
      storeWord(&words[state->deadTail - 1],
                ((slot + 1) << WeavecRtWordShift) | WeavecRtDead);
    else
      state->deadHead = slot + 1;
    state->deadTail = slot + 1;
    bytes += slotBytes;
  }
  if (held != NULL)
    give(&held->lock);
  released->count = 0;
  if (bytes != 0) {
    const size_t total =
        __atomic_add_fetch(&quarantineBytes, bytes, __ATOMIC_RELAXED);
    (void)__atomic_add_fetch(&classGained[c], bytes, __ATOMIC_RELAXED);
    if (total > peakQuarantine)
      peakQuarantine = total;
  }
}

/* Gives class `c`'s cached free slots back to their regions' free lists. */
static void returnSlots(ThreadCache *cache, unsigned c, int check) {
  SlotCache *available = &cache->alloc[c];
  unsigned i;
  for (i = 0; i < available->count; ++i) {
    const unsigned region = entryRegion(available->slots[i]);
    const uint32_t slot = entrySlot(available->slots[i]);
    RegionState *state = &regionState[region];
    uint32_t *words = slotWords(region);
    if (check && (region >= __weavec_rt_heap.regions ||
                  regionClass[region] != c || slot >= state->bump ||
                  (loadWord(&words[slot]) & WeavecRtWordState) == WeavecRtLive ||
                  (loadWord(&words[slot]) & WeavecRtWordState) == WeavecRtDead))
      continue;
    take(&state->lock);
    storeWord(&words[slot],
              (state->freeHead << WeavecRtWordShift) | WeavecRtFree);
    state->freeHead = slot + 1;
    give(&state->lock);
  }
  available->count = 0;
}

static void flushPools(ThreadCache *cache, int check);

/* Empties a cache into the shared lists and counts; its pools' slots too
 * unless `pools` is 0 (a sweep's flush: they are not the sweep's to
 * recycle). */
static void drainCaches(ThreadCache *cache, int check, int pools) {
  unsigned c;
  for (c = 0; c < cachedClasses; ++c) {
    flushReleases(cache, c, check);
    returnSlots(cache, c, check);
  }
  if (pools)
    flushPools(cache, check);
  foldLive(cache);
}
static void drainCache(ThreadCache *cache, int check) {
  drainCaches(cache, check, 1);
}

/* A thread's exit: its cache goes, and the thread uses none from then on
 * (a destructor that runs after this one may still allocate). */
static void dropCache(void *value) {
  ThreadCache *cache = (ThreadCache *)value;
  (void)setCacheValue(CacheGone);
  weavecRtAltStackDrop();
  if (cache == NULL || cache == CacheGone)
    return;
  drainCache(cache, 0);
  take(&cacheListLock);
  {
    ThreadCache **at = &caches;
    while (*at != NULL && *at != cache)
      at = &(*at)->next;
    if (*at != NULL)
      *at = cache->next;
  }
  give(&cacheListLock);
  dropMaps(cache);
}

void weavecRtFlushThread(void) {
  ThreadCache *cache;
  if (!__atomic_load_n(&cacheKeyReady, __ATOMIC_ACQUIRE))
    return;
  cache = (ThreadCache *)cacheValue();
  if (cache != NULL && cache != CacheGone)
    drainCaches(cache, 0, 0);
}

static int overBudget(void);

/* An allocation of class `c` from the cache, refilled when empty. */
static void *cachedAlloc(ThreadCache *cache, unsigned c, size_t size,
                         unsigned form, uint32_t stack) {
  SlotCache *available = &cache->alloc[c];
  const size_t slotBytes = __weavec_rt_heap.table[c].size;
  if (available->count == 0) {
    unsigned i;
    available->count = popClass(c, available->slots, available->limit);
    if (available->count == 0)
      return NULL;
    /* Taken from the end: the lowest address last in, so that slots are
     * handed out in address order (RFC 0036 amendment 4). */
    for (i = 0; i < available->count / 2; ++i) {
      const uint64_t swap = available->slots[i];
      available->slots[i] = available->slots[available->count - 1 - i];
      available->slots[available->count - 1 - i] = swap;
    }
  }
  cache->liveDelta += (intptr_t)slotBytes;
  if (cache->liveDelta >= FoldBytes)
    foldLive(cache);
  return makeLive(available->slots[--available->count], size, slotBytes,
                  form, stack);
}

/*===-- The quarantine (section 2.4) ----------------------------------------===*/

/* Read in a constructor, never by `free`: the C library frees with its
 * environment lock held (`unsetenv`), and `getenv` takes it again. */
__attribute__((constructor)) static void readQuarantineBudget(void) {
  const char *text = getenv("WEAVEC_RT_QUARANTINE");
  if (text != NULL && *text >= '0' && *text <= '9')
    quarantineBudget = (size_t)strtoull(text, NULL, 10);
}

static uint64_t nanoseconds(void) {
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  return (uint64_t)now.tv_sec * 1000000000ULL + (uint64_t)now.tv_nsec;
}

/* RFC 0036 section 3.3: whether the quarantine should be swept. `gained`,
 * the bytes released since the last sweep, is past the hard budget
 * max(2 Q, live / 2); or past the soft budget max(Q, live / 4) with the
 * last sweep at least eight of its durations ago, so that sweeps take at
 * most about a ninth of the run time. The clock is read once per sixteenth
 * of the soft budget released. */
static int overBudget(void) {
  const size_t held = __atomic_load_n(&quarantineBytes, __ATOMIC_RELAXED) +
                      __atomic_load_n(&hugeDeadBytes, __ATOMIC_RELAXED);
  const size_t kept = __atomic_load_n(&retainedBytes, __ATOMIC_RELAXED);
  const size_t live = liveNow();
  const size_t gained = held > kept ? held - kept : 0;
  const size_t soft = quarantineBudget > live / 4 ? quarantineBudget : live / 4;
  const size_t hard =
      2 * quarantineBudget > live / 2 ? 2 * quarantineBudget : live / 2;
  if (gained < soft ||
      gained < __atomic_load_n(&nextPacingCheck, __ATOMIC_RELAXED))
    return 0;
  if (gained >= hard ||
      nanoseconds() - __atomic_load_n(&lastSweepEnd, __ATOMIC_RELAXED) >=
          8 * __atomic_load_n(&lastSweepTook, __ATOMIC_RELAXED))
    return 1;
  __atomic_store_n(&nextPacingCheck, gained + soft / 16, __ATOMIC_RELAXED);
  return 0;
}

void weavecRtPeaks(size_t *live, size_t *quarantine) {
  *live = peakLive;
  *quarantine = peakQuarantine;
}

/* After a sweep that could not mark (a thread that never answered, no
 * memory for the marks), the next waits for a hard budget of releases past
 * those it left (RFC 0038, amendments 13 and 26). */
void weavecRtSwept(uint64_t ended, uint64_t took, int marked) {
  const size_t held = __atomic_load_n(&quarantineBytes, __ATOMIC_RELAXED) +
                      __atomic_load_n(&hugeDeadBytes, __ATOMIC_RELAXED);
  const size_t kept = __atomic_load_n(&retainedBytes, __ATOMIC_RELAXED);
  const size_t half = liveNow() / 2;
  const size_t hard = 2 * quarantineBudget > half ? 2 * quarantineBudget : half;
  __atomic_store_n(&lastSweepEnd, ended, __ATOMIC_RELAXED);
  __atomic_store_n(&lastSweepTook, took, __ATOMIC_RELAXED);
  __atomic_store_n(&nextPacingCheck,
                   marked ? 0 : (held > kept ? held - kept : 0) + hard,
                   __ATOMIC_RELAXED);
}

/* Gives the whole pages inside a dead slot back to the system, at once: a
 * released slot waits for a sweep while fresh slots are taken, so its pages
 * must not stay resident meanwhile (Darwin's MADV_FREE leaves them resident
 * until the system needs memory; a fresh mapping drops them). Its shadow
 * stays: it says the slot is released (a page given back reads 0). */
static void decommit(uintptr_t base, size_t bytes) {
  const uintptr_t first = (base + pageBytes - 1) & ~(uintptr_t)(pageBytes - 1);
  const uintptr_t last = (base + bytes) & ~(uintptr_t)(pageBytes - 1);
  if (last <= first)
    return;
#if defined(__APPLE__)
  if (mmap((void *)first, last - first, PROT_READ | PROT_WRITE,
           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED)
    (void)madvise((void *)first, last - first, MADV_FREE);
#else
  (void)madvise((void *)first, last - first, MADV_DONTNEED);
#endif
}

/* Takes the live slot `ref`, whose word was `word`, for its release: its
 * word says released, with the value `CachedDead` (a sweep leaves it be
 * until it is queued), so a second release of it, even one racing this
 * one, is a double free. */
static inline __attribute__((always_inline)) int
claim(SlotRef ref, uint32_t word, uint32_t stack) {
  uint32_t *at = &slotWords(ref.region)[ref.slot];
  if (!__atomic_compare_exchange_n(
          at, &word, ((uint32_t)CachedDead << WeavecRtWordShift) | WeavecRtDead,
          0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
    return 0;
  /* RFC 0040 section 3: with the block's size, which its word no longer
   * holds; not in the block (RFC 0042 section 9). */
  if (releaseRecords != NULL) {
    uint32_t *record = releaseRecordOf(ref.region, ref.slot);
    record[0] = stack;
    record[1] = weavecRtLiveSize(word);
  }
  return 1;
}

/* Queues the claimed slot `ref` in its region's quarantine; sweeps when
 * the quarantine is over budget. `live`: the slot still counts as live. */
static void queueDead(SlotRef ref, int live, int sweeps);
static void retire(SlotRef ref) { queueDead(ref, 1, 1); }
/* (`sweeps`: a sweep may start when the quarantine is over budget.) */
static void queueDead(SlotRef ref, int live, int sweeps) {
  const struct __weavec_rt_class *entry = &__weavec_rt_heap.table[ref.region];
  RegionState *state = &regionState[ref.region];
  uint32_t *words = slotWords(ref.region);
  /* Before the slot is queued: a sweep may recycle it once it is. */
  shadowDead(ref.base, entry->size);
  if (entry->size >= WeavecRtDecommitBytes)
    decommit(ref.base, entry->size);
  take(&state->lock);
  storeWord(&words[ref.slot], WeavecRtDead);
  if (state->deadTail != 0)
    storeWord(&words[state->deadTail - 1],
              ((ref.slot + 1) << WeavecRtWordShift) | WeavecRtDead);
  else
    state->deadHead = ref.slot + 1;
  state->deadTail = ref.slot + 1;
  give(&state->lock);
  {
    const size_t held =
        __atomic_add_fetch(&quarantineBytes, entry->size, __ATOMIC_RELAXED);
    if (held > peakQuarantine)
      peakQuarantine = held;
  }
  (void)__atomic_add_fetch(&classGained[regionClass[ref.region]], entry->size,
                           __ATOMIC_RELAXED);
  if (live)
    addLive(-(intptr_t)entry->size);
  if (sweeps && overBudget())
    weavecRtSweep();
}

/* A release through the thread's cache: the slot waits there, claimed,
 * until the cache's class fills and moves to the quarantine. */
static void cachedRelease(ThreadCache *cache, unsigned c, SlotRef ref) {
  SlotCache *released = &cache->release[c];
  const size_t slotBytes = __weavec_rt_heap.table[c].size;
  shadowDead(ref.base, slotBytes);
  released->slots[released->count++] = slotEntry(ref.region, ref.slot, 1);
  cache->liveDelta -= (intptr_t)slotBytes;
  if (cache->liveDelta <= -(intptr_t)FoldBytes)
    foldLive(cache);
  if (released->count == released->limit) {
    flushReleases(cache, c, 0);
    if (overBudget())
      weavecRtSweep();
  }
}

/*===-- Huge blocks ---------------------------------------------------------===*/

/* The index of the last block whose base is at most `address`, or -1. The
 * lock is held. */
static long hugeIndex(uintptr_t address) {
  size_t low = 0;
  size_t high = hugeCount;
  while (low < high) {
    const size_t mid = low + (high - low) / 2;
    if (hugeBlocks[mid].map <= address)
      low = mid + 1;
    else
      high = mid;
  }
  return (long)low - 1;
}

/* The huge block that the program poisoned bytes of last, and no other was
 * added since (`weavecRtPoisonsIn`). */
static uintptr_t lastPoisoned;

/* Room for one more huge block in the list. The lock is held. */
static int growHuge(void) {
  const size_t capacity = hugeCapacity != 0 ? hugeCapacity * 2 : 256;
  HugeBlock *grown;
  if (hugeCount < hugeCapacity)
    return 1;
  grown = (HugeBlock *)mmap(NULL, capacity * sizeof(HugeBlock),
                            PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if ((void *)grown == MAP_FAILED)
    return 0;
  if (hugeCount != 0)
    memcpy(grown, hugeBlocks, hugeCount * sizeof(HugeBlock));
  weavecRtInternal((uintptr_t)grown,
                   (uintptr_t)grown + capacity * sizeof(HugeBlock));
  if (hugeBlocks != NULL) {
    weavecRtInternalDrop((uintptr_t)hugeBlocks);
    (void)munmap(hugeBlocks, hugeCapacity * sizeof(HugeBlock));
  }
  hugeBlocks = grown;
  hugeCapacity = capacity;
  return 1;
}

/* A new entry of the list, which has room, for the pages at `map`. The lock is
 * held. */
static size_t addHuge(uintptr_t map, size_t mapBytes) {
  const size_t at = (size_t)(hugeIndex(map) + 1);
  memmove(&hugeBlocks[at + 1], &hugeBlocks[at],
          (hugeCount - at) * sizeof(HugeBlock));
  memset(&hugeBlocks[at], 0, sizeof(HugeBlock));
  __atomic_store_n(&lastPoisoned, 0, __ATOMIC_RELEASE);
  hugeBlocks[at].map = map;
  hugeBlocks[at].mapBytes = mapBytes;
  ++hugeCount;
  if (map < __atomic_load_n(&hugeLow, __ATOMIC_RELAXED))
    __atomic_store_n(&hugeLow, map, __ATOMIC_RELAXED);
  if (map + mapBytes > __atomic_load_n(&hugeHigh, __ATOMIC_RELAXED))
    __atomic_store_n(&hugeHigh, map + mapBytes, __ATOMIC_RELAXED);
  return at;
}

static void *hugeAlloc(size_t size, size_t alignment, unsigned form,
                       uint32_t stack) {
  const size_t page = pageBytes;
  size_t bytes;
  size_t mapBytes;
  uintptr_t map;
  uintptr_t base;
  size_t at;
  if (alignment < page)
    alignment = page;
  /* RFC 0037 section 2.3: a block the shadow's window has no room for (more
   * than a quarter of it) fails, as the system allocator fails one the
   * address space has no room for. */
  if (size > (~(size_t)0 >> 1) - 2 * alignment - 2 * page ||
      (weavecRtShadowReady() && __weavec_rt_shadow.bits < 64 &&
       size > ((size_t)1 << (__weavec_rt_shadow.bits - 2)))) {
    errno = ENOMEM;
    return NULL;
  }
  bytes = (size + page - 1) / page * page;
  if (bytes == 0)
    bytes = page;
  /* Room to align, and one inaccessible page after the block. */
  mapBytes = bytes + page + (alignment > page ? alignment : 0);
  map = (uintptr_t)mmap(NULL, mapBytes, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if ((void *)map == MAP_FAILED) {
    errno = ENOMEM;
    return NULL;
  }
  base = (map + alignment - 1) & ~(uintptr_t)(alignment - 1);
  (void)mprotect((void *)(base + bytes), page, PROT_NONE);

  take(&hugeLock);
  if (!growHuge()) {
    give(&hugeLock);
    (void)munmap((void *)map, mapBytes);
    errno = ENOMEM;
    return NULL;
  }
  at = addHuge(map, mapBytes);
  hugeBlocks[at].base = base;
  hugeBlocks[at].size = size;
  hugeBlocks[at].form = form;
  hugeBlocks[at].allocated = stack;
  shadowLive(base, size, bytes);
  give(&hugeLock);
  return (void *)base;
}

static inline int maybeHuge(uintptr_t address) {
  return address >= __atomic_load_n(&hugeLow, __ATOMIC_RELAXED) &&
         address < __atomic_load_n(&hugeHigh, __ATOMIC_RELAXED);
}

/* The huge block that holds `address`, live or dead. */
static int hugeFind(uintptr_t address, HugeBlock *out) {
  int found = 0;
  long index;
  if (!maybeHuge(address))
    return 0;
  take(&hugeLock);
  index = hugeIndex(address);
  if (index >= 0 && address < hugeBlocks[index].map + hugeBlocks[index].mapBytes) {
    *out = hugeBlocks[index];
    found = 1;
  }
  give(&hugeLock);
  return found;
}

/* Releases the live huge block at `address`, by `form` with `bytes`
 * (SIZE_MAX: unsized), called from `caller`; false when there is none. */
static int hugeFree(uintptr_t address, unsigned form, size_t bytes,
                    const void *caller, uint32_t stack,
                    const struct __weavec_rt_site *site) {
  long index;
  int ok = 0;
  if (!maybeHuge(address))
    return 0;
  take(&hugeLock);
  index = hugeIndex(address);
  if (index >= 0 && hugeBlocks[index].base == address &&
      hugeBlocks[index].dead == 0) {
    HugeBlock *block = &hugeBlocks[index];
    if (form != WeavecRtFormAny &&
        (block->form != form || (bytes != SIZE_MAX && bytes != block->size))) {
      const struct weavecRtRelease bad = {
          WeavecRtMismatch,         weavecRtReleaseName(form),
          (const void *)address,    NULL,
          block->form,              block->form != form ? SIZE_MAX : bytes,
          site};
      give(&hugeLock);
      if (weavecRtCallerForm(form, caller) == WeavecRtFormAny)
        return hugeFree(address, WeavecRtFormAny, SIZE_MAX, NULL, stack, site);
      weavecRtFailRelease(&bad);
    }
    block->dead = ++hugeReleases;
    block->released = stack;
    /* A large block's ends are poisoned, its middle cleared rather than
     * written: the middle is mapped without access below, so a use there
     * faults, and its shadow costs no memory. */
    if (block->size > 2 * (size_t)TailLimit) {
      shadowDead(block->base, TailLimit);
      weavecRtShadowClear(block->base + TailLimit,
                          block->base + block->size - TailLimit);
      shadowDead(block->base + block->size - TailLimit, TailLimit);
    } else {
      shadowDead(block->base, block->size);
    }
    /* The memory goes back; the address range stays this block's until a
     * sweep finds no pointer to it. */
    (void)mmap((void *)block->map, block->mapBytes, PROT_NONE,
               MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0);
    ok = 1;
    ++hugeDeadCount;
    (void)__atomic_add_fetch(&hugeDeadBytes, heldFor(block), __ATOMIC_RELAXED);
  }
  give(&hugeLock);
  return ok;
}

/*===-- The next allocator (section 2.5) ------------------------------------===*/

/* RFC 0040 section 5.5: a release of what no allocator owns. */
static __attribute__((noreturn)) void
notHeap(const void *p, const char *by, const struct __weavec_rt_site *site) {
  const struct weavecRtRelease bad = {WeavecRtInvalidFree, by, p,
                                      "not heap memory", 0, 0, site};
  weavecRtFailRelease(&bad);
}

#if defined(__APPLE__)

static void nextFree(void *p, const struct __weavec_rt_site *site) {
  malloc_zone_t *zone = malloc_zone_from_ptr(p);
  if (zone == NULL)
    notHeap(p, "free", site);
  malloc_zone_free(zone, p);
}

static void *nextRealloc(void *p, size_t size,
                         const struct __weavec_rt_site *site) {
  malloc_zone_t *zone = malloc_zone_from_ptr(p);
  if (zone == NULL)
    notHeap(p, "realloc", site);
  return malloc_zone_realloc(zone, p, size);
}

static size_t nextSize(const void *p) {
  malloc_zone_t *zone = malloc_zone_from_ptr(p);
  return zone != NULL ? zone->size(zone, p) : 0;
}

static void *nextAlign(size_t alignment, size_t size) {
  return malloc_zone_memalign(malloc_default_zone(), alignment, size);
}

#else

extern void __libc_free(void *) __attribute__((weak));
extern void *__libc_realloc(void *, size_t) __attribute__((weak));
extern void *__libc_memalign(size_t, size_t) __attribute__((weak));
extern void *dlsym(void *, const char *) __attribute__((weak));
extern int dladdr(const void *, Dl_info *) __attribute__((weak));

#ifndef RTLD_NEXT
#define RTLD_NEXT ((void *)-1L)
#endif

static void *nextSymbol(const char *name) {
  return dlsym != NULL ? dlsym(RTLD_NEXT, name) : NULL;
}

/* Whether `p`, which none of this runtime's blocks holds, is known not to
 * be the C library's either: it lies on the calling thread's stack or in a
 * loaded image (a global). The C library need not notice. */
static int notLibraryBlock(const void *p) {
  const uintptr_t address = (uintptr_t)p;
  const uintptr_t top = weavecRtStackTop();
  Dl_info info;
  if (top != 0 && address < top &&
      address >= (uintptr_t)__builtin_frame_address(0))
    return 1;
  return dladdr != NULL && dladdr(p, &info) != 0;
}

static void nextFree(void *p, const struct __weavec_rt_site *site) {
  void (*release)(void *) = __libc_free;
  if (release == NULL)
    release = (void (*)(void *))nextSymbol("free");
  /* Without a next allocator the block is nobody's this runtime knows. */
  if (notLibraryBlock(p) || release == NULL)
    notHeap(p, "free", site);
  release(p);
}

static void *nextRealloc(void *p, size_t size,
                         const struct __weavec_rt_site *site) {
  void *(*resize)(void *, size_t) = __libc_realloc;
  if (resize == NULL)
    resize = (void *(*)(void *, size_t))nextSymbol("realloc");
  if (notLibraryBlock(p) || resize == NULL)
    notHeap(p, "realloc", site);
  return resize(p, size);
}

static size_t nextSize(const void *p) {
  size_t (*usable)(void *) = (size_t (*)(void *))nextSymbol("malloc_usable_size");
  /* The next definition after the runtime's is the C library's, which
   * answers; in a static program there is none. */
  extern size_t malloc_usable_size(void *);
  if (usable == NULL || usable == malloc_usable_size)
    return 0;
  return usable((void *)(uintptr_t)p);
}

static void *nextAlign(size_t alignment, size_t size) {
  return __libc_memalign != NULL ? __libc_memalign(alignment, size) : NULL;
}

#endif

/*===-- Allocate, release, reallocate (section 2.3) -------------------------===*/

/* The cache of a call that is the thread's only one in the allocator; null
 * for a nested one (a signal handler's), which uses none. */
static ThreadCache *cacheFor(unsigned c) {
  ThreadCache *cache = c < cachedClasses ? threadCache() : NULL;
  return cache != NULL && cache->depth <= 1 ? cache : NULL;
}

static void *allocate(size_t size, size_t alignment, unsigned form,
                      uint32_t stack) {
  unsigned region;
  void *block;
  if (!weavecRtInitialize()) {
    /* Without an arena (a limit on the address space), the C library's
     * blocks, zero-filled as the arena's are (RFC 0038, amendment 15). */
    block = nextAlign(alignment > 16 ? alignment : 16, size);
    if (block == NULL)
      errno = ENOMEM;
    return block != NULL ? memset(block, 0, size) : NULL;
  }
  if (alignment > 16) {
    /* The smallest power-of-two class above the size and at least the
     * alignment: its slots are aligned to their size. */
    size_t bytes = alignment;
    if ((alignment & (alignment - 1)) != 0) {
      errno = EINVAL;
      return NULL;
    }
    while (bytes <= size && bytes < ((size_t)1 << WeavecRtMaxClassShift))
      bytes <<= 1;
    region = bytes > size ? powerClass(bytes) : WeavecRtClassCount;
  } else {
    region = classFor(size);
  }
  weavecRtCount(WeavecRtStatAllocations);
  if (region < __weavec_rt_heap.classes) {
    ThreadCache *cache = cacheFor(region);
    block = cache != NULL ? cachedAlloc(cache, region, size, form, stack)
                          : takeSlot(region, size, form, stack);
    if (block != NULL)
      return block;
  }
  weavecRtCount(WeavecRtStatHuge);
  return hugeAlloc(size, alignment, form, stack);
}

/* The requested size of the live block that starts at `p`, when the arena
 * or the huge table holds it. */
static int ownedSize(const void *p, size_t *size) {
  const uintptr_t address = (uintptr_t)p;
  if (inArena(address)) {
    const SlotRef ref = slotOf(address);
    const uint32_t word = wordOf(ref);
    if (ref.base != address || (word & WeavecRtWordState) != WeavecRtLive)
      return 0;
    *size = weavecRtLiveSize(word);
    return 1;
  }
  {
    HugeBlock block;
    if (hugeFind(address, &block) && block.base == address && block.dead == 0) {
      *size = block.size;
      return 1;
    }
  }
  return 0;
}

/* RFC 0040 section 5.5: a release by `by` of an arena address that is not
 * a live block's start. */
static __attribute__((noreturn)) void
badSlot(const void *p, const char *by, const struct __weavec_rt_site *site) {
  const uint32_t word = wordOf(slotOf((uintptr_t)p));
  struct weavecRtRelease bad = {WeavecRtInvalidFree, by, p, NULL, 0, 0, site};
  if ((word & WeavecRtWordState) == WeavecRtDead)
    bad.kind = WeavecRtDoubleFree;
  else if ((word & WeavecRtWordState) != WeavecRtLive)
    bad.why = "no block was allocated there";
  weavecRtFailRelease(&bad);
}

/* A huge block's: released already, or not its start. */
static __attribute__((noreturn)) void
badHuge(const void *p, const HugeBlock *block, const char *by,
        const struct __weavec_rt_site *site) {
  const struct weavecRtRelease bad = {
      block->dead != 0 && block->base == (uintptr_t)p ? WeavecRtDoubleFree
                                                      : WeavecRtInvalidFree,
      by, p, NULL, 0, 0, site};
  weavecRtFailRelease(&bad);
}

/* RFC 0039 section 4: `form` allocated what the release takes (or any). */

static void poolRelease(SlotRef ref, unsigned c, uint32_t index, size_t size);
static inline void zeroObject(uintptr_t base, size_t size);
static void *mapInternal(size_t bytes);

/* RFC 0058 section 10: the typed releases that found a mark, by the index
 * of the block's type (WEAVEC_RT_STATS=1). */
static unsigned long long *referencedTypes;
enum { ReferencedTypes = 1u << 16 };

static void weavecRtCountReferenced(SlotRef ref) {
  weavecRtCount(WeavecRtStatReferenced);
  if (!weavecRtStatsOn)
    return;
  if (referencedTypes == NULL)
    referencedTypes = (unsigned long long *)mapInternal(
        ReferencedTypes * sizeof(unsigned long long));
  if (referencedTypes != NULL) {
    const uint32_t type =
        slotTypes != NULL ? *typeOf(ref.region, ref.slot) : 0;
    ++referencedTypes[type < ReferencedTypes ? type : 0];
  }
}

const unsigned long long *weavecRtReferencedByType(void) {
  return referencedTypes;
}

/*===-- The monitor (RFC 0058 section 8) ------------------------------------===*/

/* In a program with a verify unit (weavecRtTestsReleased), a typed block
 * released with no mark is queued as a marked one is, watched: the byte of
 * the map for its first granule is WatchedMark, and the site of its release
 * is kept by its address. A sweep's mark that reaches a watched block from
 * a word of a live heap block or a registered global, where the type of
 * what holds the word has a pointer that is not a link, is a finding; the
 * findings are reported once per holder type and offset after the sweep
 * (weavecRtReportWatched), when the threads run again. A word on a stack or
 * in a register may be a borrow or a dead value, and is not one. */
/* Amendment 23: OwnedMark, which a verify unit of C leaves for a block it
 * gives an owner and nothing else marked, is no reference; the block is then
 * watched as WatchedOwnedMark, and an element of an array of pointers that
 * points to it is the owner. (An array's type does not say what its elements
 * are; a member's does.) */
enum { WatchedMark = 2, WatchedOwnedMark = 3, OwnedMark = 4 };
enum { WatchedSites = 1u << 12, Findings = 64 };
struct Watched {
  uintptr_t base;
  const struct __weavec_rt_site *site;
};
static struct Watched *watchedSites;
static unsigned long watchedCount;
struct Finding {
  uintptr_t target;
  size_t size;
  uint32_t targetType;
  uintptr_t holder;
  const struct __weavec_rt_layout *holderType;
  uint64_t offset;
};
static struct Finding findings[Findings];
static unsigned findingCount;

/* Whether only owners were given the block at `base`; its mark is cleared. */
static int onlyOwned(uintptr_t base) {
  if (!weavecRtTestsReleased || __weavec_rt_heap.marks == 0 ||
      *marksOf(base) != OwnedMark)
    return 0;
  *marksOf(base) = 0;
  return 1;
}

static void watch(SlotRef ref, int owned, const struct __weavec_rt_site *site) {
  if (__weavec_rt_heap.marks == 0)
    return;
  *marksOf(ref.base) = owned ? WatchedOwnedMark : WatchedMark;
  if (watchedSites == NULL)
    watchedSites = (struct Watched *)mapInternal(WatchedSites *
                                                 sizeof(struct Watched));
  if (watchedSites != NULL) {
    struct Watched *at = &watchedSites[(ref.base >> 4) & (WatchedSites - 1)];
    __atomic_store_n(&at->site, site, __ATOMIC_RELAXED);
    __atomic_store_n(&at->base, ref.base, __ATOMIC_RELAXED);
  }
  __atomic_fetch_add(&watchedCount, 1, __ATOMIC_RELAXED);
}

/* During a sweep, every lock held: the watched block `target` (a released
 * slot) is pointed to by the word at `holder`. */
/* Section 8: whether offset `offset` of an object of type `type` holds a
 * pointer that is not a link: a pointer part without the link bit, or an
 * element of an array of pointers (a holder whose type is a pointer, such
 * as a `std::vector<T *>`'s buffer or a `T **` array; amendment 14). */
static int referenceAt(const struct __weavec_rt_layout *type,
                       uint64_t offset) {
  const int link = weavecRtLinkAt(type, offset);
  if (link >= 0)
    return link == 0;
  return type->count == 0 && (type->flags & WeavecRtLayoutScalar) != 0 &&
         (type->flags & WeavecRtLayoutPlain) == 0 &&
         type->size == sizeof(void *) && offset % sizeof(void *) == 0;
}

static __attribute__((noinline)) void noteWatched(SlotRef target,
                                                  uintptr_t holder) {
  const struct __weavec_rt_layout *type = NULL;
  uint64_t offset = 0;
  const unsigned char mark = *marksOf(target.base);
  if (mark != WatchedMark && mark != WatchedOwnedMark)
    return;
  if (inArena(holder)) {
    const SlotRef ref = slotOf(holder);
    const uint32_t word = wordOf(ref);
    if ((word & WeavecRtWordState) != WeavecRtLive || slotTypes == NULL)
      return;
    type = weavecRtTypeLayout(
        __atomic_load_n(typeOf(ref.region, ref.slot), __ATOMIC_RELAXED));
    offset = holder - ref.base;
  } else {
    const struct __weavec_rt_global *global = weavecRtGlobalAt(holder);
    if (global == NULL || global->layout == 0)
      return;
    type = (const struct __weavec_rt_layout *)((const char *)&global->layout +
                                               global->layout);
    offset = holder - global->address;
  }
  if (type == NULL || !referenceAt(type, offset) ||
      (mark == WatchedOwnedMark && type->count == 0))
    return;
  {
    const unsigned i = __atomic_fetch_add(&findingCount, 1, __ATOMIC_RELAXED);
    if (i < Findings) {
      findings[i].target = target.base;
      findings[i].targetType =
          slotTypes != NULL ? *typeOf(target.region, target.slot) : 0;
      /* (The released slot's word keeps no size: its type's, or the
       * slot's.) */
      findings[i].size =
          weavecRtTypeLayout(findings[i].targetType) != NULL &&
                  weavecRtTypeLayout(findings[i].targetType)->size != 0
              ? weavecRtTypeLayout(findings[i].targetType)->size
              : __weavec_rt_heap.table[target.region].size;
      findings[i].holder = holder;
      findings[i].holderType = type;
      findings[i].offset = offset;
    }
  }
}

void weavecRtReportWatched(void) {
  static struct {
    const struct __weavec_rt_layout *type;
    uint64_t offset;
  } said[Findings];
  static unsigned saidCount;
  unsigned count = __atomic_exchange_n(&findingCount, 0, __ATOMIC_RELAXED);
  unsigned i;
  if (count > Findings)
    count = Findings;
  for (i = 0; i < count; ++i) {
    const struct Finding *finding = &findings[i];
    const struct Watched *watched =
        watchedSites != NULL
            ? &watchedSites[(finding->target >> 4) & (WatchedSites - 1)]
            : NULL;
    unsigned j;
    int seen = 0;
    for (j = 0; j < saidCount; ++j)
      seen |= said[j].type == finding->holderType &&
              said[j].offset == finding->offset;
    if (seen)
      continue;
    if (saidCount < Findings) {
      said[saidCount].type = finding->holderType;
      said[saidCount].offset = finding->offset;
      ++saidCount;
    }
    weavecRtFailUnmarked(
        finding->target, finding->size,
        weavecRtLayoutName(weavecRtTypeLayout(finding->targetType)),
        finding->holder, weavecRtLayoutName(finding->holderType),
        finding->offset,
        watched != NULL && watched->base == finding->target ? watched->site
                                                             : NULL);
  }
}

/* RFC 0062 section 4. (Zero in a process with one image before its first
 * constructor.) */
struct __weavec_rt_local weavecRtNoLocals[2];
#if defined(__APPLE__)
__thread struct __weavec_rt_held_t __weavec_rt_held = {
    0, 0, 0, 0, 0, &weavecRtNoLocals[1]};
#else
__thread struct __weavec_rt_held_t __weavec_rt_held
    __attribute__((tls_model("initial-exec"))) = {0, 0, 0,
                                                  0, 0, &weavecRtNoLocals[1]};
#endif
struct __weavec_rt_leads_t __weavec_rt_leads;
static uint64_t globalsLead;

/* What the units said, and what it comes to: a struct whose owner is in
 * another counts there with all that it leads to itself. */
static struct __weavec_rt_types leadsOwned[64];
static struct __weavec_rt_types leadsBelow[64];
static struct __weavec_rt_types leadsBeyond[64];
static struct __weavec_rt_types leadsGlobals;
static WeavecRtLock leadsLock;

static void addTypes(struct __weavec_rt_types *to,
                     const struct __weavec_rt_types *from) {
  to->bits |= from->bits;
  to->owned |= from->owned;
  to->below |= from->below;
  to->beyond |= from->beyond;
}

/* Adds to `word` what `types` are now; whether that is more. */
static int settleTypes(uint64_t *word, const struct __weavec_rt_types *types) {
  uint64_t bits = *word | types->bits;
  uint64_t left;
  for (left = types->owned; left != 0; left &= left - 1)
    bits |= __weavec_rt_leads.owned[__builtin_ctzll(left)];
  for (left = types->below; left != 0; left &= left - 1)
    bits |= __weavec_rt_leads.below[__builtin_ctzll(left)];
  for (left = types->beyond; left != 0; left &= left - 1)
    bits |= __weavec_rt_leads.beyond[__builtin_ctzll(left)];
  if (bits == *word)
    return 0;
  __atomic_store_n(word, bits, __ATOMIC_RELAXED);
  return 1;
}

void __weavec_rt_add_leads(const struct __weavec_rt_lead *leads, size_t count) {
  int changed;
  size_t i;
  take(&leadsLock);
  for (i = 0; i < count; ++i) {
    if (leads[i].type == 0) {
      addTypes(&leadsGlobals, &leads[i].below);
    } else {
      const int at = __builtin_ctzll(leads[i].type);
      addTypes(&leadsOwned[at], &leads[i].owned);
      addTypes(&leadsBelow[at], &leads[i].below);
      addTypes(&leadsBeyond[at], &leads[i].beyond);
    }
  }
  do {
    changed = 0;
    for (i = 0; i < 64; ++i) {
      changed |= settleTypes(&__weavec_rt_leads.owned[i], &leadsOwned[i]);
      changed |= settleTypes(&__weavec_rt_leads.below[i], &leadsBelow[i]);
      changed |= settleTypes(&__weavec_rt_leads.beyond[i], &leadsBeyond[i]);
    }
  } while (changed);
  (void)settleTypes(&globalsLead, &leadsGlobals);
  give(&leadsLock);
}

static int heldPool(uint32_t index);

/* RFC 0067 section 6: no other thread runs that was given the block. */
static void checkGiven(uintptr_t address, const char *by,
                       const struct __weavec_rt_site *site) {
  const struct weavecRtRelease bad = {
      WeavecRtShared, by, (const void *)address, NULL, 0, 0, site};
  struct weavecRtHeapObject object;
  if (__builtin_expect(
          __atomic_load_n(&weavecRtThreadsGiven, __ATOMIC_ACQUIRE) == 0, 1))
    return;
  object = weavecRtHeapObjectAt(address);
  if (object.found && object.live &&
      weavecRtIsGiven(object.base, object.size == 0 ? 1 : object.size))
    weavecRtFailRelease(&bad);
}

static void release(void *p, unsigned form, size_t bytes, const void *caller,
                    uint32_t stack, const struct __weavec_rt_site *site) {
  const uintptr_t address = (uintptr_t)p;
  checkGiven(address, weavecRtReleaseName(form), site);
  if (inArena(address)) {
    const SlotRef ref = slotOf(address);
    const uint32_t word = wordOf(ref);
    const unsigned c = regionClass[ref.region];
    ThreadCache *cache;
    if (ref.base != address || (word & WeavecRtWordState) != WeavecRtLive)
      badSlot(p, weavecRtReleaseName(form), site);
    if (form != WeavecRtFormAny && weavecRtLiveForm(word) != WeavecRtFormAny &&
        (weavecRtLiveForm(word) != form ||
         (bytes != SIZE_MAX && bytes != weavecRtLiveSize(word))) &&
        weavecRtCallerForm(form, caller) != WeavecRtFormAny) {
      const struct weavecRtRelease bad = {
          WeavecRtMismatch, weavecRtReleaseName(form), p, NULL, weavecRtLiveForm(word),
          weavecRtLiveForm(word) != form ? SIZE_MAX : bytes, site};
      weavecRtFailRelease(&bad);
    }
    weavecRtCount(WeavecRtStatReleases);
    /* (A second release racing this one.) */
    if (!claim(ref, word, stack))
      badSlot(p, weavecRtReleaseName(form), site);
    /* RFC 0045 section 3: a typed block safe code released goes back to its
     * pool; any other release takes it out of the pool for good. */
    if (slotPools != NULL) {
      uint32_t *pool = poolOf(ref.region, ref.slot);
      int held = 0;
      const int owned = onlyOwned(ref.base);
      if (*pool != 0) {
        if (site != NULL && (site->flags & WeavecRtSiteTyped) != 0 &&
            !(held = heldPool(*pool & ~PoolWaits)) && !referenced(ref.base, weavecRtLiveSize(word))) {
          /* Section 8: under the monitor it waits for a sweep, watched. */
          if (!weavecRtTestsReleased) {
            poolRelease(ref, c, *pool, weavecRtLiveSize(word));
            return;
          }
          watch(ref, owned, site);
        } else
        /* RFC 0058 section 7: a typed block a pointer to which was stored
         * as a reference is zeroed, so that a stale reference reads an
         * empty object, and waits for a sweep to find no pointer to it;
         * it leaves its pool. So is one that a caller may borrow (RFC 0062
         * section 4). */
        if (site != NULL && (site->flags & WeavecRtSiteTyped) != 0) {
          zeroObject(ref.base, weavecRtLiveSize(word));
          if (held)
            weavecRtCount(WeavecRtStatHeld);
          else
            weavecRtCountReferenced(ref);
        }
        *pool = 0;
      }
    }
    cache = cacheFor(c);
    if (cache != NULL)
      cachedRelease(cache, c, ref);
    else
      retire(ref);
    return;
  }
  if (hugeFree(address, form, bytes, caller, stack, site)) {
    if (overBudget())
      weavecRtSweep();
    return;
  }
  {
    HugeBlock block;
    if (hugeFind(address, &block))
      badHuge(p, &block, weavecRtReleaseName(form), site);
  }
  nextFree(p, site);
}

/* RFC 0037 amendment 11: a call made while the thread is already inside
 * the allocator (by a signal handler, which C does not allow but programs
 * do) uses no cache and starts no sweep; while the thread holds an
 * allocator lock it allocates nothing and defers its release. */
/* A deferred release, by its form (its pointer as given: an invalid one is
 * reported as such). */
static void releaseDeferred(ThreadCache *self) {
  while (self->deferredCount != 0) {
    --self->deferredCount;
    weavecRtReleaseForm(self->deferred[self->deferredCount],
                        self->deferredForm[self->deferredCount], SIZE_MAX, NULL,
                        NULL);
  }
}

/* RFC 0040 section 3: the calling stack, taken before the thread is inside
 * the allocator; none in a nested call (a signal handler's) or when
 * recording is off. */
static inline __attribute__((always_inline)) uint32_t
captureStack(ThreadCache *self, uintptr_t fp) {
  uintptr_t low;
  uintptr_t high;
  if (__builtin_expect(self != NULL && self->staying != 0, 0))
    return WeavecRtStays;
  if (!weavecRtHeapStacks || allocStacks == NULL ||
      (self != NULL && self->depth != 0))
    return 0;
  if (self == NULL) {
    weavecRtOwnStack(&low, &high);
    return weavecRtStackId(fp, low, high, weavecRtThread());
  }
  if (self->stackHigh == 0) {
    weavecRtOwnStack(&self->stackLow, &self->stackHigh);
    self->thread = weavecRtThread();
  }
  return weavecRtStackId(fp, self->stackLow, self->stackHigh, self->thread);
}

/* RFC 0036 amendment 12: `[low, low + bytes)`, whole pages that the program
 * mapped and unmaps, stays reserved until a sweep finds no pointer into it.
 * False when it cannot be (nothing is changed). */
int weavecRtReserve(uintptr_t low, size_t bytes) {
  int kept = 0;
  const uint32_t stack = captureStack(
      ownCache(), (uintptr_t)__builtin_frame_address(0));
  take(&hugeLock);
  if (growHuge() &&
      mmap((void *)low, bytes, PROT_NONE,
           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1,
           0) != MAP_FAILED) {
    HugeBlock *block = &hugeBlocks[addHuge(low, bytes)];
    block->base = low;
    block->size = bytes;
    block->dead = ++hugeReleases;
    block->released = stack;
    block->mapping = 1;
    ++hugeDeadCount;
    (void)__atomic_add_fetch(&hugeDeadBytes, heldFor(block), __ATOMIC_RELAXED);
    kept = 1;
  }
  give(&hugeLock);
  if (kept && overBudget())
    weavecRtSweep();
  return kept;
}

/* Whether all of `[low, high)` is reserved so. */
int weavecRtReserved(uintptr_t low, uintptr_t high) {
  if (!maybeHuge(low))
    return 0;
  take(&hugeLock);
  while (low < high) {
    const long index = hugeIndex(low);
    if (index < 0 || !hugeBlocks[index].mapping ||
        low >= hugeBlocks[index].map + hugeBlocks[index].mapBytes)
      break;
    low = hugeBlocks[index].map + hugeBlocks[index].mapBytes;
  }
  give(&hugeLock);
  return low >= high;
}

/* Gives back what is reserved so in `[low, high)`, which the program asks for
 * by its address. */
void weavecRtUnreserve(uintptr_t low, uintptr_t high) {
  size_t i;
  if (__atomic_load_n(&hugeDeadCount, __ATOMIC_RELAXED) == 0 ||
      high <= __atomic_load_n(&hugeLow, __ATOMIC_RELAXED) ||
      low >= __atomic_load_n(&hugeHigh, __ATOMIC_RELAXED))
    return;
  take(&hugeLock);
  for (i = 0; i < hugeCount;) {
    HugeBlock *block = &hugeBlocks[i];
    if (!block->mapping || block->map + block->mapBytes <= low ||
        block->map >= high) {
      ++i;
      continue;
    }
    (void)munmap((void *)block->map, block->mapBytes);
    (void)__atomic_sub_fetch(&hugeDeadBytes, heldFor(block), __ATOMIC_RELAXED);
    --hugeDeadCount;
    --hugeCount;
    memmove(block, block + 1, (hugeCount - i) * sizeof(HugeBlock));
  }
  give(&hugeLock);
}

static void *typedAllocate(size_t size, unsigned form,
                           struct __weavec_rt_type *type, uint32_t stack);
static void *poolTake(size_t size, unsigned form,
                      struct __weavec_rt_type *type);
static int poolGive(void *p, unsigned form, size_t bytes,
                    const struct __weavec_rt_site *site);

static inline __attribute__((always_inline)) void *
allocForm(size_t size, size_t alignment, unsigned form,
          struct __weavec_rt_type *type) {
  ThreadCache *self;
  void *block;
  uint32_t stack = 0;
  self = ownCache();
  if (self != NULL && self->depth != 0 && self->locks != 0) {
    errno = ENOMEM;
    return NULL;
  }
  stack = captureStack(self, (uintptr_t)__builtin_frame_address(0));
  if (self != NULL)
    ++self->depth;
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  block = type != NULL && alignment <= 16
              ? typedAllocate(size, form, type, stack)
              : allocate(size, alignment, form, stack);
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  if (self != NULL && --self->depth == 0)
    releaseDeferred(self);
  return block;
}

void *weavecRtAllocForm(size_t size, size_t alignment, unsigned form) {
  return allocForm(size, alignment, form, NULL);
}

void *__weavec_rt_alloc(size_t size, size_t alignment) {
  return allocForm(size, alignment, WeavecRtFormMalloc, NULL);
}

/* RFC 0055 section 5: the short path, with the slow one out of line so
 * that the short one keeps no frame. An entry that is on and empty is
 * refilled by half from its pool's shared list (or, for a pool that grows,
 * with fresh slots that join it) before anything else is tried. */
static int refillEntry(ThreadCache *self, size_t size,
                       struct __weavec_rt_type *type);
static __attribute__((noinline)) void *
allocTypedSlow(size_t size, unsigned form, struct __weavec_rt_type *type) {
  ThreadCache *self = ownCache();
  if (weavecRtInHost)
    weavecRtScanHost();
  if (self != NULL && refillEntry(self, size, type)) {
    void *block = poolTake(size, form, type);
    if (block != NULL)
      return block;
  }
  return allocForm(size, 0, form, type);
}

void *weavecRtAllocTyped(size_t size, unsigned form,
                         struct __weavec_rt_type *type) {
  void *block = poolTake(size, form, type);
  if (__builtin_expect(block != NULL, 1))
    return block;
  return allocTypedSlow(size, form, type);
}


static __attribute__((noinline)) void
releaseSlow(void *p, unsigned form, size_t size, const void *caller,
            const struct __weavec_rt_site *site);

void weavecRtReleaseForm(void *p, unsigned form, size_t size,
                         const void *caller,
                         const struct __weavec_rt_site *site) {
  if (p == NULL || poolGive(p, form, size, site))
    return;
  releaseSlow(p, form, size, caller, site);
}

static int flushEntry(ThreadCache *self, void *p,
                      const struct __weavec_rt_site *site);
static __attribute__((noinline)) void
releaseSlow(void *p, unsigned form, size_t size, const void *caller,
            const struct __weavec_rt_site *site) {
  ThreadCache *self;
  uint32_t stack = 0;
  ++__weavec_rt_held.ended;
  self = ownCache();
  /* (An entry that is on and full gives half its slots to its pool's
   * shared list first.) */
  if (self != NULL && flushEntry(self, p, site) && poolGive(p, form, size, site))
    return;
  if (self != NULL && self->depth != 0 && self->locks != 0) {
    /* (A release that does not fit waits for no one: the block stays. The
     * loader is not asked here whose `free` this is.) */
    if (self->deferredCount < sizeof self->deferred / sizeof self->deferred[0]) {
#if defined(__APPLE__)
      form = weavecRtCallerForm(form, caller);
#else
      form = form == WeavecRtFormMalloc ? WeavecRtFormAny : form;
#endif
      self->deferredForm[self->deferredCount] = (unsigned char)form;
      self->deferred[self->deferredCount++] = p;
    }
    return;
  }
  stack = captureStack(self, (uintptr_t)__builtin_frame_address(0));
  if (self != NULL)
    ++self->depth;
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  release(p, form, size, caller, stack, site);
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  if (self != NULL && --self->depth == 0)
    releaseDeferred(self);
}

#if defined(__APPLE__)
extern const void *_dyld_get_shared_cache_range(size_t *length);
#endif

#if !defined(__APPLE__)
extern void *dlopen(const char *, int) __attribute__((weak));
extern int dlclose(void *) __attribute__((weak));

/* RFC 0039 amendment 21: whether the library that holds `caller` has an
 * `operator delete` of its own. */
static int bindsDelete(const void *caller) {
  Dl_info in, of;
  void *library, *own;
  if (caller == NULL || dladdr == NULL || dlopen == NULL || dlclose == NULL ||
      dlsym == NULL || dladdr(caller, &in) == 0 || in.dli_fname == NULL)
    return 0;
  library = dlopen(in.dli_fname, RTLD_LAZY | RTLD_NOLOAD);
  if (library == NULL)
    return 0;
  own = dlsym(library, "_ZdlPv");
  dlclose(library);
  return own != NULL && dladdr(own, &of) != 0 && of.dli_fbase == in.dli_fbase;
}
#endif

unsigned weavecRtCallerForm(unsigned form, const void *caller) {
#if !defined(__APPLE__)
  if (form == WeavecRtFormMalloc && bindsDelete(caller))
    return WeavecRtFormAny;
#endif
#if defined(__APPLE__)
  static uintptr_t cacheLow, cacheEnd; /* (cacheEnd is the end + 1) */
  if (__atomic_load_n(&cacheEnd, __ATOMIC_ACQUIRE) == 0) {
    size_t length = 0;
    cacheLow = (uintptr_t)_dyld_get_shared_cache_range(&length);
    __atomic_store_n(&cacheEnd, cacheLow + length + 1, __ATOMIC_RELEASE);
  }
  if ((uintptr_t)caller - cacheLow < cacheEnd - 1 - cacheLow)
    return WeavecRtFormAny;
#endif
  (void)caller;
  return form;
}

void __weavec_rt_free(void *p) {
  weavecRtReleaseForm(p, WeavecRtFormMalloc, SIZE_MAX, NULL, NULL);
}

void weavecRtSetForm(void *p, unsigned form) {
  const uintptr_t address = (uintptr_t)p;
  if (inArena(address)) {
    const SlotRef ref = slotOf(address);
    const uint32_t word = wordOf(ref);
    if (ref.base == address && (word & WeavecRtWordState) == WeavecRtLive)
      storeWord(&slotWords(ref.region)[ref.slot],
                liveWord(weavecRtLiveSize(word), form));
    return;
  }
  take(&hugeLock);
  if (maybeHuge(address) && hugeIndex(address) >= 0 &&
      hugeBlocks[hugeIndex(address)].base == address)
    hugeBlocks[hugeIndex(address)].form = form;
  give(&hugeLock);
}

int weavecRtAllocatorNested(void) {
  const ThreadCache *self = ownCache();
  return self != NULL && self->depth > 1;
}

void *weavecRtReallocAt(void *p, size_t size,
                        const struct __weavec_rt_site *site) {
  const uintptr_t address = (uintptr_t)p;
  size_t old = 0;
  void *moved;
  if (p == NULL)
    return __weavec_rt_alloc(size, 0);
  ++__weavec_rt_held.ended;
  if (inArena(address)) {
    const SlotRef ref = slotOf(address);
    uint32_t *word = &slotWords(ref.region)[ref.slot];
    const uint32_t value = wordOf(ref);
    if (ref.base != address || (value & WeavecRtWordState) != WeavecRtLive)
      badSlot(p, "realloc", site);
    if (weavecRtLiveForm(value) != WeavecRtFormMalloc &&
        weavecRtLiveForm(value) != WeavecRtFormAny) {
      const struct weavecRtRelease bad = {WeavecRtMismatch,
                                          "realloc",
                                          p,
                                          NULL,
                                          weavecRtLiveForm(value),
                                          SIZE_MAX,
                                          site};
      weavecRtFailRelease(&bad);
    }
    old = weavecRtLiveSize(value);
    if (classFor(size) == regionClass[ref.region]) {
      /* The block stays; bytes it gains are zero (section 2.3). Its
       * allocation is this one. */
      if (size > old)
        memset((char *)p + old, 0, size - old);
      else if (size < old) {
        memset((char *)p + size, 0, old - size);
        keepMarks(address, size, old);
      }
      shadowLive(address, size, __weavec_rt_heap.table[ref.region].size);
      storeWord(word, liveWord(size, WeavecRtFormMalloc));
      if (allocStacks != NULL)
        *allocStackOf(ref.region, ref.slot) =
            captureStack(ownCache(), (uintptr_t)__builtin_frame_address(0));
      return p;
    }
  } else if (!ownedSize(p, &old)) {
    HugeBlock block;
    if (hugeFind(address, &block))
      badHuge(p, &block, "realloc", site);
    return nextRealloc(p, size, site);
  }
  moved = __weavec_rt_alloc(size, 0);
  if (moved == NULL)
    return NULL;
  memcpy(moved, p, old < size ? old : size);
  weavecRtReleaseForm(p, WeavecRtFormMalloc, SIZE_MAX, NULL, site);
  return moved;
}

void *__weavec_rt_realloc(void *p, size_t size) {
  return weavecRtReallocAt(p, size, NULL);
}


size_t __weavec_rt_size(const void *p) {
  size_t size = 0;
  if (p == NULL)
    return 0;
  if (ownedSize(p, &size))
    return size;
  /* (The huge blocks' address span holds other allocators' blocks too: only
   * a pointer into one of them is the runtime's.) */
  {
    HugeBlock block;
    if (inArena((uintptr_t)p) || hugeFind((uintptr_t)p, &block))
      return 0;
  }
  return nextSize(p);
}

/*===-- Pools (RFC 0045 section 3) -----------------------------------------===*/

/* A pool holds the free slots of one class that allocations of one type
 * reuse at once, zeroed; a slot leaves it only through the quarantine. Its
 * shared list of slots (slotEntry values, with the shadow they keep) lives
 * in the runtime's own memory, never in a released block: each pool has
 * room for PoolSlots of them in a reservation of its own, made when the
 * pool is (RFC 0048 section 8: a type with a million objects keeps their
 * slots). */
enum { PoolHashSlots = 8192, PoolSlots = 1 << 22 };
typedef struct {
  WeavecRtLock lock;
  uint32_t cls;
  uint32_t count;
  uint64_t key;
  uint64_t *slots;
  /* RFC 0062 section 2: what its blocks hold. */
  uint64_t holds;
} __attribute__((aligned(64))) Pool;

static Pool *pools;
static uint32_t poolCount;
static uint32_t *poolHash;
static WeavecRtLock poolLock;
/* The free bytes the pools hold (each thread's changes folded in late). */
static size_t pooledBytes;

/* The word of a claimed slot, and of a slot in a pool. */
#define ClaimedWord (((uint32_t)CachedDead << WeavecRtWordShift) | WeavecRtDead)

static inline uint64_t *slotsOfPool(uint32_t index) {
  return pools[index - 1].slots;
}

static uint64_t poolHashOf(uint64_t key, unsigned c) {
  uint64_t h = key ^ ((uint64_t)(c + 1) * 0x9E3779B97F4A7C15ULL);
  h ^= h >> 33;
  h *= 0xFF51AFD7ED558CCDULL;
  h ^= h >> 33;
  return h;
}

static void *mapInternal(size_t bytes) {
  void *map = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (map == MAP_FAILED)
    return NULL;
  weavecRtExcluded(map, bytes);
  return map;
}

/* Pool `index` as its slots name it (`poolOf`). */
static inline uint32_t namedPool(uint32_t index) {
  return (pools[index - 1].holds & WeavecRtHoldsAliased) != 0
             ? index | PoolWaits
             : index;
}

/* Whether a function that is waiting for this release may have a borrow of
 * a block of pool `index` that no rule ended. */
static int heldPool(uint32_t index) {
  return ((WeavecRtHoldsAliased | __weavec_rt_held.types |
           (__weavec_rt_held.globals &
            __atomic_load_n(&globalsLead, __ATOMIC_RELAXED))) &
          pools[index - 1].holds) != 0;
}

/* The pool of `key` in class `c` (its index + 1), made on first use; 0 when
 * there is no room for one. */
static uint32_t findPool(uint64_t key, uint64_t holds, unsigned c) {
  uint32_t found = 0;
  size_t at;
  take(&poolLock);
  if (poolHash == NULL) {
    pools = (Pool *)mapInternal(PoolLimit * sizeof(Pool));
    if (pools != NULL)
      __atomic_store_n(&poolHash,
                       (uint32_t *)mapInternal(PoolHashSlots * sizeof(uint32_t)),
                       __ATOMIC_RELEASE);
  }
  if (poolHash == NULL) {
    give(&poolLock);
    return 0;
  }
  for (at = poolHashOf(key, c) & (PoolHashSlots - 1);;
       at = (at + 1) & (PoolHashSlots - 1)) {
    const uint32_t index = poolHash[at];
    if (index == 0) {
      if (poolCount < PoolLimit &&
          (pools[poolCount].slots = (uint64_t *)mapInternal(
               PoolSlots * sizeof(uint64_t))) != NULL) {
        pools[poolCount].key = key;
        pools[poolCount].holds = holds;
        pools[poolCount].cls = c;
        /* RFC 0058 section 2: from the first pool on, stores mark (no
         * block was pooled before it, so none could need a mark). */
        if (poolCount == 0 && __weavec_rt_heap.marks != 0)
          __atomic_store_n(&__weavec_rt_heap.marked, __weavec_rt_heap.bytes,
                           __ATOMIC_SEQ_CST);
        found = poolCount + 1;
        __atomic_store_n(&poolCount, found, __ATOMIC_RELEASE);
        __atomic_store_n(&poolHash[at], found, __ATOMIC_RELEASE);
      }
      break;
    }
    if (pools[index - 1].key == key && pools[index - 1].cls == c) {
      found = index;
      break;
    }
  }
  give(&poolLock);
  return found;
}

/* RFC 0050 section 3.2: the pool of (`key`, `c`) if it was made, without
 * the lock: a pool's entry is written before its index is published. */
static uint32_t lookPool(uint64_t key, unsigned c) {
  const uint32_t *hash = __atomic_load_n(&poolHash, __ATOMIC_ACQUIRE);
  size_t at;
  if (hash == NULL)
    return 0;
  for (at = poolHashOf(key, c) & (PoolHashSlots - 1);;
       at = (at + 1) & (PoolHashSlots - 1)) {
    const uint32_t index = __atomic_load_n(&hash[at], __ATOMIC_ACQUIRE);
    if (index == 0)
      return 0;
    if (pools[index - 1].key == key && pools[index - 1].cls == c)
      return index;
  }
}

/* The pool of `type` for class `c`: the type's last, the table's, or a new
 * one (null when none can be made). A type allocated in many classes (an
 * array's) finds its pools in the table without the lock. */
static uint32_t resolvePool(struct __weavec_rt_type *type, unsigned c) {
  const uint64_t cached = __atomic_load_n(&type->cache, __ATOMIC_RELAXED);
  uint32_t pool;
  if ((uint32_t)(cached >> 32) == c + 1)
    return (uint32_t)cached;
  pool = lookPool(type->key, c);
  if (pool == 0)
    pool = findPool(type->key, type->holds, c);
  if (pool != 0)
    __atomic_store_n(&type->cache, (uint64_t)(c + 1) << 32 | pool,
                     __ATOMIC_RELAXED);
  return pool;
}

static inline __attribute__((always_inline)) SlotRef
refOfEntry(uint64_t entry) {
  SlotRef ref;
  ref.region = entryRegion(entry);
  ref.slot = entrySlot(entry);
  ref.base = regionStart(ref.region) +
             (uintptr_t)ref.slot * __weavec_rt_heap.table[ref.region].size;
  return ref;
}

static void addPooled(intptr_t bytes) {
  (void)__atomic_add_fetch(&pooledBytes, (size_t)bytes, __ATOMIC_RELAXED);
}

/* The most the heap held live, for the pools' budget. */
static size_t peakLive;

/* Moves `n` claimed slots into pool `index`, or into the quarantine those
 * that would take the pools past the larger of the quarantine's budget and
 * the most the heap held live (RFC 0048 section 8: a program that frees
 * what it built keeps its slots for the next build, as an allocator's free
 * lists do, instead of waiting for a sweep). */
static void givePooled(uint32_t index, const uint64_t *slots, unsigned n) {
  Pool *pool = &pools[index - 1];
  const size_t slotBytes = __weavec_rt_heap.table[pool->cls].size;
  const size_t live = liveNow();
  unsigned kept = 0;
  unsigned i;
  if (live > __atomic_load_n(&peakLive, __ATOMIC_RELAXED))
    __atomic_store_n(&peakLive, live, __ATOMIC_RELAXED);
  take(&pool->lock);
  if (__atomic_load_n(&pooledBytes, __ATOMIC_RELAXED) <=
      (quarantineBudget > peakLive ? quarantineBudget : peakLive)) {
    kept = PoolSlots - pool->count < n ? PoolSlots - pool->count : n;
    memcpy(slotsOfPool(index) + pool->count, slots, kept * sizeof(uint64_t));
    pool->count += kept;
  }
  give(&pool->lock);
  for (i = kept; i < n; ++i) {
    const SlotRef ref = refOfEntry(slots[i]);
    *poolOf(ref.region, ref.slot) = 0;
    addPooled(-(intptr_t)slotBytes);
    weavecRtCount(WeavecRtStatUnpooled);
    queueDead(ref, 0, 0);
  }
}

/* Takes up to `want` slots of pool `index`, the newest first; how many. */
static unsigned takePooled(uint32_t index, uint64_t *out, unsigned want) {
  Pool *pool = &pools[index - 1];
  unsigned n;
  if (__atomic_load_n(&pool->count, __ATOMIC_RELAXED) == 0)
    return 0;
  take(&pool->lock);
  n = pool->count < want ? pool->count : want;
  pool->count -= n;
  memcpy(out, slotsOfPool(index) + pool->count, n * sizeof(uint64_t));
  give(&pool->lock);
  return n;
}

static void foldPooled(ThreadCache *cache) {
  if (cache->pooledDelta != 0)
    addPooled(cache->pooledDelta);
  cache->pooledDelta = 0;
}

/*===-- A thread's entries (RFC 0055 section 4) -----------------------------===*/

/* The shared table of off entries: a thread without entries of its own
 * points to it, and nothing writes it (a take finds each entry empty, a
 * give full). */
static PoolEntry offEntries[PoolLimit + 1];

/* Each thread's entries, the slow paths' counts and the slots, in a block
 * of one reservation that the sweep does not read (its slots are in no
 * pool's sweep, and a stale copy of a slot's address must keep no block in
 * the quarantine). A block goes back to the free list when its thread
 * ends; a thread that finds none uses the off table. */
enum { EntryBlocks = 1024 };
static uintptr_t entryArea;
static size_t entryBlockBytes;
static uint32_t entryBump;
static uint32_t entryFree[EntryBlocks];
static uint32_t entryFreeCount;
static WeavecRtLock entryLock;

static size_t entriesBytes(void) {
  return (sizeof(PoolEntry) + sizeof(uint32_t)) * (PoolLimit + 1);
}

static void takeEntries(ThreadCache *cache) {
  uint32_t block = 0;
  uintptr_t at;
  cache->entries = offEntries;
  cache->held = NULL;
  cache->poolSlots = NULL;
  cache->entriesOn = 0;
  cache->entryBlock = 0;
  weavecRtLock(&entryLock);
  if (entryArea == 0) {
    const size_t bytes =
        entriesBytes() + sizeof(PoolSlot) * PoolCacheSlots * (PoolLimit + 1);
    void *map;
    entryBlockBytes = (bytes + pageBytes - 1) & ~(pageBytes - 1);
    map = mmap(NULL, entryBlockBytes * EntryBlocks, PROT_READ | PROT_WRITE,
               MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    entryArea = map == MAP_FAILED ? 1 : (uintptr_t)map;
    if (map != MAP_FAILED)
      weavecRtExcluded(map, entryBlockBytes * EntryBlocks);
  }
  if (entryArea != 1) {
    if (entryFreeCount != 0)
      block = entryFree[--entryFreeCount] + 1;
    else if (entryBump < EntryBlocks)
      block = ++entryBump;
  }
  weavecRtUnlock(&entryLock);
  if (block == 0)
    return;
  at = entryArea + (uintptr_t)(block - 1) * entryBlockBytes;
  cache->entryBlock = block;
  cache->entries = (PoolEntry *)at;
  cache->held = (uint32_t *)(at + sizeof(PoolEntry) * (PoolLimit + 1));
  cache->poolSlots = (PoolSlot *)(at + entriesBytes());
}

/* A cache's block back to the free list, its entries and counts zeroed, so
 * that the next thread's start off. (Its slots were flushed; what is left of
 * them is written before it is read.) After a thread that used many pools a
 * fresh mapping gives the memory back. */
static void giveEntries(ThreadCache *cache) {
  enum { FewPools = 64 };
  const unsigned block = cache->entryBlock;
  if (block == 0)
    return;
  if (cache->usedPools <= FewPools) {
    memset(cache->entries, 0, (cache->usedPools + 1) * sizeof(PoolEntry));
    memset(cache->held, 0, (cache->usedPools + 1) * sizeof(uint32_t));
  }
  cache->entries = offEntries;
  cache->entryBlock = 0;
  if (cache->usedPools > FewPools &&
      mmap((void *)(entryArea + (uintptr_t)(block - 1) * entryBlockBytes),
           entryBlockBytes, PROT_READ | PROT_WRITE,
           MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1,
           0) == MAP_FAILED)
    return;
  weavecRtLock(&entryLock);
  entryFree[entryFreeCount++] = block - 1;
  weavecRtUnlock(&entryLock);
}

/* RFC 0050 section 3.1 (D3): in a fast program a slot that safe code
 * releases into its pool keeps the shadow of the object it held, so that
 * its next object of the same size writes none; the slot's word says
 * released. RFC 0055 section 2 (D2): a program with a verify unit marks it
 * released, so that the monitors see it; a program of fast and checked
 * units keeps it whichever language released it (RFC 0058 section 9: a
 * pooled slot is a block nobody referenced). */
static inline int keepsShadow(void) {
  return weavecRtFastProgram && !weavecRtTestsReleased;
}

/* RFC 0055 section 4: whether the threads' entries are on. In a fast
 * program that keeps its pooled slots' shadow, records no heap stacks and
 * counts nothing, the common case of a typed allocation is one pop from the
 * thread's entry for its pool and one stored word, and of its release a
 * compared and stored word, the object zeroed and one push; everything
 * else takes the slow paths, which keep the thread's slots in `held` while
 * this is false (the entries stay off). */
int weavecRtForeign;

static inline int shortPaths(void) {
  return keepsShadow() && !weavecRtHeapStacks && !weavecRtStatsOn &&
         !weavecRtForeign && slotPools != NULL &&
         __weavec_rt_heap.marks != 0;
}

/* The room of a thread's entry for pool `index`: 128 slots, or as many as
 * hold 256 KiB (PoolCacheBytes), at least 4, so that a thread keeps no more of a large
 * class's free slots than of a small one's bytes. A refill and a flush move
 * half. */
static inline unsigned entryRoom(uint32_t index) {
  const size_t fit =
      PoolCacheBytes / __weavec_rt_heap.table[pools[index - 1].cls].size;
  return fit >= PoolCacheSlots ? PoolCacheSlots : fit < 4 ? 4 : (unsigned)fit;
}

/* The slow paths' count of a cache's free slots of pool `index`: its
 * entry's while the short paths are on (an entry the thread had not used
 * gets its room), else `held`'s. The entries are turned on, or off, here:
 * a thread's first slow pool operation after the program's state changed
 * moves every count over. */
static uint32_t *entryCount(ThreadCache *cache, uint32_t index) {
  const int on = shortPaths();
  if (index > cache->usedPools)
    cache->usedPools = index;
  if (on != (int)cache->entriesOn) {
    uint32_t i;
    for (i = 1; i <= cache->usedPools; ++i) {
      PoolEntry *entry = &cache->entries[i];
      if (on) {
        if (cache->held[i] != 0) {
          entry->count = cache->held[i];
          entry->capacity = entryRoom(i);
          entry->slots = cache->poolSlots + (size_t)i * PoolCacheSlots;
          cache->held[i] = 0;
        }
      } else if (entry->capacity != 0) {
        cache->held[i] = entry->count;
        entry->count = 0;
        entry->capacity = 0;
      }
    }
    cache->entriesOn = (unsigned)on;
  }
  if (!on)
    return &cache->held[index];
  if (cache->entries[index].capacity == 0) {
    cache->entries[index].slots =
        cache->poolSlots + (size_t)index * PoolCacheSlots;
    cache->entries[index].capacity = entryRoom(index);
  }
  return &cache->entries[index].count;
}

void weavecRtSettleEntries(void) {
  ThreadCache *self = ownCache();
  if (self != NULL && self->poolSlots != NULL && self->depth == 0)
    (void)entryCount(self, 1);
}

static inline PoolSlot *slotsOfEntry(ThreadCache *cache, uint32_t index) {
  return cache->poolSlots + (size_t)index * PoolCacheSlots;
}

/* A free slot of a shared list (slotEntry with the size of the shadow it
 * keeps) as an entry names it, and the shared form of `ref` keeping the
 * shadow of `size` + 1 bytes (0: none). */
static inline void unpackSlot(uint64_t shared, PoolSlot *slot) {
  const SlotRef ref = refOfEntry(shared);
  slot->base = ref.base;
  slot->word = &slotWords(ref.region)[ref.slot];
  slot->shared = shared;
}
static inline uint64_t packSlot(SlotRef ref, uint64_t shadow) {
  return slotEntry(ref.region, ref.slot, 1) | shadow << EntryShadowShift;
}
static unsigned takeInto(uint32_t index, PoolSlot *slots, unsigned want) {
  uint64_t shared[PoolCacheSlots / 2];
  const unsigned n = takePooled(index, shared, want);
  unsigned i;
  for (i = 0; i < n; ++i)
    unpackSlot(shared[i], &slots[i]);
  return n;
}

/* Gives `n` of a thread's free slots of pool `index` to its shared list,
 * counted in bulk (H6). With `check`, a slot that is not one of the pool's
 * (a cache a fork copied mid-push) is left. */
static void flushSlots(ThreadCache *cache, uint32_t index,
                       const PoolSlot *slots, unsigned n, int check) {
  const size_t slotBytes = __weavec_rt_heap.table[pools[index - 1].cls].size;
  uint64_t shared[PoolCacheSlots];
  unsigned kept = 0;
  unsigned i;
  for (i = 0; i < n && !check; ++i)
    shared[kept++] = slots[i].shared;
  for (i = 0; i < n && check; ++i) {
    const uintptr_t base = slots[i].base;
    SlotRef ref;
    if (!inArena(base))
      continue;
    ref = slotOf(base);
    if (ref.base != base || ref.region >= __weavec_rt_heap.regions ||
        ref.slot >= regionState[ref.region].bump ||
        wordOf(ref) != ClaimedWord || *poolOf(ref.region, ref.slot) != namedPool(index))
      continue;
    shared[kept++] = slots[i].shared;
  }
  if (kept != 0)
    givePooled(index, shared, kept);
  cache->liveDelta -= (intptr_t)(slotBytes * n);
  cache->pooledDelta += (intptr_t)(slotBytes * kept);
}

static void flushPools(ThreadCache *cache, int check) {
  uint32_t i;
  if (cache->poolSlots != NULL)
    for (i = 1; i <= cache->usedPools; ++i) {
      uint32_t *count = cache->entriesOn ? &cache->entries[i].count
                                         : &cache->held[i];
      if (*count != 0) {
        flushSlots(cache, i, slotsOfEntry(cache, i), *count, check);
        *count = 0;
      }
    }
  foldLive(cache);
  foldPooled(cache);
}

/* RFC 0055 section 4: slots of class `c` that join pool `index` (of
 * `type`) at once, into a thread's entry whose pool's shared list is empty:
 * zeroed whole when they were used before, released into the pool (their
 * word says so), with their pool and type written once (H1). The shadow of
 * each is written when it is first taken. How many. */
static unsigned joinPool(uint32_t index, unsigned c, uint32_t typeIndex,
                         PoolSlot *slots, unsigned want) {
  const size_t slotBytes = __weavec_rt_heap.table[c].size;
  uint64_t fresh[PoolCacheSlots / 2];
  const unsigned n = popClass(c, fresh, want);
  unsigned i;
  for (i = 0; i < n; ++i) {
    const SlotRef ref = refOfEntry(fresh[i]);
    if ((fresh[i] & 1) != 0)
      zeroFill(ref.base, slotBytes);
    storeWord(&slotWords(ref.region)[ref.slot], ClaimedWord);
    *poolOf(ref.region, ref.slot) = namedPool(index);
    if (slotTypes != NULL)
      __atomic_store_n(typeOf(ref.region, ref.slot), typeIndex,
                       __ATOMIC_RELAXED);
    if (allocStacks != NULL)
      *allocStackOf(ref.region, ref.slot) = 0;
    /* (The newest last, so that slots are handed out in address order.) */
    slots[n - 1 - i].base = ref.base;
    slots[n - 1 - i].word = &slotWords(ref.region)[ref.slot];
    slots[n - 1 - i].shared = packSlot(ref, 0);
  }
  return n;
}

/* The index + 1 of `type`'s layout in the table of types, or 0. */
static uint32_t typeIndexOf(struct __weavec_rt_type *type) {
  uint32_t index = (uint32_t)__atomic_load_n(&type->type, __ATOMIC_RELAXED);
  if (index == 0 && type->layout != NULL) {
    index = weavecRtTypeIndex(type->layout);
    __atomic_store_n(&type->type, (uint64_t)index, __ATOMIC_RELAXED);
  }
  return index;
}

/* An allocation of class `c` from pool `index`; null when it is empty. */
static void *poolAlloc(uint32_t index, unsigned c, size_t size, unsigned form,
                       uint32_t stack, struct __weavec_rt_type *type) {
  ThreadCache *cache = cacheFor(c);
  const size_t slotBytes = __weavec_rt_heap.table[c].size;
  uint64_t taken;
  if (cache != NULL && cache->poolSlots != NULL) {
    uint32_t *count = entryCount(cache, index);
    PoolSlot *slots = slotsOfEntry(cache, index);
    if (*count == 0) {
      const unsigned pooled = takeInto(index, slots, entryRoom(index) / 2);
      unsigned n = pooled;
      /* (A pool that grows takes fresh slots by the half entry, not one at
       * a time.) */
      if (n == 0 && shortPaths())
        n = joinPool(index, c, typeIndexOf(type), slots, entryRoom(index) / 2);
      if (n == 0)
        return NULL;
      *count = n;
      /* (H6: a thread's free slots count as live.) */
      cache->liveDelta += (intptr_t)(slotBytes * n);
      cache->pooledDelta -= (intptr_t)(slotBytes * pooled);
      if (cache->liveDelta >= FoldBytes)
        foldLive(cache);
      if (cache->pooledDelta <= -(intptr_t)FoldBytes)
        foldPooled(cache);
    }
    taken = slots[--*count].shared;
  } else {
    if (takePooled(index, &taken, 1) == 0)
      return NULL;
    addLive((intptr_t)slotBytes);
    addPooled(-(intptr_t)slotBytes);
  }
  weavecRtCount(WeavecRtStatAllocations);
  weavecRtCount(WeavecRtStatTyped);
  /* (Its bytes were zeroed when it was released.) */
  return makeLive(taken & ~(uint64_t)1, size, slotBytes, form, stack);
}

/* The object of `size` bytes at `base` zeroed: a small one's granules by
 * stores (no loop, which the compiler would make a call to memset of, and
 * no call, so that the short path keeps no frame). */
static __attribute__((noinline)) void zeroLarge(uintptr_t base, size_t size) {
  zeroFill(base, size);
}
static inline __attribute__((always_inline)) void zeroObject(uintptr_t base,
                                                             size_t size) {
  uint64_t *word = (uint64_t *)base;
  switch ((size + 15) >> 4) {
  case 8:
    word[14] = word[15] = 0;
    __attribute__((fallthrough));
  case 7:
    word[12] = word[13] = 0;
    __attribute__((fallthrough));
  case 6:
    word[10] = word[11] = 0;
    __attribute__((fallthrough));
  case 5:
    word[8] = word[9] = 0;
    __attribute__((fallthrough));
  case 4:
    word[6] = word[7] = 0;
    __attribute__((fallthrough));
  case 3:
    word[4] = word[5] = 0;
    __attribute__((fallthrough));
  case 2:
    word[2] = word[3] = 0;
    __attribute__((fallthrough));
  case 1:
    word[0] = word[1] = 0;
    __attribute__((fallthrough));
  case 0:
    break;
  default:
    zeroLarge(base, size);
    break;
  }
}

/* The claimed slot `ref` of class `c`, whose object had `size` bytes, into
 * pool `index`: released (its word says so, and a second release is a
 * double free), zeroed, so that a stale pointer to it reads an empty object
 * and nothing it held is kept by a sweep, and handed to the next allocation
 * of its type and class. */
static void poolRelease(SlotRef ref, unsigned c, uint32_t index, size_t size) {
  ThreadCache *cache = cacheFor(c);
  const size_t slotBytes = __weavec_rt_heap.table[c].size;
  const int keep = keepsShadow();
  PoolSlot slot;
  zeroObject(ref.base, size);
  if (!keep)
    shadowDead(ref.base, slotBytes);
  weavecRtCount(WeavecRtStatPooled);
  slot.base = ref.base;
  slot.word = &slotWords(ref.region)[ref.slot];
  slot.shared = packSlot(ref, keep && size < EntryShadowLimit ? size + 1 : 0);
  if (cache == NULL || cache->poolSlots == NULL) {
    addPooled((intptr_t)slotBytes);
    addLive(-(intptr_t)slotBytes);
    givePooled(index, &slot.shared, 1);
    return;
  }
  {
    uint32_t *count = entryCount(cache, index);
    PoolSlot *slots = slotsOfEntry(cache, index);
    const unsigned room = entryRoom(index);
    if (*count >= room) {
      flushSlots(cache, index, slots, *count - room / 2, 0);
      memmove(slots, slots + (*count - room / 2), room / 2 * sizeof(PoolSlot));
      *count = room / 2;
      if (cache->liveDelta <= -(intptr_t)FoldBytes)
        foldLive(cache);
      if (cache->pooledDelta >= (intptr_t)FoldBytes)
        foldPooled(cache);
    }
    slots[(*count)++] = slot;
  }
}

/* RFC 0055 section 5: the short paths. Either returns null (0) for the
 * slow path, which is RFC 0050's, when anything is to be checked, reported,
 * counted or moved: a site whose record names another class's pool, a
 * thread without its cache, or inside the allocator (a signal handler's
 * call), an entry that is off, empty or full, a word that is not the live
 * word the release expects. */
/* The slot at `base`, live with an object of `size` bytes whose shadow its
 * last object's was not. */
static __attribute__((noinline, returns_nonnull)) void *
takeShadow(uintptr_t base, size_t size) {
  shadowLive(base, size, __weavec_rt_heap.table[slotOf(base).region].size);
  return (void *)base;
}

static inline __attribute__((always_inline)) void *
poolTake(size_t size, unsigned form, struct __weavec_rt_type *type) {
  const uint64_t cached = __atomic_load_n(&type->cache, __ATOMIC_RELAXED);
  const unsigned c = classFor(size);
  ThreadCache *self;
  PoolEntry *entry;
  PoolSlot *slot;
  uint32_t index;
  uint32_t count;
  /* (A type allocated in many classes, an array's, finds the pool of this
   * one in the table without the lock.) */
  index = (uint32_t)(cached >> 32) == c + 1 ? (uint32_t)cached
                                             : lookPool(type->key, c);
  /* (0, or one whose slots wait, RFC 0068 section 1.) */
  if (index - 1 >= PoolLimit ||
      !__atomic_load_n(&cacheKeyReady, __ATOMIC_RELAXED))
    return NULL;
  self = (ThreadCache *)cacheValue();
  if ((uintptr_t)self <= (uintptr_t)CacheGone || self->depth != 0)
    return NULL;
  entry = &self->entries[index];
  count = entry->count;
  if (count == 0)
    return NULL;
  slot = &entry->slots[count - 1];
  entry->count = count - 1;
  storeWord(slot->word, liveWord(size, form));
  /* (H5: a slot whose last object had another size, an array's or a
   * string's, takes the shadow of this one.) */
  if (__builtin_expect(entryShadow(slot->shared) != size + 1, 0))
    return takeShadow(slot->base, size);
  return (void *)slot->base;
}

static inline __attribute__((always_inline)) int
poolGive(void *p, unsigned form, size_t bytes,
         const struct __weavec_rt_site *site) {
  const uintptr_t address = (uintptr_t)p;
  ThreadCache *self;
  PoolEntry *entry;
  PoolSlot *slot;
  SlotRef ref;
  uint32_t *word;
  uint32_t value;
  uint32_t index;
  uint32_t count;
  size_t size;
  if (site == NULL || (site->flags & WeavecRtSiteTyped) == 0 ||
      !inArena(address))
    return 0;
  ref = slotOf(address);
  word = &slotWords(ref.region)[ref.slot];
  value = loadWord(word);
  size = weavecRtLiveSize(value);
  if (ref.base != address ||
      (value & ((1U << WeavecRtLiveShift) - 1)) !=
          ((form << WeavecRtWordShift) | WeavecRtLive) ||
      (bytes != SIZE_MAX && bytes != size))
    return 0;
  /* (No table of the slots' pools, which could not be mapped: no pools.) */
  if (slotPools == NULL)
    return 0;
  index = *poolOf(ref.region, ref.slot);
  /* (0, or one whose slots wait, RFC 0068 section 1.) */
  if (index - 1 >= PoolLimit ||
      !__atomic_load_n(&cacheKeyReady, __ATOMIC_RELAXED))
    return 0;
  self = (ThreadCache *)cacheValue();
  if ((uintptr_t)self <= (uintptr_t)CacheGone || self->depth != 0)
    return 0;
  /* RFC 0062 section 4: nor is one that a caller may borrow. */
  if (__builtin_expect((__weavec_rt_held.types | __weavec_rt_held.globals) != 0,
                       0) &&
      heldPool(index))
    return 0;
  entry = &self->entries[index];
  count = entry->count;
  if (count == entry->capacity)
    return 0;
  /* RFC 0058 section 7: a referenced block is the slow path's. */
  if (referencedMapped(address, size))
    return 0;
  /* (No compare-and-swap, D4: two threads that release one block at the
   * same instant may both push it; Safe C++'s thread rules reject such a
   * program, and the slot stays memory of its type, Y2.) */
  ++__weavec_rt_held.ended;
  storeWord(word, ClaimedWord);
  zeroObject(address, size);
  slot = &entry->slots[count];
  slot->base = address;
  slot->word = word;
  slot->shared = packSlot(ref, size + 1);
  entry->count = count + 1;
  return 1;
}

/* RFC 0055 section 4: refill and flush, with the thread's depth raised
 * around the pool's lock as the allocator's own paths raise it. Each says
 * whether it moved slots. */
static int refillEntry(ThreadCache *self, size_t size,
                       struct __weavec_rt_type *type) {
  const unsigned c = classFor(size);
  const size_t slotBytes =
      c < cachedClasses ? __weavec_rt_heap.table[c].size : 0;
  PoolEntry *entry;
  unsigned pooled;
  unsigned n;
  uint32_t index;
  if (self->depth != 0 || !self->entriesOn || c >= cachedClasses ||
      !shortPaths())
    return 0;
  index = resolvePool(type, c);
  if (index - 1 >= PoolLimit)
    return 0;
  entry = &self->entries[index];
  if (entry->capacity == 0 || entry->count != 0)
    return 0;
  ++self->depth;
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  pooled = takeInto(index, entry->slots, entry->capacity / 2);
  n = pooled != 0 ? pooled
                  : joinPool(index, c, typeIndexOf(type), entry->slots,
                             entry->capacity / 2);
  entry->count = n;
  /* (H6: a thread's free slots count as live.) */
  self->liveDelta += (intptr_t)(slotBytes * n);
  self->pooledDelta -= (intptr_t)(slotBytes * pooled);
  if (self->liveDelta >= FoldBytes)
    foldLive(self);
  if (self->pooledDelta <= -(intptr_t)FoldBytes)
    foldPooled(self);
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  if (--self->depth == 0 && self->deferredCount != 0)
    releaseDeferred(self);
  return n != 0;
}

static int flushEntry(ThreadCache *self, void *p,
                      const struct __weavec_rt_site *site) {
  const uintptr_t address = (uintptr_t)p;
  PoolEntry *entry;
  SlotRef ref;
  uint32_t index;
  if (site == NULL || (site->flags & WeavecRtSiteTyped) == 0 ||
      !inArena(address) || self->depth != 0 || !self->entriesOn ||
      !shortPaths())
    return 0;
  ref = slotOf(address);
  index = *poolOf(ref.region, ref.slot);
  if (index - 1 >= PoolLimit)
    return 0;
  entry = &self->entries[index];
  if (entry->capacity == 0 || entry->count != entry->capacity)
    return 0;
  ++self->depth;
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  {
    /* (The newest half stays; an odd room gives the larger half.) */
    const unsigned kept = entry->capacity / 2;
    const unsigned given = entry->capacity - kept;
    flushSlots(self, index, entry->slots, given, 0);
    memmove(entry->slots, entry->slots + given, kept * sizeof(PoolSlot));
    entry->count = kept;
  }
  if (self->liveDelta <= -(intptr_t)FoldBytes)
    foldLive(self);
  if (self->pooledDelta >= (intptr_t)FoldBytes)
    foldPooled(self);
  __atomic_signal_fence(__ATOMIC_SEQ_CST);
  if (--self->depth == 0 && self->deferredCount != 0)
    releaseDeferred(self);
  return 1;
}

/* An allocation of `type`: from its pool, else a slot as any other that
 * then belongs to the pool. An over-aligned or huge block is not typed. */
static void *typedBlock(size_t size, unsigned form,
                        struct __weavec_rt_type *type, uint32_t stack) {
  unsigned c;
  uint32_t index;
  void *block;
  if (!weavecRtInitialize() || slotPools == NULL)
    return allocate(size, 0, form, stack);
  c = classFor(size);
  if (c >= __weavec_rt_heap.classes)
    return allocate(size, 0, form, stack);
  index = resolvePool(type, c);
  if (index == 0)
    return allocate(size, 0, form, stack);
  block = poolAlloc(index, c, size, form, stack, type);
  if (block != NULL)
    return block;
  block = allocate(size, 0, form, stack);
  if (block != NULL && inArena((uintptr_t)block)) {
    const SlotRef ref = slotOf((uintptr_t)block);
    *poolOf(ref.region, ref.slot) = namedPool(index);
    weavecRtCount(WeavecRtStatTyped);
  }
  return block;
}

/* RFC 0054 section 1.2: a typed block also records its type, which a
 * pooled slot keeps from one object of its pool to the next. */
static void *typedAllocate(size_t size, unsigned form,
                           struct __weavec_rt_type *type, uint32_t stack) {
  void *block = typedBlock(size, form, type, stack);
  if (block != NULL)
    __weavec_rt_note_type(block, type);
  return block;
}

/* RFC 0055 section 3 (D3): a fast unit's `realloc`. A block that moves to
 * another class keeps its type: a pooled one comes from the pool of its
 * key in the new class and the old slot goes back to its pool (a typed
 * site's release) or out of it; one of no pool but a recorded type is
 * untyped with that record; a null or untyped one takes the site's type.
 * A block that stays in its class, or that is not the arena's, is
 * `realloc_at`'s. */
void *weavecRtReallocTyped(void *p, size_t size, struct __weavec_rt_type *type,
                           const struct __weavec_rt_site *site) {
  const uintptr_t address = (uintptr_t)p;
  struct __weavec_rt_type own = {0, 0, NULL, 0, UINT64_MAX};
  struct __weavec_rt_type *as = type;
  uint32_t recorded = 0;
  SlotRef ref;
  uint32_t value;
  size_t old;
  void *moved;
  if (p == NULL)
    return type != NULL ? weavecRtAllocTyped(size, WeavecRtFormMalloc, type)
                        : __weavec_rt_alloc(size, 0);
  if (!inArena(address))
    return weavecRtReallocAt(p, size, site);
  ref = slotOf(address);
  value = wordOf(ref);
  /* (What is wrong with the block, `realloc_at` reports.) */
  if (ref.base != address || (value & WeavecRtWordState) != WeavecRtLive ||
      (weavecRtLiveForm(value) != WeavecRtFormMalloc &&
       weavecRtLiveForm(value) != WeavecRtFormAny) ||
      classFor(size) == regionClass[ref.region])
    return weavecRtReallocAt(p, size, site);
  old = weavecRtLiveSize(value);
  if (slotTypes != NULL)
    recorded = __atomic_load_n(typeOf(ref.region, ref.slot), __ATOMIC_RELAXED);
  if (slotPools != NULL && *poolOf(ref.region, ref.slot) != 0) {
    const Pool *pool = &pools[(*poolOf(ref.region, ref.slot) & ~PoolWaits) - 1];
    if (type == NULL || type->key != pool->key) {
      own.key = pool->key;
      own.holds = pool->holds;
      own.type = recorded;
      as = &own;
    }
  } else if (recorded != 0 || type == NULL) {
    as = NULL;
  }
  moved = as != NULL ? weavecRtAllocTyped(size, WeavecRtFormMalloc, as)
                     : __weavec_rt_alloc(size, 0);
  if (moved == NULL)
    return NULL;
  memcpy(moved, p, old < size ? old : size);
  /* The old block's record of its type, which the site's never changes. */
  if (recorded != 0)
    weavecRtSetBlockType((uintptr_t)moved, recorded);
  weavecRtReleaseForm(p, WeavecRtFormMalloc, SIZE_MAX, NULL, site);
  return moved;
}

/* RFC 0055 section 7: the entry points a fast unit calls. */
static __attribute__((noinline)) void *
takeSlow(size_t size, struct __weavec_rt_type *type, unsigned how) {
  const unsigned form = how & WeavecRtHowForm;
  if (form == WeavecRtFormMalloc)
    return __weavec_rt_alloc_typed(size, form, type);
  return __weavec_rt_new_typed(
      size, type,
      (form == WeavecRtFormNewArray ? WeavecRtNewArray : 0U) |
          ((how & WeavecRtHowNothrow) != 0 ? WeavecRtNewNothrow : 0U));
}

void *__weavec_rt_take(size_t size, struct __weavec_rt_type *type,
                       unsigned how) {
  void *block = poolTake(size, how & WeavecRtHowForm, type);
  if (__builtin_expect(block != NULL, 1))
    return block;
  return takeSlow(size, type, how);
}

static __attribute__((noinline)) void
giveSlow(void *p, size_t size, unsigned how,
         const struct __weavec_rt_site *site) {
  switch (how & WeavecRtHowForm) {
  case WeavecRtFormNew:
    if (size == SIZE_MAX)
      __weavec_rt_delete_at(p, site);
    else
      __weavec_rt_delete_sized_at(p, size, site);
    return;
  case WeavecRtFormNewArray:
    if (size == SIZE_MAX)
      __weavec_rt_delete_array_at(p, site);
    else
      __weavec_rt_delete_array_sized_at(p, size, site);
    return;
  default:
    __weavec_rt_free_at(p, site);
    return;
  }
}

void __weavec_rt_give(void *p, size_t size, unsigned how,
                      const struct __weavec_rt_site *site) {
  if (__builtin_expect(poolGive(p, how & WeavecRtHowForm, size, site), 1))
    return;
  giveSlow(p, size, how, site);
}

/* WEAVEC_RT_STATS=1: the pools made and the free bytes they hold. */
void weavecRtPoolStats(size_t *count, size_t *bytes) {
  *count = __atomic_load_n(&poolCount, __ATOMIC_ACQUIRE);
  *bytes = __atomic_load_n(&pooledBytes, __ATOMIC_RELAXED);
}

/*===-- Types (RFC 0054 section 1.2) ---------------------------------------===*/

static void writeBlockType(uintptr_t base, uint32_t type) {
  if (inArena(base)) {
    const SlotRef ref = slotOf(base);
    if (slotTypes != NULL && ref.base == base)
      __atomic_store_n(typeOf(ref.region, ref.slot), type, __ATOMIC_RELAXED);
    return;
  }
  take(&hugeLock);
  if (maybeHuge(base) && hugeIndex(base) >= 0 &&
      hugeBlocks[hugeIndex(base)].base == base)
    hugeBlocks[hugeIndex(base)].type = type;
  give(&hugeLock);
}

/* (RFC 0056 amendment 69: what a function was told of the block before, with
 * another type or none, is asked again.) */
void weavecRtSetBlockType(uintptr_t base, uint32_t type) {
  ++__weavec_rt_held.ended;
  writeBlockType(base, type);
}

/* (A pool's slot keeps the type it was written once with: the block leaves its
 * pool, and is released as one that was never in it.) */
void weavecRtRetypeBlock(uintptr_t base, uint32_t type) {
  if (inArena(base) && slotPools != NULL) {
    const SlotRef ref = slotOf(base);
    if (ref.base == base)
      __atomic_store_n(poolOf(ref.region, ref.slot), 0, __ATOMIC_RELAXED);
  }
  weavecRtSetBlockType(base, type);
}

void __weavec_rt_note_type(const void *block, struct __weavec_rt_type *type) {
  uint32_t index;
  if (block == NULL || type == NULL)
    return;
  index = typeIndexOf(type);
  if (index != 0)
    writeBlockType((uintptr_t)block, index);
}

/*===-- Reports ------------------------------------------------------------===*/

int weavecRtInLiveBlock(uintptr_t address) {
  if (!inArena(address))
    return 0;
  const SlotRef ref = slotOf(address);
  const uint32_t word = wordOf(ref);
  return (word & WeavecRtWordState) == WeavecRtLive &&
         address - ref.base <= weavecRtLiveSize(word);
}

/* RFC 0035 amendment 19: set once the program poisoned bytes (a container's
 * unused capacity too) of a block in the region. */
static unsigned char poisonedRegions[WeavecRtRegionCount];

void weavecRtPoisonsIn(uintptr_t begin, uintptr_t end) {
  if (begin >= end)
    return;
  if (inArena(begin) && inArena(end - 1)) {
    const unsigned last =
        (unsigned)((end - 1 - __weavec_rt_heap.base) >> __weavec_rt_heap.shift);
    unsigned region =
        (unsigned)((begin - __weavec_rt_heap.base) >> __weavec_rt_heap.shift);
    for (; region <= last; ++region)
      if (!__atomic_load_n(&poisonedRegions[region], __ATOMIC_RELAXED))
        __atomic_store_n(&poisonedRegions[region], 1, __ATOMIC_SEQ_CST);
    return;
  }
  if (begin == __atomic_load_n(&lastPoisoned, __ATOMIC_ACQUIRE) ||
      end <= __atomic_load_n(&hugeLow, __ATOMIC_RELAXED) ||
      begin >= __atomic_load_n(&hugeHigh, __ATOMIC_RELAXED))
    return;
  take(&hugeLock);
  {
    size_t i;
    for (i = 0; i < hugeCount; ++i)
      if (hugeBlocks[i].map < end &&
          begin < hugeBlocks[i].map + hugeBlocks[i].mapBytes)
        hugeBlocks[i].poisoned = 1;
    __atomic_store_n(&lastPoisoned, begin, __ATOMIC_RELEASE);
  }
  give(&hugeLock);
}

int weavecRtInOneBlock(uintptr_t address, uint64_t n) {
  if (inArena(address)) {
    const SlotRef ref = slotOf(address);
    if (__atomic_load_n(&poisonedRegions[ref.region], __ATOMIC_ACQUIRE))
      return 0;
    const uint32_t word = wordOf(ref);
    const uint64_t size = weavecRtLiveSize(word);
    return (word & WeavecRtWordState) == WeavecRtLive &&
           address - ref.base <= size && n <= size - (address - ref.base);
  }
  {
    HugeBlock block;
    return hugeFind(address, &block) && block.dead == 0 && !block.mapping &&
           !block.poisoned && address >= block.base && address - block.base <= block.size &&
           n <= block.size - (address - block.base);
  }
}

uintptr_t weavecRtHeapSlotEnd(uintptr_t address) {
  if (inArena(address)) {
    const SlotRef ref = slotOf(address);
    return ref.base + __weavec_rt_heap.table[ref.region].size;
  }
  return 0;
}

struct weavecRtHeapObject weavecRtHeapObjectAt(uintptr_t address) {
  struct weavecRtHeapObject object = {0, 0, 0, 0, 0, 0, 0, 0, 0};
  if (inArena(address)) {
    const SlotRef ref = slotOf(address);
    const uint32_t word = wordOf(ref);
    object.found = (word & WeavecRtWordState) != WeavecRtNever;
    object.live = (word & WeavecRtWordState) == WeavecRtLive;
    object.base = ref.base;
    /* A released slot: its whole extent. */
    object.size = object.live ? weavecRtLiveSize(word)
                              : __weavec_rt_heap.table[ref.region].size;
    object.form = object.live ? weavecRtLiveForm(word) : 0;
    if (object.found && allocStacks != NULL)
      object.allocated = *allocStackOf(ref.region, ref.slot);
    if (object.found && slotTypes != NULL)
      object.type =
          __atomic_load_n(typeOf(ref.region, ref.slot), __ATOMIC_RELAXED);
    /* RFC 0040 section 3: a released block's record. */
    if (object.found && !object.live && releaseRecords != NULL) {
      const uint32_t *record = releaseRecordOf(ref.region, ref.slot);
      object.released = record[0];
      if (record[1] != 0 && record[1] <= object.size)
        object.size = record[1];
    }
    return object;
  }
  {
    HugeBlock block;
    if (hugeFind(address, &block)) {
      object.found = 1;
      object.live = block.dead == 0;
      object.base = block.base;
      object.size = block.size;
      object.form = block.form;
      object.allocated = block.allocated;
      object.released = block.released;
      object.type = block.type;
      object.mapping = block.mapping;
    }
  }
  return object;
}

/* (Most blocks have a type already: nothing more is asked of them.) */
void __weavec_rt_opens(const void *address,
                       const struct __weavec_rt_layout *type) {
  if (inArena((uintptr_t)address) && slotTypes != NULL) {
    const SlotRef ref = slotOf((uintptr_t)address);
    if (__atomic_load_n(typeOf(ref.region, ref.slot), __ATOMIC_RELAXED) != 0)
      return;
  }
  weavecRtOpens(address, type);
}

uint32_t weavecRtTypeOfWhole(uintptr_t address, uint64_t *size) {
  if (__builtin_expect(inArena(address) && slotTypes != NULL, 1)) {
    const SlotRef ref = slotOf(address);
    const uint32_t word = wordOf(ref);
    if (ref.base == address && (word & WeavecRtWordState) == WeavecRtLive) {
      *size = weavecRtLiveSize(word);
      return __atomic_load_n(typeOf(ref.region, ref.slot), __ATOMIC_RELAXED);
    }
  }
  return 0;
}

/*===-- Found bounds (RFC 0056 section 7) ----------------------------------===*/

/* A live slot of a type, or of no type and an element whose size is no power
 * of two: what the question's last general answers say of the slot's type.
 * No lock and no counter; everything else is the general path's. */
static __attribute__((noinline)) struct __weavec_rt_bounds
boundInTyped(uintptr_t address, const struct __weavec_rt_layout *element,
             struct __weavec_rt_question *question) {
  const SlotRef ref = slotOf(address);
  const uint32_t word = wordOf(ref);
  const uint32_t type =
      __atomic_load_n(typeOf(ref.region, ref.slot), __ATOMIC_RELAXED);
  /* (An element of no bytes, a GNU C empty struct's, is the general
   * path's: no whole number of them makes a block.) */
  if (!weavecRtStatsOn && element->size != 0 &&
      (word & WeavecRtWordState) == WeavecRtLive) {
    /* (A block with no type is whole elements on the pointer's
     * alignment, whatever the element.) */
    if (type == 0 ||
        type == __atomic_load_n(&question->type, __ATOMIC_RELAXED)) {
      const uint32_t size = weavecRtLiveSize(word);
      const uint32_t offset = (uint32_t)(address - ref.base);
      const uint32_t each = (uint32_t)element->size;
      if (offset <= size && offset % each == 0 && size % each == 0) {
        const struct __weavec_rt_bounds bounds = {ref.base, ref.base + size};
        return bounds;
      }
    }
    if (type != 0) {
      /* (The part of an object that the question's last answer was, at the
       * same offset of a block of the same type that is one object.) */
      uint64_t part = __atomic_load_n(&question->part, __ATOMIC_RELAXED);
      const uint64_t offset = address - ref.base;
      const struct __weavec_rt_layout *layout;
      /* (Or one that any question's was, amendment 73.) */
      if ((part & 0xFFFF) != 0 && offset <= 0xFFFF &&
          part >> 32 != (((uint64_t)type << 16) | offset)) {
        const struct weavecRtPart *kept =
            weavecRtPartFor(element, (type << 16) | (uint32_t)offset);
        const uint64_t other = __atomic_load_n(&kept->part, __ATOMIC_RELAXED);
        if ((__atomic_load_n(&kept->mixed, __ATOMIC_RELAXED) ^ other) ==
            (uint64_t)(uintptr_t)element)
          part = other;
      }
      if (offset <= 0xFFFF && part >> 32 == (((uint64_t)type << 16) | offset) &&
          (layout = weavecRtTypeLayout(type)) != NULL &&
          layout->size == weavecRtLiveSize(word)) {
        const struct __weavec_rt_bounds bounds = {
            ref.base + ((part >> 16) & 0xFFFF), ref.base + (part & 0xFFFF)};
        return bounds;
      }
      /* (Amendment 69: it was the flexible array member's, to the block's
       * end.) */
      if ((part & 0xFFFF) == 0 && part >> 48 == type &&
          (layout = weavecRtTypeLayout(type)) != NULL &&
          layout->size < weavecRtLiveSize(word) && element->size <= 0xFFFFFFFF) {
        const uint32_t first = (uint32_t)(part >> 16) & 0xFFFF;
        const uint32_t each = (uint32_t)element->size;
        const uint32_t held = weavecRtLiveSize(word) - first;
        const uint32_t past = (uint32_t)offset - first;
        if (offset >= first && past <= held &&
            (each == 1 || past % each == 0)) {
          const struct __weavec_rt_bounds bounds = {
              ref.base + first,
              ref.base + first + held - (each == 1 ? 0 : held % each)};
          return bounds;
        }
      }
    }
  }
  return weavecRtBoundSlow(address, element, question);
}

/* The short path: a live slot with no type, or whose type is the one the
 * question's last general answer gave the whole block for (an array of the
 * element's type, or bytes a plain scalar of the same size views), with the
 * pointer on an element boundary. It is a leaf, whose calls are its last
 * steps: it saves no register. */
struct __weavec_rt_bounds
__weavec_rt_bound(const void *pointer, const struct __weavec_rt_layout *element,
                  struct __weavec_rt_question *question) {
  const uintptr_t address = (uintptr_t)pointer;
  if (__builtin_expect(
          inArena(address) && slotTypes != NULL && element != NULL, 1)) {
    const SlotRef ref = slotOf(address);
    const uint32_t word = wordOf(ref);
    const uint32_t shift = (question->flags >> WeavecRtQuestionShift) & 0xFF;
    const uint32_t type =
        __atomic_load_n(typeOf(ref.region, ref.slot), __ATOMIC_RELAXED);
    if ((word & WeavecRtWordState) == WeavecRtLive && shift != 0 &&
        !weavecRtStatsOn &&
        (type == 0 ||
         type == __atomic_load_n(&question->type, __ATOMIC_RELAXED))) {
      const uint32_t size = weavecRtLiveSize(word);
      const uint32_t offset = (uint32_t)(address - ref.base);
      if (offset <= size &&
          ((offset | size) & ((1U << (shift - 1)) - 1)) == 0) {
        const struct __weavec_rt_bounds bounds = {ref.base, ref.base + size};
        return bounds;
      }
    }
    return boundInTyped(address, element, question);
  }
  return weavecRtBoundSlow(address, element, question);
}

/*===-- fork ----------------------------------------------------------------===*/

void weavecRtLockAll(void) {
  unsigned i;
  weavecRtLock(&initLock);
  weavecRtLock(&spareLock);
  for (i = 0; i < WeavecRtRegionCount; ++i)
    weavecRtLock(&regionState[i].lock);
  weavecRtLock(&hugeLock);
  weavecRtLock(&poolLock);
  for (i = 0; i < poolCount; ++i)
    weavecRtLock(&pools[i].lock);
  weavecRtLock(&entryLock);
}

void weavecRtUnlockAll(void) {
  unsigned i;
  weavecRtUnlock(&entryLock);
  for (i = poolCount; i-- > 0;)
    weavecRtUnlock(&pools[i].lock);
  weavecRtUnlock(&poolLock);
  weavecRtUnlock(&hugeLock);
  for (i = WeavecRtRegionCount; i-- > 0;)
    weavecRtUnlock(&regionState[i].lock);
  weavecRtUnlock(&spareLock);
  weavecRtUnlock(&initLock);
}

/* The sweep's lock comes first, so that a fork never copies a sweep in
 * progress. */
static void forkPrepare(void) {
  weavecRtThreadsLock();
  weavecRtSweepLock();
  weavecRtLock(&cacheListLock);
  weavecRtLockAll();
}
static void forkParent(void) {
  weavecRtUnlockAll();
  weavecRtUnlock(&cacheListLock);
  weavecRtSweepUnlock();
  weavecRtThreadsUnlock(0);
}
/* The child has one thread: the other threads' caches go back to the
 * shared lists (RFC 0037 section 2.1). */
static void forkChild(void) {
  ThreadCache *own = NULL;
  ThreadCache *cache;
  weavecRtUnlockAll();
  weavecRtThreadsUnlock(1);
  if (__atomic_load_n(&cacheKeyReady, __ATOMIC_ACQUIRE))
    own = (ThreadCache *)pthread_getspecific(cacheKey);
  cache = caches;
  caches = NULL;
  while (cache != NULL) {
    ThreadCache *next = cache->next;
    if (cache == own) {
      cache->next = caches;
      caches = cache;
    } else {
      drainCache(cache, 1);
      dropMaps(cache);
    }
    cache = next;
  }
  weavecRtUnlock(&cacheListLock);
  weavecRtSweepForkChild();
  weavecRtSweepUnlock();
}

/*===-- The allocator's side of the sweep (RFC 0036 section 3.4) -----------===*/

/* Whether the quarantine or the released huge blocks hold anything. */
int weavecRtSweepWanted(void) {
  return __atomic_load_n(&quarantineBytes, __ATOMIC_RELAXED) != 0 ||
         __atomic_load_n(&hugeDeadCount, __ATOMIC_RELAXED) != 0;
}

/* Maps the marks of each class whose quarantine holds slots. Every lock is
 * held. */
int weavecRtPrepareMarks(void) {
  unsigned region;
  for (region = 0; region < __weavec_rt_heap.regions; ++region) {
    RegionState *state = &regionState[region];
    if (state->deadHead == 0 || state->marks != NULL)
      continue;
    {
      const size_t bytes =
          ((size_t)__weavec_rt_heap.table[region].capacity + 63) / 64 * 8;
      void *map = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
      if (map == MAP_FAILED)
        return 0;
      weavecRtInternal((uintptr_t)map, (uintptr_t)map + bytes);
      state->marks = (uint64_t *)map;
    }
  }
  return 1;
}

/* Marks the quarantined slot or released huge block `value`, the word at
 * `holder`, points into. */
static inline void markAddress(uintptr_t value, uintptr_t holder) {
  if (value - __weavec_rt_heap.base < __weavec_rt_heap.bytes) {
    /* A class with nothing in its quarantine needs no slot index. */
    const RegionState *quick =
        &regionState[(value - __weavec_rt_heap.base) >> __weavec_rt_heap.shift];
    SlotRef ref;
    if (quick->marks == NULL || quick->deadHead == 0)
      return;
    ref = slotOf(value);
    /* Atomic: mark workers set bits of one word at once (RFC 0037
     * section 3). */
    if ((wordOf(ref) & WeavecRtWordState) == WeavecRtDead) {
      (void)__atomic_fetch_or(&regionState[ref.region].marks[ref.slot >> 6],
                              (uint64_t)1 << (ref.slot & 63), __ATOMIC_RELAXED);
      /* RFC 0058 section 8: a watched block's holder. */
      if (__builtin_expect(watchedCount != 0, 0))
        noteWatched(ref, holder);
    }
    return;
  }
  if (hugeDeadCount != 0 && value >= hugeLow && value < hugeHigh) {
    const long index = hugeIndex(value);
    if (index >= 0 && hugeBlocks[index].dead != 0 &&
        value < hugeBlocks[index].map + hugeBlocks[index].mapBytes)
      hugeBlocks[index].marked = 1;
  }
}

/* RFC 0065 section 2: while the running mark looks for leaks. */
static int leaking;
static void reach(uintptr_t value);

void weavecRtMarkWords(uintptr_t low, uintptr_t high) {
  const uintptr_t *word = (const uintptr_t *)((low + 7) & ~(uintptr_t)7);
  const uintptr_t *end = (const uintptr_t *)(high & ~(uintptr_t)7);
  if (__builtin_expect(leaking, 0)) {
    /* (The lowest huge block's address is the allocator's own.) */
    for (; word < end; ++word)
      if (word != &hugeLow)
        reach(*word);
    return;
  }
  for (; word < end; ++word)
    markAddress(*word, (uintptr_t)word);
}

void weavecRtMarkSlots(unsigned region, uint32_t first, uint32_t last) {
  const struct __weavec_rt_class *entry = &__weavec_rt_heap.table[region];
  const uint32_t *words = slotWords(region);
  uint32_t slot;
  for (slot = first; slot < last; ++slot) {
    const uint32_t word = loadWord(&words[slot]);
    if ((word & WeavecRtWordState) == WeavecRtLive) {
      const uintptr_t base = regionStart(region) + (uintptr_t)slot * entry->size;
      weavecRtMarkWords(base, base + weavecRtLiveSize(word));
    } else if (word == ClaimedWord && slotPools != NULL &&
               *poolOf(region, slot) != 0) {
      /* RFC 0045 section 3: a slot in a pool keeps what it points to, which
       * a stale pointer to it may still read until it is reused. */
      const uintptr_t base = regionStart(region) + (uintptr_t)slot * entry->size;
      weavecRtMarkWords(base, base + entry->size);
    }
  }
}

void weavecRtHeapWork(void (*add)(unsigned, uint32_t, uint32_t), size_t chunk) {
  unsigned region;
  for (region = 0; region < __weavec_rt_heap.regions; ++region) {
    const size_t size = __weavec_rt_heap.table[region].size;
    const uint32_t bump = regionState[region].bump;
    const uint32_t step = size >= chunk ? 1 : (uint32_t)(chunk / size);
    uint32_t first;
    for (first = 0; first < bump; first += step)
      add(region, first, bump - first > step ? first + step : bump);
  }
}

void weavecRtMarkHuge(void) {
  size_t i;
  for (i = 0; i < hugeCount; ++i)
    if (hugeBlocks[i].dead == 0)
      weavecRtMarkWords(hugeBlocks[i].base,
                        hugeBlocks[i].base + hugeBlocks[i].size);
}

void weavecRtEachLive(void (*visit)(uintptr_t base, size_t size)) {
  unsigned region;
  size_t i;
  for (region = 0; region < __weavec_rt_heap.regions; ++region) {
    const size_t size = __weavec_rt_heap.table[region].size;
    const uint32_t *words = slotWords(region);
    const uint32_t bump = __atomic_load_n(&regionState[region].bump,
                                          __ATOMIC_ACQUIRE);
    uint32_t slot;
    for (slot = 0; slot < bump; ++slot) {
      const uint32_t word = loadWord(&words[slot]);
      if ((word & WeavecRtWordState) == WeavecRtLive)
        visit(regionStart(region) + (uintptr_t)slot * size,
              weavecRtLiveSize(word));
    }
  }
  take(&hugeLock);
  for (i = 0; i < hugeCount; ++i)
    if (hugeBlocks[i].dead == 0)
      visit(hugeBlocks[i].base, hugeBlocks[i].size);
  give(&hugeLock);
}

void weavecRtMarkHeap(void) {
  unsigned region;
  for (region = 0; region < __weavec_rt_heap.regions; ++region)
    weavecRtMarkSlots(region, 0, regionState[region].bump);
  weavecRtMarkHuge();
}

size_t weavecRtLiveBytes(void) { return liveNow(); }

/*===-- Leaks at exit (RFC 0065) --------------------------------------------===*/

/* A lost block that no other one points to, and what only it kept. */
typedef struct {
  uintptr_t base;
  struct weavecRtLeak leak;
} Lost;

/* One mapping: a bit for each slot, by region; the blocks that are marked and
 * not scanned; the lost ones, the arena's and then the huge ones, each part
 * by address; the leaks. */
static uint64_t *leakBits[WeavecRtRegionCount];
static uintptr_t *leakWork;
static size_t leakWorkCount;
static Lost *lost;
static size_t lostCount;
static size_t lostInArena;
static struct weavecRtLeak *leaks;
/* The lost block whose own are being found, or none. */
static Lost *lostNow;

/* Whether `value` points into a block. (Not to its end: that is where the next
 * slot begins, or the mapping above a huge block, whose address the loader may
 * hold.) */
static inline int pointsInto(uintptr_t value, uintptr_t base, size_t size) {
  return value == base || value - base < size;
}

/* The live block that `value` points into. */
static int liveBlockAt(uintptr_t value, SlotRef *ref, long *huge,
                       uintptr_t *base, size_t *size) {
  if (inArena(value)) {
    uint32_t word;
    *huge = -1;
    *ref = slotOf(value);
    if (ref->region >= __weavec_rt_heap.regions ||
        ref->slot >= regionState[ref->region].bump)
      return 0;
    word = wordOf(*ref);
    *base = ref->base;
    *size = weavecRtLiveSize(word);
    return (word & WeavecRtWordState) == WeavecRtLive &&
           pointsInto(value, *base, *size);
  }
  if (hugeCount == 0 || value < hugeLow || value >= hugeHigh)
    return 0;
  *huge = hugeIndex(value);
  if (*huge < 0 || hugeBlocks[*huge].dead != 0)
    return 0;
  *base = hugeBlocks[*huge].base;
  *size = hugeBlocks[*huge].size;
  return pointsInto(value, *base, *size);
}

/* Marks a live block: whether it was not marked before. */
static int markLive(const SlotRef *ref, long huge) {
  if (huge < 0) {
    uint64_t *bits = &leakBits[ref->region][ref->slot >> 6];
    const uint64_t bit = (uint64_t)1 << (ref->slot & 63);
    const int first = (*bits & bit) == 0;
    *bits |= bit;
    return first;
  }
  if (hugeBlocks[huge].marked)
    return 0;
  hugeBlocks[huge].marked = 1;
  return 1;
}

static Lost *lostAt(uintptr_t base) {
  size_t low = inArena(base) ? 0 : lostInArena;
  size_t high =
      inArena(base) && lostInArena < lostCount ? lostInArena : lostCount;
  while (low < high) {
    const size_t mid = low + (high - low) / 2;
    if (lost[mid].base == base)
      return &lost[mid];
    if (lost[mid].base < base)
      low = mid + 1;
    else
      high = mid;
  }
  return NULL;
}

/* A word that the mark read. */
static void reach(uintptr_t value) {
  SlotRef ref;
  long huge;
  uintptr_t base;
  size_t size;
  if (!liveBlockAt(value, &ref, &huge, &base, &size))
    return;
  if (markLive(&ref, huge)) {
    leakWork[leakWorkCount++] = base;
    if (lostNow != NULL) {
      ++lostNow->leak.below;
      lostNow->leak.belowBytes += size;
    }
  } else if (lostNow != NULL) {
    /* Found before what points to it: it is below this one. */
    Lost *other = lostAt(base);
    if (other != NULL && other != lostNow && other->leak.blocks != 0) {
      lostNow->leak.below += 1 + other->leak.below;
      lostNow->leak.belowBytes += other->leak.bytes + other->leak.belowBytes;
      other->leak.blocks = 0;
    }
  }
}

static void reachAll(void) {
  while (leakWorkCount != 0) {
    const uintptr_t base = leakWork[--leakWorkCount];
    SlotRef ref;
    long huge;
    uintptr_t start;
    size_t size;
    if (liveBlockAt(base, &ref, &huge, &start, &size))
      weavecRtMarkWords(start, start + size);
  }
}

int weavecRtLeaksBegin(void) {
  /* (Mapped once; a later check clears the bits.) */
  static uintptr_t mapped;
  static size_t mappedBytes;
  size_t slots = 0;
  size_t words = 0;
  size_t bytes;
  uintptr_t at;
  unsigned region;
  size_t i;
  for (region = 0; region < __weavec_rt_heap.regions; ++region) {
    slots += regionState[region].bump;
    words += ((size_t)regionState[region].bump + 63) / 64;
  }
  slots += hugeCount;
  bytes = words * 8 +
          slots * (sizeof *leakWork + sizeof *lost + sizeof *leaks) + pageBytes;
  bytes = (bytes + pageBytes - 1) & ~(size_t)(pageBytes - 1);
  if (mapped != 0) {
    weavecRtInternalDrop(mapped);
    (void)munmap((void *)mapped, mappedBytes);
    mapped = 0;
  }
  {
    void *map = mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (map == MAP_FAILED)
      return 0;
    mapped = at = (uintptr_t)map;
    mappedBytes = bytes;
  }
  weavecRtInternal(at, at + bytes);
  for (region = 0; region < __weavec_rt_heap.regions; ++region) {
    leakBits[region] = (uint64_t *)at;
    at += ((size_t)regionState[region].bump + 63) / 64 * 8;
  }
  leakWork = (uintptr_t *)at;
  at += slots * sizeof *leakWork;
  lost = (Lost *)at;
  at += slots * sizeof *lost;
  leaks = (struct weavecRtLeak *)at;
  leakWorkCount = 0;
  lostCount = 0;
  lostNow = NULL;
  for (i = 0; i < hugeCount; ++i)
    hugeBlocks[i].marked = 0;
  leaking = 1;
  return 1;
}

/* Visits the live blocks that are not marked, in the order of `lost`. */
static void eachUnmarked(void (*visit)(uintptr_t base, size_t size,
                                       uint32_t stack, uint32_t type)) {
  unsigned region;
  size_t i;
  for (region = 0; region < __weavec_rt_heap.regions; ++region) {
    const uint32_t *words = slotWords(region);
    uint32_t slot;
    for (slot = 0; slot < regionState[region].bump; ++slot) {
      const uint32_t word = loadWord(&words[slot]);
      if ((word & WeavecRtWordState) == WeavecRtLive &&
          (leakBits[region][slot >> 6] >> (slot & 63) & 1) == 0)
        visit(regionStart(region) +
                  (uintptr_t)slot * __weavec_rt_heap.table[region].size,
              weavecRtLiveSize(word),
              allocStacks != NULL ? *allocStackOf(region, slot) : 0,
              slotTypes != NULL ? *typeOf(region, slot) : 0);
    }
  }
  lostInArena = lostCount;
  for (i = 0; i < hugeCount; ++i)
    if (hugeBlocks[i].dead == 0 && !hugeBlocks[i].marked)
      visit(hugeBlocks[i].base, hugeBlocks[i].size, hugeBlocks[i].allocated,
            hugeBlocks[i].type);
}

static void reachStaying(uintptr_t base, size_t size, uint32_t stack,
                         uint32_t type) {
  (void)size;
  (void)type;
  if (stack != WeavecRtStays)
    return;
  reach(base);
  reachAll();
}

static void lose(uintptr_t base, size_t size, uint32_t stack, uint32_t type) {
  Lost *block = &lost[lostCount];
  const struct weavecRtLeak leak = {stack, type, 1, size, 0, 0};
  /* (While the arena's are found, all of them are.) */
  lostInArena = inArena(base) ? lostCount + 1 : lostInArena;
  ++lostCount;
  block->base = base;
  block->leak = leak;
  lostNow = NULL;
  reach(base);
  lostNow = block;
  reachAll();
  lostNow = NULL;
}

void weavecRtLeaksEnd(int scanned) {
  if (scanned) {
    reachAll();
    eachUnmarked(reachStaying);
    lostInArena = 0;
    eachUnmarked(lose);
  }
  leaking = 0;
}

/* Whether `a` comes before `b`: by what made them, or by size. */
static int leakBefore(const struct weavecRtLeak *a,
                      const struct weavecRtLeak *b, int bySize) {
  if (bySize) {
    const size_t first = a->bytes + a->belowBytes;
    const size_t second = b->bytes + b->belowBytes;
    if (first != second)
      return first > second;
  }
  return a->stack != b->stack ? a->stack < b->stack : a->type < b->type;
}

/* A heap sort: nothing here may allocate. */
static void sortLeaks(size_t count, int bySize) {
  size_t top = count / 2;
  size_t end = count;
  while (end > 1) {
    struct weavecRtLeak leak;
    size_t at;
    if (top != 0) {
      leak = leaks[--top];
    } else {
      leak = leaks[--end];
      leaks[end] = leaks[0];
    }
    for (at = top; at * 2 + 1 < end;) {
      size_t child = at * 2 + 1;
      if (child + 1 < end &&
          leakBefore(&leaks[child], &leaks[child + 1], bySize))
        ++child;
      if (!leakBefore(&leak, &leaks[child], bySize))
        break;
      leaks[at] = leaks[child];
      at = child;
    }
    leaks[at] = leak;
  }
}

const struct weavecRtLeak *weavecRtLeaksFound(size_t *count) {
  size_t found = 0;
  size_t kept = 0;
  size_t i;
  for (i = 0; i < lostCount; ++i)
    if (lost[i].leak.blocks != 0)
      leaks[found++] = lost[i].leak;
  sortLeaks(found, 0);
  for (i = 0; i < found; ++i) {
    struct weavecRtLeak *last = kept != 0 ? &leaks[kept - 1] : NULL;
    if (last == NULL || last->stack != leaks[i].stack ||
        last->type != leaks[i].type) {
      leaks[kept++] = leaks[i];
      continue;
    }
    last->blocks += leaks[i].blocks;
    last->bytes += leaks[i].bytes;
    last->below += leaks[i].below;
    last->belowBytes += leaks[i].belowBytes;
  }
  sortLeaks(kept, 1);
  *count = kept;
  return leaks;
}

void weavecRtStay(uintptr_t address) {
  if (inArena(address)) {
    const SlotRef ref = slotOf(address);
    if (allocStacks != NULL &&
        (wordOf(ref) & WeavecRtWordState) == WeavecRtLive)
      *allocStackOf(ref.region, ref.slot) = WeavecRtStays;
    return;
  }
  take(&hugeLock);
  if (hugeCount != 0) {
    const long index = hugeIndex(address);
    if (index >= 0 && hugeBlocks[index].dead == 0 &&
        address < hugeBlocks[index].map + hugeBlocks[index].mapBytes)
      hugeBlocks[index].allocated = WeavecRtStays;
  }
  give(&hugeLock);
}

void weavecRtStaying(int on) {
  ThreadCache *self = threadCache();
  if (self != NULL && (on || self->staying != 0))
    self->staying += on ? 1u : ~0u;
}

/* RFC 0042 section 9 (amendment 21): in a program with typed code, a
 * released block that something still refers to is cleared at the sweep, so
 * that no pointer in it keeps a reused block reachable: a typed function
 * holding a pointer to it reads nulls and zero counts, which are typed, and
 * nothing it pointed to is kept for it. */
int weavecRtTypedProgram;

void weavecRtClearReleased(void) {
  unsigned region;
  if (!weavecRtTypedProgram)
    return;
  for (region = 0; region < __weavec_rt_heap.regions; ++region) {
    const RegionState *state = &regionState[region];
    const size_t size = __weavec_rt_heap.table[region].size;
    uint32_t w;
    if (state->marks == NULL || state->deadHead == 0)
      continue;
    for (w = 0; w < (state->bump + 63) / 64; ++w) {
      uint64_t bits = state->marks[w];
      while (bits != 0) {
        const uint32_t slot = w * 64 + (uint32_t)__builtin_ctzll(bits);
        const uintptr_t base = regionStart(region) + (uintptr_t)slot * size;
        bits &= bits - 1;
        if (size >= WeavecRtDecommitBytes) {
          const uintptr_t first = (base + pageBytes - 1) & ~(uintptr_t)(pageBytes - 1);
          const uintptr_t last = (base + size) & ~(uintptr_t)(pageBytes - 1);
          memset((void *)base, 0, first - base);
          decommit(base, size);
          memset((void *)last, 0, base + size - last);
        } else {
          memset((void *)base, 0, size);
        }
      }
    }
  }
}

void weavecRtRecycle(struct weavecRtSweepCounts *counts, int recycle) {
  unsigned region;
  size_t i;
  for (region = 0; region < __weavec_rt_heap.classes; ++region)
    classGained[region] = 0;
  for (region = 0; region < __weavec_rt_heap.regions; ++region) {
    RegionState *state = &regionState[region];
    uint32_t *words = slotWords(region);
    const size_t size = __weavec_rt_heap.table[region].size;
    uint32_t keptHead = 0;
    uint32_t slot;
    if (state->marks == NULL || state->deadHead == 0)
      continue;
    /* By slot, from the last: the free list and the quarantine come out in
     * address order, so that slots are reused, and their words read, in
     * order. */
    for (slot = state->bump; slot-- > 0;) {
      const uint32_t word = loadWord(&words[slot]);
      /* A slot in a thread's cache, or being released, is not queued: it
       * stays as it is (RFC 0037 section 2.1). */
      if ((word & WeavecRtWordState) != WeavecRtDead ||
          weavecRtWordValue(word) == CachedDead)
        continue;
      if (!recycle || (state->marks[slot >> 6] >> (slot & 63) & 1) != 0) {
        if (keptHead == 0)
          state->deadTail = slot + 1;
        storeWord(&words[slot],
                  (keptHead << WeavecRtWordShift) | WeavecRtDead);
        keptHead = slot + 1;
        ++counts->retained;
        counts->retainedBytes += size;
      } else {
        storeWord(&words[slot],
                  (state->freeHead << WeavecRtWordShift) | WeavecRtFree);
        state->freeHead = slot + 1;
        /* RFC 0058 section 2: a recycled slot is unmarked. */
        clearMarks(regionStart(region) + (uintptr_t)slot * size, size);
        quarantineBytes -= size;
        ++counts->recycled;
        weavecRtCount(WeavecRtStatRecycled);
      }
    }
    state->deadHead = keptHead;
    if (keptHead == 0)
      state->deadTail = 0;
    memset(state->marks, 0, ((size_t)state->bump + 63) / 64 * 8);
  }
  for (i = 0; i < hugeCount;) {
    HugeBlock *block = &hugeBlocks[i];
    if (block->dead == 0 || block->marked || !recycle) {
      if (block->dead != 0) {
        ++counts->retained;
        counts->retainedBytes += heldFor(block);
      }
      block->marked = 0;
      ++i;
      continue;
    }
    weavecRtShadowClear(block->base, block->base + block->size + 16);
    (void)munmap((void *)block->map, block->mapBytes);
    hugeDeadBytes -= heldFor(block);
    memmove(block, block + 1, (hugeCount - i - 1) * sizeof(HugeBlock));
    --hugeCount;
    --hugeDeadCount;
    ++counts->recycled;
  }
  __atomic_store_n(&retainedBytes, quarantineBytes + hugeDeadBytes,
                   __ATOMIC_RELAXED);
}

/*===-- The Darwin zone (section 2.5) ---------------------------------------===*/

#if defined(__APPLE__)

#include <mach/mach.h>

static size_t zoneSize(malloc_zone_t *zone, const void *p) {
  size_t size = 0;
  (void)zone;
  /* 0 means "not this zone's", so a zero-size block answers 1. */
  if (!ownedSize(p, &size))
    return 0;
  return size != 0 ? size : 1;
}

/* RFC 0045: what the system's libraries allocate through the zone (the C++
 * library's own operator new reaches it as malloc) takes any release: an
 * inline `operator delete` of the program may free it. */
static void *zoneMalloc(malloc_zone_t *zone, size_t size) {
  (void)zone;
  return weavecRtAllocForm(size, 0, WeavecRtFormAny);
}

static void *zoneCalloc(malloc_zone_t *zone, size_t count, size_t size) {
  size_t bytes;
  (void)zone;
  if (__builtin_mul_overflow(count, size, &bytes)) {
    errno = ENOMEM;
    return NULL;
  }
  return weavecRtAllocForm(bytes, 0, WeavecRtFormAny);
}

static void *zoneValloc(malloc_zone_t *zone, size_t size) {
  (void)zone;
  return weavecRtAllocForm(size, pageBytes, WeavecRtFormAny);
}

static void *zoneMemalign(malloc_zone_t *zone, size_t alignment, size_t size) {
  (void)zone;
  return weavecRtAllocForm(size, alignment, WeavecRtFormAny);
}

/* (The zone's callers are the system's.) */
static void zoneFree(malloc_zone_t *zone, void *p) {
  (void)zone;
  weavecRtReleaseForm(p, WeavecRtFormAny, SIZE_MAX, NULL, NULL);
}

static void zoneFreeDefinite(malloc_zone_t *zone, void *p, size_t size) {
  (void)zone;
  (void)size;
  weavecRtReleaseForm(p, WeavecRtFormAny, SIZE_MAX, NULL, NULL);
}

static void *zoneRealloc(malloc_zone_t *zone, void *p, size_t size) {
  (void)zone;
  return __weavec_rt_realloc(p, size);
}

static void zoneDestroy(malloc_zone_t *zone) { (void)zone; }

static unsigned zoneBatchMalloc(malloc_zone_t *zone, size_t size,
                                void **results, unsigned count) {
  (void)zone;
  (void)size;
  (void)results;
  (void)count;
  return 0;
}

static void zoneBatchFree(malloc_zone_t *zone, void **blocks, unsigned count) {
  unsigned i;
  (void)zone;
  for (i = 0; i < count; ++i)
    __weavec_rt_free(blocks[i]);
}

static size_t zonePressureRelief(malloc_zone_t *zone, size_t goal) {
  (void)zone;
  (void)goal;
  return 0;
}

static boolean_t zoneClaimedAddress(malloc_zone_t *zone, void *p) {
  HugeBlock block;
  (void)zone;
  return inArena((uintptr_t)p) || hugeFind((uintptr_t)p, &block);
}

static kern_return_t zoneEnumerator(task_t task, void *context,
                                    unsigned typeMask, vm_address_t address,
                                    memory_reader_t reader,
                                    vm_range_recorder_t recorder) {
  (void)task;
  (void)context;
  (void)typeMask;
  (void)address;
  (void)reader;
  (void)recorder;
  return KERN_SUCCESS;
}

static size_t zoneGoodSize(malloc_zone_t *zone, size_t size) {
  (void)zone;
  return size;
}

static boolean_t zoneCheck(malloc_zone_t *zone) {
  (void)zone;
  return 1;
}

static void zonePrint(malloc_zone_t *zone, boolean_t verbose) {
  (void)zone;
  (void)verbose;
}

static void zoneLog(malloc_zone_t *zone, void *address) {
  (void)zone;
  (void)address;
}

static void zoneForceLock(malloc_zone_t *zone) {
  (void)zone;
  forkPrepare();
}

static void zoneForceUnlock(malloc_zone_t *zone) {
  (void)zone;
  forkParent();
}

static void zoneStatistics(malloc_zone_t *zone, malloc_statistics_t *stats) {
  (void)zone;
  memset(stats, 0, sizeof *stats);
}

static boolean_t zoneLocked(malloc_zone_t *zone) {
  (void)zone;
  return 0;
}

static void zoneReinitLock(malloc_zone_t *zone) {
  (void)zone;
  forkChild();
}

static malloc_introspection_t zoneIntrospection;
static malloc_zone_t arenaZone;

static void registerZone(void) {
  zoneIntrospection.enumerator = zoneEnumerator;
  zoneIntrospection.good_size = zoneGoodSize;
  zoneIntrospection.check = zoneCheck;
  zoneIntrospection.print = zonePrint;
  zoneIntrospection.log = zoneLog;
  zoneIntrospection.force_lock = zoneForceLock;
  zoneIntrospection.force_unlock = zoneForceUnlock;
  zoneIntrospection.statistics = zoneStatistics;
  zoneIntrospection.zone_locked = zoneLocked;
  zoneIntrospection.reinit_lock = zoneReinitLock;

  arenaZone.size = zoneSize;
  arenaZone.malloc = zoneMalloc;
  arenaZone.calloc = zoneCalloc;
  arenaZone.valloc = zoneValloc;
  arenaZone.free = zoneFree;
  arenaZone.realloc = zoneRealloc;
  arenaZone.destroy = zoneDestroy;
  arenaZone.zone_name = "weavec";
  arenaZone.batch_malloc = zoneBatchMalloc;
  arenaZone.batch_free = zoneBatchFree;
  arenaZone.introspect = &zoneIntrospection;
  /* Version 10: the fields through `claimed_address`. */
  arenaZone.version = 10;
  arenaZone.memalign = zoneMemalign;
  arenaZone.free_definite_size = zoneFreeDefinite;
  arenaZone.pressure_relief = zonePressureRelief;
  arenaZone.claimed_address = zoneClaimedAddress;
  malloc_zone_register(&arenaZone);
}

/* The zone malloc() serves from: the first registered one. */
static malloc_zone_t *firstZone(void) {
  vm_address_t *zones = NULL;
  unsigned count = 0;
  if (malloc_get_all_zones(0, NULL, &zones, &count) != KERN_SUCCESS ||
      count == 0)
    return malloc_default_zone();
  return (malloc_zone_t *)zones[0];
}

/* RFC 0033 section 6.2: the arena's zone becomes the process's default, so
 * that malloc() from every image, the C library's own calls included
 * (strdup, getline, asprintf), is served by the arena. Registering a zone
 * appends it: the zones before the arena's are moved to the end, one at a
 * time, until it is first (jemalloc's zone_promote moves the system's
 * zones the same way). Blocks the system's zones allocated before stay
 * theirs; the next allocator releases them. */
static void promoteZone(void) {
  unsigned tries;
  for (tries = 0; tries < 64; ++tries) {
    malloc_zone_t *first = firstZone();
    if (first == &arenaZone)
      return;
    malloc_zone_unregister(first);
    malloc_zone_register(first);
  }
}

#endif
