/*===- weavec_rt.h - The WeaveC runtime's internal interface ------*- C -*-===*\
|*
|* Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
|* See LICENSE for license information.
|* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
|*
|*===----------------------------------------------------------------------===*|
|*
|* RFC 0035, section 5, and RFC 0036, section 5. Shared by the runtime's own
|* sources and its tests;
|* not installed. Compiled code reaches the runtime through the entry points
|* the guard pass calls (lib/Frontend/GuardPass*.cpp declares the same
|* ones), the shadow descriptor it reads inline, and the standard allocation
|* functions weavec_malloc.c defines.
|*
\*===----------------------------------------------------------------------===*/

#ifndef WEAVEC_RUNTIME_WEAVEC_RT_H
#define WEAVEC_RUNTIME_WEAVEC_RT_H

#include <stdarg.h>
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <wchar.h>

/* The entry points the library exports (runtime/weavec_rt.exports lists
 * them); everything else the runtime defines is hidden. */
#define WEAVEC_RT_API __attribute__((visibility("default")))
/* An entry point a program may define itself (an allocation function, ASan's
 * and UBSan's interface): weak on ELF, so that a -static program's own links
 * beside the archive. Not on Darwin, where ld64 would take an archive
 * member's strong definition over the library's weak one. */
#if defined(__APPLE__)
#define WEAVEC_RT_REPLACEABLE WEAVEC_RT_API
#else
#define WEAVEC_RT_REPLACEABLE WEAVEC_RT_API __attribute__((weak))
#endif

/* The guards' slow paths keep every register of their caller, so that an
 * inline guard costs the code around it no spills and the register
 * allocator no live-range splits; the guard pass calls them so on AArch64
 * and x86-64. Clang builds the runtime. */
#if defined(__aarch64__) || defined(__x86_64__)
#define WEAVEC_RT_SLOW __attribute__((preserve_all))
#else
#define WEAVEC_RT_SLOW
#endif

/*===-- The shadow (section 2.2) ------------------------------------------===*/

/* One byte per 16-byte granule of a window of the address space, at
 * base + ((address >> 4) & mask). The guard pass reads `base` and `mask` at
 * offsets 0 and 8 once per function. Until the shadow is reserved, and when
 * it cannot be, `mask` is 0 and `base` points to zero bytes the frame code
 * may scribble on: every guard then passes, because the slow path knows. */
struct __weavec_rt_shadow_t {
  uintptr_t base;
  uintptr_t mask;
  /* Addresses at or above 1 << bits alias lower ones (section 2.2). */
  unsigned bits;
};

WEAVEC_RT_API extern struct __weavec_rt_shadow_t __weavec_rt_shadow;

/* Shadow values. 0: the granule's 16 bytes are addressable; 1-15: its first
 * k bytes are; the rest name why bytes are not. */
/* RFC 0037 section 7.1: 0x00-0x7F, the whole granule is addressable, in an
 * object of this color (0: untracked or uncolored); 0x80-0xEF, `1ccc
 * kkkk`, its first k bytes (1-15) are, in an object whose color's low three
 * bits are ccc (a color's are never 111); 0xF0-0xFF, poison. */
enum {
  WeavecRtShadowAddressable = 0x00,
  WeavecRtShadowGranule = 16,
  WeavecRtShadowPoisonFrom = 0xF0,
  WeavecRtShadowStackLeft = 0xF1,
  WeavecRtShadowStackMid = 0xF2,
  WeavecRtShadowStackRight = 0xF3,
  WeavecRtShadowStackDynamic = 0xF4,
  /* RFC 0037 section 9: a frame that returned. */
  WeavecRtShadowReturned = 0xF5,
  /* RFC 0036 section 5: poisoned by the program through ASan's interface. */
  WeavecRtShadowUser = 0xF7,
  WeavecRtShadowStackScope = 0xF8,
  WeavecRtShadowGlobal = 0xF9,
  WeavecRtShadowHeapTail = 0xFA,
  /* RFC 0039 section 5: a container's storage past its elements. */
  WeavecRtShadowContainer = 0xFC,
  WeavecRtShadowHeapFreed = 0xFD,
  /* The lowest WeavecRtNullPage bytes: an access there is through null. */
  WeavecRtShadowNull = 0xFE
};
enum { WeavecRtNullPage = 65536 };

static inline int weavecRtShadowFull(unsigned char v) { return v < 0x80; }
static inline int weavecRtShadowPoison(unsigned char v) {
  return v >= WeavecRtShadowPoisonFrom;
}
/* The addressable bytes of a granule that is neither whole nor poison. */
static inline unsigned weavecRtShadowBytes(unsigned char v) { return v & 15U; }
static inline unsigned char weavecRtShadowPartialOf(unsigned color,
                                                    unsigned k) {
  return (unsigned char)(0x80 | ((color & 7U) << 4) | k);
}
/* The low three bits of a granule's color, whole or partial. */
static inline unsigned weavecRtShadowClass(unsigned char v) {
  return v < 0x80 ? (v & 7U) : ((v >> 4) & 7U);
}
/* The n-th color: 1 <= color <= 126, low bits never 7; n apart by less
 * than 111 differ. */
static inline unsigned char weavecRtColor(uint64_t n) {
  const unsigned m = (unsigned)(n % 111) + 1;
  return (unsigned char)(((m / 7) << 3) | (m % 7));
}

static inline int weavecRtShadowReady(void) {
  return __atomic_load_n(&__weavec_rt_shadow.mask, __ATOMIC_ACQUIRE) != 0;
}

/* Whether the shadow describes `address` itself rather than an alias. */
static inline int weavecRtInWindow(uintptr_t address) {
  return __weavec_rt_shadow.bits >= 64 ||
         (address >> __weavec_rt_shadow.bits) == 0;
}

static inline unsigned char *weavecRtShadowOf(uintptr_t address) {
  return (unsigned char *)(__weavec_rt_shadow.base +
                           ((address >> 4) & __weavec_rt_shadow.mask));
}

/* Whether the n bytes at `address` are addressable, decided from one
 * eight-byte load of the shadow (the inline guard's chunk check); 0 when
 * that cannot tell (more than 113 bytes, or a poisoned byte), for the full
 * check to decide. */
static inline int weavecRtQuickOk(uintptr_t address, uint64_t n) {
  uint64_t last;
  unsigned shift;
  uint64_t chunk;
  unsigned char value;
  if (n == 0)
    return 1;
  if (n > 113 || !weavecRtShadowReady() || !weavecRtInWindow(address))
    return 0;
  last = (address & 15) + n - 1;
  shift = (unsigned)(last >> 4) * 8;
  /* (The shadow has room for an eight-byte load past its last byte.) */
  __builtin_memcpy(&chunk, weavecRtShadowOf(address), sizeof chunk);
  if (shift != 0 &&
      (chunk & (((uint64_t)1 << shift) - 1) & 0x8080808080808080ULL) != 0)
    return 0;
  value = (unsigned char)(chunk >> shift);
  return weavecRtShadowFull(value) ||
         (!weavecRtShadowPoison(value) &&
          (last & 15) < weavecRtShadowBytes(value));
}

/* Writes `value` over the shadow of [base, base + size), 16-aligned base,
 * whole granules (the last one partial counts whole). */
void weavecRtShadowSet(uintptr_t base, size_t size, unsigned char value);

/* Marks [base, base + size) addressable, in an object of `color`, and the
 * rest of its last granule not, with `tail`; base is 16-aligned. */
void weavecRtShadowObject(uintptr_t base, size_t size, unsigned char tail,
                          unsigned char color);
/* RFC 0037 section 7.2: the color of the heap slot that holds `address`, or
 * 0 outside the arena. */
unsigned char weavecRtColorOfHeap(uintptr_t address);

/* Clears the shadow of [low, high), rounded outwards to granules; whole
 * pages of it by mapping them afresh. */
void weavecRtShadowClear(uintptr_t low, uintptr_t high);

/* The calling thread's stack top (its highest address) and bottom, or 0. */
uintptr_t weavecRtStackTop(void);
uintptr_t weavecRtStackBottom(void);

struct __weavec_rt_site;

/*===-- The arena (sections 5.1) -------------------------------------------===*/

enum {
  /* 16, 32, ..., 128, then four classes per doubling up to 2^30. */
  WeavecRtClassCount = 100,
  /* Regions: one per class, and spares a class takes when its own is full
   * (RFC 0037 section 2.3). */
  WeavecRtRegionCount = 160,
  WeavecRtSmallClasses = 8,
  /* (RFC 0039 section 4: a live slot word holds a size below 2^28.) */
  WeavecRtMaxClassShift = 28,
  /* A dead slot at least this large gives its pages back. */
  WeavecRtDecommitBytes = 64 * 1024
};

/* One size class: slot = ((offset >> shift) * magic) >> 32. */
struct __weavec_rt_class {
  uint32_t size;
  uint32_t magic;
  uint32_t shift;
  /* Slots in a region. */
  uint32_t capacity;
};

/* What a lookup of an arena pointer needs; `bytes` is 0 until the arena
 * exists, so every pointer is outside it. */
struct __weavec_rt_heap_t {
  uintptr_t base;
  /* WeavecRtRegionCount << shift. */
  uintptr_t bytes;
  /* RFC 0058 section 2: the map of marks, one byte for each granule of the
   * arena (the byte of `p` is at marks + ((p - base) >> 4)), and the window
   * a store marks in: the arena's bytes once a pool exists (no block can be
   * pooled before), 0 until then, so that a program of guarded code pays a
   * compare. */
  uintptr_t marks;
  uintptr_t marked;
  /* Region r's slot words start at meta + (r << (shift - 2)). */
  uintptr_t meta;
  uint32_t shift;
  /* Classes, and regions in use (the classes' own and the spares taken):
   * region r < classes serves class r. */
  uint32_t classes;
  uint32_t regions;
  /* Region r's class geometry (a spare's is its class's). */
  struct __weavec_rt_class table[WeavecRtRegionCount];
};

WEAVEC_RT_API extern struct __weavec_rt_heap_t __weavec_rt_heap;


/* A free or dead slot's word is `next << 2 | state`, the index + 1 of the
 * next slot on its list (0 for none); a live slot's is `size << 4 | form <<
 * 2 | state` (RFC 0039 section 4: what allocated it). */
enum {
  WeavecRtNever = 0,
  WeavecRtLive = 1,
  WeavecRtFree = 2,
  WeavecRtDead = 3,
  WeavecRtWordState = 3,
  WeavecRtWordShift = 2,
  WeavecRtLiveShift = 4
};
/* (WeavecRtFormAny: a release that takes a block of any form.) */
enum { WeavecRtFormMalloc, WeavecRtFormNew, WeavecRtFormNewArray, WeavecRtFormAny };

