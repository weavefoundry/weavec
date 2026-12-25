// RFC 0043 amendment 101: a block taken out of a place, or, where the place
// is null, one that the function made.
//
// RUN: %weavec_cc -DACCEPT -fsyntax-only %s
// RUN: not %weavec_cc -fsyntax-only %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct buffer {
  char *WEAVEC_OWNED data;
  size_t size;
};
static void init(struct buffer *b) {
  b->data = NULL;
  b->size = 0;
}
char *WEAVEC_OWNED detach(struct buffer *b) {
  char *data = b->data;
  if (!data)
    data = calloc(1, 1);
  b->data = NULL;
  return data;
}
char *WEAVEC_OWNED detach_by_init(struct buffer *b) {
  char *data = b->data;
  if (data == NULL)
    data = calloc(1, 1);
  init(b);
  return data;
}
char *WEAVEC_OWNED detach_first(struct buffer *b) {
  char *data = b->data;
  init(b);
  if (!data)
    data = calloc(1, 1);
  return data;
}

#ifndef ACCEPT
// The place still owns the block on one path.
char *WEAVEC_OWNED kept(struct buffer *b) {
  char *data = b->data;
  if (!data)
    data = calloc(1, 1);
  // CHECK: :[[#@LINE+1]]:10: error: 'data' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]
  return data;
}
// What the place owns is not what the local holds.
char *WEAVEC_OWNED other(struct buffer *b, int fresh) {
  char *data = b->data;
  if (fresh)
    data = calloc(1, 1);
  // CHECK: :[[#@LINE+1]]:{{[0-9]+}}: error: 'b->data' is assigned over while it may still own its block [weavec-safe:owner-leak]
  b->data = NULL;
  // CHECK: :[[#@LINE+1]]:10: error: 'data' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]
  return data;
}
// The block made was released.
char *WEAVEC_OWNED gone(struct buffer *b) {
  char *data = b->data;
  if (!data) {
    data = calloc(1, 1);
    free(data);
  }
  // CHECK: :[[#@LINE+1]]:{{[0-9]+}}: error: 'b->data' is assigned over while it may still own its block [weavec-safe:owner-leak]
  b->data = NULL;
  // CHECK: :[[#@LINE+1]]:10: error: 'data' is used after it was moved [weavec-safe:owner-moved]
  return data;
}
// It owns the block now, and does not give it up.
void leaks(struct buffer *b) {
  char *data = b->data;
  if (!data)
    data = calloc(1, 1);
  b->data = NULL;
  // CHECK: :[[#@LINE+1]]:1: error: 'data' goes out of scope while it may still own its block [weavec-safe:owner-leak]
}
#endif
