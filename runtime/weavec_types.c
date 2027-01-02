/*===- weavec_types.c - Which type is at an address -----------------------===*
 *
 * Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
 * See LICENSE for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 *===----------------------------------------------------------------------===*
 *
 * RFC 0054 section 1: the runtime answers one question for a safe
 * function's checked conversions (a `void *` to a struct, a base to the
 * object that begins with it): is an object of type T at this address? It
 * keeps a table of the types the program's units describe (a layout each),
 * the type of each heap block (the allocator's slot records), of each
 * registered global, and of each local of a safe function whose address
 * leaves it (the frame records below). Memory with no record of its type is
 * believed, and counted (D5).
 *
 *===----------------------------------------------------------------------===*/

#include "weavec_rt.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include <sys/mman.h>

/*===-- The table of types ------------------------------------------------===*/

/* A power of two; a program that describes more types than this records
 * none of the rest (their blocks are believed). */
enum { TypeSlots = 1u << 16 };

static const struct __weavec_rt_layout *types[TypeSlots];
static uint32_t typeCount;
static WeavecRtLock typeLock;
/* Index + 1 of each type, by its identity's hash. */
static uint32_t typeHash[TypeSlots];

static inline uint32_t hashOf(uint64_t identity) {
  uint64_t h = identity;
  h ^= h >> 33;
  h *= 0xFF51AFD7ED558CCDULL;
  h ^= h >> 33;
  return (uint32_t)h & (TypeSlots - 1);
}

uint32_t weavecRtTypeIndex(const struct __weavec_rt_layout *layout) {
  uint32_t at;
  uint32_t found = 0;
  if (layout == NULL)
    return 0;
  /* Without the lock first: an entry is written before its index. */
  for (at = hashOf(layout->identity);; at = (at + 1) & (TypeSlots - 1)) {
    const uint32_t index = __atomic_load_n(&typeHash[at], __ATOMIC_ACQUIRE);
    if (index == 0)
      break;
    if (types[index - 1]->identity == layout->identity)
      return index;
  }
  weavecRtLock(&typeLock);
  for (at = hashOf(layout->identity);; at = (at + 1) & (TypeSlots - 1)) {
    const uint32_t index = typeHash[at];
    if (index == 0) {
      /* (One slot of the hash stays empty, so that a search ends.) */
      if (typeCount + 1 < TypeSlots) {
        types[typeCount] = layout;
        found = ++typeCount;
        __atomic_store_n(&typeHash[at], found, __ATOMIC_RELEASE);
      }
      break;
    }
    if (types[index - 1]->identity == layout->identity) {
      found = index;
      break;
    }
  }
  weavecRtUnlock(&typeLock);
  return found;
}

/* The layout of a block's objects; none for a block that is divided. */
const struct __weavec_rt_layout *weavecRtTypeLayout(uint32_t type) {
  if (type != WEAVEC_RT_DIVIDED)
    type &= ~WEAVEC_RT_BEGUN;
  return type != 0 && type <= __atomic_load_n(&typeCount, __ATOMIC_ACQUIRE)
             ? types[type - 1]
             : NULL;
}

/* RFC 0058 section 8: whether `layout` has a link (1) or a pointer that is
 * not one (0) at `offset`, into an array of the type; -1 when no pointer
 * part is there (a union, a word of no pointer, a type of no parts). */
int weavecRtLinkAt(const struct __weavec_rt_layout *layout, uint64_t offset) {
  uint32_t i;
  if (layout == NULL || layout->size == 0)
    return -1;
  offset %= layout->size;
  for (i = 0; i < layout->count; ++i) {
    const struct __weavec_rt_part *part = &layout->parts[i];
    uint64_t in;
    if ((part->flags & WeavecRtPartPointer) == 0 ||
        (part->flags & WeavecRtPartUnion) != 0 || offset < part->offset)
      continue;
    in = offset - part->offset;
    if (part->stride != 0) {
      if (part->elements != 0 && in / part->stride >= part->elements)
        continue;
      in %= part->stride;
      if (in / 8 < weavecRtPartInner(part))
        in %= 8;
    }
    if (in != 0)
      continue;
    return (part->flags & WeavecRtPartLink) != 0;
  }
  return -1;
}

/*===-- Frame records -----------------------------------------------------===*/

/* RFC 0054 section 1.2: the locals of a safe function whose address leaves
 * it, on a list each thread keeps, pushed where a local's scope begins and
 * popped where it ends. An entry below the stack pointer belongs to a frame
 * that is gone (a non-local exit skipped its pop) and is dropped where it
 * is met. A thread with more than WeavecRtLocals recorded locals records no
 * more of them, which are then believed (as are all of a thread's when its
 * list cannot be mapped). */

/* The list is mapped on a thread's first push and unmapped when the thread
 * ends: the static TLS block keeps only a pointer and a depth, since a
 * runtime a program that weavec-cc did not link loads with dlopen must fit
 * glibc's small surplus of static TLS (the allocator's cache copy is
 * initial-exec), which a list of WeavecRtLocals entries does not. */
static __thread struct ThreadRecords *threadRecords;

/* RFC 0056 amendment 53: the thread's last answers about globals and the
 * other objects the units registered, by the address and the element, after
 * its list in the same mapping. Every element of a run has the run for its
 * answer, until an image is unloaded. */
enum { GlobalAnswers = 128 };
struct GlobalAnswer {
  const struct __weavec_rt_layout *element;
  uint64_t generation;
  struct __weavec_rt_bounds bounds;
};

/* RFC 0054 amendment 35: what a call which is running was lent of a tagged
 * union, the frame that lent it, and where. */
struct LentUnion {
  uintptr_t member;
  uintptr_t frame;
  const struct __weavec_rt_site *site;
};
/* `sets` says how many of the first `counted` are in each set of 16-byte
 * granules (four sets for each place in the list), so that a function that
 * calls itself with the unions of a tree looks at few. */
enum { LentFew = 16 };
struct LentUnions {
  struct LentUnion *list;
  uint32_t *sets;
  uint64_t capacity;
  uint64_t counted;
};
static size_t lentBytes(uint64_t capacity) {
  return capacity * (sizeof(struct LentUnion) + 4 * sizeof(uint32_t));
}

struct ThreadRecords {
  struct __weavec_rt_local below;
  struct __weavec_rt_local frames[WeavecRtLocals];
  struct GlobalAnswer answers[GlobalAnswers];
  struct LentUnions lent;
};
static pthread_key_t frameKey;
static pthread_once_t frameKeyOnce = PTHREAD_ONCE_INIT;
static int frameKeyReady;

static void dropThreadRecords(void *records) {
  const struct LentUnions *const lent = &((struct ThreadRecords *)records)->lent;
  threadRecords = NULL;
  __weavec_rt_held.recorded = 0;
  __weavec_rt_held.locals = &weavecRtNoLocals[1];
  __weavec_rt_held.lent = 0;
  if (lent->list != NULL)
    (void)munmap(lent->list, lentBytes(lent->capacity));
  (void)munmap(records, sizeof(struct ThreadRecords));
}

static void makeFrameKey(void) {
  frameKeyReady = pthread_key_create(&frameKey, dropThreadRecords) == 0;
}

/* The calling thread's records, mapped if it has none; null when they cannot
 * be. */
static struct ThreadRecords *ownRecords(void) {
  void *records;
  if (threadRecords != NULL)
    return threadRecords;
  (void)pthread_once(&frameKeyOnce, makeFrameKey);
  if (!frameKeyReady)
    return NULL;
  records = mmap(NULL, sizeof(struct ThreadRecords), PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANON, -1, 0);
  if (records == MAP_FAILED)
    return NULL;
  if (pthread_setspecific(frameKey, records) != 0) {
    (void)munmap(records, sizeof(struct ThreadRecords));
    return NULL;
  }
  threadRecords = (struct ThreadRecords *)records;
  __weavec_rt_held.locals = threadRecords->frames;
  return threadRecords;
}

uint32_t __weavec_rt_frame_push(const void *address,
                                const struct __weavec_rt_layout *layout,
                                uint64_t size) {
  const uint32_t depth = (uint32_t)__weavec_rt_held.recorded;
  const uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
  struct ThreadRecords *const records = ownRecords();
  struct __weavec_rt_local *list;
  uint32_t top = depth;
  /* A local that was placed on the heap: its block takes the type. (One just
   * above this frame, of a stack that is not in the arena, is on the stack.) */
  if ((uintptr_t)address - sp >= WeavecRtNearby ||
      sp - __weavec_rt_heap.base < __weavec_rt_heap.bytes) {
    const struct weavecRtHeapObject block =
        weavecRtHeapObjectAt((uintptr_t)address);
    if (block.found) {
      const uint32_t index =
          block.live && block.type == 0 ? weavecRtTypeIndex(layout) : 0;
      if (index != 0)
        weavecRtSetBlockType(block.base, index);
      return depth;
    }
  }
  if (records == NULL)
    return depth;
  list = records->frames;
  /* The entries of frames that are gone. */
  while (top != 0 && list[top - 1].address < sp)
    --top;
  /* (So that the next is made without a call: see recordLocal.) */
  records->below.address = (uintptr_t)address + WeavecRtNearby / 2;
  if (top < WeavecRtLocals) {
    list[top].address = (uintptr_t)address;
    list[top].size = size;
    list[top].layout = layout;
    __weavec_rt_held.recorded = top + 1;
  } else {
    __weavec_rt_held.recorded = top;
  }
  return top;
}

void __weavec_rt_frame_pop(uint32_t depth) {
  if (depth < __weavec_rt_held.recorded)
    __weavec_rt_held.recorded = depth;
}