static inline uint32_t weavecRtWordValue(uint32_t word) {
  return word >> WeavecRtWordShift;
}
static inline uint32_t weavecRtLiveSize(uint32_t word) {
  return word >> WeavecRtLiveShift;
}
static inline unsigned weavecRtLiveForm(uint32_t word) {
  return (word >> WeavecRtWordShift) & 3U;
}

WEAVEC_RT_API void *__weavec_rt_alloc(size_t size, size_t alignment);
WEAVEC_RT_API void __weavec_rt_free(void *p);
WEAVEC_RT_API void *__weavec_rt_realloc(void *p, size_t size);

/* RFC 0054 section 1.1: what an object of a type is made of, for the one
 * question the runtime answers of it: is an object of type T at this
 * address? A type is named by its `identity`: a hash of its name, in the
 * upper half, and one of its name, its size and the offsets where it keeps
 * pointers, so that two definitions
 * of one name that could forge a pointer from each other's bytes are two
 * types. Its parts are every base, member and array element of record type
 * inside it, at any depth, sorted by offset; a part inside a union is
 * marked, and no conversion finds an object there. */
enum {
  /* The type holds no pointer and no `bool`: any type of that kind may
   * view its bytes. */
  WeavecRtLayoutPlain = 1,
  /* A scalar type (the target of a conversion to `int *`). */
  WeavecRtLayoutScalar = 2,
  /* RFC 0056 amendment 46: bytes of no type, which a library call reads (or
   * clears), or writes, through a `void *`. */
  WeavecRtLayoutBytesRead = 4,
  WeavecRtLayoutBytesWritten = 8,
  /* RFC 0054 amendment 39: a type that the unit does not define: `identity`
   * has its name's half alone, and its size is not known. */
  WeavecRtLayoutNamed = 16,
  /* RFC 0054 amendment 42: a struct of a system header. */
  WeavecRtLayoutSystem = 32
};
/* A part inside a union; a pointer (or `bool`) of the type's own bytes,
 * which a view of the bytes as a scalar must not cover: its identity is
 * what it points to (RFC 0054 amendment 23), and 0 for a `bool`, a
 * reference or a pointer to a member. */
enum {
  WeavecRtPartUnion = 1,
  WeavecRtPartPointer = 2,
  /* RFC 0056 section 3: the type's last member, an array (of any number
   * of elements: `T data[]`, `T data[1]`, `T data[n]`). */
  WeavecRtPartTrailing = 4,
  /* RFC 0058 section 8: a pointer the checker calls a link (an owner's
   * member, a member of a library owner's structure). */
  WeavecRtPartLink = 8,
  /* A pointer part that is a `bool`: one byte, not the eight of a pointer. */
  WeavecRtPartBool = 16,
  /* RFC 0056 amendment 58: above this many bits, how many of the part follow
   * one another in each element of an array member (`struct { char name[16]; }
   * e[4]`: 16); 0 for one. */
  WeavecRtPartInnerShift = 8
};
struct __weavec_rt_part {
  uint64_t identity;
  uint32_t offset;
  /* The element size of an array of the part; 0 for one object. */
  uint32_t stride;
  uint32_t elements;
  uint32_t flags;
};
static inline uint32_t
weavecRtPartInner(const struct __weavec_rt_part *part) {
  const uint32_t inner = part->flags >> WeavecRtPartInnerShift;
  return inner == 0 ? 1 : inner;
}
struct __weavec_rt_layout {
  uint64_t identity;
  uint64_t size;
  /* The type's name, an offset from this field. */
  int64_t name;
  uint32_t flags;
  uint32_t count;
  struct __weavec_rt_part parts[];
};
static inline const char *
weavecRtLayoutName(const struct __weavec_rt_layout *layout) {
  return layout != NULL && layout->name != 0
             ? (const char *)&layout->name + layout->name
             : "?";
}

/* RFC 0045 section 2: an allocation site's element type, a key the pass
 * hashes from the type's name (and its unit, for a type without linkage),
 * and the pool the site last resolved: (class + 1) << 32 | (pool + 1).
 * RFC 0054 section 1.2: its layout, when the unit knew one, and the index
 * + 1 of the layout in the runtime's table of types, once resolved. */
struct __weavec_rt_type {
  uint64_t key;
  uint64_t cache;
  const struct __weavec_rt_layout *layout;
  uint64_t type;
  /* RFC 0062 section 2: the types that its blocks hold, a bit each; and
   * WeavecRtHoldsAliased. */
  uint64_t holds;
};
/* RFC 0068 section 1: a block of the type holds an object that others may
 * have pointers to, in a register or on a stack too. It is never pooled again:
 * each release waits for a sweep. */
#define WeavecRtHoldsAliased (UINT64_C(1) << 63)

/* RFC 0062 section 4: the types that the calling thread's functions borrow
 * by a path that no rule follows while what they called runs, which sets and
 * restores them: `types`, whatever releases them, and `globals`, if it may
 * have found them through a global. A typed release of a block that holds one
 * waits for a sweep. */
struct __weavec_rt_held_t {
  uint64_t types;
  uint64_t globals;
  /* RFC 0056 amendment 51: grows whenever the thread ends or resizes a block,
   * and after what may show it that another thread did. A bound found before
   * is not one now. */
  uint64_t ended;
  /* RFC 0054 amendment 35: how many unions the calls that are running were
   * lent. */
  uint64_t lent;
  /* RFC 0054 amendment 52: how many of its running functions' locals the
   * thread records, and the records. The one before the first is no record: its
   * address says where the stack was when the first was made. */
  uint64_t recorded;
  struct __weavec_rt_local *locals;
  /* RFC 0055 amendment 17: the type that the function called `allocator` (a
   * hash of its name) is to allocate for, which it takes when it starts. */
  struct __weavec_rt_type *allocates;
  uint64_t allocator;
};
struct __weavec_rt_local {
  uintptr_t address;
  uint64_t size;
  const struct __weavec_rt_layout *layout;
};
/* A thread records so many, each nearer to the stack pointer than so many
 * bytes when the next is made: the code that records one itself knows both. */
enum { WeavecRtLocals = 1024, WeavecRtNearby = 1 << 20 };
WEAVEC_RT_API extern __thread struct __weavec_rt_held_t __weavec_rt_held;
/* What a thread that recorded none has for `locals`. */
extern struct __weavec_rt_local weavecRtNoLocals[2];
/* What each struct leads to, by the number of its type's bit, for the units
 * that do not define it: the types of the blocks that it owns; all that it
 * and they hold; and all that is changed through what they refer to. Each
 * unit adds its own as the program starts. */
struct __weavec_rt_leads_t {
  uint64_t owned[64];
  uint64_t below[64];
  uint64_t beyond[64];
};
WEAVEC_RT_API extern struct __weavec_rt_leads_t __weavec_rt_leads;
/* Some types, and those that the table says of some structs. */
struct __weavec_rt_types {
  uint64_t bits;
  uint64_t owned;
  uint64_t below;
  uint64_t beyond;
};
struct __weavec_rt_lead {
  uint64_t type; /* Its bit; 0: the unit's globals (`below` alone). */
  struct __weavec_rt_types owned;
  struct __weavec_rt_types below;
  struct __weavec_rt_types beyond;
};
WEAVEC_RT_API void __weavec_rt_add_leads(const struct __weavec_rt_lead *leads,
                                         size_t count);
/* RFC 0055 section 7: a fast safe unit's typed allocation of `size` bytes
 * and its typed release (`size` SIZE_MAX when the release is not sized):
 * `how` is the form (WeavecRtFormMalloc, WeavecRtFormNew,
 * WeavecRtFormNewArray), and for a take WeavecRtHowNothrow, a `new` that
 * returns null rather than throw. Each is section 5's short path, and
 * otherwise the entry point of its form (alloc_typed, new_typed, free_at,
 * delete_at, delete_sized_at and their array forms). */
enum { WeavecRtHowForm = 3, WeavecRtHowNothrow = 4 };

WEAVEC_RT_API void *__weavec_rt_take(size_t size, struct __weavec_rt_type *type,
                                     unsigned how);
WEAVEC_RT_API void __weavec_rt_give(void *p, size_t size, unsigned how,
                                    const struct __weavec_rt_site *site);
/* A program that defines its own `malloc`, `free`, `operator new` or
 * `operator delete`: the short paths stay off (its allocations are its
 * own). */
extern int weavecRtForeign;
/* The shadow or the heap could not be reserved: nothing records what is
 * allocated. */
extern int weavecRtUnrecorded;
/* weavec_host.c (RFC 0038 amendment 31): whether the program is one that
 * weavec-cc did not link, whose calls to `free` the runtime takes; looks at the
 * images loaded since the last time; and whether one of them has guarded code,
 * whose accesses to the program's heap are not checked. */
extern int weavecRtInHost;
void weavecRtScanHost(void);
int weavecRtHostIsGuarded(void);
/* The function that the process's calls of `name` reach; null if there is
 * none. */
void *weavecRtProcessSymbol(const char *name);
/* RFC 0055 section 3: a fast unit's `realloc` (D3): the old block's type
 * wins, from its type's pool; `type`, the site's, gives a null or untyped
 * block its type; `site` as `realloc_at`'s (a typed one returns the old
 * block to its pool). */
WEAVEC_RT_API void *__weavec_rt_realloc_typed(void *p, size_t size,
                                              struct __weavec_rt_type *type,
                                              const struct __weavec_rt_site *site);
void *weavecRtReallocTyped(void *p, size_t size, struct __weavec_rt_type *type,
                           const struct __weavec_rt_site *site);
/* RFC 0054 section 1.2: the block `block` (an allocation's result, or
 * null) holds objects of `type`, in a build that does not pool it. */
WEAVEC_RT_API void __weavec_rt_note_type(const void *block,
                                         struct __weavec_rt_type *type);
/* RFC 0054 section 2.2: a safe function converts a pointer to `address`
 * into a pointer to `target`: `bad-cast` unless an object of that type is
 * there, or the memory has no record of its type (believed). Returns the
 * bytes from `address` that are objects of `target` one after another, as
 * the record of what holds it shows: the rest of an array of the type, or
 * one object (amendment 22). */
WEAVEC_RT_API uint64_t __weavec_rt_cast(const void *address,
                                        const struct __weavec_rt_layout *target,
                                        const struct __weavec_rt_site *site);
