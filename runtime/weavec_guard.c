/*===- weavec_guard.c - Guards, frames and globals -----------------*- C -*-===*\
|*
|* Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
|* See LICENSE for license information.
|* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
|*
|*===----------------------------------------------------------------------===*|
|*
|* RFC 0035, sections 2 to 5, and RFC 0036, sections 4 and 6. The guard
|* pass checks the shadow inline and calls the slow path when a byte it
|* reads is not 0; the slow path decides exactly, from the shadow alone, and
|* names a failure by the shadow value that caused it. Frames and globals
|* poison their redzones; this file clears what a non-local exit left behind
|* and registers the globals, in the process's runtime.
|*
\*===----------------------------------------------------------------------===*/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif

#include "weavec_rt.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/*===-- Deciding (section 2.3) ---------------------------------------------===*/

/* Whether a shadow value is a poison (not an addressable granule's). */
static inline int isPoison(unsigned char value) {
  return weavecRtShadowPoison(value);
}

/* The name of a failure whose first unaddressable byte has shadow `value`;
 * for a partial granule, the poison after it says whose object it is (one
 * with none after it is the program's, through ASan's interface). */
static const char *kindOf(unsigned char value, uintptr_t granule) {
  unsigned look;
  if (!isPoison(value)) {
    for (look = 1; look < 64; ++look) {
      const uintptr_t next = granule + ((uintptr_t)look << 4);
      if (!weavecRtInWindow(next))
        break;
      value = *weavecRtShadowOf(next);
      if (isPoison(value))
        break;
    }
    if (!isPoison(value))
      return "use-after-poison";
  }
  switch (value) {
  case WeavecRtShadowHeapTail:
    return "heap-buffer-overflow";
  case WeavecRtShadowHeapFreed:
    return "heap-use-after-free";
  case WeavecRtShadowStackLeft:
  case WeavecRtShadowStackMid:
  case WeavecRtShadowStackRight:
    return "stack-buffer-overflow";
  case WeavecRtShadowStackDynamic:
    return "dynamic-stack-buffer-overflow";
  case WeavecRtShadowReturned:
    return "stack-use-after-return";
  case WeavecRtShadowStackScope:
    return "stack-use-after-scope";
  case WeavecRtShadowUser:
    return "use-after-poison";
  case WeavecRtShadowGlobal:
    return "global-buffer-overflow";
  case WeavecRtShadowContainer:
    return "container-overflow";
  case WeavecRtShadowNull:
    return "null-dereference";
  default:
    return "invalid-access";
  }
}

/* RFC 0037 section 9: a granule a returned frame left (0xF5) below `here`
 * (the frame of the runtime's entry point, just below its caller's) on the
 * calling thread's own stack is a frame that returned; any other is stale
 * (a frame of code without WeaveC, or one with no tracked locals, holds the
 * bytes now, or the access runs on another stack): it is cleared, and the
 * access decided as if it were addressable. */
static unsigned char settle(uintptr_t granule, unsigned char v,
                            uintptr_t here) {
  if (v != WeavecRtShadowReturned)
    return v;
  if (granule + 16 <= here && granule >= weavecRtStackBottom() &&
      here < weavecRtStackTop())
    return v;
  *weavecRtShadowOf(granule) = WeavecRtShadowAddressable;
  return WeavecRtShadowAddressable;
}

/* The first byte of [address, address + n) that is not addressable: 0 when
 * there is none (or the shadow cannot say: before it exists, outside the
 * window). `value` receives its shadow byte. */
static int firstUnaddressable(uintptr_t address, uint64_t n, uintptr_t *bad,
                              unsigned char *value, uintptr_t here) {
  uintptr_t end;
  uintptr_t granule;
#if defined(__aarch64__)
  /* RFC 0037 section 4: the hardware ignores an address's top byte, so a
   * tagged address outside the window is decided as the one it reaches. */
  if (!weavecRtInWindow(address) &&
      weavecRtInWindow(address & ~((uintptr_t)0xFF << 56)))
    address &= ~((uintptr_t)0xFF << 56);
#endif
  if (n == 0 || !weavecRtShadowReady() || !weavecRtInWindow(address))
    return 0;
  if (__builtin_add_overflow(address, (uintptr_t)n, &end) ||
      !weavecRtInWindow(end - 1)) {
    /* A range that leaves the window: the part inside it is decided. */
    const unsigned bits = __weavec_rt_shadow.bits;
    end = bits >= 64 ? ~(uintptr_t)0 : (uintptr_t)1 << bits;
  }
  granule = address & ~(uintptr_t)15;
  while (granule < end) {
    unsigned char v = settle(granule, *weavecRtShadowOf(granule), here);
    if (weavecRtShadowFull(v)) {
      /* Eight granules at a time while they are all whole. */
      while (granule + 128 <= end && (granule & 127) == 0) {
        uint64_t eight;
        memcpy(&eight, weavecRtShadowOf(granule), sizeof eight);
        if ((eight & 0x8080808080808080ULL) != 0)
          break;
        granule += 128;
      }
      if (granule >= end)
        break;
      v = settle(granule, *weavecRtShadowOf(granule), here);
      if (weavecRtShadowFull(v)) {
        granule += 16;
        continue;
      }
    }
    {
      const uintptr_t low = granule > address ? granule : address;
      const uintptr_t high = granule + 16 < end ? granule + 16 : end;
      if (!isPoison(v)) {
        /* The first k bytes are addressable. */
        const unsigned k = weavecRtShadowBytes(v);
        if (high <= granule + k) {
          granule += 16;
          continue;
        }
        *bad = low > granule + k ? low : granule + k;
      } else {
        *bad = low;
      }
      *value = v;
      return 1;
    }
  }
  return 0;
}

static void failAt(uintptr_t bad, unsigned char value, uintptr_t address,
                   uint64_t width, const struct __weavec_rt_site *site) {
  /* A partial granule of the arena or a huge block is a heap object's: its
   * end, or its container's elements' (RFC 0039 section 5). */
  const struct weavecRtHeapObject object = weavecRtHeapObjectAt(bad);
  const uintptr_t next = (bad | 15) + 1;
  if (!isPoison(value) && object.found)
    value = next < object.base + object.size &&
                    *weavecRtShadowOf(next) == WeavecRtShadowContainer
                ? WeavecRtShadowContainer
                : WeavecRtShadowHeapTail;
  weavecRtFail(kindOf(value, bad & ~(uintptr_t)15), address, width, site);
}

__attribute__((noinline)) static void
guardSlow(uintptr_t address, uint64_t width,
          const struct __weavec_rt_site *site, uintptr_t here) {
  uintptr_t bad;
  unsigned char value;
  weavecRtCount(WeavecRtStatSlowGuards);
  if (firstUnaddressable(address, width, &bad, &value, here) &&
      !(site != NULL && (site->flags & WeavecRtSiteBelieved) != 0 &&
        value == WeavecRtShadowHeapFreed))
    failAt(bad, value, address, width, site);
}

WEAVEC_RT_SLOW void __weavec_rt_guard(uintptr_t address, uint64_t width,
                       const struct __weavec_rt_site *site) {
  guardSlow(address, width, site, (uintptr_t)__builtin_frame_address(0));
}