/* Control landed in the frame above `frame`, from frames that are gone: an
 * exception's landing pad, a handler that caught it, or a `setjmp` that
 * returned (from `longjmp`, or the first time, when no frame below is
 * live). Their records go, which a frame that grows the stack again past
 * them would otherwise find. */
void weavecRtSettleFrames(uintptr_t frame) {
  uint32_t top = (uint32_t)__weavec_rt_held.recorded;
  if (threadRecords == NULL)
    return;
  while (top != 0 && threadRecords->frames[top - 1].address < frame)
    --top;
  __weavec_rt_held.recorded = top;
  while (__weavec_rt_held.lent != 0 &&
         threadRecords->lent.list[__weavec_rt_held.lent - 1].frame < frame)
    --__weavec_rt_held.lent;
}

/* RFC 0067 section 6: the records of the thread that started this one, as
 * they were then: what this thread was lent lives until it was joined. */
struct weavecRtInherited {
  uint32_t count;
  size_t bytes;
  uintptr_t low;
  uintptr_t high;
  struct __weavec_rt_local frames[];
};
static __thread const struct weavecRtInherited *inherited;

struct weavecRtInherited *weavecRtCopyRecords(void) {
  const uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
  const uint32_t before = inherited == NULL ? 0 : inherited->count;
  const uint32_t count = before + (uint32_t)__weavec_rt_held.recorded;
  const size_t bytes = sizeof(struct weavecRtInherited) +
                       count * sizeof(struct __weavec_rt_local);
  struct weavecRtInherited *copy;
  uint32_t i;
  void *map;
  if (count == 0)
    return NULL;
  map = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1,
             0);
  if (map == MAP_FAILED)
    return NULL;
  copy = (struct weavecRtInherited *)map;
  copy->bytes = bytes;
  copy->low = UINTPTR_MAX;
  copy->high = 0;
  for (i = 0; i < count; ++i) {
    const struct __weavec_rt_local *record = i < before
                                           ? &inherited->frames[i]
                                           : &threadRecords->frames[i - before];
    if (i >= before && record->address < sp)
      continue;
    copy->frames[copy->count++] = *record;
    if (record->address < copy->low)
      copy->low = record->address;
    if (record->address + record->size > copy->high)
      copy->high = record->address + record->size;
  }
  return copy;
}

void weavecRtDropRecords(struct weavecRtInherited *records) {
  if (records != NULL)
    (void)munmap(records, records->bytes);
}

void weavecRtInherit(const struct weavecRtInherited *records) {
  inherited = records;
}

/* The recorded local that holds `address`, of this thread's or of those it
 * was started from; or, with `end`, one that ends there when none holds it (a
 * local may end where another begins); or null. */
static const struct __weavec_rt_local *localAt(uintptr_t address, int end) {
  const uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
  const int own = address >= sp && address < weavecRtStackTop();
  const struct __weavec_rt_local *ends = NULL;
  const struct __weavec_rt_local *records;
  uint32_t i;
  if (own) {
    i = (uint32_t)__weavec_rt_held.recorded;
    records = threadRecords == NULL ? NULL : threadRecords->frames;
  } else {
    if (inherited == NULL || address < inherited->low ||
        address > inherited->high)
      return NULL;
    i = inherited->count;
    records = inherited->frames;
  }
  while (i != 0) {
    const struct __weavec_rt_local *record = &records[--i];
    if ((own && record->address < sp) || address < record->address ||
        address - record->address > record->size)
      continue;
    if (address - record->address != record->size)
      return record;
    if (end && ends == NULL)
      ends = record;
  }
  return ends;
}

static const struct __weavec_rt_local *recordAt(uintptr_t address) {
  return localAt(address, 0);
}

/*===-- The question ------------------------------------------------------===*/

enum Answer { No, Yes, Believed };

/* The bytes of one element of a pointer part. */
static uint64_t partWidth(const struct __weavec_rt_part *part) {
  return (part->flags & WeavecRtPartBool) != 0 ? 1 : 8;
}

/* Whether a pointer of `object`'s own bytes overlaps [offset, end). */
static int coversPointer(const struct __weavec_rt_layout *object,
                         uint64_t offset, uint64_t end) {
  uint32_t i;
  for (i = 0; i < object->count; ++i) {
    const struct __weavec_rt_part *part = &object->parts[i];
    uint32_t e;
    if ((part->flags & WeavecRtPartPointer) == 0)
      continue;
    for (e = 0; e < (part->stride == 0 ? 1 : part->elements); ++e) {
      const uint64_t at = part->offset + (uint64_t)e * part->stride;
      if (at < end && at + partWidth(part) * weavecRtPartInner(part) > offset)
        return 1;
    }
  }
  return 0;
}

/* A pointer, or a `bool`: a scalar that is not plain. Two pointer types
 * are one element for a bound (`const char *` over an array of `char *`):
 * the rules of conversions say which pointer may be read as which. */
static int pointerLike(const struct __weavec_rt_layout *layout) {
  return (layout->flags & WeavecRtLayoutScalar) != 0 &&
         (layout->flags & WeavecRtLayoutPlain) == 0;
}

/* The type's last member when it is an array (`T data[]`, `T data[1]`,
 * `T data[n]`), as its unit marked it; null when it has none. */
static const struct __weavec_rt_part *
trailingOf(const struct __weavec_rt_layout *object) {
  uint32_t i;
  for (i = object->count; i-- > 0;)
    if ((object->parts[i].flags & WeavecRtPartTrailing) != 0)
      return &object->parts[i];
  return NULL;
}

/* Whether the first `end` bytes of `object` hold no pointer and no union
 * (which may hold one): a header that its data may read back through a
 * negative index (sds's `s[-1]`) without forging a pointer. */
static int plainHeader(const struct __weavec_rt_layout *object, uint64_t end) {
  uint32_t i;
  for (i = 0; i < object->count; ++i)
    if ((object->parts[i].flags & (WeavecRtPartPointer | WeavecRtPartUnion)) !=
            0 &&
        object->parts[i].offset < end)
      return 0;
  return 1;
}

/* Whether a block of `object`'s type may be one object and its trailing
 * elements rather than an array of the type (runIn's `flexible`): a last
 * member of one element or none, unless it is one element and the header
 * holds a pointer (B-A2). The short path's answer of the whole block is
 * then not always the general path's, so the question does not remember
 * the type. */
static int mayExtend(const struct __weavec_rt_layout *object) {
  const struct __weavec_rt_part *trailing;
  if (object == NULL)
    return 0;
  trailing = trailingOf(object);
  return trailing != NULL && trailing->elements <= 1 &&
         !(trailing->elements == 1 && !plainHeader(object, trailing->offset));
}

/* Whether `part` is an object of `target`, or an array of them: a pointer
 * only by what it points to (amendment 23), and nothing in a union. */
static int isPart(const struct __weavec_rt_part *part,
                  const struct __weavec_rt_layout *target) {
  return part->identity != 0 && part->identity == target->identity &&
         (part->flags & WeavecRtPartUnion) == 0 &&
         ((part->flags & WeavecRtPartPointer) == 0 || pointerLike(target));
}

/* The answer for the bytes after a first object, which no record describes:
 * what has no pointer views them; a pointer there would be made of what safe
 * code may have written as bytes (amendment 32). */
static enum Answer pastHeader(const struct __weavec_rt_layout *target) {
  return (target->flags & WeavecRtLayoutPlain) != 0 ? Believed : No;
}

/* Whether an object of `target` is `offset` bytes into an object of
 * `object`, which holds `extent` bytes from that object's start (an array
 * of it, when larger); when it is, `*run` may be set to the bytes from there
 * that are objects of `target` one after another (amendment 22). */