/* Amendment 58: the same of a block that the call just returned, for a size
 * that may be 0: a block of no bytes is an array of no objects, and 0 is
 * returned. */
WEAVEC_RT_API uint64_t
__weavec_rt_cast_new(const void *address,
                     const struct __weavec_rt_layout *target,
                     const struct __weavec_rt_site *site);
/* RFC 0054 amendment 32: a safe function makes a `void *` of a pointer to
 * `type`: a block that nothing gave a type holds that, if `type` is a scalar
 * without pointers or the size of the block. */
WEAVEC_RT_API void __weavec_rt_opens(const void *address,
                                     const struct __weavec_rt_layout *type);
/* RFC 0054 amendment 40: an allocation of a size that says nothing of `type`
 * is to be one, which other structs begin with: in a block with no type yet
 * and room for more, one of those may be what it was made for. The first
 * conversion to one says so. */
WEAVEC_RT_API void __weavec_rt_begins(const void *address,
                                      const struct __weavec_rt_layout *type);
/* RFC 0054 amendment 32: a function that is not safe gives out the bytes at
 * `address`. At the start of a block of plain bytes, the block has no type yet;
 * inside a block, code that is not safe divides it among objects, and what a
 * safe function converts a pointer into it to is believed from now on. */
WEAVEC_RT_API void __weavec_rt_divides(const void *address);
/* RFC 0054 amendment 32: a safe function has the C library write `bytes` bytes
 * through a `void *`: of any value (`how` 0); copies of those at `from`, in an
 * object of `source` if the program says so (1); the object's own elements, of
 * `bytes` bytes each, in another order (2); or zeroes (3). `bad-cast` when that
 * would make a pointer of them. A block with no type then holds what it was
 * given, `text` for bytes. */
WEAVEC_RT_API void
__weavec_rt_written(const void *to, uint64_t bytes, uint32_t how,
                    const void *from, const struct __weavec_rt_layout *source,
                    const struct __weavec_rt_layout *text,
                    const struct __weavec_rt_site *site);
/* RFC 0054 amendment 51: a call's result was converted, which has `run` bytes
 * of the type after `__weavec_rt_cast`; its declaration says `count` elements
 * of `element` bytes. Returns their bytes where the memory has no record that
 * knows better. */
WEAVEC_RT_API uint64_t __weavec_rt_sized(const void *address, uint64_t run,
                                         uint64_t count, uint64_t element);
/* RFC 0074 section 4: a safe C++ function reads the value at `value` through
 * an iterator of a list, a map or a set: `iterator-end` unless it is `offset`
 * bytes into a node, a heap block of the type `node`. The end is links in the
 * container's own object. With `elsewhere`, an allocator of the program's own
 * may have put the nodes in its memory: only what is of another type, or on a
 * stack, is none. */
WEAVEC_RT_API void __weavec_rt_element(const void *value,
                                       const struct __weavec_rt_layout *node,
                                       uint64_t offset, int elsewhere,
                                       const struct __weavec_rt_site *site);
/* The C++ downcast's check failed (the class's own test said no). */
/* Whether `address` is on the calling thread's stack. */
int weavecRtOnStack(uintptr_t address);
WEAVEC_RT_API void __weavec_rt_cast_fail(const void *address,
                                         const struct __weavec_rt_layout *target,
                                         const struct __weavec_rt_site *site);
/* RFC 0054 section 3.3: a member of a tagged union used while its tag
 * says another (`union-member`); the names are offsets from their
 * fields. */
struct __weavec_rt_member {
  int64_t member;
  int64_t tag;
  /* 1: a write. */
  uint32_t write;
  uint32_t reserved;
};
WEAVEC_RT_API void __weavec_rt_union_fail(uint64_t tag,
                                          const struct __weavec_rt_member *member,
                                          const struct __weavec_rt_site *site);
/* Amendment 35: a call is lent `member`, a place in a tagged union: gives how
 * many the thread's calls were lent before, which the caller puts back when the
 * call has returned. */
WEAVEC_RT_API uint64_t __weavec_rt_lend_union(const void *member,
                                              const struct __weavec_rt_site *site);
/* `size` bytes at `address` are written, a tagged union or a struct with one
 * (all ones: what is left of its block): `union-member` when a union there is
 * lent. */
WEAVEC_RT_API void __weavec_rt_lent_check(const void *address, uint64_t size,
                                          const struct __weavec_rt_site *site);
/* RFC 0043 amendment 49: `n->next = l->head`, where `n->next` still owns
 * `block` (`owner-leak`). Amendment 70: `l->head = n->next`, which takes `node`
 * (null for the other) out of `place`, where `place` owns `block` and not the
 * node. Amendment 117: `free(node)`, where its member `place` still owns
 * `block` (`released`: 1). RFC 0064 section 2: `free(node)`, where its member
 * `place` counts `block` owners, more than one (`owner-count`; `released`: 2).
 * RFC 0043 amendment 372: a loop has ended that empties the object whose member
 * `place` still owns `block` (`released`: 3).
 */
WEAVEC_RT_API void __weavec_rt_link_fail(const void *block, const char *place,
                                         const char *node,
                                         const struct __weavec_rt_site *site,
                                         uint32_t released);
/* RFC 0054 section 1.2: a local of a safe function whose address leaves
 * it (`size` bytes: an array of `layout`'s type), recorded for its scope:
 * push gives the depth to pop back to. */
WEAVEC_RT_API uint32_t
__weavec_rt_frame_push(const void *address,
                       const struct __weavec_rt_layout *layout, uint64_t size);
WEAVEC_RT_API void __weavec_rt_frame_pop(uint32_t depth);

/* Typed allocations (section 3): a block of `form` from the pool of its
 * type and size class, reused at once after a typed release. */
WEAVEC_RT_API void *__weavec_rt_alloc_typed(size_t size, unsigned form,
                                            struct __weavec_rt_type *type);
WEAVEC_RT_API void *__weavec_rt_calloc_typed(size_t count, size_t size,
                                             struct __weavec_rt_type *type);
/* `strdup` and `strndup`: a block of `type`, which is `char`. */
WEAVEC_RT_API char *__weavec_rt_strdup_typed(const char *s,
                                             struct __weavec_rt_type *type);
WEAVEC_RT_API char *__weavec_rt_strndup_typed(const char *s, size_t count,
                                              struct __weavec_rt_type *type);
/* C++'s `operator new` and `operator new[]` (`how`: WeavecRtNewArray,
 * WeavecRtNewNothrow), which throw or return null as theirs do. */
enum { WeavecRtNewArray = 1, WeavecRtNewNothrow = 2 };
WEAVEC_RT_API void *__weavec_rt_new_typed(size_t size,
                                          struct __weavec_rt_type *type,
                                          unsigned how);
/* RFC 0041 amendment 20: the result of a safe C function points to a local
 * of its own, or holds a pointer that does (`stack-escape`); `local` is empty
 * for a compound literal. */
WEAVEC_RT_API void
__weavec_rt_local_escape(const char *function, const char *local,
                         const struct __weavec_rt_site *site);
/* RFC 0045 (Y4): a safe function's result `address` points into its own
 * frame, or a frame it called (`stack-escape`). */
WEAVEC_RT_API void __weavec_rt_frame_escape(uintptr_t address,
                                            const char *function,
                                            const struct __weavec_rt_site *site);
/* RFC 0051 section 3: what a safe function does not leave undefined stops.
 * Reached code its source says cannot be (`unreachable`); the end of a C
 * function that must return a value (`missing-return`); a division by zero,
 * `bits` 0, or of the least `bits`-bit integer by -1 (`division-by-zero`,
 * `division-overflow`). Each reports and ends the program in every mode. */
WEAVEC_RT_API __attribute__((noreturn)) void
__weavec_rt_unreachable(const struct __weavec_rt_site *site);
WEAVEC_RT_API __attribute__((noreturn)) void
__weavec_rt_missing_return(const struct __weavec_rt_site *site);
WEAVEC_RT_API __attribute__((noreturn)) void
__weavec_rt_division(const struct __weavec_rt_site *site, unsigned bits);
/* RFC 0051 section 7: the calling thread's alternate signal stack, on which
 * the fault handler reports a full stack (`stack-exhaustion`): made when
 * the thread has none, given back when it ends. */
/* RFC 0067 section 6 (weavec_threads.c): safe code is about to start a thread
 * that it lends `object` to, or shares it with (null: neither). */
WEAVEC_RT_API void __weavec_rt_lend(const void *object);
/* The call that was to start it is back, with `status` (0: it runs), and its
 * handle; and so is one that joined a thread. */
WEAVEC_RT_API void __weavec_rt_lent(int status, uintptr_t handle);
WEAVEC_RT_API void __weavec_rt_joined(int status, uintptr_t handle);
/* Section 7: how many of the threads that safe code started run; and what safe
 * code calls that found one where it asked for none: `what`, "'verbose' is
 * changed" (`use-while-shared`). */
WEAVEC_RT_API extern uint32_t __weavec_rt_running;
WEAVEC_RT_API void __weavec_rt_not_alone(const char *what,
                                         const struct __weavec_rt_site *site);
/* RFC 0046 amendment 43: stops the program if another thread runs, whoever
 * started it: `what`, "'setenv' is called". */
WEAVEC_RT_API void __weavec_rt_alone(const char *what,
                                     const struct __weavec_rt_site *site);
/* A thread is started by another, and ends (`handle`: on Darwin, which tells
 * of each, its pthread_t; on Linux 0). */
void weavecRtBegins(uintptr_t handle);
void weavecRtEnds(uintptr_t handle);
/* Section 5: a pointer in the struct that a thread is given, `offset` bytes
 * into it, and how much it says that it reaches: `count` elements of `size`
 * bytes, or as many as the integer of `width` bytes says that is `count` bytes
 * into the struct (or up to the pointer there). */
struct __weavec_rt_lent_part {
  const char *name;
  uint64_t offset;
  uint64_t count;
  uint64_t width;
  uint64_t size;
  uint64_t flags;
};
enum {
  WeavecRtLentWrites = 1,
  WeavecRtLentSigned = 2,
  WeavecRtLentEnded = 4
};
/* The parts of arrays that `object` says it has, before a thread is given it
 * (`starts`) or a function is: no other thread may change them, nor use what
 * is changed through them (`overlap-while-shared`). */
WEAVEC_RT_API void __weavec_rt_parts(const void *object,
                                     const struct __weavec_rt_lent_part *parts,
                                     uint32_t count, uint32_t starts,
                                     const struct __weavec_rt_site *site);