/*===-- Colors (RFC 0037 section 8.3) -------------------------------------===*/

/* Set once a non-local exit cleared the thread's stack's shadow (and the
 * colors of frames that live on); per thread (RFC 0039 section 3). */
static __thread int stackLostColors;

/* Whether `address` lies on the calling thread's stack, above `here`. */
static int onStack(uintptr_t address, uintptr_t here) {
  const uintptr_t top = weavecRtStackTop();
  return address >= here && address < top;
}

int weavecRtOnStack(uintptr_t address) {
  return onStack(address, (uintptr_t)__builtin_frame_address(0));
}

/* A color mismatch is decided exactly where it can be (the heap) and by
 * color where it cannot (frames, globals). A root outside any object (one
 * past it, before it, released) cannot be compared. */
/* The kind of the failure of an access to `address` computed from `root`,
 * whose shadow byte was `rootShadow`, or null when it passes. */
static const char *jumpKind(uintptr_t address, uintptr_t root,
                            unsigned char rootShadow, uintptr_t here) {
  unsigned char v;
  if (!weavecRtShadowReady() || !weavecRtInWindow(address))
    return NULL;
  v = *weavecRtShadowOf(address);
  if (isPoison(v) || isPoison(rootShadow))
    return NULL;
  if (v == rootShadow ||
      ((!weavecRtShadowFull(v) || !weavecRtShadowFull(rootShadow)) &&
       weavecRtShadowClass(v) == weavecRtShadowClass(rootShadow)))
    return NULL;
  /* A root in uncolored memory (untracked memory, a huge block, dead
   * stack, a frame a non-local exit cleared) has no object to hold the
   * access to; nor one whose shadow is uncolored now (RFC 0039 am. 16). */
  if (rootShadow == 0 || *weavecRtShadowOf(root) == 0)
    return NULL;
  /* A frame that lives on after a non-local exit cleared the stack's shadow
   * has lost its locals' colors. */
  if (v == 0 && stackLostColors && onStack(address, here))
    return NULL;
  {
    const struct weavecRtHeapObject target = weavecRtHeapObjectAt(address);
    const struct weavecRtHeapObject from = weavecRtHeapObjectAt(root);
    /* One heap object; or a root inside a live heap object other than at
     * its start, which the program biased or moved on purpose (a one-based
     * array, a compressor's window base): only an object's start is held to
     * its color on the heap (RFC 0037 amendment 12). */
    if (from.found && (target.base == from.base || from.base != root))
      return NULL;
    if (target.found)
      return "heap-buffer-overflow";
    if (onStack(address, here))
      return "stack-buffer-overflow";
  }
  return "global-buffer-overflow";
}

__attribute__((noinline)) static void
jumpSlow(uintptr_t address, uint64_t width, uintptr_t root,
         unsigned char rootShadow, const struct __weavec_rt_site *site,
         uintptr_t here) {
  const char *kind;
  if (width == 0)
    return;
  kind = jumpKind(address, root, rootShadow, here);
  if (kind != NULL)
    weavecRtFailJump(kind, address, width, root, site);
}

/* RFC 0037 section 8.5: whether a loop range starting at `address`, from
 * `root`, may run without its color checks. */
int __weavec_rt_color_ok(uintptr_t root, uintptr_t address) {
  if (!weavecRtShadowReady() || !weavecRtInWindow(root))
    return 1;
  return jumpKind(address, root, *weavecRtShadowOf(root),
                  (uintptr_t)__builtin_frame_address(0)) == NULL;
}

/* An inline check with a root: the guard first, then the color. */
__attribute__((noinline)) static void
guardJumpSlow(uintptr_t address, uint64_t width, uintptr_t root,
              unsigned char rootShadow, const struct __weavec_rt_site *site,
              uintptr_t here) {
  guardSlow(address, width, site, here);
  jumpSlow(address, width, root, rootShadow, site, here);
}

WEAVEC_RT_SLOW void __weavec_rt_guard_jump(uintptr_t address, uint64_t width,
                                           uintptr_t root, uint64_t rootShadow,
                                           const struct __weavec_rt_site *site) {
  guardJumpSlow(address, width, root, (unsigned char)rootShadow, site,
                (uintptr_t)__builtin_frame_address(0));
}

WEAVEC_RT_SLOW void __weavec_rt_jump(uintptr_t address, uint64_t width,
                                     uintptr_t root, uint64_t rootShadow,
                                     const struct __weavec_rt_site *site) {
  jumpSlow(address, width, root, (unsigned char)rootShadow, site,
           (uintptr_t)__builtin_frame_address(0));
}

void __weavec_rt_overlap(uintptr_t destination, uintptr_t source, uint64_t n,
                         const struct __weavec_rt_site *site) {
  (void)source;
  weavecRtFail("overlapping-copy", destination, n, site);
}

WEAVEC_RT_SLOW void __weavec_rt_null(uintptr_t address,
                                     const struct __weavec_rt_site *site) {
  weavecRtFail("null-dereference", address, 0, site);
}

/* From how many bytes on a range is first looked for in the heap: a tokenizer
 * that is given the rest of its input at each call asks about all of it. */
enum { LongRange = 1024 };

/* Whether every byte of [address, address + n) is addressable, for a
 * range inside the window whose shadow is contiguous: every granule's
 * shadow byte but the last is 0, read eight at a time, and the last holds
 * the range's last byte. 0 also when that cannot be decided so. */
static int allAddressable(uintptr_t address, uint64_t n) {
  const uintptr_t last = address + n - 1;
  const unsigned char *shadow;
  uint64_t granules;
  uint64_t i = 0;
  unsigned char value;
  if (n == 0 || n > ((uint64_t)1 << 30) || last < address ||
      !weavecRtShadowReady() || !weavecRtInWindow(address) ||
      !weavecRtInWindow(last))
    return 0;
  shadow = weavecRtShadowOf(address);
  granules = (last >> 4) - (address >> 4) + 1;
  for (; i + 8 < granules; i += 8) {
    uint64_t eight;
    memcpy(&eight, shadow + i, sizeof eight);
    if ((eight & 0x8080808080808080ULL) != 0)
      return 0;
  }
  for (; i + 1 < granules; ++i)
    if (!weavecRtShadowFull(shadow[i]))
      return 0;
  value = shadow[granules - 1];
  return weavecRtShadowFull(value) ||
         (!isPoison(value) && (last & 15) < weavecRtShadowBytes(value));
}

void __weavec_rt_range(uintptr_t address, uint64_t n,
                       const struct __weavec_rt_site *site) {
  uintptr_t bad;
  unsigned char value;
  if (weavecRtQuickOk(address, n) ||
      (n >= LongRange && weavecRtInOneBlock(address, n)) ||
      allAddressable(address, n))
    return;
  weavecRtCount(WeavecRtStatRanges);
  if (firstUnaddressable(address, n, &bad, &value,
                         (uintptr_t)__builtin_frame_address(0)))
    failAt(bad, value, address, n, site);
}

