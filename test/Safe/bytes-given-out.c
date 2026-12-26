// RFC 0054 amendment 32: a safe function that gives out part of a block of
// bytes cannot make memory for what holds pointers: safe code may write those
// bytes as text.
// RUN: not %weavec_cc -fweavec-safe -fsyntax-only %s 2>&1 | FileCheck %s --implicit-check-not=error:
// RUN: %weavec_cc -fweavec-safe -DTRUSTED -fsyntax-only %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

#ifdef TRUSTED
#define DIVIDES WEAVEC_GUARDED
#else
#define DIVIDES
#endif

struct chunk {
  struct chunk *next;
  size_t used;
  char data[];
};
struct symbol {
  const char *text;
  int hash;
};
struct point {
  int x;
  int y;
};
struct flag {
  bool set;
};

// CHECK: bytes-given-out.c:[[#@LINE+14]]:25: error: 'arena_alloc' returns bytes of 'data', which cannot become a 'struct symbol': it holds pointers, and safe code may have written any value there [weavec-safe:pointer-cast]
// CHECK: bytes-given-out.c:[[#@LINE+1]]:9: note: choice: declare 'arena_alloc' WEAVEC_GUARDED: it is trusted to give out each part of the block once, and the audit lists it; or allocate each 'struct symbol' on its own
DIVIDES static void *arena_alloc(struct chunk *chunk, size_t size) {
  void *given = chunk->data + chunk->used;
  chunk->used += size;
  return given;
}
char *text_of(struct chunk *chunk, const char *text) {
  size_t size = strlen(text) + 1;
  char *copy = arena_alloc(chunk, size);
  memcpy(copy, text, size);
  return copy;
}
int symbol(struct chunk *chunk) {
  struct symbol *made = arena_alloc(chunk, sizeof *made);
  made->text = NULL;
  // (What holds no pointer views bytes.)
  struct point *point = arena_alloc(chunk, sizeof *point);
  return point->x;
}

// A block that is allocated as bytes.
struct arena {
  char *WEAVEC_OWNED WEAVEC_COUNTED_BY(size) base;
  size_t size;
  size_t used;
};
bool start(struct arena *arena) {
  char *base = malloc(4096);
  if (base == NULL)
    return false;
  free(arena->base);
  arena->base = base;
  arena->size = 4096;
  arena->used = 0;
  return true;
}
DIVIDES void *take(struct arena *arena, size_t size) {
  if (size > arena->size - arena->used)
    return NULL;
  arena->used += size;
  return arena->base + arena->used - size;
}
// CHECK: error: 'take' returns bytes of 'base', which cannot become a 'struct flag': it holds a 'bool'
struct flag *flag(struct arena *arena) { return take(arena, sizeof(struct flag)); }

// A cursor over elements of any type may point to any of them.
struct cursor {
  const char *at;
  size_t left, size;
};
const void *next(struct cursor *cursor) {
  if (cursor->left == 0)
    return NULL;
  const char *here = cursor->at;
  --cursor->left;
  cursor->at += cursor->size;
  return here;
}
const char *name(struct cursor *cursor) {
  const struct symbol *symbol = next(cursor);
  return symbol != NULL ? symbol->text : "";
}
#ifndef TRUSTED
// CHECK: error: bytes of 'pool' cannot become a 'struct symbol': it holds pointers
// CHECK: note: allocate each 'struct symbol' on its own; or divide the block among objects in a function of its own that is WEAVEC_GUARDED
struct symbol *pooled(void) {
  static _Alignas(16) char pool[256];
  void *given = pool + 16;
  struct symbol *made = given;
  return made;
}
#endif