/* The call that starts it (`handle`, where the platform tells of the thread
 * apart from the call): a number for what it is given (0: nothing that is
 * watched); the thread, as it begins; as it ends, or was not started. */
unsigned weavecRtGive(uintptr_t handle);
unsigned weavecRtGivenTo(uintptr_t handle);
void weavecRtGiven(unsigned number);
void weavecRtGiveBack(unsigned number);
/* Whether another thread runs that was given something in the `size` bytes at
 * `low`; how many run. */
int weavecRtIsGiven(uintptr_t low, size_t size);
/* The records of the locals of the calling thread and of those it was started
 * from, copied for a thread that it starts (null: none); given back; and what
 * the calling thread was started with (weavec_types.c). */
struct weavecRtInherited;
struct weavecRtInherited *weavecRtCopyRecords(void);
void weavecRtDropRecords(struct weavecRtInherited *records);
void weavecRtInherit(const struct weavecRtInherited *records);
/* Around a fork, whose child has one thread. */
void weavecRtThreadsLock(void);
void weavecRtThreadsUnlock(int child);
extern unsigned weavecRtThreadsGiven;

void weavecRtAltStack(void);
void weavecRtAltStackDrop(void);

/* RFC 0055 amendment: mappings of one size that ended threads leave to the
 * ones that start (a mapping of its own for each costs the kernel's lock on
 * the address space, and its pages). No lock: a child of a fork may take and
 * give. */
enum { WeavecRtKept = 16 };
struct weavecRtKept {
  void *maps[WeavecRtKept];
};
/* One of `bytes` bytes, as it was given; NULL when none can be mapped. */
void *weavecRtMapKept(struct weavecRtKept *kept, size_t bytes);
void weavecRtUnmapKept(struct weavecRtKept *kept, void *map, size_t bytes);
/* RFC 0045 section 9: called by each fast safe C++ unit's constructor: the
 * container annotations of every unit are ignored. */
WEAVEC_RT_API void __weavec_rt_fast_program(void);
extern int weavecRtFastProgram;
/* RFC 0050 section 3.1, RFC 0055 section 2 (D2): called by each unit
 * compiled with -fweavec-checks=verify, whose monitors read a released
 * block's shadow: a pooled slot's shadow says released, the short paths
 * are off, and the monitor of RFC 0058 section 8 watches the typed blocks
 * released with no mark. */
WEAVEC_RT_API void __weavec_rt_tests_released(void);
extern int weavecRtTestsReleased;
/* RFC 0055 section 4: the calling thread's entries off, when the short
 * paths are (another thread's go off at its next slow path). */
void weavecRtSettleEntries(void);
/* Allocates as `allocForm` does, from the pool of `type` when it has one. */
void *weavecRtAllocTyped(size_t size, unsigned form,
                         struct __weavec_rt_type *type);
/* WEAVEC_RT_STATS=1: the pools made, and the free bytes they hold. */
void weavecRtPoolStats(size_t *count, size_t *bytes);
/* RFC 0058 section 10: with WEAVEC_RT_STATS=1, the typed releases that
 * found a mark, by type: the count of the type of index + 1 `type` (0: of
 * no recorded type), or null when none was counted. */
const unsigned long long *weavecRtReferencedByType(void);
/* RFC 0058 section 7: whether the block of `size` bytes at the slot start
 * `base` has a mark (0 without a map). */
int weavecRtReferenced(uintptr_t base, size_t size);
/* RFC 0058 section 8: after a sweep, the findings of the monitor: each
 * watched block (released unmarked under verify mode) a word of a heap
 * block's or a global's type that is not a link pointed to, once per
 * holder type and offset. */
void weavecRtReportWatched(void);
/* Whether `layout` has a link (1) or another pointer (0) at `offset` (into
 * an array of the type), or -1: nothing says (weavec_types.c). */
int weavecRtLinkAt(const struct __weavec_rt_layout *layout, uint64_t offset);
/* The report (weavec_report.c): `unmarked-reference`, always
 * `weavec.proven`, at the site of the release; the program goes on. */
void weavecRtFailUnmarked(uintptr_t target, size_t size, const char *type,
                          uintptr_t holder, const char *holderType,
                          uint64_t offset,
                          const struct __weavec_rt_site *site);
/* The requested size of a live block; of any other pointer, what the next
 * allocator says, or 0. */
WEAVEC_RT_API size_t __weavec_rt_size(const void *p);
/* RFC 0039 section 4: an allocation by `form`; a release by its release
 * (free, operator delete, operator delete[]: weavecRtReleaseName) of `size`
 * bytes, SIZE_MAX when not sized, called from `caller` (or null); the form a
 * release called from `caller` checks (any, from Darwin's shared cache:
 * amendment 1; for `free`, from a library with an `operator delete` of its
 * own: amendment 21); a block another allocator's call returned recorded as
 * `form`; an invalid release by another form (`size` SIZE_MAX) or size. */
void *weavecRtAllocForm(size_t size, size_t alignment, unsigned form);
/* (RFC 0040 section 5.5: `site` is a guarded call's, or null.) */
void weavecRtReleaseForm(void *p, unsigned form, size_t size,
                         const void *caller,
                         const struct __weavec_rt_site *site);
void *weavecRtReallocAt(void *p, size_t size,
                        const struct __weavec_rt_site *site);
const char *weavecRtReleaseName(unsigned form);
unsigned weavecRtCallerForm(unsigned form, const void *caller);
void weavecRtSetForm(void *p, unsigned form);

/* RFC 0040 section 5.5: a bad release of `p` by `by` (free, realloc,
 * operator delete[...]): `why` it is no live block's start (null: inside
 * one); the allocation's form, or (`size`) a sized release's size. */
enum {
  WeavecRtDoubleFree,
  WeavecRtInvalidFree,
  WeavecRtMismatch,
  WeavecRtShared /* RFC 0067: another thread was given it, and runs. */
};
struct weavecRtRelease {
  unsigned kind;
  const char *by;
  const void *p;
  const char *why;
  unsigned allocatedBy;
  size_t size;
  const struct __weavec_rt_site *site;
};
void weavecRtFailRelease(const struct weavecRtRelease *release)
    __attribute__((noreturn));

/* What the allocator knows of an address, for reports: whether it is in a
 * heap slot or huge block, that object's start, size, state and form, and
 * its allocation's and release's stacks (RFC 0040 section 3; 0: none). */
struct weavecRtHeapObject {
  int found;
  int live;
  uintptr_t base;
  size_t size;
  unsigned form;
  uint32_t allocated;
  uint32_t released;
  /* RFC 0054 section 1.2: the index + 1 of its type (0: none). */
  uint32_t type;
  /* RFC 0036 amendment 12: it is a mapping, which the program unmapped. */
  int mapping;
};
struct weavecRtHeapObject weavecRtHeapObjectAt(uintptr_t address);
/* The type of the live block that starts at `address`, and its size; 0 when
 * there is none, or it has none. */
uint32_t weavecRtTypeOfWhole(uintptr_t address, uint64_t *size);
void weavecRtOpens(const void *address, const struct __weavec_rt_layout *type);
/* The end of the arena slot `address` lies in (the bytes after it are
 * another slot's, whatever their shadow says), or 0 outside the arena. */
uintptr_t weavecRtHeapSlotEnd(uintptr_t address);
/* RFC 0035 amendment 17: whether [address, address + n) lies in one live
 * block, none of whose bytes the program poisoned itself: then every byte is
 * addressable, whatever `n` is. */
int weavecRtInOneBlock(uintptr_t address, uint64_t n);
/* The program poisons bytes of [begin, end) itself, through ASan's
 * interface. */
void weavecRtPoisonsIn(uintptr_t begin, uintptr_t end);
/* RFC 0054 section 1: the block's type (index + 1 in the table of types),
 * set once an allocation or a conversion gives it one. */
void weavecRtSetBlockType(uintptr_t base, uint32_t type);
/* RFC 0054 amendment 32: the type of a block that is divided among objects;
 * and gives a block `type` (0, or this) in place of its own, out of any pool. */
#define WEAVEC_RT_DIVIDED UINT32_MAX
/* RFC 0054 amendment 40: added to the type of a block whose object was only
 * begun: a struct that others begin with, in a block with room for more. */
#define WEAVEC_RT_BEGUN 0x40000000U
void weavecRtRetypeBlock(uintptr_t base, uint32_t type);
/* The table of types (weavec_types.c): a layout's index + 1, made on first
 * use (0 when the table is full), and the layout and name of an index. */
uint32_t weavecRtTypeIndex(const struct __weavec_rt_layout *layout);
const struct __weavec_rt_layout *weavecRtTypeLayout(uint32_t type);
/* The thread's frame records of the frames below `frame`, which are gone
 * (weavec_types.c). */
void weavecRtSettleFrames(uintptr_t frame);
/* RFC 0048 section 3: whether `address` lies in a live slot's object or on
 * the byte after it. */
int weavecRtInLiveBlock(uintptr_t address);

/*===-- Guards (section 5.2) -----------------------------------------------===*/

/* The constant record the guard pass emits per guarded site. */
enum {
  WeavecRtSiteWrite = 1,
  /* Report mode: report once and return instead of trapping. */
  WeavecRtSiteReport = 2,
  /* Verify mode's monitor of a guard section 6 removed. */
  WeavecRtSiteProven = 4,
  /* A string the call accepts as null (`system(NULL)`). */
  WeavecRtSiteNullOk = 8,
  /* RFC 0045 section 3: a release by safe code, which returns a typed
   * block to its pool. */
  WeavecRtSiteTyped = 16,
  /* Section 10: verify mode's monitor of a believed access, which a released
   * heap block passes (its pointer reaches memory of its type); and a pointer
   * that is copied, not used (RFC 0056 amendment 74). */
  WeavecRtSiteBelieved = 32,
  /* RFC 0056 section 5: a found bound's conversion to a declared one
   * (`bounds-conversion`). */
  WeavecRtSiteConvert = 64,
  /* RFC 0057 section 5.1: the site is a call of a function with a declared
   * contract, and a second record follows it: the place the contract is
   * declared at, which a report at the site names. */
  WeavecRtSiteContract = 128
};
/* RFC 0037 section 11: the file name lies `file` bytes from the record (0:
 * none), so that the records and the names are read-only data without a
 * relocation the loader applies; a copy is re-based (weavecRtSiteSet). */
struct __weavec_rt_site {
  int64_t file;
  unsigned line;
  unsigned short column;
  unsigned short flags;
};