int __weavec_rt_range_ok(uintptr_t address, uint64_t n) {
  uintptr_t bad;
  unsigned char value;
  if (weavecRtQuickOk(address, n) ||
      (n >= LongRange && weavecRtInOneBlock(address, n)) ||
      allAddressable(address, n))
    return 1;
  weavecRtCount(WeavecRtStatRanges);
  return !firstUnaddressable(address, n, &bad, &value,
                             (uintptr_t)__builtin_frame_address(0));
}

/* The C library's scan, then the shadow of what it scanned: a sixteenth of
 * the bytes. A scan that left the string's object read bytes the program
 * never sees: the guard fails before the call returns. */
static uint64_t stringLength(const char *s, uint64_t max,
                             const struct __weavec_rt_site *site) {
  const uint64_t length = strnlen(s, max);
  const uint64_t scanned = length < max ? length + 1 : max;
  uintptr_t bad;
  unsigned char value;
  if (!weavecRtQuickOk((uintptr_t)s, scanned) &&
      firstUnaddressable((uintptr_t)s, scanned, &bad, &value,
                         (uintptr_t)__builtin_frame_address(0)))
    weavecRtFail(value == WeavecRtShadowHeapFreed ? "heap-use-after-free"
                                                  : "unterminated-string",
                 (uintptr_t)s, scanned, site);
  return length;
}

/* Whether one of the eight bytes of `word` is zero. */
static inline int hasZeroByte(uint64_t word) {
  return ((word - 0x0101010101010101ULL) & ~word & 0x8080808080808080ULL) != 0;
}

uint64_t __weavec_rt_strlen(const char *s, uint64_t max,
                            const struct __weavec_rt_site *site) {
  const uintptr_t start = (uintptr_t)s;
  weavecRtCount(WeavecRtStatStrings);
  /* A null string is the call's to accept (system(NULL)) or an access
   * through null. */
  if (s == NULL) {
    if (site == NULL || (site->flags & WeavecRtSiteNullOk) == 0)
      weavecRtFail("null-dereference", 0, 1, site);
    return 0;
  }
  /* Most strings end within their first 32 bytes: when the granules those
   * lie in are addressable, they are scanned here, a word at a time. */
  /* (Inside one 4 KiB page: the shadow of untracked memory says
   * addressable, and the next page may not be mapped.) */
  if (max >= 32 && (start & 4095) <= 4096 - 32 && weavecRtShadowReady() &&
      weavecRtInWindow(start + 32)) {
    const unsigned char *shadow = weavecRtShadowOf(start);
    if (((shadow[0] | shadow[1] | ((start & 15) != 0 ? shadow[2] : 0)) &
         0x80) == 0) {
      uint64_t words[4];
      unsigned i;
      memcpy(words, s, sizeof words);
      for (i = 0; i < 4; ++i)
        if (hasZeroByte(words[i])) {
          const char *at = s + 8 * i;
          while (*at != 0)
            ++at;
          return (uint64_t)(at - s);
        }
    }
  }
  return stringLength(s, max, site);
}

/*===-- Frames (section 3) -------------------------------------------------===*/

/* The calling thread's own stack, [low, top), cached per thread. */
static __thread uintptr_t stackLow;
static __thread uintptr_t stackHigh;

static void readStack(void) {
  pthread_t self = pthread_self();
#if defined(__APPLE__)
  stackHigh = (uintptr_t)pthread_get_stackaddr_np(self);
  stackLow = stackHigh - pthread_get_stacksize_np(self);
#elif defined(__linux__)
  /* It frees under the thread's lock; freeing a libc block asks again. */
  static __thread int reading;
  pthread_attr_t attributes;
  void *low = NULL;
  size_t size = 0;
  if (reading)
    return;
  reading = 1;
  if (pthread_getattr_np(self, &attributes) == 0) {
    if (pthread_attr_getstack(&attributes, &low, &size) == 0 && low != NULL) {
      stackLow = (uintptr_t)low;
      stackHigh = (uintptr_t)low + size;
    }
    (void)pthread_attr_destroy(&attributes);
  }
  reading = 0;
#else
  (void)self;
#endif
}

uintptr_t weavecRtStackTop(void) {
  if (stackHigh == 0)
    readStack();
  return stackHigh;
}

uintptr_t weavecRtStackBottom(void) {
  if (stackHigh == 0)
    readStack();
  return stackLow;
}

/* Whether [address, end) overlaps the calling thread's own stack. Another
 * stack (a coroutine's, an alternate signal stack) has no known extent: a
 * frame's or an object's shadow on it is written up to 1 GiB, as
 * __weavec_rt_unpoison_stack's is. */
static int onOwnStack(uintptr_t address, uintptr_t end) {
  const uintptr_t top = weavecRtStackTop();
  return top != 0 && address < top && end > weavecRtStackBottom();
}

/* RFC 0037 section 4: a run of a frame's shadow too long for stores, for
 * the part of [address, address + bytes) that lies on the calling thread's
 * stack: a frame larger than the stack cannot be used without leaving it,
 * and its first access faults, as without WeaveC. */
void __weavec_rt_frame_shadow(uintptr_t address, uint64_t bytes,
                              uint64_t value) {
  uintptr_t end;
  if (__builtin_add_overflow(address, (uintptr_t)bytes, &end))
    end = ~(uintptr_t)0;
  if (onOwnStack(address, end)) {
    if (address < weavecRtStackBottom())
      address = weavecRtStackBottom();
    if (end > weavecRtStackTop())
      end = weavecRtStackTop();
  } else if (end - address > ((uintptr_t)1 << 30)) {
    return;
  }
  if (end <= address)
    return;
  if (value == WeavecRtShadowAddressable)
    weavecRtShadowClear(address, end);
  else
    weavecRtShadowSet(address, end - address, (unsigned char)value);
}

void __weavec_rt_unpoison_stack(void) {
  const uintptr_t low = (uintptr_t)__builtin_frame_address(0);
  const uintptr_t top = weavecRtStackTop();
  weavecRtCount(WeavecRtStatStackUnpoisons);
  stackLostColors = 1;
  /* A stack the thread runs on that is not its own (a coroutine's, an
   * alternate signal stack) is left alone: its extent is not known. */
  if (top > low && top - low <= ((uintptr_t)1 << 30))
    weavecRtShadowClear(low, top);
}

void __weavec_rt_alloca_poison(uintptr_t address, uint64_t size) {
  const uint64_t used = (size + 15) & ~(uint64_t)15;
  const uint64_t padded = ((size + 31) & ~(uint64_t)31) + 32;
  uintptr_t end;
  /* RFC 0037 section 4: an object that does not fit on the thread's stack
   * (a variable-length array of negative size wraps to one) is not written:
   * its first access leaves the stack and faults, as without WeaveC. */
  if ((address & 15) != 0 || padded < size ||
      __builtin_add_overflow(address, (uintptr_t)padded, &end) ||
      (onOwnStack(address, end)
           ? end > weavecRtStackTop() || address < weavecRtStackBottom()
           : padded > ((uint64_t)1 << 30)))
    return;
  weavecRtShadowObject(address, size, WeavecRtShadowStackDynamic, 0);
  weavecRtShadowSet(address + used, padded - used, WeavecRtShadowStackDynamic);
  /* RFC 0056 section 3: the object's extent, in the 32 bytes or more of
   * its redzone that no access reaches. */
  {
    uint64_t *const words = (uint64_t *)(address + used);
    words[0] = WeavecRtDynamicMagic;
    words[1] = (uint64_t)address;
    words[2] = size;
  }
}

