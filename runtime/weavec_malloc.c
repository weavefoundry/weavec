/*===- weavec_malloc.c - The image's allocation functions ---------*- C -*-===*\
|*
|* Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
|* See LICENSE for license information.
|* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
|*
|*===----------------------------------------------------------------------===*|
|*
|* RFC 0032 section 2.5, RFC 0038 section 1: the standard allocation
|* functions over the arena, which the runtime's library exports. On ELF they
|* precede the C library's in the search order and serve every image; on
|* Darwin the images weavec-cc linked bind to them, and the rest reach the
|* arena through the malloc zone. A program's own allocator comes first.
|* Beyond the four standard functions they are weak, so that a program's
|* shim (`reallocarray`) links beside a -static program's archive.
|*
\*===----------------------------------------------------------------------===*/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1 /* RTLD_DEFAULT, dladdr */
#endif

#include "weavec_rt.h"

#include <dlfcn.h>
#include <errno.h>
#include <stdlib.h>
#include <unistd.h>

#define WEAVEC_RT_WEAK WEAVEC_RT_REPLACEABLE

/* The functions beyond the standard ones are defined only where the C
 * library exports them too: a definition the platform lacks would make a
 * configure probe find a function the reference compiler does not
 * (autoconf's link test of `reallocarray` on Darwin, whose libSystem has
 * only a variant symbol). On Darwin the C library's own versions reach the
 * arena through its malloc zone anyway. */
#if defined(__APPLE__)
#define WEAVEC_RT_REALLOCARRAY 0
#define WEAVEC_RT_FREE_SIZED 0
#elif defined(__GLIBC__)
#define WEAVEC_RT_REALLOCARRAY __GLIBC_PREREQ(2, 26)
#define WEAVEC_RT_FREE_SIZED __GLIBC_PREREQ(2, 41)
#else
#define WEAVEC_RT_REALLOCARRAY 1
#define WEAVEC_RT_FREE_SIZED 0
#endif

WEAVEC_RT_API void *malloc(size_t size);
WEAVEC_RT_API void *calloc(size_t count, size_t size);
WEAVEC_RT_API void *realloc(void *p, size_t size);
WEAVEC_RT_API void free(void *p);
#if WEAVEC_RT_REALLOCARRAY
WEAVEC_RT_WEAK void *reallocarray(void *p, size_t count, size_t size);
#endif
WEAVEC_RT_WEAK void *aligned_alloc(size_t alignment, size_t size);
WEAVEC_RT_WEAK int posix_memalign(void **slot, size_t alignment, size_t size);
WEAVEC_RT_WEAK void *valloc(size_t size);
#if WEAVEC_RT_FREE_SIZED
WEAVEC_RT_WEAK void free_sized(void *p, size_t size);
WEAVEC_RT_WEAK void free_aligned_sized(void *p, size_t alignment, size_t size);
#endif

void *malloc(size_t size) { return __weavec_rt_alloc(size, 0); }

void *calloc(size_t count, size_t size) {
  size_t bytes;
  if (__builtin_mul_overflow(count, size, &bytes)) {
    errno = ENOMEM;
    return NULL;
  }
  /* Every block is zero-filled. */
  return __weavec_rt_alloc(bytes, 0);
}

void *realloc(void *p, size_t size) { return __weavec_rt_realloc(p, size); }

#if WEAVEC_RT_REALLOCARRAY
void *reallocarray(void *p, size_t count, size_t size) {
  size_t bytes;
  if (__builtin_mul_overflow(count, size, &bytes)) {
    errno = ENOMEM;
    return NULL;
  }
  return __weavec_rt_realloc(p, bytes);
}
#endif

void free(void *p) {
  weavecRtReleaseForm(p, WeavecRtFormMalloc, SIZE_MAX,
                      __builtin_return_address(0), NULL);
}

/* RFC 0040 section 5.5: a guarded call's release, with its site. A
 * program that defines `free` and `realloc` itself (an allocator of its
 * own) gets its calls; RFC 0045 section 2: its `malloc` and `calloc` serve
 * a fast unit's typed allocations too, since code the runtime does not see
 * releases them with the program's `free`. */