static inline const char *
weavecRtSiteFile(const struct __weavec_rt_site *site) {
  return site != NULL && site->file != 0 ? (const char *)site + site->file
                                         : NULL;
}

static inline void weavecRtSiteSet(struct __weavec_rt_site *site,
                                   const char *file, unsigned line,
                                   unsigned column, unsigned flags) {
  site->file = file != NULL ? (int64_t)((intptr_t)file - (intptr_t)site) : 0;
  site->line = line;
  site->column = (unsigned short)(column > 0xFFFF ? 0xFFFF : column);
  /* (A copy is one record: the contract's place does not follow it.) */
  site->flags = (unsigned short)(flags & ~(unsigned)WeavecRtSiteContract);
}

/* The slow path of an inline guard of `width` bytes at `address`: returns
 * when the bytes are addressable; else traps, or reports and returns. */
WEAVEC_RT_API WEAVEC_RT_SLOW void
__weavec_rt_guard(uintptr_t address, uint64_t width,
                  const struct __weavec_rt_site *site);
/* RFC 0037 section 8.3: the access's granule and its root's differ in
 * color; `rootShadow` is the root's shadow byte as the guard read it. */
WEAVEC_RT_API WEAVEC_RT_SLOW void
__weavec_rt_jump(uintptr_t address, uint64_t width, uintptr_t root,
                 uint64_t rootShadow, const struct __weavec_rt_site *site);
/* An inline check with a root whose byte was poison, a partial granule's
 * end, or of another color: __weavec_rt_guard, then __weavec_rt_jump. */
WEAVEC_RT_API WEAVEC_RT_SLOW void
__weavec_rt_guard_jump(uintptr_t address, uint64_t width, uintptr_t root,
                       uint64_t rootShadow,
                       const struct __weavec_rt_site *site);
/* RFC 0037 section 8.5: whether a loop range from `root` starting at
 * `address` may run without its color checks. */
WEAVEC_RT_API int __weavec_rt_color_ok(uintptr_t root, uintptr_t address);
/* A guard of a base that may be null (section 2.4). */
WEAVEC_RT_API WEAVEC_RT_SLOW void
__weavec_rt_null(uintptr_t address, const struct __weavec_rt_site *site);
/* A range guard; `n` may be 0. */
WEAVEC_RT_API void __weavec_rt_range(uintptr_t address, uint64_t n,
                                     const struct __weavec_rt_site *site);
/* Whether the range is addressable, without a report (section 6.4). */
WEAVEC_RT_API int __weavec_rt_range_ok(uintptr_t address, uint64_t n);
/* The length of the string at `s`, checking that its bytes and terminator
 * are addressable; `max` bounds the scan (the bytes read are then at most
 * `max`). */
WEAVEC_RT_API uint64_t __weavec_rt_strlen(const char *s, uint64_t max,
                                          const struct __weavec_rt_site *site);
/* RFC 0048 section 3: a string a fast unit's safe function is handed by
 * code that is not safe: taken at once in a live heap block, scanned
 * against the shadow anywhere else. */
WEAVEC_RT_API void __weavec_rt_string_entry(const char *s,
                                            const struct __weavec_rt_site *site);

/* A copy whose operands overlap (section 2.5). */
WEAVEC_RT_API void __weavec_rt_overlap(uintptr_t destination, uintptr_t source,
                                       uint64_t n,
                                       const struct __weavec_rt_site *site);

/* Checked library calls (section 2.5). A writing call whose row has a
 * fortified alias takes `limit`, the size of the object it writes at most
 * (RFC 0036 section 6: a fortified call's object size; SIZE_MAX when
 * unknown): after the call's arguments and before the site, or right after
 * the site when the call is variadic. */
WEAVEC_RT_API char *__weavec_rt_strcpy(char *d, const char *s, size_t limit,
                                       const struct __weavec_rt_site *site);
WEAVEC_RT_API char *__weavec_rt_stpcpy(char *d, const char *s, size_t limit,
                                       const struct __weavec_rt_site *site);
WEAVEC_RT_API char *__weavec_rt_strcat(char *d, const char *s, size_t limit,
                                       const struct __weavec_rt_site *site);
/* A buffer its caller gives without a size: what the call wrote. */
WEAVEC_RT_API char *__weavec_rt_realpath(const char *path, char *resolved,
                                         size_t limit,
                                         const struct __weavec_rt_site *site);