int weavecRtDynamicLocalAt(uintptr_t address, uintptr_t *base,
                           uint64_t *size) {
  const uintptr_t top = weavecRtStackTop();
  uintptr_t at = address & ~(uintptr_t)15;
  unsigned long steps;
  if (top == 0 || address < (uintptr_t)__builtin_frame_address(0) ||
      address >= top || !weavecRtShadowReady() || !weavecRtInWindow(address))
    return 0;
  /* Up through the object's granules to its redzone (a gigabyte at most,
   * as `__weavec_rt_alloca_poison` writes). */
  for (steps = 0; steps < ((unsigned long)1 << 26) && at < top;
       ++steps, at += 16) {
    const unsigned char value = *weavecRtShadowOf(at);
    const uint64_t *words = (const uint64_t *)at;
    if (value < 0xF0)
      continue;
    if (value != WeavecRtShadowStackDynamic || words[0] != WeavecRtDynamicMagic ||
        address < words[1] || address - words[1] > words[2] ||
        ((words[2] + 15) & ~(uint64_t)15) != at - words[1])
      return 0;
    *base = (uintptr_t)words[1];
    *size = words[2];
    return 1;
  }
  return 0;
}

void __weavec_rt_alloca_unpoison(uintptr_t low, uintptr_t high) {
  if (high > low && high - low <= ((uintptr_t)1 << 30))
    weavecRtShadowClear(low, high);
}

/*===-- Globals (section 4) ------------------------------------------------===*/

static uint64_t globalColors;

/* RFC 0040 sections 5.3, 5.4: the units registered, for reports: their
 * globals and their frames' descriptors. */
typedef struct {
  const struct __weavec_rt_global *globals;
  uint64_t n;
  const struct __weavec_rt_frame *const *frames;
  uint64_t m;
} Unit;
static Unit *units;
static size_t unitCount;
static size_t unitRoom;
static WeavecRtLock unitLock;
/* RFC 0056 section 3: raised when what the units define changes, so that
 * the index of it (below) is made again. */
static uint64_t definedGeneration = 1;

static void addUnit(const Unit *unit) {
  weavecRtLock(&unitLock);
  if (unitCount == unitRoom) {
    const size_t room = unitRoom != 0 ? unitRoom * 2 : 256;
    Unit *grown = (Unit *)mmap(NULL, room * sizeof(Unit),
                               PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANON, -1, 0);
    if (grown == MAP_FAILED) {
      weavecRtUnlock(&unitLock);
      return;
    }
    weavecRtExcluded(grown, room * sizeof(Unit));
    if (unitCount != 0)
      memcpy(grown, units, unitCount * sizeof(Unit));
    /* (The old table stays mapped: a report may be reading it.) */
    units = grown;
    unitRoom = room;
  }
  units[unitCount] = *unit;
  __atomic_store_n(&unitCount, unitCount + 1, __ATOMIC_RELEASE);
  __atomic_add_fetch(&definedGeneration, 1, __ATOMIC_RELEASE);
  weavecRtUnlock(&unitLock);
}

void __weavec_rt_globals_register(const struct __weavec_rt_global *globals,
                                  uint64_t n,
                                  const struct __weavec_rt_frame *const *frames,
                                  uint64_t m) {
  const Unit unit = {globals, n, frames, m};
  uint64_t i;
  (void)weavecRtInitialize();
  addUnit(&unit);
  for (i = 0; i < n; ++i) {
    const struct __weavec_rt_global *global = &globals[i];
    const uint64_t used = (global->size + 15) & ~(uint64_t)15;
    if ((global->address & 15) != 0 || global->padded < used)
      continue;
    /* RFC 0037 section 7.2: the n-th global the process registers takes
     * the n-th color, so that a unit's globals differ. */
    weavecRtShadowObject(global->address, global->size, WeavecRtShadowGlobal,
                         weavecRtColor(__atomic_fetch_add(
                             &globalColors, 1, __ATOMIC_RELAXED)));
    if (global->padded > used)
      weavecRtShadowSet(global->address + used, global->padded - used,
                        WeavecRtShadowGlobal);
  }
}

void __weavec_rt_globals_unregister(const struct __weavec_rt_global *globals,
                                    uint64_t n,
                                    const struct __weavec_rt_frame *const *frames,
                                    uint64_t m) {
  size_t i;
  (void)frames;
  (void)m;
  ++__weavec_rt_held.ended;
  weavecRtForgetParts();
  weavecRtLock(&unitLock);
  for (i = 0; i < unitCount; ++i)
    if (units[i].globals == globals) {
      units[i] = units[unitCount - 1];
      --unitCount;
      break;
    }
  __atomic_add_fetch(&definedGeneration, 1, __ATOMIC_RELEASE);
  weavecRtUnlock(&unitLock);
  for (i = 0; i < n; ++i)
    weavecRtShadowClear(globals[i].address,
                        globals[i].address + globals[i].padded);
}

const struct __weavec_rt_global *weavecRtGlobalAt(uintptr_t address) {
  const size_t count = __atomic_load_n(&unitCount, __ATOMIC_ACQUIRE);
  size_t i;
  uint64_t j;
  for (i = 0; i < count; ++i)
    for (j = 0; j < units[i].n; ++j) {
      const struct __weavec_rt_global *global = &units[i].globals[j];
      if (address >= global->address &&
          address - global->address < global->padded)
        return global;
    }
  return NULL;
}

int weavecRtFrameKnown(const struct __weavec_rt_frame *frame) {
  const size_t count = __atomic_load_n(&unitCount, __ATOMIC_ACQUIRE);
  size_t i;
  uint64_t j;
  for (i = 0; i < count; ++i)
    for (j = 0; j < units[i].m; ++j)
      if (units[i].frames[j] == frame)
        return 1;
  return 0;
}

/*===-- What the units define (RFC 0056 section 3) -------------------------===*/

/* Section 3.1: the lists of extents the units registered, and the objects
 * the runtime records for the process (its arguments and environment). */
typedef struct {
  const struct __weavec_rt_extent *extents;
  uint64_t n;
} ExtentList;
static ExtentList *extentLists;
static size_t extentListCount;
static size_t extentListRoom;
typedef struct {
  uintptr_t address;
  uint64_t size;
} ProcessExtent;
static ProcessExtent *processExtents;
static size_t processExtentCount;
static size_t processExtentRoom;

/* Room for one more element of `size` bytes in the table `*table` of
 * `*room`, which holds `count`; 0 when it cannot be mapped. */
static int growTable(void **table, size_t *room, size_t count, size_t size) {
  if (count == *room) {
    const size_t wanted = *room != 0 ? *room * 2 : 256;
    void *grown = mmap(NULL, wanted * size, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANON, -1, 0);
    if (grown == MAP_FAILED)
      return 0;
    weavecRtExcluded(grown, wanted * size);
    if (count != 0)
      memcpy(grown, *table, count * size);
    /* (The old table stays mapped: a reader may hold it.) */
    *table = grown;
    *room = wanted;
  }
  return 1;
}

