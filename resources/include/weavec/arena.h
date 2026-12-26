/*===- weavec/arena.h - Objects that are released together --------*- C -*-===*\
|*
|* Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
|* See LICENSE for license information.
|* SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
|*
|*===----------------------------------------------------------------------===*|
|*
|* `struct weavec_arena`: objects, arrays and strings that live until the arena
|* is released (RFC 0066): the nodes of a syntax tree, the symbols of a unit.
|* They point to one another freely, and nothing frees one alone.
|*
|*   struct node { int op; struct node *left, *right; };
|*
|*   struct weavec_arena a = {0};
|*   struct node *n = weavec_arena_new(&a, struct node);
|*   int *counts = weavec_arena_array(&a, int, 100);
|*   char *name = weavec_arena_strdup(&a, "name");
|*   weavec_arena_free(&a);
|*
|* Everything is zero when it is made. Where there is no memory the program
|* stops, so that no result is null. A pointer into the arena ends at
|* `weavec_arena_free`: a later use does not compile where the compiler can see
|* it, and elsewhere never reads another object.
|*
|* Nothing here is trusted: it is safe C, checked with the code that includes
|* it. The objects that one `weavec_arena_new` makes are in arrays of their
type,
|* and each other array is a block of its own.
|*
|* The header is C99 and a statement expression, which Clang and GCC have, and
|* does the same with either. C++ sees only the struct: use containers there.
|*
\*===----------------------------------------------------------------------===*/

#ifndef WEAVEC_ARENA_H
#define WEAVEC_ARENA_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

/** The objects of one `weavec_arena_new`: those of the last array it made. */
struct weavec_arena_site_ {
  uintptr_t site;
  /** The index of the array in `blocks`, and of the next object in it. */
  size_t block, used, count;
};

/** An arena; `{0}` is an empty one. Its members are its functions' own. */
struct weavec_arena {
  /** Every block, in the order in which it was made. */
  void *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(room) blocks;
  size_t used, room;
  /** By a hash of the site. At least half of them are null. */
  struct weavec_arena_site_ * WEAVEC_OWNED *
      WEAVEC_OWNED WEAVEC_COUNTED_BY(sites_room) sites;
  size_t sites_used, sites_room;
  /** Where the last new object is in its array. */
  size_t at;
};

#ifndef __cplusplus

/** A new block of `count` zeroed objects of `size` bytes, which `a` owns. */
static inline void *weavec_arena_block_(struct weavec_arena *WEAVEC_PRESERVES a
                                            WEAVEC_LIFETIMEBOUND,
                                        size_t count, size_t size) {
  if (a->used == a->room) {
    const size_t room = a->room != 0 ? a->room * 2 : 16;
    void **bigger = (void **)realloc(a->blocks, room * sizeof *bigger);
    if (bigger == NULL)
      abort();
    memset(bigger + a->room, 0, (room - a->room) * sizeof *bigger);
    a->blocks = bigger;
    a->room = room;
  }
  void *block = calloc(count != 0 ? count : 1, size);
  if (block == NULL)
    abort();
  a->blocks[a->used++] = block;
  return block;
}

/** Where `site` is in the table, or the empty place where it belongs. */
static inline size_t weavec_arena_find_(
    struct weavec_arena_site_ *WEAVEC_OWNED const *WEAVEC_COUNTED_BY(room)
        sites,
    size_t room, uintptr_t site) {
  size_t i = (size_t)(site / sizeof(void *)) & (room - 1);
  while (sites[i] != NULL && sites[i]->site != site)
    i = (i + 1) & (room - 1);
  return i;
}

/** A larger table of the sites. */
static inline void weavec_arena_grow_(struct weavec_arena *WEAVEC_PRESERVES a) {
  const size_t room = a->sites_room != 0 ? a->sites_room * 2 : 16;
  struct weavec_arena_site_ **more =
      (struct weavec_arena_site_ **)calloc(room, sizeof *more);
  if (more == NULL)
    abort();
  for (size_t i = 0; i < a->sites_room; i++)
    if (a->sites[i] != NULL) {
      const size_t to = weavec_arena_find_(more, room, a->sites[i]->site);
      more[to] = a->sites[i];
      a->sites[i] = NULL;
    }
  free(a->sites);
  a->sites = more;
  a->sites_room = room;
}

/** The array of `site` in which its next object is, at `a->at`. */
static inline void *
weavec_arena_take_(struct weavec_arena *WEAVEC_PRESERVES a WEAVEC_LIFETIMEBOUND,
                   uintptr_t site, size_t size) {
  if (a->sites_used * 2 >= a->sites_room)
    weavec_arena_grow_(a);
  const size_t place = weavec_arena_find_(a->sites, a->sites_room, site);
  if (a->sites[place] == NULL) {
    struct weavec_arena_site_ *made =
        (struct weavec_arena_site_ *)calloc(1, sizeof *made);
    if (made == NULL)
      abort();
    made->site = site;
    a->sites[place] = made;
    a->sites_used++;
  }
  struct weavec_arena_site_ *entry = a->sites[place];
  if (entry->used == entry->count) {
    size_t count = entry->count != 0 ? entry->count * 2 : 8;
    if (count > 65536 / size)
      count = size < 65536 ? 65536 / size : 1;
    entry->block = a->used;
    entry->used = 0;
    entry->count = count;
    weavec_arena_block_(a, count, size);
  }
  a->at = entry->used++;
  return a->blocks[entry->block];
}

/** A new object of type T, zeroed: a `T *` into `a`. */
#define weavec_arena_new(a, T)                                                 \
  __extension__({                                                              \
    static const char weavec_site_;                                            \
    struct weavec_arena *weavec_arena_ = (a);                                  \
    T *weavec_all_ = (T *)weavec_arena_take_(                                  \
        weavec_arena_, (uintptr_t)&weavec_site_, sizeof(T));                   \
    &weavec_all_[weavec_arena_->at];                                           \
  })

/** A new array of N objects of type T, zeroed: a `T *` into `a`. */
#define weavec_arena_array(a, T, n)                                            \
  ((T *)weavec_arena_block_((a), (n), sizeof(T)))

/** A copy of the string `text`, in `a`. */
static inline char *WEAVEC_NULL_TERMINATED weavec_arena_strdup(
    struct weavec_arena *WEAVEC_PRESERVES a WEAVEC_LIFETIMEBOUND,
    const char *WEAVEC_NULL_TERMINATED text) {
  const size_t length = strlen(text);
  char *copy = weavec_arena_array(a, char, length + 1);
  memcpy(copy, text, length);
  return copy;
}

/** Releases all that is in `a`, which is empty then and may be used again. */
static inline void weavec_arena_free(struct weavec_arena *WEAVEC_DROPS a) {
  for (size_t i = 0; i < a->used; i++)
    free(a->blocks[i]);
  free(a->blocks);
  a->blocks = NULL;
  a->used = a->room = 0;
  for (size_t i = 0; i < a->sites_room; i++)
    free(a->sites[i]);
  free(a->sites);
  a->sites = NULL;
  a->sites_used = a->sites_room = 0;
}

#endif /* __cplusplus */

#endif /* WEAVEC_ARENA_H */
