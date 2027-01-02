/*===- weavec_host.c - Libraries in programs of other compilers ---*- C -*-===*\
|*
|* Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
|* See LICENSE for license information.
|* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
|*
|*===----------------------------------------------------------------------===*|
|*
|* RFC 0038, amendment 31: on Linux, the C library's allocator serves a program
|* that weavec-cc did not link and that uses a library it did. The library's
|* typed blocks come from the arena all the same, and the program may release
|* one (`char *text = render(doc); ...; free(text);`), as it always could.
|*
|* So the runtime takes the calls that the process's images make to `free`,
|* `realloc`, `reallocarray` and `malloc_usable_size`: it changes their slots
|* in each image's table of addresses, as the loader would have filled them had
|* the runtime come first. A block of the arena goes back to the arena, and any
|* other is the C library's, as it was. `malloc` stays the C library's: what
|* the program allocates is its own. `dlsym` is one of them too, for the names
|* above, and because an image that was loaded since is looked at then.
|*
|* The images that weavec-cc made are given the arena for their untyped blocks
|* too (amendment 33): one of the C library's has no record, by which safe code
|* finds the bounds and the type of a pointer that says none.
|*
\*===----------------------------------------------------------------------===*/

#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1 /* RTLD_DEFAULT, dl_iterate_phdr */
#endif

#include "weavec_rt.h"

#include <stdlib.h>

int weavecRtInHost;

#if defined(__APPLE__) || !defined(__LP64__)

#include <dlfcn.h>

void weavecRtScanHost(void) {}
int weavecRtHostIsGuarded(void) { return 1; }
void *weavecRtProcessSymbol(const char *name) {
  return dlsym(RTLD_DEFAULT, name);
}

#else

#include <dlfcn.h>
#include <elf.h>
#include <errno.h>
#include <link.h>
#include <pthread.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#if defined(__x86_64__)
enum { SlotData = R_X86_64_GLOB_DAT, SlotCall = R_X86_64_JUMP_SLOT,
       SlotWord = R_X86_64_64 };
#elif defined(__aarch64__)
enum { SlotData = R_AARCH64_GLOB_DAT, SlotCall = R_AARCH64_JUMP_SLOT,
       SlotWord = R_AARCH64_ABS64 };
#else
enum { SlotData = -1, SlotCall = -1, SlotWord = -1 };
#endif

/*===-- The process's own functions ----------------------------------------===*/

/* An executable that takes the address of `free` and is loaded where it was
 * linked has a stub of its own at the address that every image then finds: a
 * jump through its table, and no function. What that reaches is the first
 * definition in the images after it. */
void *weavecRtProcessSymbol(const char *name) {
  void *found = dlsym(RTLD_DEFAULT, name);
#if defined(__GLIBC__)
  const ElfW(Sym) *symbol = NULL;
  Dl_info where;
  void *program;
  struct link_map *image = NULL;
  if (found == NULL ||
      dladdr1(found, &where, (void **)&symbol, RTLD_DL_SYMENT) == 0 ||
      symbol == NULL || symbol->st_shndx != SHN_UNDEF)
    return found;
  program = dlopen(NULL, RTLD_LAZY);
  if (program == NULL || dlinfo(program, RTLD_DI_LINKMAP, &image) != 0)
    image = NULL;
  for (image = image != NULL ? image->l_next : NULL; image != NULL;
       image = image->l_next) {
    Dl_info in;
    void *next;
    void *library = image->l_name[0] != '\0'
                        ? dlopen(image->l_name, RTLD_LAZY | RTLD_NOLOAD)
                        : NULL;
    if (library == NULL)
      continue;
    next = dlsym(library, name);
    (void)dlclose(library);
    if (next != NULL && next != found && dladdr(next, &in) != 0 &&
        (uintptr_t)in.dli_fbase == (uintptr_t)image->l_addr) {
      found = next;
      break;
    }
  }
  if (program != NULL)
    (void)dlclose(program);
#endif
  return found;
}

/*===-- What the images call instead ---------------------------------------===*/

typedef void (*Release)(void *);
typedef void *(*Resize)(void *, size_t);
typedef void *(*ResizeArray)(void *, size_t, size_t);
typedef size_t (*Usable)(void *);
typedef void *(*Find)(void *, const char *);

static int inArena(const void *p) {
  return (uintptr_t)p - __weavec_rt_heap.base < __weavec_rt_heap.bytes;
}

static void hostFree(void *p);
static void *hostRealloc(void *p, size_t size);
static void *hostReallocArray(void *p, size_t count, size_t size);
static size_t hostUsable(void *p);
static void *hostFind(void *library, const char *name);