void __weavec_rt_extents_register(const struct __weavec_rt_extent *extents,
                                  uint64_t n) {
  (void)weavecRtInitialize();
  weavecRtLock(&unitLock);
  if (growTable((void **)&extentLists, &extentListRoom, extentListCount,
                sizeof(ExtentList))) {
    extentLists[extentListCount].extents = extents;
    extentLists[extentListCount].n = n;
    ++extentListCount;
    __atomic_add_fetch(&definedGeneration, 1, __ATOMIC_RELEASE);
  }
  weavecRtUnlock(&unitLock);
}

void __weavec_rt_extents_unregister(const struct __weavec_rt_extent *extents,
                                    uint64_t n) {
  size_t i;
  (void)n;
  weavecRtForgetParts();
  weavecRtLock(&unitLock);
  for (i = 0; i < extentListCount; ++i)
    if (extentLists[i].extents == extents) {
      extentLists[i] = extentLists[extentListCount - 1];
      --extentListCount;
      break;
    }
  __atomic_add_fetch(&definedGeneration, 1, __ATOMIC_RELEASE);
  weavecRtUnlock(&unitLock);
}

void weavecRtAddExtent(uintptr_t address, uint64_t size) {
  weavecRtLock(&unitLock);
  if (growTable((void **)&processExtents, &processExtentRoom,
                processExtentCount, sizeof(ProcessExtent))) {
    processExtents[processExtentCount].address = address;
    processExtents[processExtentCount].size = size;
    ++processExtentCount;
    __atomic_add_fetch(&definedGeneration, 1, __ATOMIC_RELEASE);
  }
  weavecRtUnlock(&unitLock);
}

/* What the program mapped (RFC 0056 amendment 43), in no order. */
typedef struct {
  uintptr_t low;
  uintptr_t high;
} Mapping;
static Mapping *mappings;
static size_t mappingCount;
static size_t mappingRoom;
static WeavecRtLock mappingLock;

static void addMapping(uintptr_t low, uintptr_t high) {
  if (low < high && growTable((void **)&mappings, &mappingRoom, mappingCount,
                              sizeof(Mapping))) {
    mappings[mappingCount].low = low;
    mappings[mappingCount].high = high;
    __atomic_store_n(&mappingCount, mappingCount + 1, __ATOMIC_RELAXED);
  }
}

/* Takes `[low, high)` out of the mappings; what is left of one on either
 * side of it stays one. */
static void cutMappings(uintptr_t low, uintptr_t high) {
  size_t i = 0;
  while (i < mappingCount) {
    const Mapping old = mappings[i];
    if (old.high <= low || old.low >= high) {
      ++i;
      continue;
    }
    /* (The last one takes its place, and is looked at next; the pieces go
     * to the end, and are outside the range.) */
    mappings[i] = mappings[mappingCount - 1];
    __atomic_store_n(&mappingCount, mappingCount - 1, __ATOMIC_RELAXED);
    addMapping(old.low, low);
    addMapping(high, old.high);
  }
}

void weavecRtAddMapping(uintptr_t low, uint64_t size) {
  const uintptr_t high = low + size;
  size_t i;
  weavecRtLock(&mappingLock);
  /* (Pages mapped inside a range the program reserved stay part of it.) */
  for (i = 0; i < mappingCount; ++i)
    if (mappings[i].low <= low && high <= mappings[i].high)
      break;
  if (i == mappingCount) {
    cutMappings(low, high);
    addMapping(low, high);
  }
  weavecRtUnlock(&mappingLock);
}

void weavecRtDropMapping(uintptr_t low, uint64_t size) {
  const uintptr_t page = (uintptr_t)sysconf(_SC_PAGESIZE);
  weavecRtLock(&mappingLock);
  cutMappings(low, (low + size + page - 1) & ~(page - 1));
  weavecRtUnlock(&mappingLock);
}

int weavecRtMappingAt(uintptr_t address, uintptr_t *base, uint64_t *size) {
  int found = 0;
  size_t i;
  if (__atomic_load_n(&mappingCount, __ATOMIC_RELAXED) == 0)
    return 0;
  weavecRtLock(&mappingLock);
  for (i = 0; i < mappingCount; ++i)
    /* One past the end is its end, unless another starts there. */
    if (address >= mappings[i].low && address <= mappings[i].high &&
        (!found || address != mappings[i].high)) {
      *base = mappings[i].low;
      *size = mappings[i].high - mappings[i].low;
      found = 1;
    }
  weavecRtUnlock(&mappingLock);
  return found;
}

/* The index: every registered global and extent, sorted by address, made
 * again when a unit comes or goes. A reader takes the current one without
 * a lock; one that was replaced stays mapped. */
typedef struct {
  uintptr_t address;
  uint64_t size;
  const struct __weavec_rt_global *global;
} Defined;
typedef struct {
  uint64_t generation;
  size_t count;
  Defined entries[];
} DefinedIndex;
static DefinedIndex *definedIndex;

static void siftDefined(Defined *entries, size_t root, size_t count) {
  for (;;) {
    size_t child = 2 * root + 1;
    Defined swap;
    if (child >= count)
      return;
    if (child + 1 < count &&
        entries[child].address < entries[child + 1].address)
      ++child;
    if (entries[root].address >= entries[child].address)
      return;
    swap = entries[root];
    entries[root] = entries[child];
    entries[child] = swap;
    root = child;
  }
}

static void sortDefined(Defined *entries, size_t count) {
  size_t i;
  for (i = count / 2; i-- > 0;)
    siftDefined(entries, i, count);
  for (i = count; i-- > 1;) {
    const Defined swap = entries[0];
    entries[0] = entries[i];
    entries[i] = swap;
    siftDefined(entries, 0, i);
  }
}

/* The current index, made if a unit came or went since the last; null
 * when it cannot be mapped. */
