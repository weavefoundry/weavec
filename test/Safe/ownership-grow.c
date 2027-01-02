// RFC 0043 amendment 74: a function whose `realloc` failed leaves the owner as
// it was: null, for a struct that was just made.
// RUN: %weavec_cc -DACCEPT -fsyntax-only %s
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

struct buffer {
  int *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) items;
  size_t count, capacity;
};

static int reserve(struct buffer *b, size_t capacity) {
  if (capacity <= b->capacity)
    return 0;
  int *items = realloc(b->items, capacity * sizeof *items);
  if (items == NULL)
    return -1;
  b->items = items;
  b->capacity = capacity;
  return 0;
}
struct buffer *WEAVEC_OWNED buffer_new(void) {
  struct buffer *b = calloc(1, sizeof *b);
  if (!b)
    return NULL;
  if (reserve(b, 16) != 0) {
    free(b);
    return NULL;
  }
  return b;
}

#ifndef ACCEPT
// It has a block already.
struct buffer *WEAVEC_OWNED twice(void) {
  struct buffer *b = calloc(1, sizeof *b);
  if (!b)
    return NULL;
  if (reserve(b, 16) != 0 || reserve(b, 32) != 0) {
    free(b); // expected-error {{'b->items' may still own its block when 'b' is released [weavec-safe:owner-leak]}}
    return NULL;
  }
  return b;
}
#endif