WEAVEC_RT_API char *__weavec_rt_gcvt(double value, int digits, char *d,
                                     size_t limit,
                                     const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_sprintf(const struct __weavec_rt_site *site,
                                      size_t limit, char *d,
                                      const char *format, ...);
WEAVEC_RT_API int __weavec_rt_vsprintf(char *d, const char *format,
                                       va_list arguments, size_t limit,
                                       const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_snprintf(const struct __weavec_rt_site *site,
                                       size_t limit, char *d, size_t n,
                                       const char *format, ...);
WEAVEC_RT_API int __weavec_rt_vsnprintf(char *d, size_t n, const char *format,
                                        va_list arguments, size_t limit,
                                        const struct __weavec_rt_site *site);
WEAVEC_RT_API char *__weavec_rt_gets(char *d, size_t limit,
                                     const struct __weavec_rt_site *site);
/* The scanf family checks, after the call, what each conversion that ran
 * wrote. */
WEAVEC_RT_API int __weavec_rt_sscanf(const struct __weavec_rt_site *site,
                                     const char *s, const char *format, ...);
WEAVEC_RT_API int __weavec_rt_vsscanf(const char *s, const char *format,
                                      va_list arguments,
                                      const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_fscanf(const struct __weavec_rt_site *site,
                                     FILE *stream, const char *format, ...);
WEAVEC_RT_API int __weavec_rt_vfscanf(FILE *stream, const char *format,
                                      va_list arguments,
                                      const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_scanf(const struct __weavec_rt_site *site,
                                    const char *format, ...);
WEAVEC_RT_API int __weavec_rt_vscanf(const char *format, va_list arguments,
                                     const struct __weavec_rt_site *site);
/* The comparisons check the bytes they read, up to where they stop (the
 * searches are checked by the guards, after the call: RFC 0038 section 2). */
WEAVEC_RT_API int __weavec_rt_strcmp(const char *a, const char *b,
                                     const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_strncmp(const char *a, const char *b, size_t n,
                                      const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_strcasecmp(const char *a, const char *b,
                                         const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_strncasecmp(const char *a, const char *b,
                                          size_t n,
                                          const struct __weavec_rt_site *site);
/* RFC 0036 section 6: the number parsers check, after the call, the bytes
 * the C library read: up to the end pointer and the character that stopped
 * it, or, when nothing was converted, the leading white space and sign and
 * the character after them. */
WEAVEC_RT_API long __weavec_rt_strtol(const char *s, char **end, int base,
                                      const struct __weavec_rt_site *site);
WEAVEC_RT_API long long __weavec_rt_strtoll(const char *s, char **end,
                                            int base,
                                            const struct __weavec_rt_site *site);
WEAVEC_RT_API unsigned long
__weavec_rt_strtoul(const char *s, char **end, int base,
                    const struct __weavec_rt_site *site);
WEAVEC_RT_API unsigned long long
__weavec_rt_strtoull(const char *s, char **end, int base,
                     const struct __weavec_rt_site *site);
WEAVEC_RT_API intmax_t __weavec_rt_strtoimax(const char *s, char **end,
                                             int base,
                                             const struct __weavec_rt_site *site);
WEAVEC_RT_API uintmax_t
__weavec_rt_strtoumax(const char *s, char **end, int base,
                      const struct __weavec_rt_site *site);
WEAVEC_RT_API double __weavec_rt_strtod(const char *s, char **end,
                                        const struct __weavec_rt_site *site);
WEAVEC_RT_API float __weavec_rt_strtof(const char *s, char **end,
                                       const struct __weavec_rt_site *site);
WEAVEC_RT_API long double
__weavec_rt_strtold(const char *s, char **end,
                    const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_atoi(const char *s,
                                   const struct __weavec_rt_site *site);
WEAVEC_RT_API long __weavec_rt_atol(const char *s,
                                    const struct __weavec_rt_site *site);
WEAVEC_RT_API long long __weavec_rt_atoll(const char *s,
                                          const struct __weavec_rt_site *site);
WEAVEC_RT_API double __weavec_rt_atof(const char *s,
                                      const struct __weavec_rt_site *site);
/* The mappings clear the shadow of what they map and unmap. */
WEAVEC_RT_API void *__weavec_rt_mmap(void *address, size_t length,
                                     int protection, int flags, int fd,
                                     long long offset,
                                     const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_munmap(void *address, size_t length,
                                     const struct __weavec_rt_site *site);

/* RFC 0037 section 5: the calls whose bytes are a C type's size, a length
 * read through a pointer, or the buffers an array of iovec names; the narrow
 * printf family, whose format the wrapper reads; and Darwin's calls of the
 * kind. (Types the header does not include are declared incomplete;
 * socklen_t is `unsigned`, time_t `long`, off_t `int64_t`, locale_t a
 * pointer.) */
struct iovec;
struct msghdr;
struct sockaddr;
struct stat;
struct tm;
struct utsname;
WEAVEC_RT_API long __weavec_rt_readv(int fd, const struct iovec *v, int count,
                                     const struct __weavec_rt_site *site);
WEAVEC_RT_API long __weavec_rt_writev(int fd, const struct iovec *v, int count,
                                      const struct __weavec_rt_site *site);
WEAVEC_RT_API long __weavec_rt_preadv(int fd, const struct iovec *v, int count,
                                      int64_t offset,
                                      const struct __weavec_rt_site *site);
WEAVEC_RT_API long __weavec_rt_pwritev(int fd, const struct iovec *v,
                                       int count, int64_t offset,
                                       const struct __weavec_rt_site *site);
WEAVEC_RT_API long __weavec_rt_recvmsg(int fd, struct msghdr *m, int flags,
                                       const struct __weavec_rt_site *site);
WEAVEC_RT_API long __weavec_rt_sendmsg(int fd, const struct msghdr *m,
                                       int flags,
                                       const struct __weavec_rt_site *site);
WEAVEC_RT_API long __weavec_rt_getline(char **line, size_t *n, FILE *stream,
                                       const struct __weavec_rt_site *site);
WEAVEC_RT_API long __weavec_rt_getdelim(char **line, size_t *n, int delimiter,
                                        FILE *stream,
                                        const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_inet_pton(int family, const char *text,
                                        void *address,
                                        const struct __weavec_rt_site *site);
WEAVEC_RT_API const char *
__weavec_rt_inet_ntop(int family, const void *address, char *text,
                      unsigned size, const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_stat(const char *path, struct stat *out,
                                   const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_lstat(const char *path, struct stat *out,
                                    const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_fstat(int fd, struct stat *out,
                                    const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_fstatat(int fd, const char *path,
                                      struct stat *out, int flags,
                                      const struct __weavec_rt_site *site);
WEAVEC_RT_API struct tm *__weavec_rt_gmtime_r(const long *time, struct tm *out,
                                              const struct __weavec_rt_site *site);
WEAVEC_RT_API struct tm *
__weavec_rt_localtime_r(const long *time, struct tm *out,
                        const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_uname(struct utsname *out,
                                    const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_getsockopt(int fd, int level, int name,
                                         void *value, unsigned *length,
                                         const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_getsockname(int fd, struct sockaddr *address,
                                          unsigned *length,
                                          const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_getpeername(int fd, struct sockaddr *address,
                                          unsigned *length,
                                          const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_accept(int fd, struct sockaddr *address,
                                     unsigned *length,
                                     const struct __weavec_rt_site *site);
WEAVEC_RT_API long __weavec_rt_recvfrom(int fd, void *buffer, size_t n,
                                        int flags, struct sockaddr *address,
                                        unsigned *length, size_t limit,
                                        const struct __weavec_rt_site *site);
WEAVEC_RT_API char *__weavec_rt_if_indextoname(unsigned index, char *name,
                                               const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_printf(const struct __weavec_rt_site *site,
                                     const char *format, ...);
WEAVEC_RT_API int __weavec_rt_vprintf(const char *format, va_list arguments,
                                      const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_fprintf(const struct __weavec_rt_site *site,
                                      FILE *stream, const char *format, ...);
WEAVEC_RT_API int __weavec_rt_vfprintf(FILE *stream, const char *format,
                                       va_list arguments,
                                       const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_dprintf(const struct __weavec_rt_site *site,
                                      int fd, const char *format, ...);
WEAVEC_RT_API int __weavec_rt_vdprintf(int fd, const char *format,
                                       va_list arguments,
                                       const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_asprintf(const struct __weavec_rt_site *site,
                                       char **out, const char *format, ...);
WEAVEC_RT_API int __weavec_rt_vasprintf(char **out, const char *format,
                                        va_list arguments,
                                        const struct __weavec_rt_site *site);
#if defined(__APPLE__)
WEAVEC_RT_API int __weavec_rt_sysctl(int *name, unsigned count, void *old,
                                     size_t *length, void *new_,
                                     size_t newLength,
                                     const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_sysctlbyname(const char *name, void *old,
                                           size_t *length, void *new_,
                                           size_t newLength,
                                           const struct __weavec_rt_site *site);
WEAVEC_RT_API char *__weavec_rt_basename_r(const char *path, char *base,
                                           const struct __weavec_rt_site *site);
WEAVEC_RT_API char *__weavec_rt_dirname_r(const char *path, char *base,
                                          const struct __weavec_rt_site *site);
WEAVEC_RT_API int __weavec_rt_sprintf_l(const struct __weavec_rt_site *site,
                                        char *d, void *locale,
                                        const char *format, ...);
WEAVEC_RT_API int __weavec_rt_snprintf_l(const struct __weavec_rt_site *site,
                                         char *d, size_t n, void *locale,
                                         const char *format, ...);
WEAVEC_RT_API int __weavec_rt_vsnprintf_l(char *d, size_t n, void *locale,
                                          const char *format,
                                          va_list arguments,
                                          const struct __weavec_rt_site *site);
#endif
/* A wide string's checked length in elements, at most `max`. */
WEAVEC_RT_API uint64_t __weavec_rt_wcslen(const wchar_t *s, uint64_t max,
                                          const struct __weavec_rt_site *site);

/* Frames (RFC 0035 section 3). */
WEAVEC_RT_API void __weavec_rt_unpoison_stack(void);
/* RFC 0039 section 3: at a landing pad, marks the frames the exception
 * unwound returned; the interposers say where it was raised and caught. */
WEAVEC_RT_API void __weavec_rt_landed(void);
void weavecRtRaising(uintptr_t frame);
void weavecRtCaught(uintptr_t frame);
/* A dynamic stack object of `size` bytes at `address` (32-aligned), followed
 * by its redzone up to the next 32-byte boundary and 32 bytes more. */
WEAVEC_RT_API void __weavec_rt_alloca_poison(uintptr_t address, uint64_t size);
/* Clears the shadow of [low, high): the dynamic objects a stack restore or a
 * return frees. */
WEAVEC_RT_API void __weavec_rt_alloca_unpoison(uintptr_t low, uintptr_t high);
/* RFC 0037 section 4: `value` over the shadow of the frame bytes
 * [address, address + bytes) that lie on the calling thread's stack. */
WEAVEC_RT_API void __weavec_rt_frame_shadow(uintptr_t address, uint64_t bytes,
                                            uint64_t value);

/* A fortified call that writes `width` bytes at `address`, more than the
 * `limit` its object size allows (RFC 0036 section 6). */
WEAVEC_RT_API WEAVEC_RT_SLOW void
__weavec_rt_limit_fail(uintptr_t address, uint64_t width, uint64_t limit,
                       const struct __weavec_rt_site *site);

/* RFC 0041 section 4: an access of `width` bytes at `address` in a safe
 * function, outside its pointer's bounds [lo, hi). */
WEAVEC_RT_API WEAVEC_RT_SLOW void
__weavec_rt_bounds_fail(uintptr_t address, uint64_t width, uintptr_t lo,
                        uintptr_t hi, const struct __weavec_rt_site *site);
/* RFC 0042 section 6: a pointer stored, passed or returned where `width`
 * bytes are declared, whose bounds [lo, hi) do not cover them
 * (`bounds-conversion`). */
WEAVEC_RT_API WEAVEC_RT_SLOW void
__weavec_rt_convert_fail(uintptr_t address, uint64_t width, uintptr_t lo,
                         uintptr_t hi, const struct __weavec_rt_site *site);
/* RFC 0042 section 6: a pointer with bounds [address, hi) converted to a
 * string has a zero byte in them (`unterminated-string` otherwise). */
WEAVEC_RT_API void
__weavec_rt_convert_string(uintptr_t address, uintptr_t hi,
                           const struct __weavec_rt_site *site);
/* RFC 0042 section 9: called by each typed unit's constructor; the
 * program records no heap stacks unless WEAVEC_RT_HEAP_STACKS says so. */
WEAVEC_RT_API void __weavec_rt_typed_program(void);

/* RFC 0039 section 6: a failed check of the C++ library (libc++'s trap,
 * libstdc++'s assertion function, libc++'s verbose abort), reported as
 * `library-assertion`. */
WEAVEC_RT_API void
__weavec_rt_library_assertion(const char *message,
                              const struct __weavec_rt_site *site)
    __attribute__((noreturn));
WEAVEC_RT_API void __weavec_rt_glibcxx_assert_fail(
    const char *file, int line, const char *function, const char *condition,
    const struct __weavec_rt_site *site) __attribute__((noreturn));
WEAVEC_RT_API void
__weavec_rt_libcpp_verbose_abort(const struct __weavec_rt_site *site,
                                 const char *format, ...)
    __attribute__((noreturn));

/* Globals (section 4): `n` records {address, size, size with redzone, and
 * (RFC 0040 section 5.4) the global's name and "<file>:<line>", each as an
 * offset from the record (0: none)}. */
struct __weavec_rt_global {
  uintptr_t address;
  uint64_t size;
  uint64_t padded;
  int64_t name;
  int64_t location;
  /* RFC 0054 section 1.2: the global's layout, an offset from this field
   * (0: none). */
  int64_t layout;
};
/* RFC 0040 section 5.3: the descriptor a frame names in its left redzone
 * ({WeavecRtFrameMagic, descriptor}): its function, size (`reserved`) and
 * locals, each name an offset from its record. */
struct __weavec_rt_frame_object {
  uint32_t offset;
  uint32_t size;
  int64_t name;
};
struct __weavec_rt_frame {
  int64_t function;
  uint32_t objects;
  uint32_t reserved;
  struct __weavec_rt_frame_object object[];
};
#define WeavecRtFrameMagic (0x5745415645430000ULL | WEAVEC_RT_ABI)
/* RFC 0056 section 3: the words a dynamic stack object's right redzone
 * begins with ({WeavecRtDynamicMagic, address, size}), which say its extent
 * to a found bound. */
#define WeavecRtDynamicMagic (0x5745415644590000ULL | WEAVEC_RT_ABI)
/* A unit's globals and its frames' descriptors (`m` pointers). */
WEAVEC_RT_API void
__weavec_rt_globals_register(const struct __weavec_rt_global *globals,
                             uint64_t n,
                             const struct __weavec_rt_frame *const *frames,
                             uint64_t m);
WEAVEC_RT_API void
__weavec_rt_globals_unregister(const struct __weavec_rt_global *globals,
                               uint64_t n,
                               const struct __weavec_rt_frame *const *frames,
                               uint64_t m);
/* The registered global whose padded extent holds `address`, or null;
 * whether `frame` is a registered descriptor. */
const struct __weavec_rt_global *weavecRtGlobalAt(uintptr_t address);
int weavecRtFrameKnown(const struct __weavec_rt_frame *frame);

/* RFC 0056 section 3: the bound of a pointer that has no declared bound.
 * `[low, high)` is the run: the largest range around the pointer that the
 * record of what holds it shows to be whole objects of the element's type,
 * one after another, with the pointer at the start of one of them (or one
 * past the last). Memory with no record is one object, or, outside the
 * thread's stack, for a pointer to bytes the string there, if there is one
 * (amendment 41); a released block and null are empty. */
struct __weavec_rt_bounds {
  uintptr_t low;
  uintptr_t high;
};
/* A question's record: its site, the index + 1 of the element's type in
 * the table of types once the first question resolved it (section 7), the
 * function and the declaration it asks for (offsets from their fields; 0:
 * none), and, under WEAVEC_RT_STATS=1, how often it asked and the list of
 * the questions that have. */
enum {
  WeavecRtQuestionResolved = 1,
  /* The element is a plain scalar, which views the bytes of a plain
   * object. */
  WeavecRtQuestionPlain = 2,
  /* Bits 8 to 15: 1 + log2 of the element's size when it is a power of
   * two. */
  WeavecRtQuestionShift = 8
};
struct __weavec_rt_question {
  struct __weavec_rt_site site;
  uint32_t type;
  uint32_t flags;
  int64_t function;
  int64_t declaration;
  uint64_t asked;
  struct __weavec_rt_question *next;
  /* The last answer that was a part of one object: four numbers of 16 bits,
   * the block's type (0: none yet), the offset asked for, and the part's
   * first and end offsets; or (amendment 69) a flexible array member's: the
   * type, 0, the member's offset, and 0. */
  uint64_t part;
};
WEAVEC_RT_API struct __weavec_rt_bounds
__weavec_rt_bound(const void *pointer, const struct __weavec_rt_layout *element,
                  struct __weavec_rt_question *question);
/* RFC 0056 amendment 73: the answers that were a part of one object, for every
 * question: `question->part` is only the last of one that is asked at several
 * offsets by turns. An entry's words are written apart, by any thread: `mixed`
 * is the element's layout exclusive-or'ed with `part`, so that two halves of
 * different entries answer nobody. */
struct weavecRtPart {
  uint64_t mixed;
  uint64_t part;
};
#define WeavecRtPartCount 512U
extern struct weavecRtPart weavecRtParts[WeavecRtPartCount];
static inline struct weavecRtPart *
weavecRtPartFor(const struct __weavec_rt_layout *element, uint32_t place) {
  const uint64_t key = ((uint64_t)(uintptr_t)element >> 3) ^ place;
  return &weavecRtParts[(key * UINT64_C(0x9E3779B97F4A7C15)) >> 55];
}
/* Forgets them: a layout may be another one's at its address (`dlclose`). */
void weavecRtForgetParts(void);
/* The general path (weavec_types.c): every row of section 3's table. */
struct __weavec_rt_bounds
weavecRtBoundSlow(uintptr_t address, const struct __weavec_rt_layout *element,
                  struct __weavec_rt_question *question);
/* Section 5: an access of `width` bytes at `address` outside the found
 * bound `[lo, hi)` (`pointer-out-of-bounds`), or a conversion to a declared
 * bound that the found one does not cover (`bounds-conversion`, when the
 * site says SiteConvert); the report says where the bound came from. */
WEAVEC_RT_API WEAVEC_RT_SLOW void
__weavec_rt_found_fail(uintptr_t address, uint64_t width, uintptr_t lo,
                       uintptr_t hi, const struct __weavec_rt_site *site,
                       const struct __weavec_rt_question *question);
/* RFC 0057 section 8, the monitor of a checked build: around a call of a
 * function WeaveC did not compile, for each argument its contract (or row)
 * lets it write `bytes` bytes through. `before` looks at what follows the
 * bytes: where they end at their object's end (a heap block's, a guarded
 * frame's local's, a global's), the redzone after it, which is the
 * runtime's own memory, gets a pattern in its first bytes (at most 32; a
 * global's is only remembered). `after`, given the same pointer and
 * argument, compares them: a changed byte is `foreign-overflow`, a report
 * at the call's `site` that names `function` and the argument (`argument`,
 * from 1), made only while the bytes are still the redzone `before`
 * watched (a callback may grow or release the block during the call).
 * Bytes that end inside their object, memory with no redzone and a fast
 * unit's plain frames are not monitored. `before` answers 1, and
 * `after` does nothing when its `watched` is 0: compiled code calls
 * `before` only where the byte after the bytes is in no whole granule of
 * an object, and gives `after` its answer, or 0 where it made no call. */
WEAVEC_RT_API uint32_t
__weavec_rt_foreign_before(const void *pointer, uint64_t bytes,
                           const struct __weavec_rt_site *site,
                           const char *function, uint32_t argument);
WEAVEC_RT_API void __weavec_rt_foreign_after(const void *pointer,
                                             uint32_t argument,
                                             uint32_t watched);
/* The report (weavec_report.c): the first byte changed is at `address`. */
void weavecRtFailForeign(const char *function, uint64_t bytes,
                         uint32_t argument, uintptr_t address,
                         const struct __weavec_rt_site *site);
/* Section 3.1: the objects a unit defines that have no redzone (a string
 * literal, a constant the linker may merge, a global with a section): each
 * record is the object's address as an offset from the record, and its
 * size; with WeavecRtExtentFar in the size, the offset is that of a pointer to
 * the object, which another image may define (amendment 71). */
#define WeavecRtExtentFar (UINT64_C(1) << 63)
struct __weavec_rt_extent {
  int64_t address;
  uint64_t size;
};
WEAVEC_RT_API void
__weavec_rt_extents_register(const struct __weavec_rt_extent *extents,
                             uint64_t n);
WEAVEC_RT_API void
__weavec_rt_extents_unregister(const struct __weavec_rt_extent *extents,
                               uint64_t n);
/* What the units registered hold at `address`: a global with its record,
 * or an extent (`*global` null); 0 when nothing does. `*base` and `*size`
 * are the object's. An address one past an object and in no other finds
 * that object. */
int weavecRtDefinedAt(uintptr_t address, uintptr_t *base, uint64_t *size,
                      const struct __weavec_rt_global **global);
/* Changes whenever what the units registered does. */
uint64_t weavecRtDefinedGeneration(void);
void weavecRtDefinedChanged(void);
/* An object the runtime records for the process: the program's arguments
 * and environment. */
void weavecRtAddExtent(uintptr_t address, uint64_t size);
void weavecRtFailFound(uintptr_t address, uint64_t width, uintptr_t lo,
                       uintptr_t hi, const struct __weavec_rt_site *site,
                       const struct __weavec_rt_question *question);
/* Which of section 3's rows holds `address`, for a report: 1 a record, 0
 * none, 2 a released block; and the questions that asked under
 * WEAVEC_RT_STATS=1. */
int weavecRtBoundRecord(uintptr_t address);
struct __weavec_rt_question *weavecRtQuestions(void);
/* The local of a guarded frame of the calling thread that holds `address`
 * (or ends there), from the frame's descriptor: 1 with its extent; 0 when
 * the address is in no live guarded frame's local. */
int weavecRtFrameLocalAt(uintptr_t address, uintptr_t *base, uint64_t *size);
/* The dynamic stack object (a variable-length array, an `alloca`) of a
 * guarded frame of the calling thread that holds `address` (or ends there),
 * from the words its redzone begins with: 1 with its extent; 0 when none
 * does. */
int weavecRtDynamicLocalAt(uintptr_t address, uintptr_t *base, uint64_t *size);

/* RFC 0040 sections 5.5, 9: a guarded call's release, with its site. */
WEAVEC_RT_API void __weavec_rt_free_at(void *p,
                                       const struct __weavec_rt_site *site);
/* C23's: they work with a C library that has none, too. */
WEAVEC_RT_API void
__weavec_rt_free_sized_at(void *p, size_t size,
                          const struct __weavec_rt_site *site);
WEAVEC_RT_API void
__weavec_rt_free_aligned_sized_at(void *p, size_t alignment, size_t size,
                                  const struct __weavec_rt_site *site);
WEAVEC_RT_API void *__weavec_rt_realloc_at(void *p, size_t size,
                                           const struct __weavec_rt_site *site);
WEAVEC_RT_API void *
__weavec_rt_reallocf_at(void *p, size_t size,
                        const struct __weavec_rt_site *site);
WEAVEC_RT_API void *
__weavec_rt_reallocarray_at(void *p, size_t count, size_t size,
                            const struct __weavec_rt_site *site);
WEAVEC_RT_API void __weavec_rt_delete_at(void *p,
                                         const struct __weavec_rt_site *site);
WEAVEC_RT_API void
__weavec_rt_delete_sized_at(void *p, size_t size,
                            const struct __weavec_rt_site *site);
WEAVEC_RT_API void
__weavec_rt_delete_array_at(void *p, const struct __weavec_rt_site *site);
WEAVEC_RT_API void
__weavec_rt_delete_array_sized_at(void *p, size_t size,
                                  const struct __weavec_rt_site *site);

/*===-- Reports (section 5.3) ----------------------------------------------===*/

/* Reports a failed guard of `kind` (a report kind's name) and traps, unless
 * the site asks for a report, which is printed once per site. */
void weavecRtFail(const char *kind, uintptr_t address, uint64_t width,
                  const struct __weavec_rt_site *site);
/* RFC 0037 section 8.3: a report whose second line names the root the
 * access was computed from, in another object. */
void weavecRtFailJump(const char *kind, uintptr_t address, uint64_t width,
                      uintptr_t root, const struct __weavec_rt_site *site);
/* As weavecRtFail, with a second line that places `address` relative to
 * [lo, hi), which `what` names ("destination": RFC 0036 section 6; "bounds
 * of the pointer": RFC 0041 section 4). */
void weavecRtFailObject(const char *kind, const char *what, uintptr_t address,
                        uint64_t width, uintptr_t lo, uintptr_t hi,
                        const struct __weavec_rt_site *site);
/* A report whose first line ends in `message` (library-assertion). */
void weavecRtFailMessage(const char *kind, const char *message,
                         const struct __weavec_rt_site *site)
    __attribute__((noreturn));
/* RFC 0054: a report whose first line ends in `message`, with the paragraph
 * of the object that holds `address` (none for 0); it stops the program
 * unless the site reports and goes on. */
void weavecRtFailTyped(const char *kind, const char *message,
                       uintptr_t address, const struct __weavec_rt_site *site);
/* Called by a failure right before it traps, so that the trap ends the
 * program even where the program blocked or caught SIGTRAP and SIGILL. */
WEAVEC_RT_API void __weavec_rt_trapping(void);
/* Prints `weavec: error: <message>` and traps: the runtime cannot go on
 * (an allocation `operator new` cannot fail, no unwinder). */
void weavecRtDie(const char *message) __attribute__((noreturn));

/*===-- Stacks (RFC 0040 sections 1 to 4) ----------------------------------===*/

/* Frames a heap block's stack keeps by default and at most, and a
 * report's own stack. */
enum { WeavecRtHeapFrames = 8, WeavecRtHeapFramesMax = 32 };
enum { WeavecRtReportFrames = 32 };
/* The calling thread's number (T<n>; the main thread is T0) and stack. */
unsigned weavecRtThread(void);
void weavecRtOwnStack(uintptr_t *low, uintptr_t *high);
/* Whether `address` is in the process's arguments and environment, as the
 * kernel put them on the main thread's stack: the arrays of pointers, or
 * (`*text`) the strings above them. */
int weavecRtInArguments(uintptr_t address, int *text);
/* Whether the byte at `at` can be read. */
int weavecRtReadable(uintptr_t at);
/* RFC 0056 amendment 43: what the program maps and unmaps, `size` bytes at
 * `low`, and the mapping that holds `address`. */
void weavecRtAddMapping(uintptr_t low, uint64_t size);
void weavecRtDropMapping(uintptr_t low, uint64_t size);
int weavecRtMappingAt(uintptr_t address, uintptr_t *base, uint64_t *size);
/* RFC 0036 amendment 12: the pages of a mapping that was unmapped, which stay
 * reserved until a sweep finds no pointer into them. */
int weavecRtReserve(uintptr_t low, size_t bytes);
int weavecRtReserved(uintptr_t low, uintptr_t high);
void weavecRtUnreserve(uintptr_t low, uintptr_t high);
/* Up to `max` call addresses from the frame records at `fp`, after `pc`
 * (a faulting instruction) or else past the runtime's own frames. */
unsigned weavecRtUnwind(uintptr_t *frames, unsigned max, uintptr_t fp,
                        uintptr_t pc);
/* The store: a stack's identifier (0: not recorded), the identifier of the
 * stack walked from `fp` within [low, high), a stored stack, statistics. */
uint32_t weavecRtStackStore(const uintptr_t *frames, unsigned count,
                            unsigned thread);
uint32_t weavecRtStackId(uintptr_t fp, uintptr_t low, uintptr_t high,
                         unsigned thread);
unsigned weavecRtStackGet(uint32_t id, uintptr_t *frames, unsigned max,
                          unsigned *thread);
void weavecRtStoreStats(size_t *entries, size_t *bytes);
/* The frames a heap block's stack keeps (WEAVEC_RT_HEAP_STACKS; 0: none). */
extern unsigned weavecRtHeapStacks;
/* Whether the variable said so: a program with a safe function keeps none
 * by default (RFC 0042 section 9). */
extern int weavecRtHeapStacksSet;
/* A mapping of the runtime's that neither the sweep nor a core dump reads. */
void weavecRtExcluded(void *p, size_t bytes);

/* Symbolization (section 4), only while reporting: each pc's module,
 * offset and lines {function, file, line, column}, the innermost first. */
struct weavecRtSymbol {
  const char *function;
  const char *file;
  unsigned line;
  unsigned column;
};
struct weavecRtFrameInfo {
  const char *module;
  uintptr_t offset;
  unsigned count;
  struct weavecRtSymbol lines[4];
};
void weavecRtSymbolize(const uintptr_t *pcs, unsigned count,
                       struct weavecRtFrameInfo *out);

/*===-- One runtime per process (RFC 0038 section 1) -----------------------===*/

/* The library's interface version (libweavec_rt.so.<abi>,
 * libweavec_rt.<abi>.dylib), raised whenever an entry point, the shadow
 * encoding or a site record changes. */
#define WEAVEC_RT_ABI 55

/*===-- Internal -----------------------------------------------------------===*/

/* Reserves the shadow and this copy's arena on first use; 0 when there is
 * no room for the arena. */
int weavecRtInitialize(void);

/* The runtime's own mappings, which the sweep does not scan. */
void weavecRtInternal(uintptr_t low, uintptr_t high);
void weavecRtInternalDrop(uintptr_t low);

/* The sweep (weavec_sweep.c), and the allocator's side of it. */
struct weavecRtSweepCounts {
  size_t recycled;
  size_t retained;
  size_t retainedBytes;
};
void weavecRtSweep(void);
void weavecRtLastSweep(struct weavecRtSweepCounts *out);
extern unsigned long long weavecRtSweepNanos;
extern unsigned long long weavecRtSweepLongest;
/* RFC 0036 section 3.3: a sweep that ended at `ended` (CLOCK_MONOTONIC
 * nanoseconds) after `took`, and `marked` the heap or not, paces the next. */
void weavecRtSwept(uint64_t ended, uint64_t took, int marked);
/* The most bytes the live heap's slots and the quarantine held, for
 * WEAVEC_RT_STATS=1 (not synchronized). */
void weavecRtPeaks(size_t *live, size_t *quarantine);
void weavecRtSweepLock(void);
void weavecRtSweepUnlock(void);
void weavecRtLockAll(void);
void weavecRtUnlockAll(void);
int weavecRtSweepWanted(void);
/* RFC 0037 section 2.1: moves the calling thread's cached slots to the
 * shared lists, as a sweep does first. */
void weavecRtFlushThread(void);
/* Whether the calling thread is inside the allocator twice (a signal
 * handler interrupted it): such a call sweeps nothing. */
int weavecRtAllocatorNested(void);
int weavecRtPrepareMarks(void);
void weavecRtMarkWords(uintptr_t low, uintptr_t high);
void weavecRtMarkHeap(void);
/* RFC 0045 section 9: calls `visit` with each live heap block's start and
 * size (a late fast unit clears what containers marked). */
void weavecRtEachLive(void (*visit)(uintptr_t base, size_t size));

/* RFC 0065: leaks at exit. `WEAVEC_RT_LEAKS=1` was set. */
extern int weavecRtLeaks;
/* Has the check run when the process ends. */
void weavecRtReadyLeaks(void);
/* The stack of a block that is meant to stay (`__lsan_ignore_object`): no
 * stack has this id. */
enum { WeavecRtStays = 0xFFFFFFFFu };
/* Lost blocks with one allocation stack and one type; `below` are those that
 * only they point to. */
struct weavecRtLeak {
  uint32_t stack;
  uint32_t type;
  size_t blocks;
  size_t bytes;
  size_t below;
  size_t belowBytes;
};
/* Reports what is lost now: 1 if anything is, 0 if nothing is, -1 if the
 * threads could not be stopped or the memory not read (weavec_sweep.c). */
int weavecRtFindLeaks(void);
/* The mark's side (weavec_alloc.c), with every thread stopped: maps what it
 * needs (0: it could not); then weavecRtMarkWords marks what the roots reach;
 * the last marks the rest of what is reached and finds what is lost. */
int weavecRtLeaksBegin(void);
void weavecRtLeaksEnd(int scanned);
/* With the threads running: the lost blocks, as `count` leaks, the largest
 * first. */
const struct weavecRtLeak *weavecRtLeaksFound(size_t *count);
/* Marks the block that `address` is in as one that stays; what the calling
 * thread allocates between the two calls stays as well. */
void weavecRtStay(uintptr_t address);
void weavecRtStaying(int on);
/* The reports (weavec_report.c). */
void weavecRtReportLeaks(const struct weavecRtLeak *leaks, size_t count);
/* Ends the program after a report of leaks. */
void weavecRtLeaksExit(void);
/* RFC 0042 section 9: clears the marked released blocks, in a program with
 * typed code (weavecRtTypedProgram). */
extern int weavecRtTypedProgram;
void weavecRtClearReleased(void);
/* RFC 0037 section 3: the live heap's marking in parts, for the mark
 * workers. weavecRtHeapWork calls `add` for runs of slots of about `chunk`
 * bytes; weavecRtMarkSlots marks from the live ones; weavecRtMarkHuge from
 * the live huge blocks. */
void weavecRtHeapWork(void (*add)(unsigned region, uint32_t first,
                                  uint32_t last),
                      size_t chunk);
void weavecRtMarkSlots(unsigned region, uint32_t first, uint32_t last);
void weavecRtMarkHuge(void);
/* RFC 0040 section 7: the resident bytes of writable memory the runtime
 * does not track (WEAVEC_RT_STATS=1). */
size_t weavecRtUntrackedBytes(void);
/* The bytes of live heap slots (approximate). */
size_t weavecRtLiveBytes(void);
/* A fork's child: it has no mark workers. */
void weavecRtSweepForkChild(void);
/* Moves what nothing marked to the free lists (unless `recycle` is 0), and
 * clears the marks. */
void weavecRtRecycle(struct weavecRtSweepCounts *counts, int recycle);

/* WEAVEC_RT_STATS=1: what the runtime did, printed when the program exits. */
enum {
  WeavecRtStatAllocations,
  WeavecRtStatReleases,
  WeavecRtStatRecycled,
  WeavecRtStatHuge,
  WeavecRtStatSlowGuards,
  WeavecRtStatRanges,
  WeavecRtStatStrings,
  WeavecRtStatStackUnpoisons,
  WeavecRtStatSweeps,
  /* RFC 0045 section 3. */
  WeavecRtStatTyped,
  WeavecRtStatPooled,
  WeavecRtStatUnpooled,
  /* RFC 0054 section 2.2: conversions checked, and those believed because
   * the memory has no record of its type. */
  WeavecRtStatCasts,
  WeavecRtStatBelieved,
  /* RFC 0056 section 8: bounds found, those the short path answered, and
   * those of memory with no record. */
  WeavecRtStatBounds,
  WeavecRtStatBoundsShort,
  WeavecRtStatBoundsNone,
  /* RFC 0058 section 10: typed releases that found a mark. */
  WeavecRtStatReferenced,
  WeavecRtStatHeld, /* RFC 0062. */
  WeavecRtStatCount
};
extern unsigned long long weavecRtStats[WeavecRtStatCount];
/* Whether WEAVEC_RT_STATS=1: the counters are written only then, so that
 * threads do not share their cache line (RFC 0037 section 2.2); sweeps are
 * always counted. */
extern int weavecRtStatsOn;
static inline void weavecRtCount(int stat) {
  if (weavecRtStatsOn || stat == WeavecRtStatSweeps)
    ++weavecRtStats[stat];
}

/* A lock that needs no initialization and nothing from the C library. */
typedef struct {
  volatile int held;
} WeavecRtLock;

static inline void weavecRtLock(WeavecRtLock *lock) {
  unsigned spins = 0;
  while (__atomic_exchange_n(&lock->held, 1, __ATOMIC_ACQUIRE) != 0) {
    while (__atomic_load_n(&lock->held, __ATOMIC_RELAXED) != 0) {
      if (++spins < 64) {
#if defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#elif defined(__aarch64__)
        __asm__ __volatile__("yield");
#endif
      } else {
        extern int sched_yield(void);
        (void)sched_yield();
      }
    }
  }
}

static inline void weavecRtUnlock(WeavecRtLock *lock) {
  __atomic_store_n(&lock->held, 0, __ATOMIC_RELEASE);
}

/* RFC 0040 section 1: the runtime's code in a section of its own, which the
 * unwinder recognizes (not the runtime's test, which includes this). */
#if !defined(WEAVEC_RT_TEST)
#if defined(__APPLE__)
#pragma clang section text = "__TEXT,__weavec_rt,regular,pure_instructions"
#else
#pragma clang section text = "weavec_rt_text"
#endif
#endif

#endif /* WEAVEC_RUNTIME_WEAVEC_RT_H */