static const DefinedIndex *definedNow(void) {
  DefinedIndex *index = __atomic_load_n(&definedIndex, __ATOMIC_ACQUIRE);
  const uint64_t generation =
      __atomic_load_n(&definedGeneration, __ATOMIC_ACQUIRE);
  size_t count = 0;
  size_t at = 0;
  size_t bytes;
  size_t i;
  uint64_t j;
  if (index != NULL && index->generation == generation)
    return index;
  weavecRtLock(&unitLock);
  index = definedIndex;
  if (index != NULL && index->generation == definedGeneration) {
    weavecRtUnlock(&unitLock);
    return index;
  }
  for (i = 0; i < unitCount; ++i)
    count += units[i].n;
  for (i = 0; i < extentListCount; ++i)
    count += extentLists[i].n;
  count += processExtentCount;
  bytes = sizeof(DefinedIndex) + (count + 1) * sizeof(Defined);
  index = (DefinedIndex *)mmap(NULL, bytes, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANON, -1, 0);
  if (index == MAP_FAILED) {
    weavecRtUnlock(&unitLock);
    return NULL;
  }
  weavecRtExcluded(index, bytes);
  for (i = 0; i < unitCount; ++i)
    for (j = 0; j < units[i].n; ++j) {
      index->entries[at].address = units[i].globals[j].address;
      index->entries[at].size = units[i].globals[j].size;
      index->entries[at].global = &units[i].globals[j];
      ++at;
    }
  for (i = 0; i < extentListCount; ++i)
    for (j = 0; j < extentLists[i].n; ++j) {
      const struct __weavec_rt_extent *extent = &extentLists[i].extents[j];
      uintptr_t address =
          (uintptr_t)((intptr_t)(uintptr_t)extent + (intptr_t)extent->address);
      if ((extent->size & WeavecRtExtentFar) != 0)
        address = *(const uintptr_t *)address;
      index->entries[at].address = address;
      index->entries[at].size = extent->size & ~WeavecRtExtentFar;
      index->entries[at].global = NULL;
      ++at;
    }
  for (i = 0; i < processExtentCount; ++i) {
    index->entries[at].address = processExtents[i].address;
    index->entries[at].size = processExtents[i].size;
    index->entries[at].global = NULL;
    ++at;
  }
  sortDefined(index->entries, at);
  index->count = at;
  index->generation = definedGeneration;
  __atomic_store_n(&definedIndex, index, __ATOMIC_RELEASE);
  weavecRtUnlock(&unitLock);
  return index;
}

uint64_t weavecRtDefinedGeneration(void) {
  return __atomic_load_n(&definedGeneration, __ATOMIC_ACQUIRE);
}

int weavecRtDefinedAt(uintptr_t address, uintptr_t *base, uint64_t *size,
                      const struct __weavec_rt_global **global) {
  const DefinedIndex *index = definedNow();
  size_t low = 0;
  size_t high;
  if (index == NULL || index->count == 0)
    return 0;
  /* The last entry that starts at or before the address. */
  high = index->count;
  while (low < high) {
    const size_t middle = low + (high - low) / 2;
    if (index->entries[middle].address <= address)
      low = middle + 1;
    else
      high = middle;
  }
  /* (Two literals the linker merged share their end: the one before may
   * hold an address the later one starts after.) */
  for (high = 0; low != 0 && high < 4; ++high) {
    const Defined *entry = &index->entries[--low];
    /* One past the object is its end, and in no other: the next entry
     * starts after it. */
    if (address - entry->address <= entry->size) {
      *base = entry->address;
      *size = entry->size;
      *global = entry->global;
      return 1;
    }
  }
  return 0;
}

/* The lowest address of the process's arguments, which the kernel puts at
 * the top of the main thread's stack: the arrays of argv and of the
 * environment, and above them their strings. No frame is above it, and it
 * lives as long as the process. */
static uintptr_t argumentsLow;
/* Where the strings start (characters, and nothing else), and their end. */
static uintptr_t argumentsText;
static uintptr_t argumentsHigh;

int weavecRtInArguments(uintptr_t address, int *text) {
  *text = address >= argumentsText;
  return argumentsHigh != 0 && address >= argumentsLow &&
         address < argumentsHigh;
}

/* The program's arguments and environment, as the process got them: the
 * two arrays and each string. */
static void recordStrings(char **strings, size_t limit) {
  size_t count = 0;
  if (strings == NULL)
    return;
  while (count < limit && strings[count] != NULL) {
    weavecRtAddExtent((uintptr_t)strings[count], strlen(strings[count]) + 1);
    ++count;
  }
  weavecRtAddExtent((uintptr_t)strings, (count + 1) * sizeof(char *));
}

#if defined(__APPLE__) || defined(__GLIBC__)
/* (Both pass a constructor what `main` gets.) */
__attribute__((constructor)) static void recordArguments(int argc, char **argv,
                                                         char **envp) {
  if (argc > 0 && argc < (1 << 20) && argv != NULL) {
    recordStrings(argv, (size_t)argc);
    argumentsLow = (uintptr_t)argv;
    /* (The strings follow one another, the arguments' and then the
     * environment's. A top of the stack as the C library tells it may be
     * below them.) */
    if ((uintptr_t)argv[0] > argumentsLow) {
      uintptr_t end = (uintptr_t)argv[0];
      size_t i;
      for (i = 0; argv[i] != NULL && (uintptr_t)argv[i] == end; ++i)
        end += strlen(argv[i]) + 1;
      for (i = 0; envp != NULL && envp[i] != NULL && (uintptr_t)envp[i] == end;
           ++i)
        end += strlen(envp[i]) + 1;
      argumentsText = (uintptr_t)argv[0];
      argumentsHigh = end;
    }
  }
  recordStrings(envp, (size_t)1 << 16);
}
#else
extern char **environ;
__attribute__((constructor)) static void recordArguments(void) {
  recordStrings(environ, (size_t)1 << 16);
  argumentsLow = (uintptr_t)environ;
}
#endif

/*===-- Fortified sizes (RFC 0036 section 6) ------------------------------===*/

WEAVEC_RT_SLOW void __weavec_rt_limit_fail(uintptr_t address, uint64_t width,
                                           uint64_t limit,
                                           const struct __weavec_rt_site *site) {
  weavecRtFailObject("intra-object-overflow", "destination", address, width,
                     address, address + limit, site);
}

/*===-- Safe functions (RFC 0041 sections 4 and 5) -------------------------===*/

/* What the bounds [lo, hi) of a pointer say of an access outside them: a null
 * pointer has none. */
static int nullBounds(uintptr_t address, uint64_t width, uintptr_t lo,
                      uintptr_t hi, const struct __weavec_rt_site *site) {
  if (lo != 0 || hi != 0)
    return 0;
  weavecRtFail("null-dereference", address, width, site);
  return 1;
}

WEAVEC_RT_SLOW void __weavec_rt_bounds_fail(uintptr_t address, uint64_t width,
                                            uintptr_t lo, uintptr_t hi,
                                            const struct __weavec_rt_site *site) {
  if (!nullBounds(address, width, lo, hi, site))
    weavecRtFailObject("pointer-out-of-bounds", "bounds of the pointer",
                       address, width, lo, hi, site);
}

/* RFC 0056 section 5: outside a found bound. */
WEAVEC_RT_SLOW void
__weavec_rt_found_fail(uintptr_t address, uint64_t width, uintptr_t lo,
                       uintptr_t hi, const struct __weavec_rt_site *site,
                       const struct __weavec_rt_question *question) {
  /* (RFC 0056 amendment 74: a pointer that is only copied may be to a block
   * that was released: it reaches that block's bytes alone, RFC 0058.) */
  if (site != NULL && (site->flags & WeavecRtSiteBelieved) != 0 &&
      weavecRtBoundRecord(address) == 2)
    return;
  weavecRtFailFound(address, width, lo, hi, site, question);
}

/*===-- The monitor of foreign calls (RFC 0057 section 8) -------------------===*/