static enum Answer objectHolds(const struct __weavec_rt_layout *object,
                               uint64_t offset, uint64_t extent,
                               const struct __weavec_rt_layout *target,
                               uint64_t *run) {
  const uint64_t start = offset;
  uint64_t limit = extent;
  const struct __weavec_rt_part *trailing = trailingOf(object);
  uint32_t i;
  if (target->size != 0 && offset + target->size > extent)
    return No;
  /* Amendment 23: past the start of a flexible array member the block holds
   * the member's elements, however its size divides; a part inside one has
   * no record, and one that is a pointer has none. (RFC 0056 amendment 56:
   * so it does past a struct whose last member has one element, as safe code
   * steps over neither; a second struct there would be of those elements'
   * bytes.) */
  if (trailing != NULL && trailing->elements <= 1 && extent > object->size &&
      offset >= (trailing->elements == 0 ? trailing->offset : object->size) &&
      (object->flags & WeavecRtLayoutPlain) == 0) {
    if (object->identity == target->identity)
      return No;
    if (trailing->stride == 0 || !isPart(trailing, target) ||
        (offset - trailing->offset) % trailing->stride != 0)
      return (trailing->flags & WeavecRtPartPointer) != 0 ? No
                                                          : pastHeader(target);
    *run = (extent - offset) / trailing->stride * trailing->stride;
    return Yes;
  }
  /* A block holds an array of its type, when its size is a multiple of the
   * type's; the bytes after a first object of another size (data a program
   * keeps after a header, `s + 1`) have no record. */
  if (object->size != 0 && offset >= object->size && extent % object->size != 0)
    return pastHeader(target);
  /* Amendment 22: the bytes the record describes, from which the objects of
   * `target` that follow one another at `start` are counted. */
  if (object->size != 0 && extent % object->size != 0)
    limit = object->size;
  if (object->size != 0)
    offset %= object->size;
  if (offset == 0 && object->identity == target->identity) {
    *run = limit - start;
    return Yes;
  }
  /* Section 2.1 (d): a plain scalar views bytes where no pointer is; over a
   * plain object, whole elements to the end. Amendment 24: so does any plain
   * type over an array of bytes, which a program divides among objects (an
   * arena). Amendment 42: and a plain struct of a system header, which the
   * system's calls read as another (`struct sockaddr`). */
  if ((target->flags & WeavecRtLayoutPlain) != 0 &&
      (object->flags & WeavecRtLayoutPlain) != 0 &&
      (((target->flags | object->flags) & WeavecRtLayoutSystem) != 0 ||
       (target->flags & WeavecRtLayoutScalar) != 0 ||
       ((object->flags & WeavecRtLayoutScalar) != 0 && object->size == 1))) {
    if (target->size != 0)
      *run = (limit - start) / target->size * target->size;
    return Yes;
  }
  for (i = 0; i < object->count; ++i) {
    const struct __weavec_rt_part *part = &object->parts[i];
    uint64_t at;
    if (!isPart(part, target) || offset < part->offset)
      continue;
    at = offset - part->offset;
    if (part->stride != 0 && weavecRtPartInner(part) > 1 &&
        at / part->stride < part->elements) {
      /* RFC 0056 amendment 58: an array in each element of an array member. */
      const uint64_t width = target->size;
      at %= part->stride;
      if (width == 0 || at % width != 0 ||
          at / width >= weavecRtPartInner(part))
        continue;
      *run = weavecRtPartInner(part) * width - at;
      return Yes;
    }
    if (part->stride == 0
            ? at == 0
            : at % part->stride == 0 && at / part->stride < part->elements) {
      /* An array member's elements, from this one to its last, when they
       * follow one another. A record nested in each element of an array
       * member has the element's stride, with the element's other members
       * between: one object of it. */
      if (part->stride != 0 && part->stride == target->size)
        *run = (part->elements - at / part->stride) * part->stride;
      return Yes;
    }
  }
  /* Over an object that holds pointers, a plain scalar that is not in an
   * array member of its type (above) is one. */
  if ((target->flags & WeavecRtLayoutScalar) != 0 &&
      (target->flags & WeavecRtLayoutPlain) != 0 &&
      !coversPointer(object, offset, offset + target->size))
    return Yes;
  /* A last member of one element may run on (`T data[1]`): the block is one
   * object and more of its elements, or an array of the type. */
  return start >= object->size && mayExtend(object) ? pastHeader(target) : No;
}

/* The answer for `address`. `*run` is left as one object of `target`, or
 * set to the bytes from `address` that the record of what holds it shows
 * to be objects of `target`, one after another (amendment 22). */
/* RFC 0054 amendment 40: whether the object of `block` was only begun. */
static int isBegun(const struct weavecRtHeapObject *block) {
  return block->type != WEAVEC_RT_DIVIDED &&
         (block->type & WEAVEC_RT_BEGUN) != 0;
}

/* The bytes of `block` before `end` are used: past the object that was begun,
 * they are what comes after it, and it is what it is. */
static void usedUntil(const struct weavecRtHeapObject *block, uint64_t end) {
  if (isBegun(block) && end > weavecRtTypeLayout(block->type)->size)
    weavecRtSetBlockType(block->base, block->type & ~WEAVEC_RT_BEGUN);
}

/* Whether what was begun in `block` is a `target`, which it is from now on:
 * one begins with it, fits, and nothing wrote the bytes that are to be the
 * rest. */
static int becomes(const struct weavecRtHeapObject *block,
                   const struct __weavec_rt_layout *target) {
  const struct __weavec_rt_layout *begun = weavecRtTypeLayout(block->type);
  uint64_t run = 0;
  uint64_t at;
  uint32_t index;
  if (target->size <= begun->size || target->size > block->size ||
      objectHolds(target, 0, target->size, begun, &run) != Yes)
    return 0;
  if ((target->flags & WeavecRtLayoutPlain) == 0)
    for (at = begun->size; at < target->size; ++at)
      if (((const unsigned char *)block->base)[at] != 0)
        return 0;
  index = weavecRtTypeIndex(target);
  if (index == 0)
    return 0;
  /* (And that may be what another begins with.) */
  weavecRtSetBlockType(block->base, target->size < block->size &&
                                            trailingOf(target) == NULL
                                        ? index | WEAVEC_RT_BEGUN
                                        : index);
  return 1;
}

/* Amendment 57: the global arrays of bytes that code which is not safe divides
 * among objects, as it may a block. (A program with more has the others as
 * they were: a conversion in them is an error.) */
enum { MostDivided = 64 };
static uintptr_t divided[MostDivided];
static uint32_t dividedCount;

static int isDivided(uintptr_t global) {
  const uint32_t count = __atomic_load_n(&dividedCount, __ATOMIC_ACQUIRE);
  uint32_t i;
  for (i = 0; i < count && i < MostDivided; ++i)
    if (__atomic_load_n(&divided[i], __ATOMIC_ACQUIRE) == global)
      return 1;
  return 0;
}

static int plain(const struct __weavec_rt_layout *layout);

/* The layout of a registered global; none if it has none, or is divided. */
static const struct __weavec_rt_layout *
layoutOfGlobal(const struct __weavec_rt_global *global) {
  const struct __weavec_rt_layout *layout =
      global->layout != 0
          ? (const struct __weavec_rt_layout *)((const char *)&global->layout +
                                                global->layout)
          : NULL;
  return layout != NULL && plain(layout) && isDivided(global->address)
             ? NULL
             : layout;
}

/* `address` in a global, for __weavec_rt_divides. */
static void divideGlobal(uintptr_t address) {
  const struct __weavec_rt_global *global = weavecRtGlobalAt(address);
  const struct __weavec_rt_layout *layout =
      global != NULL ? layoutOfGlobal(global) : NULL;
  uint32_t at;
  if (layout == NULL || !plain(layout))
    return;
  at = __atomic_fetch_add(&dividedCount, 1, __ATOMIC_ACQ_REL);
  if (at < MostDivided) {
    __atomic_store_n(&divided[at], global->address, __ATOMIC_RELEASE);
    weavecRtDefinedChanged();
  } else {
    __atomic_store_n(&dividedCount, MostDivided, __ATOMIC_RELEASE);
  }
}

static enum Answer answer(uintptr_t address,
                          const struct __weavec_rt_layout *target,
                          uint64_t *run) {
  struct weavecRtHeapObject block = weavecRtHeapObjectAt(address);
  if (block.found) {
    const struct __weavec_rt_layout *object = weavecRtTypeLayout(block.type);
    const uint64_t offset = address - block.base;
    if (block.type == WEAVEC_RT_DIVIDED) {
      if (target->size != 0 && offset + target->size > block.size)
        return No;
      if (target->size != 0)
        *run = (block.size - offset) / target->size * target->size;
      return Believed;
    }
    if (object == NULL) {
      /* D5: a block with no type takes the type of its first checked
       * conversion, at its start, when the type fits; elsewhere in it the
       * conversion is believed. Plain types only view bytes. */
      if (target->size != 0 && offset + target->size > block.size)
        return No;
      if (offset == 0) {
        const uint32_t index = weavecRtTypeIndex(target);
        if (index != 0)
          weavecRtSetBlockType(block.base, index);
        /* It now holds an array of the type when its size is a multiple of
         * the type's, as objectHolds reads a typed block; or one object and
         * the elements of its last member. */
        if (index != 0 && target->size != 0 &&
            (block.size % target->size == 0 ||
             (trailingOf(target) != NULL && trailingOf(target)->elements <= 1)))
          *run = block.size;
        return Yes;
      }
      /* (Its elements may go on to the block's end, as a found bound has it:
       * the memory after an allocator's header.) */
      if (target->size != 0)
        *run = (block.size - offset) / target->size * target->size;
      return Believed;
    }
    if (isBegun(&block)) {
      enum Answer held;
      if (offset == 0 && object->identity == target->identity) {
        *run = object->size;
        return Yes;
      }
      if (offset == 0 && becomes(&block, target)) {
        *run = target->size;
        return Yes;
      }
      held = objectHolds(object, offset, block.size, target, run);
      if (held != No)
        usedUntil(&block, offset + (*run > target->size ? *run : target->size));
      return held;
    }
    return objectHolds(object, offset, block.size, target, run);
  }
  {
    const struct __weavec_rt_global *global = weavecRtGlobalAt(address);
    if (global != NULL) {
      const struct __weavec_rt_layout *object = layoutOfGlobal(global);
      if (object == NULL) {
        if (target->size != 0) {
          const uint64_t offset = address - global->address;
          if (offset + target->size > global->size)
            return No;
          *run = (global->size - offset) / target->size * target->size;
        }
        return Believed;
      }
      return objectHolds(object, address - global->address, global->size,
                         target, run);
    }
  }
  {
    const struct __weavec_rt_local *record = recordAt(address);
    if (record != NULL)
      return objectHolds(record->layout, address - record->address,
                         record->size, target, run);
  }
  /* RFC 0054 amendment 29: what the program was started with is text, and
   * arrays of pointers to it. Nothing else that holds a pointer was made
   * there. */
  if ((target->flags & WeavecRtLayoutPlain) == 0) {
    int text = 0;
    if (weavecRtInArguments(address, &text) &&
        (text || (target->flags & WeavecRtLayoutScalar) == 0))
      return No;
  }
  return Believed;
}

/* The report: `bad-cast`, the address and the type, then the paragraph of
 * the object that holds the address, which names its type. */