static void *(*programMalloc)(size_t);
static void *(*programCalloc)(size_t, size_t);
static void (*programFree)(void *);
static void *(*programRealloc)(void *, size_t);

static void *programs(const char *name, const void *own) {
#if defined(__APPLE__)
  void *found = dlsym(RTLD_MAIN_ONLY, name);
  return found != own ? found : NULL;
#else
  Dl_info mine;
  Dl_info where;
  void *found = weavecRtProcessSymbol(name);
  if (found == NULL || found == own || dladdr(own, &mine) == 0 ||
      dladdr(found, &where) == 0 || where.dli_fbase == mine.dli_fbase ||
      (where.dli_fname != NULL && strstr(where.dli_fname, "/libc.so") != NULL))
    return NULL;
  return found;
#endif
}

__attribute__((constructor(101))) static void findProgramAllocator(void) {
  programMalloc = (void *(*)(size_t))programs("malloc", (const void *)malloc);
  programCalloc =
      (void *(*)(size_t, size_t))programs("calloc", (const void *)calloc);
  programFree = (void (*)(void *))programs("free", (const void *)free);
  programRealloc =
      (void *(*)(void *, size_t))programs("realloc", (const void *)realloc);
  /* (RFC 0055 section 7: the short paths stay off.) */
  if (programMalloc != NULL || programCalloc != NULL || programFree != NULL ||
      programRealloc != NULL)
    weavecRtForeign = 1;
}

/* An arena block (a typed allocation's, RFC 0045) is the runtime's to
 * release whatever the program's allocator. */
static int arenaBlock(const void *p) {
  return (uintptr_t)p - __weavec_rt_heap.base < __weavec_rt_heap.bytes;
}

void *__weavec_rt_alloc_typed(size_t size, unsigned form,
                              struct __weavec_rt_type *type) {
  if (form != WeavecRtFormNew && programMalloc != NULL)
    return programMalloc(size);
  return weavecRtAllocTyped(
      size, form == WeavecRtFormNew ? form : WeavecRtFormMalloc, type);
}

void *__weavec_rt_calloc_typed(size_t count, size_t size,
                               struct __weavec_rt_type *type) {
  size_t bytes;
  if (programCalloc != NULL)
    return programCalloc(count, size);
  if (__builtin_mul_overflow(count, size, &bytes)) {
    errno = ENOMEM;
    return NULL;
  }
  return weavecRtAllocTyped(bytes, WeavecRtFormMalloc, type);
}

static char *copyTyped(const char *s, size_t length,
                       struct __weavec_rt_type *type) {
  char *copy;
  if (length == SIZE_MAX) {
    errno = ENOMEM;
    return NULL;
  }
  copy = (char *)__weavec_rt_take(length + 1, type, WeavecRtFormMalloc);
  if (copy != NULL) {
    memcpy(copy, s, length);
    copy[length] = '\0';
  }
  return copy;
}

char *__weavec_rt_strdup_typed(const char *s, struct __weavec_rt_type *type) {
  return copyTyped(s, strlen(s), type);
}

char *__weavec_rt_strndup_typed(const char *s, size_t count,
                                struct __weavec_rt_type *type) {
  return copyTyped(s, strnlen(s, count), type);
}

void __weavec_rt_free_at(void *p, const struct __weavec_rt_site *site) {
  if (programFree != NULL && !arenaBlock(p))
    programFree(p);
  else
    weavecRtReleaseForm(p, WeavecRtFormMalloc, SIZE_MAX,
                        __builtin_return_address(0), site);
}

void __weavec_rt_free_sized_at(void *p, size_t size,
                               const struct __weavec_rt_site *site) {
  if (programFree != NULL && !arenaBlock(p))
    programFree(p);
  else
    weavecRtReleaseForm(p, WeavecRtFormMalloc, size,
                        __builtin_return_address(0), site);
}