/* A contract is what nothing checks: the checked build tests the bytes
 * that follow what a foreign function may write. The watches of a thread
 * are a short stack, since a foreign function may call back into code that
 * calls another: `before` pushes one for every call (an empty one when the
 * bytes have no redzone after them) and `after` takes the newest of its
 * pointer and argument, which is the top unless a call above it never came
 * back (a `longjmp` or an exception out of it). The site is no part of the
 * name: the compiler makes a call's site again after inlining, and joins
 * the `after` calls of two paths. A watch a call never came back to is
 * dropped without a report; its bytes are put back only if they are still
 * the pattern in a redzone (the memory may be another object's by then). A
 * full stack is emptied the same way before the next watch. */
enum { ForeignWatches = 8, ForeignBytes = 32 };

struct ForeignWatch {
  uintptr_t pointer;
  /* The first byte after the bytes the contract gives. */
  uintptr_t end;
  uint64_t bytes;
  const struct __weavec_rt_site *site;
  const char *function;
  uint32_t argument;
  /* The redzone bytes watched, and whether they hold the pattern (a
   * global's are only remembered: its memory may be read-only). */
  uint8_t count;
  uint8_t patterned;
  unsigned char saved[ForeignBytes];
};

/* (One thread-local object: a call finds its thread's state once.) */
struct ForeignState {
  unsigned depth;
  struct ForeignWatch watch[ForeignWatches];
};
static __thread struct ForeignState foreignState;

/* The pattern: byte i is 0xA5 ^ (i * 29). */
static const unsigned char foreignPattern[ForeignBytes] = {
    0xA5, 0xB8, 0x9F, 0xF2, 0xD1, 0x34, 0x0B, 0x6E, 0x4D, 0xA0, 0x87,
    0x9A, 0xF9, 0xDC, 0x33, 0x16, 0x75, 0x48, 0xAF, 0x82, 0xE1, 0xC4,
    0xDB, 0x3E, 0x1D, 0x70, 0x57, 0xAA, 0x89, 0xEC, 0xC3, 0x26};

/* The bytes from `end` that belong to no object and are the runtime's: the
 * rest of the granule an object ends in, and the redzone that follows (a
 * heap slot's tail, a frame's, a global's); 0 when `end` is not where an
 * object ends. `*writable`: a heap's or a frame's. */
static unsigned foreignRedzone(uintptr_t end, uint64_t bytes, int *writable) {
  const unsigned offset = (unsigned)(end & 15U);
  unsigned count = 0;
  uintptr_t slot;
  uintptr_t at;
  *writable = 1;
  if (!weavecRtShadowReady() || !weavecRtInWindow(end) || end < 16)
    return 0;
  if (offset != 0) {
    const unsigned char last = *weavecRtShadowOf(end);
    if (weavecRtShadowFull(last) || weavecRtShadowPoison(last) ||
        weavecRtShadowBytes(last) != offset)
      return 0;
    count = 16 - offset;
  } else if (bytes != 0 && !weavecRtShadowFull(*weavecRtShadowOf(end - 1))) {
    return 0;
  }
  for (at = end + count; count < ForeignBytes; at += 16) {
    const unsigned char next = *weavecRtShadowOf(at);
    if (next == WeavecRtShadowGlobal)
      *writable = 0;
    else if (next != WeavecRtShadowHeapTail && next != WeavecRtShadowStackMid &&
             next != WeavecRtShadowStackRight &&
             next != WeavecRtShadowStackDynamic)
      break;
    count += 16;
  }
  if (count == 0)
    return 0;
  /* A slot of the arena ends where the next begins, and a slot not handed
   * out yet has a tail's shadow: the bytes past this one's end are not
   * its redzone (another thread may allocate them while the call runs).
   * With no bytes the slot is `end`'s own: a pointer into an object (or
   * past its last byte, which is never its slot's last) lies in its slot,
   * and so does a `malloc(0)` block's. */
  slot = weavecRtHeapSlotEnd(bytes != 0 ? end - 1 : end);
  if (slot != 0) {
    if (end + count > slot)
      count = slot > end ? (unsigned)(slot - end) : 0;
    return count > ForeignBytes ? ForeignBytes : count;
  }
  /* (The granule's rest alone says nothing of whose it is: a global's
   * padding may be read-only.) */
  if (count != 0 && count < 16 && weavecRtHeapObjectAt(end - 1).found == 0)
    *writable = 0;
  return count > ForeignBytes ? ForeignBytes : count;
}

/* The first byte of the watch that is not what `before` left, or 0. */
static uintptr_t foreignChanged(const struct ForeignWatch *watch) {
  const unsigned char *at = (const unsigned char *)watch->end;
  const unsigned char *left = watch->patterned ? foreignPattern : watch->saved;
  unsigned i;
  if (memcmp(at, left, watch->count) == 0)
    return 0;
  for (i = 0; at[i] == left[i]; ++i)
    ;
  return watch->end + i;
}

/* Drops the watches from `depth` up, which belong to calls that did not
 * return to their `after`. */
static __attribute__((noinline)) void foreignDrop(struct ForeignState *state,
                                                  unsigned depth) {
  while (state->depth > depth) {
    const struct ForeignWatch *watch = &state->watch[--state->depth];
    int writable = 0;
    if (watch->count != 0 && watch->patterned &&
        foreignRedzone(watch->end, watch->bytes, &writable) >= watch->count &&
        writable && foreignChanged(watch) == 0)
      memcpy((void *)watch->end, watch->saved, watch->count);
  }
}

uint32_t __weavec_rt_foreign_before(const void *pointer, uint64_t bytes,
                                    const struct __weavec_rt_site *site,
                                    const char *function, uint32_t argument) {
  struct ForeignState *state = &foreignState;
  const uintptr_t end = (uintptr_t)pointer + (uintptr_t)bytes;
  struct ForeignWatch *watch;
  int writable = 0;
  unsigned count;
  if (state->depth >= ForeignWatches)
    foreignDrop(state, 0);
  count = pointer == NULL || end < (uintptr_t)pointer
              ? 0
              : foreignRedzone(end, bytes, &writable);
  watch = &state->watch[state->depth++];
  watch->pointer = (uintptr_t)pointer;
  watch->argument = argument;
  watch->count = (uint8_t)count;
  if (count == 0)
    return 1;
  watch->end = end;
  watch->bytes = bytes;
  watch->site = site;
  watch->function = function;
  watch->patterned = (uint8_t)writable;
  memcpy(watch->saved, (const void *)end, count);
  if (writable)
    memcpy((void *)end, foreignPattern, count);
  return 1;
}

void __weavec_rt_foreign_after(const void *pointer, uint32_t argument,
                               uint32_t watched) {
  struct ForeignState *state;
  unsigned depth;
  const struct ForeignWatch *watch;
  uintptr_t changed;
  int writable = 0;
  int still;
  if (watched == 0)
    return;
  state = &foreignState;
  depth = state->depth;
  /* The call's watch: the newest of this argument. */
  while (depth != 0 && (state->watch[depth - 1].pointer != (uintptr_t)pointer ||
                        state->watch[depth - 1].argument != argument))
    --depth;
  if (depth == 0)
    return;
  if (depth != state->depth)
    foreignDrop(state, depth);
  watch = &state->watch[--state->depth];
  if (watch->count == 0)
    return;
  changed = foreignChanged(watch);
  /* Code the call ran may have changed whose the bytes are (a callback
   * that grew the block in its slot with `realloc`, or released it): they
   * are compared only while they are still the redzone `before` watched,
   * and put back only then or while they still hold the pattern. */
  still = foreignRedzone(watch->end, watch->bytes, &writable) >= watch->count &&
          writable == watch->patterned;
  if (watch->patterned && (still || changed == 0))
    memcpy((void *)watch->end, watch->saved, watch->count);
  if (still && changed != 0)
    weavecRtFailForeign(watch->function, watch->bytes, watch->argument,
                        changed, watch->site);
}