static __attribute__((noinline)) void
badCast(const void *address, const struct __weavec_rt_layout *target,
        const struct __weavec_rt_site *site) {
  char message[320];
  (void)snprintf(message, sizeof message, "0x%lx is not a '%s'",
                 (unsigned long)(uintptr_t)address, weavecRtLayoutName(target));
  weavecRtFailTyped("bad-cast", message, (uintptr_t)address, site);
}

static struct __weavec_rt_bounds
findBounds(uintptr_t address, const struct __weavec_rt_layout *element,
           int *record, int *whole, uint32_t *wholeType, uint64_t *part);

/* A run, as offsets from the start of what holds it. */
struct Run {
  uint64_t low;
  uint64_t high;
  /* The whole of what holds it, as an array of the element's size. */
  int whole;
};

static struct Run bytesIn(const struct __weavec_rt_layout *object,
                          uint64_t extent, uint64_t offset, int written);

/* What holds an address, as far as the records say. */
struct Holder {
  const struct __weavec_rt_layout *layout;
  uint64_t offset;
  uint64_t size;
  /* The block, when it is one of the heap's that may take a type. */
  uintptr_t block;
};

static struct Holder holderOf(uintptr_t address) {
  struct Holder holder = {NULL, 0, 0, 0};
  const struct weavecRtHeapObject block = weavecRtHeapObjectAt(address);
  if (block.found) {
    if (block.live && address - block.base <= block.size) {
      holder.layout = weavecRtTypeLayout(block.type);
      holder.offset = address - block.base;
      holder.size = block.size;
      holder.block = block.type != WEAVEC_RT_DIVIDED ? block.base : 0;
    }
    return holder;
  }
  {
    const struct __weavec_rt_global *global = weavecRtGlobalAt(address);
    if (global != NULL) {
      holder.layout = layoutOfGlobal(global);
      holder.offset = address - global->address;
      holder.size = global->size;
      return holder;
    }
  }
  {
    const struct __weavec_rt_local *record = recordAt(address);
    if (record != NULL) {
      holder.layout = record->layout;
      holder.offset = address - record->address;
      holder.size = record->size;
    }
  }
  return holder;
}

static int plain(const struct __weavec_rt_layout *layout) {
  return (layout->flags & WeavecRtLayoutPlain) != 0;
}

/* Whether `offset` bytes into objects of `object`, one after another, is
 * inside a pointer. */
static int insidePointer(const struct __weavec_rt_layout *object,
                         uint64_t offset) {
  uint32_t i;
  if (object->size == 0)
    return 0;
  offset %= object->size;
  for (i = 0; i < object->count; ++i) {
    const struct __weavec_rt_part *part = &object->parts[i];
    uint64_t at;
    if ((part->flags & WeavecRtPartPointer) == 0 || offset < part->offset)
      continue;
    at = offset - part->offset;
    if (part->stride != 0 && at / part->stride < part->elements)
      at %= part->stride;
    if (at < partWidth(part) * weavecRtPartInner(part) &&
        at % partWidth(part) != 0)
      return 1;
  }
  return 0;
}

static __attribute__((noinline)) void
badWrite(uintptr_t to, uint64_t bytes, const struct __weavec_rt_layout *object,
         const struct __weavec_rt_site *site) {
  char message[320];
  uint32_t i = 0;
  while (i < object->count &&
         ((object->parts[i].flags & WeavecRtPartPointer) == 0 ||
          (object->parts[i].flags & WeavecRtPartBool) != 0))
    ++i;
  (void)snprintf(message, sizeof message,
                 "0x%lx is in a '%s', whose %s the %llu byte%s written "
                 "there would forge",
                 (unsigned long)to, weavecRtLayoutName(object),
                 i < object->count ? "pointers" : "'bool' members",
                 (unsigned long long)bytes, bytes == 1 ? "" : "s");
  weavecRtFailTyped("bad-cast", message, to, site);
}

static void setType(uintptr_t block, const struct __weavec_rt_layout *layout) {
  const uint32_t index = layout != NULL ? weavecRtTypeIndex(layout) : 0;
  if (index != 0)
    weavecRtSetBlockType(block, index);
}

void weavecRtOpens(const void *address, const struct __weavec_rt_layout *type) {
  const struct weavecRtHeapObject block =
      weavecRtHeapObjectAt((uintptr_t)address);
  if (!block.found || !block.live || block.type != 0 || type == NULL)
    return;
  if (((type->flags & WeavecRtLayoutScalar) != 0 && plain(type)) ||
      ((uintptr_t)address == block.base && type->size == block.size))
    setType(block.base, type);
}

void __weavec_rt_begins(const void *address,
                        const struct __weavec_rt_layout *type) {
  const struct weavecRtHeapObject block =
      weavecRtHeapObjectAt((uintptr_t)address);
  uint32_t index;
  if (!block.found || !block.live || block.type != 0 || type == NULL ||
      block.base != (uintptr_t)address || block.size < type->size)
    return;
  index = weavecRtTypeIndex(type);
  if (index != 0)
    weavecRtSetBlockType(block.base, block.size > type->size
                                         ? index | WEAVEC_RT_BEGUN
                                         : index);
}

void __weavec_rt_divides(const void *address) {
  struct weavecRtHeapObject block;
  /* (Only a safe function's conversions ask.) */
  if (!weavecRtTypedProgram)
    return;
  block = weavecRtHeapObjectAt((uintptr_t)address);
  if (!block.found)
    divideGlobal((uintptr_t)address);
  if (!block.found || !block.live || block.type == WEAVEC_RT_DIVIDED)
    return;
  if ((uintptr_t)address != block.base)
    weavecRtRetypeBlock(block.base, WEAVEC_RT_DIVIDED);
  else if (block.type != 0 && plain(weavecRtTypeLayout(block.type)))
    weavecRtRetypeBlock(block.base, 0);
}

void __weavec_rt_written(const void *to, uint64_t bytes, uint32_t how,
                         const void *from,
                         const struct __weavec_rt_layout *source,
                         const struct __weavec_rt_layout *text,
                         const struct __weavec_rt_site *site) {
  const struct Holder holder = holderOf((uintptr_t)to);
  const struct __weavec_rt_layout *object = holder.layout;
  struct Holder given = {NULL, 0, 0, 0};
  if (to == NULL || bytes == 0)
    return;
  if (how == 1) {
    given = holderOf((uintptr_t)from);
    /* (What the program says the source is, where nothing records it.) */
    if (given.layout == NULL && source != NULL) {
      given.layout = source;
      given.offset = 0;
    }
  }
  if (how != 3 && holder.block != 0) {
    const struct weavecRtHeapObject block = weavecRtHeapObjectAt(holder.block);
    usedUntil(&block, holder.offset + bytes);
  }
  if (object == NULL) {
    /* Only a block takes a type; what else has none is believed. */
    if (holder.block == 0 || how >= 2)
      return;
    /* (A copy of a block with no type has none either: no safe code wrote
     * bytes in it.) */
    if (how == 1 && given.layout == NULL && given.block != 0)
      return;
    if (given.layout != NULL && !plain(given.layout) &&
        given.layout->size != 0 && holder.offset % given.layout->size == 0 &&
        given.offset % given.layout->size == 0 &&
        !insidePointer(given.layout, bytes))
      setType(holder.block, given.layout);
    else
      setType(holder.block, text);
    return;
  }
  if (plain(object) || object->size == 0)
    return;
  if (how == 3) {
    if (insidePointer(object, holder.offset) ||
        insidePointer(object, holder.offset + bytes))
      badWrite((uintptr_t)to, bytes, object, site);
    return;
  }
  if (how == 2) {
    if (holder.offset % object->size != 0 || bytes % object->size != 0)
      badWrite((uintptr_t)to, bytes, object, site);
    return;
  }
  /* The same members at the same places. */
  if (how == 1 && given.layout != NULL &&
      given.layout->identity == object->identity &&
      holder.offset % object->size == given.offset % object->size &&
      !insidePointer(object, holder.offset) &&
      !insidePointer(object, holder.offset + bytes))
    return;
  {
    const struct Run run = bytesIn(object, holder.size, holder.offset, 1);
    if (holder.offset < run.low || run.high <= holder.offset)
      badWrite((uintptr_t)to, bytes, object, site);
    else if (run.high - holder.offset < bytes) {
      /* (It starts where bytes are, and goes on past them.) */
      const uintptr_t start = (uintptr_t)to - holder.offset;
      weavecRtFailObject("pointer-out-of-bounds", "bounds of the pointer",
                         (uintptr_t)to, bytes, start + run.low,
                         start + run.high, site);
    }
  }
}

/* Whether `identity` is of a type with the name of `target`, which has no
 * more. */
static int isNamed(uint64_t identity,
                   const struct __weavec_rt_layout *target) {
  return identity >> 32 == target->identity >> 32;
}

/* Amendment 39: whether an object of a type that the unit that asks does not
 * define starts at `address`, by the name of the type. `*run`: the bytes of
 * it and those after it that the record has. */
static enum Answer namedAt(uintptr_t address,
                           const struct __weavec_rt_layout *target,
                           uint64_t *run) {
  const struct Holder holder = holderOf(address);
  const struct __weavec_rt_layout *object = holder.layout;
  uint64_t offset = holder.offset;
  uint32_t i;
  if (object == NULL) {
    int text = 0;
    if (weavecRtInArguments(address, &text))
      return No;
    if (holder.size > holder.offset)
      *run = holder.size - holder.offset;
    return Believed;
  }
  if (offset >= holder.size)
    return No;
  if (object->size != 0 && offset >= object->size &&
      holder.size % object->size != 0)
    return No;
  if (object->size != 0)
    offset %= object->size;
  if (offset == 0 && isNamed(object->identity, target)) {
    *run = holder.size - holder.offset;
    return Yes;
  }
  for (i = 0; i < object->count; ++i) {
    const struct __weavec_rt_part *part = &object->parts[i];
    uint64_t at;
    if ((part->flags & (WeavecRtPartUnion | WeavecRtPartPointer)) != 0 ||
        !isNamed(part->identity, target) || offset < part->offset)
      continue;
    at = offset - part->offset;
    if (part->stride == 0 ? at == 0
                          : at % part->stride == 0 &&
                                at / part->stride < part->elements)
      return Yes;
  }
  return No;
}

