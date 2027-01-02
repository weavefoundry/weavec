// RFC 0061: a constructor in C's style of inheritance returns the first
// member of the block; an element of a local array that a function pointer
// releases is cleared where nothing reads it later.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/shapes.c
// RUN: cd %t && %weavec fix shapes.c -- | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=FIXED < %t/shapes.c
// RUN: cd %t && %weavec check shapes.c -- | FileCheck %s --check-prefix=CLEAN
// FIX: 0 after
// CLEAN: no errors
#include <stdlib.h>

struct shape {
  int id;
  void (*destroy)(struct shape *self);
};
struct circle {
  struct shape base;
  double r;
};

static void plain_destroy(struct shape *s) { free(s); }

// FIXED: static struct shape *WEAVEC_OWNED circle_new(int id)
static struct shape *circle_new(int id) {
  struct circle *c = calloc(1, sizeof *c);
  if (!c)
    return NULL;
  c->base.id = id;
  c->base.destroy = plain_destroy;
  return &c->base;
}

int main(void) {
  struct shape *shapes[3] = {circle_new(1), circle_new(2), circle_new(3)};
  for (int i = 0; i < 3; i++)
    // FIXED: if (shapes[i]) { shapes[i]->destroy(shapes[i]); shapes[i] = NULL; }
    if (shapes[i]) shapes[i]->destroy(shapes[i]);
  return 0;
}
