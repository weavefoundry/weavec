// RFC 0063 amendment 1: `struct obj WEAVEC_OWNED_IF(return != 0) *o`: with
// other results the function leaves nothing in the struct.
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct object {
  char *WEAVEC_OWNED a;
  char *WEAVEC_OWNED b;
};
void object_clear(struct object *WEAVEC_DROPS o);
bool object_open(struct object WEAVEC_OWNED_IF(return) *o);

// The function.
int object_init(struct object WEAVEC_OWNED_IF(return != 0) *o) {
  memset(o, 0, sizeof *o);
  o->a = malloc(4);
  if (!o->a)
    return 0;
  o->b = malloc(4);
  if (!o->b) {
    free(o->a);
    o->a = NULL;
    return 0;
  }
  return 1;
}
int half_made(struct object WEAVEC_OWNED_IF(return != 0) *o) {
  *o = (struct object){0};
  o->a = malloc(4);
  if (!o->a)
    return 0;
  o->b = malloc(4);
  if (!o->b)
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: returning 0 while 'o->a' may own a block, and with 'WEAVEC_OWNED_IF(return != 0)' the caller does not look for one then [weavec-safe:owner-leak]
    return 0;
  return 1;
}

// Its callers.
int in_a_local(void) {
  struct object o;
  if (!object_open(&o))
    return 1;
  object_clear(&o);
  return 0;
}
struct object *WEAVEC_OWNED in_a_block(void) {
  struct object *o = malloc(sizeof *o);
  if (!o)
    return NULL;
  if (!object_open(o)) {
    free(o);
    return NULL;
  }
  return o;
}
int the_wrong_way(void) {
  struct object o;
  if (object_open(&o))
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: returning while 'o' may still own blocks [weavec-safe:owner-leak]
    return 1;
  return 0;
}
int untested(void) {
  struct object o;
  object_open(&o);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: returning while 'o' may still own blocks [weavec-safe:owner-leak]
  return 0;
}

// Where it may stand.
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_OWNED_IF says when a function takes or leaves a block, and is for a parameter or what one points to [weavec-safe:bad-annotation]
int by_value(struct object WEAVEC_OWNED_IF(return != 0) o);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: WEAVEC_OWNED_IF says when a function takes or leaves a block, and is for a parameter or what one points to [weavec-safe:bad-annotation]
int too_deep(struct object WEAVEC_OWNED_IF(return != 0) **o);

// A `realloc` that is returned: null leaves the block with the caller.
void *WEAVEC_OWNED resize(void *WEAVEC_OWNED_IF(return != NULL) p, size_t n) {
  return realloc(p, n);
}