static __attribute__((noinline)) uint64_t
castSlow(const void *address, const struct __weavec_rt_layout *target,
         const struct __weavec_rt_site *site, int mayBeEmpty) {
  enum Answer result;
  uint64_t run;
  if (address == NULL || target == NULL)
    return target != NULL ? target->size : 0;
  run = target->size;
  weavecRtCount(WeavecRtStatCasts);
  if ((target->flags & WeavecRtLayoutNamed) != 0) {
    result = namedAt((uintptr_t)address, target, &run);
    if (result == No)
      badCast(address, target, site);
    if (result == Believed)
      weavecRtCount(WeavecRtStatBelieved);
    return run;
  }
  result = answer((uintptr_t)address, target, &run);
  if (result == Believed) {
    weavecRtCount(WeavecRtStatBelieved);
    /* (Under a limit on the address space no heap block has a record, and any
     * may hold more than one: RFC 0038 amendment 32.) */
    if (__atomic_load_n(&weavecRtUnrecorded, __ATOMIC_RELAXED))
      return (uint64_t)1 << 62;
    /* RFC 0056 amendment 44: what is no block, global or local of a type is
     * asked about as a pointer that arrives is (a mapping, a string of the C
     * library's). */
    if ((target->flags & WeavecRtLayoutPlain) != 0) {
      int record = 0;
      int whole = 0;
      uint32_t type = 0;
      uint64_t part = 0;
      const struct __weavec_rt_bounds bounds = findBounds(
          (uintptr_t)address, target, &record, &whole, &type, &part);
      run = bounds.high - (uintptr_t)address;
      return run > target->size ? run : target->size;
    }
  } else if (result == No) {
    /* RFC 0054 amendment 28: a block of no bytes (`malloc(0)` through a
     * pointer) holds no scalar, and the accesses are compared with that.
     * Amendment 58: nor a struct, where the block is new: an array of none. */
    if (mayBeEmpty || (target->flags & WeavecRtLayoutScalar) != 0) {
      const struct weavecRtHeapObject block =
          weavecRtHeapObjectAt((uintptr_t)address);
      if (block.found && (uintptr_t)address - block.base == block.size)
        return 0;
    }
    badCast(address, target, site);
  }
  /* Never less than the one object the conversion gives (section 2.1). */
  return run > target->size ? run : target->size;
}

uint64_t __weavec_rt_cast(const void *address,
                          const struct __weavec_rt_layout *target,
                          const struct __weavec_rt_site *site) {
  /* RFC 0054 amendment 36: one object of the type, which has a block of its
   * own, as a tree's node or a request does; amendment 49: or what follows it
   * there, the elements of a last member or what was only begun. (Twice its
   * size or more may be an array of the type.) */
  if (__builtin_expect(target != NULL && !weavecRtStatsOn, 1)) {
    uint64_t size = 0;
    const struct __weavec_rt_layout *object =
        weavecRtTypeLayout(weavecRtTypeOfWhole((uintptr_t)address, &size));
    if (object != NULL && object->identity == target->identity &&
        size - target->size < target->size)
      return target->size;
  }
  return castSlow(address, target, site, 0);
}

uint64_t __weavec_rt_cast_new(const void *address,
                              const struct __weavec_rt_layout *target,
                              const struct __weavec_rt_site *site) {
  return castSlow(address, target, site, 1);
}

/* Amendment 51: a block of an allocator that no record knows (a mapping, the
 * program's own arena) is as large as the function that gave it says. */
uint64_t __weavec_rt_sized(const void *address, uint64_t run, uint64_t count,
                           uint64_t element) {
  uint64_t declared;
  if (address == NULL || __builtin_mul_overflow(count, element, &declared) ||
      declared <= run || declared > PTRDIFF_MAX ||
      weavecRtHeapObjectAt((uintptr_t)address).found ||
      holderOf((uintptr_t)address).size != 0 ||
      !__weavec_rt_range_ok((uintptr_t)address, declared))
    return run;
  return declared;
}

void __weavec_rt_cast_fail(const void *address,
                           const struct __weavec_rt_layout *target,
                           const struct __weavec_rt_site *site) {
  badCast(address, target, site);
}

/*===-- Nodes (RFC 0074 section 4) -----------------------------------------===*/

static __attribute__((noinline)) void
elementSlow(uintptr_t node, uintptr_t value,
            const struct __weavec_rt_layout *type, int elsewhere,
            const struct __weavec_rt_site *site) {
  char message[320];
  const struct weavecRtHeapObject block = weavecRtHeapObjectAt(node);
  weavecRtCount(WeavecRtStatCasts);
  /* (A null link faults where it is read.) */
  if (value < 4096)
    return;
  if (block.found) {
    const struct __weavec_rt_layout *holds = weavecRtTypeLayout(block.type);
    if (block.base == node && block.size >= type->size &&
        (holds == NULL || holds->identity == type->identity))
      return;
    /* (A block of the program's own allocator, with several.) */
    if (elsewhere && holds == NULL)
      return;
  } else if (elsewhere ||
             (!weavecRtOnStack(node) && weavecRtGlobalAt(node) == NULL)) {
    /* What nothing records: a node of a program that another compiler made. */
    return;
  }
  (void)snprintf(
      message, sizeof message,
      "an iterator at the end of its container is read through (at 0x%lx)",
      (unsigned long)node);
  weavecRtFailTyped("iterator-end", message, node, site);
}

void __weavec_rt_element(const void *value,
                         const struct __weavec_rt_layout *node, uint64_t offset,
                         int elsewhere, const struct __weavec_rt_site *site) {
  const uintptr_t start = (uintptr_t)value - offset;
  if (__builtin_expect(!weavecRtStatsOn, 1)) {
    uint64_t size = 0;
    const struct __weavec_rt_layout *object =
        weavecRtTypeLayout(weavecRtTypeOfWhole(start, &size));
    if (object != NULL && object->identity == node->identity)
      return;
  }
  elementSlow(start, (uintptr_t)value, node, elsewhere, site);
}

/*===-- Found bounds (RFC 0056 section 3)
 * ----------------------------------===*/

static int plainScalar(const struct __weavec_rt_layout *layout) {
  return (layout->flags & WeavecRtLayoutScalar) != 0 &&
         (layout->flags & WeavecRtLayoutPlain) != 0;
}

/* The whole elements of `size` bytes in [from, to), on the alignment of
 * the one at `offset`. */
static struct Run wholeElements(uint64_t from, uint64_t to, uint64_t offset,
                                uint64_t size) {
  struct Run run;
  run.low = from + (offset - from) % size;
  run.high = run.low + (to - run.low) / size * size;
  run.whole = 0;
  return run;
}

/* Whether `part` holds elements of `element`'s type. */
static int partOf(const struct __weavec_rt_part *part,
                  const struct __weavec_rt_layout *element) {
  if ((part->flags & WeavecRtPartUnion) != 0)
    return 0;
  if ((part->flags & WeavecRtPartPointer) != 0)
    return pointerLike(element) &&
           (part->stride == 0 || part->stride == element->size ||
            partWidth(part) == element->size);
  return part->identity != 0 && part->identity == element->identity;
}

/* RFC 0056 amendment 46: the bytes around `offset` a library call may read
 * through a `void *`: the object's; or write: those of them that are of no
 * pointer (or `bool`), which bytes would forge. What a flexible array member
 * of records holds is not described. */
static struct Run bytesIn(const struct __weavec_rt_layout *object,
                          uint64_t extent, uint64_t offset, int written) {
  struct Run run = {0, extent, 1};
  uint64_t start = 0;
  uint64_t within = offset;
  uint32_t i;
  if (!written || object == NULL || object->size == 0 ||
      extent < object->size || (object->flags & WeavecRtLayoutPlain) != 0)
    return run;
  run.whole = 0;
  {
    const struct __weavec_rt_part *trailing = trailingOf(object);
    if (trailing != NULL && trailing->elements <= 1 && extent > object->size &&
        offset >= trailing->offset) {
      run.low = trailing->offset;
      if ((trailing->flags & WeavecRtPartPointer) != 0)
        run.low = run.high = offset;
      return run;
    }
  }
  if (extent % object->size == 0) {
    within = offset % object->size;
    /* (One past the last: the run that ends there.) */
    if (offset == extent && within == 0)
      within = object->size;
    start = offset - within;
  } else if (offset >= object->size) {
    run.low = object->size;
    return run;
  }
  run.low = start;
  run.high = start + object->size;
  for (i = 0; i < object->count; ++i) {
    const struct __weavec_rt_part *part = &object->parts[i];
    uint32_t e;
    if ((part->flags & WeavecRtPartPointer) == 0)
      continue;
    for (e = 0; e < (part->stride == 0 ? 1 : part->elements); ++e) {
      const uint64_t at = start + part->offset + (uint64_t)e * part->stride;
      const uint64_t past = at + partWidth(part) * weavecRtPartInner(part);
      if (past <= offset && past > run.low)
        run.low = past;
      else if (past > offset && at < run.high)
        run.high = at > offset ? at : offset;
    }
  }
  return run;
}

