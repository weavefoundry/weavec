// RFC 0043 amendment 44: `&c->base`, with `base` the first member of what the
// owner `c` points to, is the block itself where an owner is taken, as the
// cast `(struct shape *)c` is.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// RUN: %weavec_cc -O2 -fweavec-safe -DRUN %s -o %t && %t
// RUN: %weavec_cc -O0 -fweavec-safe -DRUN %s -o %t && %t
// expected-note@* 0+ {{}}
#include <stdlib.h>
#include <weavec.h>

struct shape {
  int id;
};
struct circle {
  struct shape base;
  struct shape other;
  double r;
};
struct ring {
  struct circle outer;
  double *WEAVEC_OWNED widths;
};

static struct shape *WEAVEC_OWNED circle_new(int id) {
  struct circle *c = malloc(sizeof *c);
  if (!c)
    return NULL;
  c->base.id = id;
  c->other.id = 0;
  c->r = 1;
  return &c->base;
}
static struct shape *WEAVEC_OWNED ring_new(int id) {
  struct ring *r = calloc(1, sizeof *r);
  if (!r)
    return NULL;
  r->widths = malloc(sizeof *r->widths);
  r->outer.base.id = id;
  return &r->outer.base;
}
static void shape_free(struct shape *WEAVEC_OWNED s) { free(s); }
static void ring_free(struct shape *WEAVEC_OWNED s) {
  struct ring *r = (struct ring *)s;
  free(r->widths);
  free(r);
}
static int id_of(const struct shape *s) { return s ? s->id : -1; }

int main(void) {
  struct shape *a = circle_new(3), *b = ring_new(4);
  int sum = id_of(a) + id_of(b);
  shape_free(a);
  if (b)
    ring_free(b);
  struct circle *c = calloc(1, sizeof *c);
  if (!c)
    return 2;
  struct shape *view = &c->base;
  view->id = 5;
  sum += id_of(&c->base);
  shape_free(&c->base);
  return sum == 12 ? 0 : 1;
}

#ifndef RUN
// Not the first member, and not an owner's block.
struct shape *WEAVEC_OWNED second(void) {
  struct circle *c = calloc(1, sizeof *c);
  if (!c)
    return NULL;
  return &c->other; // expected-error 1+ {{weavec-safe:owner-}}
}
void borrowed(struct circle *c) {
  shape_free(&c->base); // expected-error {{escaping}} expected-error {{'&c->base' is the address of an object, not a block to release [weavec-safe:owner-source]}}
}
int used(void) {
  struct circle *c = calloc(1, sizeof *c);
  if (!c)
    return 0;
  shape_free(&c->base);
  return c->base.id; // expected-error {{weavec-safe:owner-moved}}
}
#endif