static void *ownMalloc(size_t size);
static void *ownCalloc(size_t count, size_t size);
static void *ownRealloc(void *p, size_t size);
static void *ownReallocArray(void *p, size_t count, size_t size);
static void *ownAligned(size_t alignment, size_t size);
static int ownPosixAligned(void **slot, size_t alignment, size_t size);
static char *ownDuplicate(const char *s);
static char *ownDuplicateSome(const char *s, size_t count);

enum { TakenFree, TakenRealloc, TakenReallocArray, TakenUsable, TakenFind,
       TakenMalloc, TakenCalloc, TakenAligned, TakenPosixAligned,
       TakenDuplicate, TakenDuplicateSome, TakenCount };

/* The names, the runtime's functions for them in each image (none: it keeps the
 * C library's) and in one that weavec-cc made, and the C library's. */
static struct Taken {
  const char *name;
  void *ours;
  void *made;
  void *theirs;
} taken[TakenCount] = {
    [TakenFree] = {"free", (void *)hostFree, (void *)hostFree, NULL},
    [TakenRealloc] = {"realloc", (void *)hostRealloc, (void *)ownRealloc, NULL},
    [TakenReallocArray] = {"reallocarray", (void *)hostReallocArray,
                           (void *)ownReallocArray, NULL},
    [TakenUsable] = {"malloc_usable_size", (void *)hostUsable,
                     (void *)hostUsable, NULL},
    [TakenFind] = {"dlsym", (void *)hostFind, (void *)hostFind, NULL},
    [TakenMalloc] = {"malloc", NULL, (void *)ownMalloc, NULL},
    [TakenCalloc] = {"calloc", NULL, (void *)ownCalloc, NULL},
    [TakenAligned] = {"aligned_alloc", NULL, (void *)ownAligned, NULL},
    [TakenPosixAligned] = {"posix_memalign", NULL, (void *)ownPosixAligned,
                           NULL},
    [TakenDuplicate] = {"strdup", NULL, (void *)ownDuplicate, NULL},
    [TakenDuplicateSome] = {"strndup", NULL, (void *)ownDuplicateSome, NULL},
};

/* (Its form is not compared: C++'s `operator delete` of the program's library
 * comes here too.) */
static void hostFree(void *p) {
  if (inArena(p)) {
    const int kept = errno;
    weavecRtReleaseForm(p, WeavecRtFormAny, SIZE_MAX,
                        __builtin_return_address(0), NULL);
    errno = kept;
    return;
  }
  ((Release)taken[TakenFree].theirs)(p);
}

static void *hostRealloc(void *p, size_t size) {
  return inArena(p) ? weavecRtReallocAt(p, size, NULL)
                    : ((Resize)taken[TakenRealloc].theirs)(p, size);
}

static void *hostReallocArray(void *p, size_t count, size_t size) {
  size_t bytes;
  if (!inArena(p))
    return ((ResizeArray)taken[TakenReallocArray].theirs)(p, count, size);
  if (__builtin_mul_overflow(count, size, &bytes)) {
    errno = ENOMEM;
    return NULL;
  }
  return weavecRtReallocAt(p, bytes, NULL);
}

static size_t hostUsable(void *p) {
  return inArena(p) ? __weavec_rt_size(p)
                    : ((Usable)taken[TakenUsable].theirs)(p);
}

static void *ownMalloc(size_t size) { return __weavec_rt_alloc(size, 0); }

static void *ownCalloc(size_t count, size_t size) {
  size_t bytes;
  if (__builtin_mul_overflow(count, size, &bytes)) {
    errno = ENOMEM;
    return NULL;
  }
  /* Every block is zero-filled. */
  return __weavec_rt_alloc(bytes, 0);
}

static void *ownRealloc(void *p, size_t size) {
  return p == NULL ? __weavec_rt_alloc(size, 0) : hostRealloc(p, size);
}

static void *ownReallocArray(void *p, size_t count, size_t size) {
  return p == NULL ? ownCalloc(count, size) : hostReallocArray(p, count, size);
}

static int alignsTo(size_t alignment) {
  return alignment != 0 && (alignment & (alignment - 1)) == 0;
}

static void *ownAligned(size_t alignment, size_t size) {
  if (!alignsTo(alignment)) {
    errno = EINVAL;
    return NULL;
  }
  return __weavec_rt_alloc(size, alignment);
}