/* RFC 0056 amendment 58: the run of the array of `element`s in a union that
 * holds `within`: a `std::string`'s own characters, a tagged union's text.
 * Members of several types lie there: the longest array that no pointer lies
 * in or, where each has one, the shortest. An empty run when there is none. */
static struct Run unionIn(const struct __weavec_rt_layout *object,
                          uint64_t within,
                          const struct __weavec_rt_layout *element) {
  struct Run found = {within, within, 0};
  int covers = 0;
  uint32_t i;
  if (!plainScalar(element))
    return found;
  for (i = 0; i < object->count; ++i) {
    const struct __weavec_rt_part *part = &object->parts[i];
    struct Run run;
    uint64_t at;
    int over;
    if ((part->flags & WeavecRtPartUnion) == 0 ||
        (part->flags & WeavecRtPartPointer) != 0 ||
        part->identity != element->identity || part->stride == 0 ||
        within < part->offset)
      continue;
    at = within - part->offset;
    if (at / part->stride >= part->elements)
      continue;
    if (part->stride == element->size) {
      run.low = part->offset;
      run.high = run.low + (uint64_t)part->elements * part->stride;
    } else {
      run.low = within - at % part->stride;
      run.high = run.low + weavecRtPartInner(part) * element->size;
    }
    if (within >= run.high || (within - run.low) % element->size != 0)
      continue;
    run.whole = 0;
    over = coversPointer(object, run.low, run.high);
    if (found.low == found.high || (covers && !over) ||
        (covers == over &&
         (over ? run.high < found.high : run.high > found.high))) {
      found = run;
      covers = over;
    }
  }
  return found;
}

/* The array of `element`s in `object`, or in an element of one of its arrays,
 * that `within` is one past the last of; an empty run if there is none. */
static struct Run endingAt(const struct __weavec_rt_layout *object,
                           uint64_t within,
                           const struct __weavec_rt_layout *element) {
  struct Run run = {within, within, 0};
  uint32_t i;
  for (i = 0; i < object->count; ++i) {
    const struct __weavec_rt_part *part = &object->parts[i];
    if (!partOf(part, element))
      continue;
    if (weavecRtPartInner(part) > 1) {
      const uint64_t bytes = weavecRtPartInner(part) * element->size;
      if (within < part->offset + bytes ||
          (within - part->offset - bytes) % part->stride != 0 ||
          (within - part->offset - bytes) / part->stride >= part->elements)
        continue;
      run.low = within - bytes;
      return run;
    }
    if (part->stride != element->size || part->elements == 0 ||
        within != part->offset + (uint64_t)part->elements * part->stride)
      continue;
    run.low = part->offset;
    return run;
  }
  return run;
}

/* The run around `offset` in an object of `extent` bytes whose record is
 * `object` (null: no type), for elements of `element`: section 3's table.
 * An empty run at `offset` when no object of the type can be there. */
static struct Run runIn(const struct __weavec_rt_layout *object,
                        uint64_t extent, uint64_t offset,
                        const struct __weavec_rt_layout *element) {
  const uint64_t size = element->size;
  struct Run run = {offset, offset, 0};
  struct Run one = {offset, offset + size, 0};
  uint64_t start = 0;
  uint64_t within = offset;
  uint64_t limit = extent;
  int array = 0;
  /* In an array of the type: past its first element. */
  int later = 0;
  /* One object, with bytes after it. */
  int header = 0;
  uint32_t i;
  if (size == 0 || offset > extent)
    return run;
  if ((element->flags &
       (WeavecRtLayoutBytesRead | WeavecRtLayoutBytesWritten)) != 0)
    return bytesIn(object, extent, offset,
                   (element->flags & WeavecRtLayoutBytesWritten) != 0);
  /* A block with no type: whole elements, on the pointer's alignment. */
  if (object == NULL || object->size == 0 || extent < object->size) {
    run = wholeElements(0, extent, offset, size);
    run.whole = run.low == 0 && run.high == extent;
    return run;
  }
  {
    const struct __weavec_rt_part *trailing = trailingOf(object);
    /* A flexible array member, and a last member of one element, the form
     * older code gives one (`T data[1]`): a block larger than its type is
     * one object and its trailing elements, not an array of the type. */
    const int flexible =
        trailing != NULL && trailing->elements <= 1 && extent > object->size &&
        /* (B-A2, amendment 30: a block of whole objects whose last member
         * is one element and whose header holds a pointer is an array of
         * them, so that the elements' pointers stay out of the run.) */
        !(trailing->elements == 1 && extent % object->size == 0 &&
          !plainHeader(object, trailing->offset));
    if (!flexible && extent % object->size == 0) {
      /* An array of the type. */
      array = 1;
      within = offset % object->size;
      start = offset - within;
      /* (One past the last: the run that ends there.) */
      if (offset == extent && within == 0) {
        start = extent - object->size;
        within = object->size;
      }
      limit = start + object->size;
      later = start != 0;
    } else if (trailing != NULL && offset >= trailing->offset &&
               partOf(trailing, element) && trailing->stride == size &&
               (offset - trailing->offset) % size == 0) {
      /* From a trailing array's first element to the block's end; from
       * the block's start when what comes before the array holds no
       * pointer (amendment: the data reads its header back). */
      if (plainHeader(object, trailing->offset))
        return wholeElements(0, extent, offset, size);
      run.low = trailing->offset;
      run.high = run.low + (extent - run.low) / size * size;
      return run;
    } else if (offset >= (flexible ? trailing->offset : object->size)) {
      /* The data after a header (or a trailing member's bytes, viewed as
       * another type): into the header only when it holds no pointer. */
      const uint64_t data = flexible ? trailing->offset : object->size;
      return wholeElements(plainHeader(object, data) ? 0 : data, extent, offset,
                           size);
    } else {
      limit = object->size;
      header = !flexible && trailing == NULL && plain(object);
    }
  }
  if (within == 0 && (object->identity == element->identity ||
                      (pointerLike(object) && pointerLike(element) &&
                       object->size == element->size))) {
    run.low = array ? 0 : start;
    /* (Amendment 61: a plain header, and the data that `(char *)(h + 1)`
     * reaches, whose length need be no multiple of the header's.) */
    run.high = array || header ? extent : limit;
    run.whole = array;
    return run;
  }
  if (within == object->size && array &&
      (object->identity == element->identity ||
       (pointerLike(object) && pointerLike(element) &&
        object->size == element->size))) {
    run.low = 0;
    run.high = extent;
    run.whole = 1;
    return run;
  }
  /* B2: an array member's elements, or one member; first where the
   * pointer is at an element, then where it is one past the last. */
  for (i = 0; i < object->count; ++i) {
    const struct __weavec_rt_part *part = &object->parts[i];
    uint64_t at;
    if (!partOf(part, element) || within < part->offset)
      continue;
    at = within - part->offset;
    /* Amendment 70: a number that stands right after an array of its type:
     * `&a->step` is that array's end, too, and nothing says which was meant. */
    if ((part->flags & WeavecRtPartPointer) == 0 && plainScalar(element) &&
        weavecRtPartInner(part) <= 1 &&
        (part->stride == 0 ? at == 0
                           : part->stride != size && at % part->stride == 0 &&
                                 at / part->stride < part->elements)) {
      const struct Run ending = endingAt(object, within, element);
      if (ending.low != ending.high) {
        run.low = start + ending.low;
        run.high = start + within + size;
        return run;
      }
    }
    if (part->stride == 0) {
      /* (Past the first object a lone scalar or pointer member is as
       * likely the data after a header: see below. A member that is a
       * record is one of the type's.) */
      if (at != 0 || (later && (plainScalar(element) || pointerLike(element))))
        continue;
      one.low = start + within;
      one.high = one.low + size;
      return one;
    }
    if (at / part->stride >= part->elements)
      continue;
    if (weavecRtPartInner(part) > 1) {
      /* Amendment 58: an array in each element of an array member. */
      const uint64_t in = at % part->stride;
      if (in % size != 0 || in / size >= weavecRtPartInner(part))
        continue;
      run.low = start + within - in;
      run.high = run.low + weavecRtPartInner(part) * size;
      return run;
    }
    if (at % part->stride != 0)
      continue;
    /* (A record nested in each element of an array member has the
     * element's stride, with the element's other members between.) */
    if (part->stride != size) {
      one.low = start + within;
      one.high = one.low + size;
      return one;
    }
    run.low = start + part->offset;
    run.high = run.low + (uint64_t)part->elements * part->stride;
    return run;
  }
  if ((object->flags & WeavecRtLayoutPlain) == 0) {
    const struct Run member = unionIn(object, within, element);
    if (member.low != member.high) {
      run.low = start + member.low;
      run.high = start + member.high;
      return run;
    }
  }
  {
    const struct Run ending = endingAt(object, within, element);
    if (ending.low != ending.high) {
      run.low = start + ending.low;
      run.high = start + within;
      return run;
    }
  }
  /* A plain scalar views the bytes of a plain object, in whole
   * elements. */
  if (plainScalar(element) && (object->flags & WeavecRtLayoutPlain) != 0) {
    run = array ? wholeElements(0, extent, offset, size)
                : wholeElements(start, limit, offset, size);
    run.whole =
        array && run.low == 0 && run.high == extent && object->size == size;
    return run;
  }
  /* A block whose size is a multiple of its type's is an array of the
   * type or one object and its data (a header of 16 bytes before a buffer
   * of 4080), and no record says which. Where the pointer is past the
   * first object and at no element of an array member and at no record
   * member of the type, it is taken as data: whole elements to the block's
   * end, never into the first object. */
  if (later && (plainScalar(element) || pointerLike(element)))
    return wholeElements(object->size, extent, offset, size);
  /* One object, where one fits that covers no pointer it is not. */
  if (within + size > object->size ||
      (plainScalar(element) && coversPointer(object, within, within + size)))
    return run;
  return one;
}

