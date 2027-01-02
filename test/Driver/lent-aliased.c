// RFC 0043 amendment 192: a function that returns an object that others keep
// pointers to is told that the struct may be WEAVEC_ALIASED. A pointer to an
// object of such a struct is a reference, and its function says nothing.
// RUN: rm -rf %t && split-file %s %t
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -fno-caret-diagnostics %t/cache.c 2>&1 | FileCheck %s --implicit-check-not=error:
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -DENTRY="WEAVEC_ALIASED entry" %t/cache.c
// CHECK: error: what is returned points into what 'c' owns, which the declaration of 'cache_find' does not show [weavec-safe:escape]
// CHECK: note: fix (likely): declare it 'struct cache *c WEAVEC_LIFETIMEBOUND', and at {{.*}}; a return of 'cache_find' is below 'c'; or, if other objects keep pointers to one, as in a collected heap or a tree, declare 'struct WEAVEC_ALIASED entry': no call ends a pointer to one then
//--- cache.h
#pragma once
#include <weavec.h>
#ifndef ENTRY
#define ENTRY entry
#endif
struct ENTRY {
  struct entry *WEAVEC_OWNED chain;
  struct entry *newer;
  struct entry *older;
  int key;
};
struct cache {
  struct entry *WEAVEC_OWNED first;
  struct entry *newest;
};
struct entry *cache_find(struct cache *c, int key);
//--- cache.c
#include "cache.h"
#include <stddef.h>
struct entry *cache_find(struct cache *c, int key) {
  for (struct entry *e = c->first; e; e = e->chain)
    if (e->key == key)
      return e;
  return NULL;
}