static int ownPosixAligned(void **slot, size_t alignment, size_t size) {
  const int saved = errno;
  void *block;
  if (!alignsTo(alignment) || alignment % sizeof(void *) != 0)
    return EINVAL;
  block = __weavec_rt_alloc(size, alignment);
  errno = saved;
  if (block == NULL)
    return ENOMEM;
  *slot = block;
  return 0;
}

static char *copied(const char *s, size_t length) {
  char *copy = length == SIZE_MAX ? NULL : __weavec_rt_alloc(length + 1, 0);
  if (copy == NULL)
    return NULL;
  memcpy(copy, s, length);
  copy[length] = '\0';
  return copy;
}

static char *ownDuplicate(const char *s) { return copied(s, strlen(s)); }

static char *ownDuplicateSome(const char *s, size_t count) {
  return copied(s, strnlen(s, count));
}

/* (The C library finds out who asks by where the call returns to, for
 * RTLD_NEXT above all: it is called in the place of this one.) */
static void *hostFind(void *library, const char *name) {
  weavecRtScanHost();
  for (unsigned i = 0;
       name != NULL && library != RTLD_NEXT && i < TakenFind; ++i)
    if (taken[i].theirs != NULL && strcmp(name, taken[i].name) == 0) {
      void *found = ((Find)taken[TakenFind].theirs)(library, name);
      return found == taken[i].theirs ? taken[i].ours : found;
    }
  __attribute__((musttail)) return ((Find)taken[TakenFind].theirs)(library,
                                                                   name);
}

/*===-- The images' tables -------------------------------------------------===*/

/* The images that were looked at are those the loader had counted by then. */
static unsigned long long scanned;
static int guardedImage;
static uintptr_t ownBase;
static uintptr_t libraryBase;

/* Writes `value` to `slot`, which may be in a page that the loader made
 * read-only (and which is so again afterwards, if `sealed`). */
static void set(uintptr_t *slot, uintptr_t value, int sealed) {
  const uintptr_t page = (uintptr_t)sysconf(_SC_PAGESIZE);
  void *at = (void *)((uintptr_t)slot & ~(page - 1));
  if (sealed && mprotect(at, page, PROT_READ | PROT_WRITE) != 0)
    return;
  __atomic_store_n(slot, value, __ATOMIC_RELEASE);
  if (sealed)
    (void)mprotect(at, page, PROT_READ);
}

struct Image {
  uintptr_t base;
  uintptr_t start;
  uintptr_t end;
  /* What the loader made read-only after it filled it. */
  uintptr_t sealed;
  uintptr_t sealedEnd;
  const ElfW(Sym) *symbols;
  const char *names;
  /* It calls the runtime, and a fast unit of it does. */
  int uses;
  int fast;
};

/* Whether the image calls the runtime, and whether a fast unit of it does. */
static void readUses(struct Image *image, const ElfW(Rela) *each,
                     size_t bytes) {
  for (size_t n = bytes / sizeof *each; n != 0; --n, ++each) {
    const char *name =
        image->names + image->symbols[ELF64_R_SYM(each->r_info)].st_name;
    if (strncmp(name, "__weavec_rt_", 12) != 0)
      continue;
    image->uses = 1;
    image->fast = image->fast || strcmp(name, "__weavec_rt_fast_program") == 0;
  }
}

static void readSlots(const struct Image *image, const ElfW(Rela) *each,
                      size_t bytes) {
  for (size_t n = bytes / sizeof *each; n != 0; --n, ++each) {
    const int type = (int)ELF64_R_TYPE(each->r_info);
    const ElfW(Sym) *symbol = image->symbols + ELF64_R_SYM(each->r_info);
    const char *name = image->names + symbol->st_name;
    uintptr_t *slot = (uintptr_t *)(image->base + each->r_offset);
    if ((type != SlotData && type != SlotCall && type != SlotWord) ||
        ELF64_R_SYM(each->r_info) == 0 ||
        /* (That of a call says where its code is, if anything.) */
        (type != SlotCall && each->r_addend != 0))
      continue;
    for (unsigned i = 0; i < TakenCount; ++i) {
      void *const ours = image->uses ? taken[i].made : taken[i].ours;
      uintptr_t held;
      if (taken[i].theirs == NULL || ours == NULL ||
          strcmp(name, taken[i].name) != 0)
        continue;
      /* (A call that was not made yet has an address in its own image, whose
       * code asks the loader. Another allocator's stays.) */
      held = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
      if (held == (uintptr_t)taken[i].theirs ||
          (type == SlotCall && held >= image->start && held < image->end &&
           (symbol->st_shndx == SHN_UNDEF || image->base == libraryBase)))
        set(slot, (uintptr_t)ours,
            (uintptr_t)slot >= image->sealed &&
                (uintptr_t)slot < image->sealedEnd);
      break;
    }
  }
}