/* WEAVEC_RT_STATS=1: the questions that asked, for the sites that asked
 * most. */
static struct __weavec_rt_question *questions;
static WeavecRtLock questionLock;

struct __weavec_rt_question *weavecRtQuestions(void) {
  return __atomic_load_n(&questions, __ATOMIC_ACQUIRE);
}

static void countQuestion(struct __weavec_rt_question *question) {
  weavecRtCount(WeavecRtStatBounds);
  if (!weavecRtStatsOn || question == NULL)
    return;
  if (__atomic_fetch_add(&question->asked, 1, __ATOMIC_RELAXED) == 0) {
    weavecRtLock(&questionLock);
    if (question->next == NULL && questions != question) {
      question->next = questions;
      __atomic_store_n(&questions, question, __ATOMIC_RELEASE);
    }
    weavecRtUnlock(&questionLock);
  }
}

/* The element's index in the table of types and what the short path reads
 * of it, once for each question. */
static void resolveQuestion(struct __weavec_rt_question *question,
                            const struct __weavec_rt_layout *element) {
  uint32_t flags = WeavecRtQuestionResolved;
  if (plainScalar(element))
    flags |= WeavecRtQuestionPlain;
  if (element->size != 0 && (element->size & (element->size - 1)) == 0 &&
      element->size < ((uint64_t)1 << 28))
    flags |= (uint32_t)(__builtin_ctzll(element->size) + 1)
             << WeavecRtQuestionShift;
  __atomic_store_n(&question->flags, flags, __ATOMIC_RELAXED);
}

/* RFC 0056 amendment 46: a `void *` to memory with no record (a mapping, a
 * local of another thread's) says nothing of one object: its bytes end where
 * the shadow says that none may be accessed, as its guard would have it. The
 * search stops after 1 MiB, past which a mapping is believed. */
static uintptr_t accessibleFrom(uintptr_t address) {
  const uintptr_t first = address & ~(uintptr_t)15;
  uintptr_t granule = first;
  for (; granule - first < ((uintptr_t)1 << 20) && weavecRtShadowReady() &&
         weavecRtInWindow(granule);
       granule += 16) {
    const unsigned char shadow = *weavecRtShadowOf(granule);
    if (weavecRtShadowFull(shadow))
      continue;
    if (!weavecRtShadowPoison(shadow))
      granule += weavecRtShadowBytes(shadow);
    return granule > address ? granule : address;
  }
  return address + ((uintptr_t)1 << 46);
}

/* Where the thread keeps the answer for `address`; null when it can map
 * nothing. */
static struct GlobalAnswer *
globalAnswer(uintptr_t address, const struct __weavec_rt_layout *element) {
  const uintptr_t key = (address >> 4) ^ ((uintptr_t)element >> 5);
  struct ThreadRecords *const records = ownRecords();
  if (records == NULL)
    return NULL;
  return &records->answers[(key ^ (key >> 7)) % GlobalAnswers];
}

/* Amendment 69: whether a block of `size` bytes is one object of the type and
 * the elements of its flexible array member, from `low` to the block's end:
 * any offset among them has the same answer, in any larger block of the type. */
static int endsInRun(const struct __weavec_rt_layout *object, uint64_t size,
                     const struct __weavec_rt_layout *element, uint64_t low) {
  const struct __weavec_rt_part *trailing =
      object != NULL ? trailingOf(object) : NULL;
  return trailing != NULL && trailing->elements == 0 && size > object->size &&
         low != 0 && low == trailing->offset && low <= 0xFFFF &&
         partOf(trailing, element) && trailing->stride == element->size &&
         (element->flags &
          (WeavecRtLayoutBytesRead | WeavecRtLayoutBytesWritten)) == 0;
}

/* What section 3's table answers for `address`; `*record` says whether a
 * record held it (1), none did (0), or its block was released (2). */
static struct __weavec_rt_bounds
boundOf(uintptr_t address, const struct __weavec_rt_layout *element,
        int *record, int *whole, uint32_t *wholeType, uint64_t *part) {
  struct __weavec_rt_bounds bounds = {address, address + element->size};
  struct weavecRtHeapObject block;
  struct Run run;
  *record = 1;
  *whole = 0;
  *wholeType = 0;
  /* (The program's arguments and environment lie above the first thread's
   * frames, in its stack: they are among what is defined, below.) */
  block = weavecRtHeapObjectAt(address);
  if (block.found) {
    if (!block.live || address - block.base > block.size) {
      *record = block.live ? 1 : 2;
      bounds.high = address;
      return bounds;
    }
    run = runIn(weavecRtTypeLayout(block.type), block.size,
                address - block.base, element);
    if ((element->flags & WeavecRtLayoutBytesRead) == 0)
      usedUntil(&block, run.high);
    bounds.low = block.base + run.low;
    bounds.high = block.base + run.high;
    /* (What the short path answers: the whole of a block with no type, or
     * of one whose type the question then remembers.) */
    *whole = run.whole && !mayExtend(weavecRtTypeLayout(block.type));
    if (*whole)
      *wholeType = block.type;
    /* (The same offset of another object of the type has the same.) */
    else if (block.type - 1 < 0xFFFF && block.size <= 0xFFFF &&
             run.low < run.high && weavecRtTypeLayout(block.type) != NULL &&
             weavecRtTypeLayout(block.type)->size == block.size)
      *part = ((uint64_t)block.type << 48) | ((address - block.base) << 32) |
              (run.low << 16) | run.high;
    else if (block.type - 1 < 0xFFFF &&
             endsInRun(weavecRtTypeLayout(block.type), block.size, element,
                       run.low))
      *part = ((uint64_t)block.type << 48) | (run.low << 16);
    return bounds;
  }
  {
    /* (A live local is above the stack pointer, which most of what is not
     * on the stack is below.) */
    const uintptr_t sp = (uintptr_t)__builtin_frame_address(0);
    const struct __weavec_rt_local *holder = localAt(address, 1);
    if (holder != NULL) {
      run = runIn(holder->layout, holder->size, address - holder->address,
                  element);
      bounds.low = holder->address + run.low;
      bounds.high = holder->address + run.high;
      return bounds;
    }
    if (address >= sp && address < weavecRtStackTop()) {
      uintptr_t base = 0;
      uint64_t size = 0;
      /* A local of a guarded frame, from the frame's descriptor or its
       * redzone. */
      if (weavecRtFrameLocalAt(address, &base, &size) ||
          weavecRtDynamicLocalAt(address, &base, &size)) {
        run = runIn(NULL, size, address - base, element);
        bounds.low = base + run.low;
        bounds.high = base + run.high;
        return bounds;
      }
    }
  }
  {
    uintptr_t base = 0;
    uint64_t size = 0;
    const struct __weavec_rt_global *global = NULL;
    struct GlobalAnswer *kept = globalAnswer(address, element);
    const uint64_t generation = weavecRtDefinedGeneration();
    if (kept != NULL && kept->element == element &&
        kept->generation == generation &&
        address - kept->bounds.low < kept->bounds.high - kept->bounds.low &&
        (address - kept->bounds.low) % element->size == 0)
      return kept->bounds;
    if (weavecRtDefinedAt(address, &base, &size, &global)) {
      const struct __weavec_rt_layout *object =
          global != NULL ? layoutOfGlobal(global) : NULL;
      run = runIn(object, size, address - base, element);
      bounds.low = base + run.low;
      bounds.high = base + run.high;
      if (kept != NULL && element->size != 0) {
        kept->element = element;
        kept->generation = generation;
        kept->bounds = bounds;
      }
      return bounds;
    }
    /* A mapping has no type: whole elements on the pointer's alignment. */
    if (weavecRtMappingAt(address, &base, &size)) {
      run = runIn(NULL, size, address - base, element);
      bounds.low = base + run.low;
      bounds.high = base + run.high;
      return bounds;
    }
  }
  /* D3: no record is one object. */
  *record = 0;
  if ((element->flags &
       (WeavecRtLayoutBytesRead | WeavecRtLayoutBytesWritten)) != 0)
    bounds.high = accessibleFrom(address);
  return bounds;
}

/* Amendment 41: one past the zero byte that ends the string at `address`, in
 * memory with no record (`strerror`, `setlocale`: the C library's own data),
 * or one past its first byte when what is there does not end in one before
 * memory that is poisoned or that cannot be read. */
static uintptr_t stringEnd(uintptr_t address) {
  const uintptr_t page = 4096;
  uintptr_t at = address;
  if (!__weavec_rt_range_ok(address, 1) || !weavecRtReadable(address))
    return address + 1;
  for (;;) {
    const size_t room = (size_t)(page - (at & (page - 1)));
    const size_t length = strnlen((const char *)at, room);
    at += length;
    if (length < room)
      return __weavec_rt_range_ok(address, at + 1 - address) ? at + 1
                                                             : address + 1;
    if (!__weavec_rt_range_ok(at, 1) || !weavecRtReadable(at))
      return address + 1;
  }
}

