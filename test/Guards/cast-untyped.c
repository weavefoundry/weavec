// RFC 0054 amendment 32: a block that nothing gave a type takes one from what
// safe code does with it first: a pointer is never made of bytes that were
// written as text, and memory passed on by a wrapper has no type yet.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-checks=verify %s -o %t.verify
// RUN: %t.0 | FileCheck %s
// RUN: %t.2 | FileCheck %s
// RUN: %t.full | FileCheck %s
// RUN: %t.verify | FileCheck %s
// CHECK: wrapped 1 cleared 2 hooked 3
// CHECK-NEXT: header 4
// CHECK-NEXT: arena 5 6
// CHECK-NEXT: copied 7 text
// RUN: not --crash %t.0 copy 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.2 copy 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.full copy 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.2 after 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.full after 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.0 library 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.2 library 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.full library 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.0 over 2>&1 | FileCheck %s --check-prefix=OVER
// RUN: not --crash %t.2 over 2>&1 | FileCheck %s --check-prefix=OVER
// RUN: not --crash %t.full over 2>&1 | FileCheck %s --check-prefix=OVER
// CAST: weavec: bad-cast at {{.*}}cast-untyped.c:{{[0-9]+}}:{{[0-9]+}}: 0x{{[0-9a-f]+}} is not a 'struct node'
// OVER: weavec: bad-cast at {{.*}}cast-untyped.c:{{[0-9]+}}:{{[0-9]+}}: 0x{{[0-9a-f]+}} is in a 'struct node', whose pointers the 16 bytes written there would forge
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  int value;
};
struct header {
  size_t size;
  long kind;
};

// A wrapper's local that only passes the block on.
static void *WEAVEC_OWNED WEAVEC_SIZED_BY(size) wrapped(size_t size) {
  char *block = malloc(size);
  if (block == NULL)
    exit(1);
  return block;
}
static void *WEAVEC_OWNED WEAVEC_SIZED_BY(size) cleared(size_t size) {
  char *block = malloc(size);
  if (block == NULL)
    exit(1);
  memset(block, 0, size);
  return block;
}
static void *WEAVEC_OWNED (*hook)(size_t size) = malloc;
static void *WEAVEC_OWNED WEAVEC_SIZED_BY(size) hooked(size_t size) {
  char *block = hook(size);
  if (block == NULL)
    exit(1);
  return block;
}

// Code that is not safe divides a block among objects.
WEAVEC_GUARDED static void *headed(size_t size) {
  size_t *block = malloc(size + sizeof(size_t));
  if (block == NULL)
    exit(1);
  *block = size;
  return block + 1;
}
WEAVEC_GUARDED static void unheaded(void *part) { free((size_t *)part - 1); }

struct arena {
  char *WEAVEC_OWNED base;
  size_t used;
};
WEAVEC_GUARDED static void *part(struct arena *arena, size_t size) {
  if (arena->base == NULL)
    arena->base = calloc(1, 256);
  if (arena->base == NULL || arena->used + size > 256)
    exit(1);
  void *given = arena->base + arena->used;
  arena->used += (size + 15) & ~(size_t)15;
  return given;
}

// A copy of an object is one; a copy of text is not.
static void *WEAVEC_OWNED duplicate(const void *WEAVEC_SIZED_BY(size) from,
                                    size_t size) {
  void *to = malloc(size);
  if (to == NULL)
    exit(1);
  memcpy(to, from, size);
  return to;
}

static void allowed(void) {
  struct node *a = wrapped(sizeof *a);
  a->next = NULL;
  a->value = 1;
  struct node *b = cleared(sizeof *b);
  b->value += 2;
  struct node *c = hooked(sizeof *c);
  c->next = NULL;
  c->value = 3;
  printf("wrapped %d cleared %d hooked %d\n", a->value, b->value, c->value);
  struct node *d = headed(sizeof *d);
  d->value = 4;
  printf("header %d\n", d->value);
  unheaded(d);
  struct arena arena = {NULL, 0};
  struct node *e = part(&arena, sizeof *e);
  struct node *f = part(&arena, sizeof *f);
  e->value = 5;
  f->value = 6;
  printf("arena %d %d\n", e->value, f->value);
  free(arena.base);
  a->value = 7;
  struct node *g = duplicate(a, sizeof *a);
  char *h = duplicate("text", 5);
  printf("copied %d %s\n", g->value, h);
  free(a);
  free(b);
  free(c);
  free(g);
  free(h);
}

int main(int argc, char **argv) {
  const char *which = argc > 1 ? argv[1] : "";
  static const char text[] = "AAAAAAAAAAAAAAA";
  if (*which == '\0')
    allowed();
  if (strcmp(which, "copy") == 0) {
    struct node *made = duplicate(text, sizeof text);
    printf("%p\n", (void *)made->next);
    free(made);
  }
  if (strcmp(which, "after") == 0) {
    struct header *head = malloc(sizeof *head + sizeof text);
    if (head == NULL)
      return 1;
    void *data = head + 1;
    memcpy(data, text, sizeof text);
    struct node *made = data;
    printf("%p\n", (void *)made->next);
    free(head);
  }
  if (strcmp(which, "library") == 0) {
    void *copy = strdup(text);
    struct node *made = copy;
    if (made != NULL)
      printf("%p\n", (void *)made->next);
    free(copy);
  }
  if (strcmp(which, "over") == 0) {
    void *place = calloc(1, sizeof(struct node));
    struct node *made = place;
    if (made == NULL)
      return 1;
    memcpy(place, text, sizeof text);
    printf("%p\n", (void *)made->next);
    free(place);
  }
  return 0;
}
