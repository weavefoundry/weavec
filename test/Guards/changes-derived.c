// RFC 0062, amendment 5: an object that a pointer to its first member leads to
// is released as that member's type. What was borrowed from the rest of it is
// held all the same: where this file converts the pointer, and where only the
// file that defines an accessor does.
// RUN: split-file %s %t
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -I %t %t/shapes.c %t/main.c -o %t/shapes
// RUN: %t/shapes | FileCheck %s
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe -fweavec-safe-checks=bounds -I %t %t/shapes.c %t/main.c -o %t/shapes0
// RUN: %t/shapes0 | FileCheck %s

//--- shapes.h
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct shape { int kind; };
struct point { int x; };
struct app { struct shape *WEAVEC_OWNED shape; };

struct shape *WEAVEC_OWNED make(int x);
struct point *center(struct shape *shape WEAVEC_LIFETIMEBOUND);
int converted(void);

//--- shapes.c
#include "shapes.h"

struct circle {
  struct shape shape;
  struct point center;
};

struct shape *WEAVEC_OWNED make(int x) {
  struct circle *made = malloc(sizeof *made);
  if (made == NULL)
    abort();
  made->shape.kind = 1;
  made->center.x = x;
  return (struct shape *)made;
}

struct point *center(struct shape *shape WEAVEC_LIFETIMEBOUND) {
  return &((struct circle *)shape)->center;
}

static struct app app;

__attribute__((noinline)) static void drop(void) {
  free(app.shape);
  app.shape = NULL;
}

int converted(void) {
  app.shape = make(7);
  struct circle *circle = (struct circle *)app.shape;
  struct point *point = &circle->center;
  drop();
  struct shape *other = make(42);
  int x = point->x;
  free(other);
  return x;
}

//--- main.c
#include "shapes.h"

static struct app app;

__attribute__((noinline)) static void drop(void) {
  free(app.shape);
  app.shape = NULL;
}

__attribute__((noinline)) static int returned(void) {
  app.shape = make(7);
  struct point *point = center(app.shape);
  drop();
  struct shape *other = make(42);
  int x = point->x;
  free(other);
  return x;
}

int main(void) {
  // CHECK: converted: 0
  printf("converted: %d\n", converted());
  // CHECK: returned: 0
  printf("returned: %d\n", returned());
}