/* boundOf, with amendment 41: bytes with no record are one string. */
static struct __weavec_rt_bounds
findBounds(uintptr_t address, const struct __weavec_rt_layout *element,
           int *record, int *whole, uint32_t *wholeType, uint64_t *part) {
  struct __weavec_rt_bounds bounds =
      boundOf(address, element, record, whole, wholeType, part);
  /* (Bytes of no type are no string: accessibleFrom has answered.) */
  if (*record == 0 && element->size == 1 && plainScalar(element) &&
      (element->flags &
       (WeavecRtLayoutBytesRead | WeavecRtLayoutBytesWritten)) == 0)
    /* (Every global of a unit that WeaveC compiled has a record, and so has a
     * local of its safe code, one that is one `char` too (amendment 62): on
     * the stack this is a local of code that another compiler compiled.) */
    bounds.high = stringEnd(address);
  return bounds;
}

struct weavecRtPart weavecRtParts[WeavecRtPartCount];
void weavecRtForgetParts(void) {
  uint32_t i;
  for (i = 0; i < WeavecRtPartCount; ++i)
    __atomic_store_n(&weavecRtParts[i].mixed, 0, __ATOMIC_RELAXED);
}

struct __weavec_rt_bounds
weavecRtBoundSlow(uintptr_t address, const struct __weavec_rt_layout *element,
                  struct __weavec_rt_question *question) {
  struct __weavec_rt_bounds bounds = {0, 0};
  int record = 1;
  int whole = 0;
  uint32_t wholeType = 0;
  uint64_t part = 0;
  if (address == 0 || element == NULL)
    return bounds;
  countQuestion(question);
  if (question != NULL && (question->flags & WeavecRtQuestionResolved) == 0)
    resolveQuestion(question, element);
  bounds = findBounds(address, element, &record, &whole, &wholeType, &part);
  if (record == 0)
    weavecRtCount(WeavecRtStatBoundsNone);
  /* (Under a limit on the address space the blocks are the C library's, and
   * nothing says where one ends: RFC 0038 amendment 32.) */
  if (record == 0 && element->size != 0 &&
      __atomic_load_n(&weavecRtUnrecorded, __ATOMIC_RELAXED)) {
    bounds.low = address % element->size;
    bounds.high = (uintptr_t)1 << 62;
    return bounds;
  }
  /* Section 7: the block's type, for the short path's next answer. */
  if (wholeType != 0 && question != NULL)
    __atomic_store_n(&question->type, wholeType, __ATOMIC_RELAXED);
  if (part != 0 && question != NULL) {
    __atomic_store_n(&question->part, part, __ATOMIC_RELAXED);
    if ((part & 0xFFFF) != 0) {
      struct weavecRtPart *kept =
          weavecRtPartFor(element, (uint32_t)(part >> 32));
      __atomic_store_n(&kept->mixed, part ^ (uint64_t)(uintptr_t)element,
                       __ATOMIC_RELAXED);
      __atomic_store_n(&kept->part, part, __ATOMIC_RELAXED);
    }
  }
  /* (With the statistics on every question comes here; these are the ones
   * the short path answers without them.) */
  if (whole)
    weavecRtCount(WeavecRtStatBoundsShort);
  return bounds;
}

/* Which of section 3's rows holds `address`, for a report: 1 a record, 0
 * none, 2 a released block. */
int weavecRtBoundRecord(uintptr_t address) {
  struct weavecRtHeapObject block = weavecRtHeapObjectAt(address);
  uintptr_t base = 0;
  uint64_t size = 0;
  const struct __weavec_rt_global *global = NULL;
  uintptr_t low = 0;
  uintptr_t high = 0;
  if (block.found)
    return block.live ? 1 : 2;
  if (weavecRtDefinedAt(address, &base, &size, &global) ||
      weavecRtMappingAt(address, &base, &size))
    return 1;
  if (recordAt(address) != NULL)
    return 1;
  weavecRtOwnStack(&low, &high);
  if (address >= low && address < high) {
    if (weavecRtFrameLocalAt(address, &base, &size) ||
        weavecRtDynamicLocalAt(address, &base, &size))
      return 1;
  }
  return 0;
}

/*===-- Links assigned over (RFC 0043 amendments 49 and 70) ---------------===*/

static __attribute__((noinline)) void
linkFail(const void *block, const char *place, const char *node,
         const struct __weavec_rt_site *site, uint32_t released) {
  char message[320];
  if (released == 2) {
    (void)snprintf(message, sizeof message,
                   "'%s' is released while '%s->%s' counts %llu owners", node,
                   node, place, (unsigned long long)(uintptr_t)block);
    weavecRtFailTyped("owner-count", message, 0, site);
    return;
  }
  if (released == 3)
    (void)snprintf(message, sizeof message,
                   "the loop has ended and '%s' still owns a block", place);
  else if (node == NULL)
    (void)snprintf(message, sizeof message,
                   "'%s' is assigned over while it owns a block", place);
  else if (released != 0)
    (void)snprintf(message, sizeof message,
                   "'%s' is released while '%s->%s' owns a block", node, node,
                   place);
  else
    (void)snprintf(message, sizeof message,
                   "'%s' is taken out of '%s', which owns %s block", node,
                   place, block == NULL ? "no" : "another");
  weavecRtFailTyped("owner-leak", message, (uintptr_t)block, site);
}

void __weavec_rt_link_fail(const void *block, const char *place,
                           const char *node,
                           const struct __weavec_rt_site *site,
                           uint32_t released) {
  linkFail(block, place, node, site, released);
}

/*===-- Tagged unions (RFC 0054 section 3) --------------------------------===*/

static __attribute__((noinline)) void
badMember(uint64_t tag, const struct __weavec_rt_member *member,
          const struct __weavec_rt_site *site) {
  char message[320];
  const char *name = member->member != 0
                         ? (const char *)&member->member + member->member
                         : "?";
  const char *field =
      member->tag != 0 ? (const char *)&member->tag + member->tag : "?";
  (void)snprintf(message, sizeof message, "'%s' %s while '%s' is %llu", name,
                 member->write != 0 ? "written" : "read", field,
                 (unsigned long long)tag);
  weavecRtFailTyped("union-member", message, 0, site);
}

void __weavec_rt_union_fail(uint64_t tag,
                            const struct __weavec_rt_member *member,
                            const struct __weavec_rt_site *site) {
  badMember(tag, member, site);
}

/* Counts the unions of `lent` up to `count`, and no others. */
static uint32_t *lentSet(const struct LentUnions *lent, uintptr_t address) {
  const uintptr_t granule = address >> 4;
  return &lent->sets[(granule ^ (granule >> 12)) & (lent->capacity * 4 - 1)];
}
static void countLent(struct LentUnions *lent, uint64_t count) {
  while (lent->counted > count)
    --*lentSet(lent, lent->list[--lent->counted].member);
  while (lent->counted < count)
    ++*lentSet(lent, lent->list[lent->counted++].member);
}

uint64_t __weavec_rt_lend_union(const void *member,
                                const struct __weavec_rt_site *site) {
  const uint64_t count = __weavec_rt_held.lent;
  struct ThreadRecords *const records = ownRecords();
  struct LentUnions *const lent = records == NULL ? NULL : &records->lent;
  struct LentUnion *next;
  if (lent == NULL)
    weavecRtDie("a lent union: out of memory");
  /* (Those that were counted and given back go before others take their
   * place.) */
  if (lent->counted > count)
    countLent(lent, count);
  if (count == lent->capacity) {
    const uint64_t capacity = count == 0 ? 128 : count * 2;
    void *map = mmap(NULL, lentBytes(capacity), PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANON, -1, 0);
    if (map == MAP_FAILED)
      weavecRtDie("a lent union: out of memory");
    if (count != 0) {
      memcpy(map, lent->list, count * sizeof(struct LentUnion));
      (void)munmap(lent->list, lentBytes(count));
    }
    lent->list = (struct LentUnion *)map;
    lent->sets = (uint32_t *)(lent->list + capacity);
    lent->capacity = capacity;
    lent->counted = 0;
  }
  next = &lent->list[count];
  next->member = (uintptr_t)member;
  next->frame = (uintptr_t)__builtin_frame_address(0);
  next->site = site;
  __weavec_rt_held.lent = count + 1;
  return count;
}

/* Whether no lent union can be in `size` bytes at `address`. */
static int noneLent(struct LentUnions *lent, uint64_t count, uintptr_t address,
                    uint64_t size) {
  uintptr_t at;
  if (count <= LentFew || size > LentFew * 16)
    return 0;
  countLent(lent, count);
  for (at = address & ~(uintptr_t)15; at < address + size; at += 16)
    if (*lentSet(lent, at) != 0)
      return 0;
  return 1;
}

void __weavec_rt_lent_check(const void *address, uint64_t size,
                            const struct __weavec_rt_site *site) {
  const uintptr_t start = (uintptr_t)address;
  const uint64_t count = __weavec_rt_held.lent;
  uint64_t i;
  if (count == 0 || threadRecords == NULL)
    return;
  if (size == UINT64_MAX) {
    const struct weavecRtHeapObject block = weavecRtHeapObjectAt(start);
    const uintptr_t top = weavecRtStackTop();
    size = block.found ? block.base + block.size - start
           : start >= (uintptr_t)__builtin_frame_address(0) && start < top
               ? top - start
               : UINTPTR_MAX - start;
  }
  if (noneLent(&threadRecords->lent, count, start, size))
    return;
  for (i = count; i-- != 0;) {
    const struct LentUnion *each = &threadRecords->lent.list[i];
    if (each->member - start < size) {
      const char *file = weavecRtSiteFile(each->site);
      char message[320];
      (void)snprintf(message, sizeof message,
                     "a union changes while the call at %s:%u uses a member of "
                     "it",
                     file != NULL ? file : "?",
                     each->site != NULL ? each->site->line : 0);
      weavecRtFailTyped("union-member", message, each->member, site);
      return;
    }
  }
}