static int readImage(struct dl_phdr_info *info, size_t size, void *unused) {
  const ElfW(Dyn) *dynamic = NULL;
  const ElfW(Rela) *calls = NULL;
  const ElfW(Rela) *others = NULL;
  size_t callBytes = 0;
  size_t otherBytes = 0;
  struct Image image = {.base = info->dlpi_addr, .start = UINTPTR_MAX};
  const uintptr_t page = (uintptr_t)sysconf(_SC_PAGESIZE);
  (void)size;
  (void)unused;
  for (unsigned i = 0; i < info->dlpi_phnum; ++i) {
    const ElfW(Phdr) *part = &info->dlpi_phdr[i];
    const uintptr_t at = image.base + part->p_vaddr;
    if (part->p_type == PT_DYNAMIC) {
      dynamic = (const ElfW(Dyn) *)at;
    } else if (part->p_type == PT_GNU_RELRO) {
      image.sealed = at & ~(page - 1);
      image.sealedEnd = (at + part->p_memsz) & ~(page - 1);
    } else if (part->p_type == PT_LOAD) {
      image.start = at < image.start ? at : image.start;
      image.end =
          at + part->p_memsz > image.end ? at + part->p_memsz : image.end;
    }
  }
  if (dynamic == NULL || image.base == ownBase)
    return 0;
  for (; dynamic->d_tag != DT_NULL; ++dynamic) {
    /* (The C library's loader has made these addresses, where the image can be
     * written; others leave the offsets.) */
    uintptr_t at = dynamic->d_un.d_ptr;
    if (at < image.start)
      at += image.base;
    switch (dynamic->d_tag) {
    case DT_SYMTAB:
      image.symbols = (const ElfW(Sym) *)at;
      break;
    case DT_STRTAB:
      image.names = (const char *)at;
      break;
    case DT_JMPREL:
      calls = (const ElfW(Rela) *)at;
      break;
    case DT_PLTRELSZ:
      callBytes = dynamic->d_un.d_val;
      break;
    case DT_RELA:
      others = (const ElfW(Rela) *)at;
      break;
    case DT_RELASZ:
      otherBytes = dynamic->d_un.d_val;
      break;
    default:
      break;
    }
  }
  if (image.symbols == NULL || image.names == NULL)
    return 0;
  if (calls != NULL)
    readUses(&image, calls, callBytes);
  if (others != NULL)
    readUses(&image, others, otherBytes);
  if (calls != NULL)
    readSlots(&image, calls, callBytes);
  if (others != NULL)
    readSlots(&image, others, otherBytes);
  if (image.uses && !image.fast)
    guardedImage = 1;
  return 0;
}

static int countImages(struct dl_phdr_info *info, size_t size, void *count) {
  if (size >= offsetof(struct dl_phdr_info, dlpi_subs))
    *(unsigned long long *)count = info->dlpi_adds;
  return 1;
}

void weavecRtScanHost(void) {
  unsigned long long count = 0;
  if (!weavecRtInHost)
    return;
  (void)dl_iterate_phdr(countImages, &count);
  /* (Two threads that both look write the same.) */
  if (count == __atomic_load_n(&scanned, __ATOMIC_ACQUIRE))
    return;
  (void)dl_iterate_phdr(readImage, NULL);
  __atomic_store_n(&scanned, count, __ATOMIC_RELEASE);
}

int weavecRtHostIsGuarded(void) { return !weavecRtInHost || guardedImage; }

/* Before the reports' constructor, which says what the host is. */
__attribute__((constructor(102))) static void findHost(void) {
  Dl_info own;
  Dl_info where;
  void *found = weavecRtProcessSymbol("free");
  if (SlotCall == -1 || found == NULL ||
      dladdr((const void *)findHost, &own) == 0 || dladdr(found, &where) == 0 ||
      where.dli_fbase == own.dli_fbase || where.dli_fname == NULL ||
      strstr(where.dli_fname, "/libc.so") == NULL ||
      weavecRtProcessSymbol("malloc") == (void *)malloc)
    return;
  ownBase = (uintptr_t)own.dli_fbase;
  libraryBase = (uintptr_t)where.dli_fbase;
  for (unsigned i = 0; i < TakenCount; ++i)
    taken[i].theirs = weavecRtProcessSymbol(taken[i].name);
  if (taken[TakenRealloc].theirs == NULL)
    return;
  weavecRtInHost = 1;
  weavecRtScanHost();
}

#endif