void __weavec_rt_free_aligned_sized_at(void *p, size_t alignment, size_t size,
                                       const struct __weavec_rt_site *site) {
  (void)alignment;
  __weavec_rt_free_sized_at(p, size, site);
}

void *__weavec_rt_realloc_at(void *p, size_t size,
                             const struct __weavec_rt_site *site) {
  if (programRealloc != NULL && !arenaBlock(p))
    return programRealloc(p, size);
  return weavecRtReallocAt(p, size, site);
}

void *__weavec_rt_realloc_typed(void *p, size_t size,
                                struct __weavec_rt_type *type,
                                const struct __weavec_rt_site *site) {
  if (programRealloc != NULL && !arenaBlock(p))
    return programRealloc(p, size);
  return weavecRtReallocTyped(p, size, type, site);
}

void *__weavec_rt_reallocf_at(void *p, size_t size,
                              const struct __weavec_rt_site *site) {
  void *moved = __weavec_rt_realloc_at(p, size, site);
  if (moved == NULL && p != NULL && size != 0)
    __weavec_rt_free_at(p, site);
  return moved;
}

void *__weavec_rt_reallocarray_at(void *p, size_t count, size_t size,
                                  const struct __weavec_rt_site *site) {
  size_t bytes;
  if (__builtin_mul_overflow(count, size, &bytes)) {
    errno = ENOMEM;
    return NULL;
  }
  return __weavec_rt_realloc_at(p, bytes, site);
}

#if WEAVEC_RT_FREE_SIZED
void free_sized(void *p, size_t size) {
  (void)size;
  __weavec_rt_free(p);
}

void free_aligned_sized(void *p, size_t alignment, size_t size) {
  (void)alignment;
  (void)size;
  __weavec_rt_free(p);
}
#endif

static int isPowerOfTwo(size_t value) {
  return value != 0 && (value & (value - 1)) == 0;
}

void *aligned_alloc(size_t alignment, size_t size) {
  if (!isPowerOfTwo(alignment)) {
    errno = EINVAL;
    return NULL;
  }
  return __weavec_rt_alloc(size, alignment);
}

int posix_memalign(void **slot, size_t alignment, size_t size) {
  void *block;
  const int saved = errno;
  if (!isPowerOfTwo(alignment) || alignment % sizeof(void *) != 0)
    return EINVAL;
  block = __weavec_rt_alloc(size, alignment);
  if (block == NULL) {
    errno = saved;
    return ENOMEM;
  }
  *slot = block;
  return 0;
}

static size_t pageSize(void) {
  const long page = sysconf(_SC_PAGESIZE);
  return page > 0 ? (size_t)page : 4096;
}

void *valloc(size_t size) { return __weavec_rt_alloc(size, pageSize()); }

#if defined(__APPLE__)

WEAVEC_RT_WEAK size_t malloc_size(const void *p);
WEAVEC_RT_WEAK size_t malloc_good_size(size_t size);
WEAVEC_RT_WEAK void *reallocf(void *p, size_t size);

size_t malloc_size(const void *p) { return __weavec_rt_size(p); }

size_t malloc_good_size(size_t size) { return size; }

void *reallocf(void *p, size_t size) {
  void *moved = __weavec_rt_realloc(p, size);
  if (moved == NULL && p != NULL && size != 0)
    __weavec_rt_free(p);
  return moved;
}

#else

WEAVEC_RT_WEAK void *memalign(size_t alignment, size_t size);
WEAVEC_RT_WEAK void *pvalloc(size_t size);
WEAVEC_RT_WEAK size_t malloc_usable_size(void *p);

void *memalign(size_t alignment, size_t size) {
  return aligned_alloc(alignment, size);
}

void *pvalloc(size_t size) {
  const size_t page = pageSize();
  size_t bytes;
  if (__builtin_add_overflow(size, page - 1, &bytes)) {
    errno = ENOMEM;
    return NULL;
  }
  return __weavec_rt_alloc(bytes / page * page, page);
}

size_t malloc_usable_size(void *p) { return __weavec_rt_size(p); }

#endif