WEAVEC_RT_SLOW void
__weavec_rt_convert_fail(uintptr_t address, uint64_t width, uintptr_t lo,
                         uintptr_t hi, const struct __weavec_rt_site *site) {
  weavecRtFailObject("bounds-conversion", "bounds of the pointer", address,
                     width, lo, hi, site);
}

void __weavec_rt_convert_string(uintptr_t address, uintptr_t hi,
                                const struct __weavec_rt_site *site) {
  if (address == 0)
    return;
  if (hi <= address || memchr((const void *)address, 0, hi - address) == NULL)
    weavecRtFail("unterminated-string", address,
                 hi > address ? hi - address : 0, site);
}

/* RFC 0048 section 3: a string a fast unit's safe function is handed by
 * code that is not safe. One inside a live heap block ends in a zero byte
 * at the latest on the byte after the block (RFC 0042 section 8), so it is
 * taken at once; any other is scanned against the shadow. */
void __weavec_rt_string_entry(const char *s,
                              const struct __weavec_rt_site *site) {
  if (s != NULL && weavecRtInLiveBlock((uintptr_t)s))
    return;
  (void)__weavec_rt_strlen(s, ~(uint64_t)0, site);
}

/* RFC 0045 (Y4): a safe function's result into its own frame. The inline
 * test takes a range below the stack pointer; only an address on this
 * thread's stack is one (another mapping may lie below a short stack). */
void __weavec_rt_frame_escape(uintptr_t address, const char *function,
                              const struct __weavec_rt_site *site) {
  char message[320];
  uintptr_t low = 0;
  uintptr_t high = 0;
  weavecRtOwnStack(&low, &high);
  if (address < low || address >= high)
    return;
  (void)snprintf(message, sizeof message,
                 "result of '%s' points into its own frame at 0x%lx",
                 function != NULL ? function : "?", (unsigned long)address);
  weavecRtFailMessage("stack-escape", message, site);
}

/* RFC 0041 section 6: a safe C function's result, or a pointer in it,
 * points to a local of the function that was placed on the heap. */
void __weavec_rt_local_escape(const char *function, const char *local,
                              const struct __weavec_rt_site *site) {
  char message[320];
  const int named = local != NULL && *local != 0;
  (void)snprintf(message, sizeof message, "result of '%s' points to %s%s%s",
                 function != NULL ? function : "?",
                 named ? "its local '" : "a temporary of its own",
                 named ? local : "", named ? "'" : "");
  weavecRtFailMessage("stack-escape", message, site);
}

/*===-- Array bounds (section 5.4) -----------------------------------------===*/

/* Clang's `array-bounds` instrumentation calls these with its own site
 * record; UBSan's runtime, when linked, provides them instead. */
struct weavecRtUbsanLocation {
  const char *file;
  uint32_t line;
  uint32_t column;
};
struct weavecRtUbsanOutOfBounds {
  struct weavecRtUbsanLocation location;
  const void *arrayType;
  const void *indexType;
};

WEAVEC_RT_REPLACEABLE void
__ubsan_handle_out_of_bounds(void *data, uintptr_t index);
WEAVEC_RT_REPLACEABLE __attribute__((noreturn)) void
__ubsan_handle_out_of_bounds_abort(void *data, uintptr_t index);

void __ubsan_handle_out_of_bounds(void *data, uintptr_t index) {
  const struct weavecRtUbsanOutOfBounds *bounds =
      (const struct weavecRtUbsanOutOfBounds *)data;
  struct __weavec_rt_site site;
  weavecRtSiteSet(&site, bounds->location.file, bounds->location.line,
                  bounds->location.column, WeavecRtSiteReport);
  weavecRtFail("index-out-of-bounds", index, 0, &site);
}

void __ubsan_handle_out_of_bounds_abort(void *data, uintptr_t index) {
  const struct weavecRtUbsanOutOfBounds *bounds =
      (const struct weavecRtUbsanOutOfBounds *)data;
  struct __weavec_rt_site site;
  weavecRtSiteSet(&site, bounds->location.file, bounds->location.line,
                  bounds->location.column, 0);
  weavecRtFail("index-out-of-bounds", index, 0, &site);
  __builtin_trap();
}

/*===-- What a safe function leaves undefined (RFC 0051 section 3) ---------===*/

/* Each stop is a report that ends the program in every mode: there is no
 * value to go on with. The entry points are trivial wrappers of noinline
 * helpers, as the guards' slow paths are. */

static __attribute__((noinline, noreturn)) void
stopUndefined(const char *kind, const char *message,
              const struct __weavec_rt_site *site) {
  weavecRtFailMessage(kind, message, site);
}

void __weavec_rt_unreachable(const struct __weavec_rt_site *site) {
  stopUndefined("unreachable",
                "reached code the program says cannot be reached", site);
}

void __weavec_rt_missing_return(const struct __weavec_rt_site *site) {
  stopUndefined("missing-return",
                "the function ended without returning a value", site);
}

static __attribute__((noinline, noreturn)) void
stopDivision(const struct __weavec_rt_site *site, unsigned bits) {
  char message[64];
  if (bits == 0)
    stopUndefined("division-by-zero", "division by zero", site);
  (void)snprintf(message, sizeof message,
                 "the least %u-bit integer divided by -1", bits);
  stopUndefined("division-overflow", message, site);
}

void __weavec_rt_division(const struct __weavec_rt_site *site, unsigned bits) {
  stopDivision(site, bits);
}

/* Clang's `return` and `unreachable` checks (SanitizerKind::Return in a safe
 * C++ unit) call these with their own location record; UBSan's runtime,
 * when linked, provides them instead. */
struct weavecRtUbsanAt {
  struct weavecRtUbsanLocation location;
};

WEAVEC_RT_REPLACEABLE __attribute__((noreturn)) void
__ubsan_handle_missing_return(void *data);
WEAVEC_RT_REPLACEABLE __attribute__((noreturn)) void
__ubsan_handle_builtin_unreachable(void *data);

static __attribute__((noinline, noreturn)) void
stopAt(const char *kind, const char *message, const void *data) {
  const struct weavecRtUbsanAt *at = (const struct weavecRtUbsanAt *)data;
  struct __weavec_rt_site site;
  weavecRtSiteSet(&site, at->location.file, at->location.line,
                  at->location.column, 0);
  stopUndefined(kind, message, &site);
}

void __ubsan_handle_missing_return(void *data) {
  stopAt("missing-return", "the function ended without returning a value",
         data);
}

void __ubsan_handle_builtin_unreachable(void *data) {
  stopAt("unreachable", "reached code the program says cannot be reached",
         data);
}
