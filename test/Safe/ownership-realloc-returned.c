// RFC 0043 amendment 314: 'realloc' as what a function returns. Null leaves
// the block where it was.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>

struct buffer {
  char *WEAVEC_OWNED data;
  size_t size;
};

// Null leaves the block with `p`, which ends.
void *WEAVEC_OWNED lost(void *WEAVEC_OWNED p, size_t n) {
// expected-error@+1 {{returning while 'p' may still own its block [weavec-safe:owner-leak]}}
  return realloc(p, n);
}
void *WEAVEC_OWNED lost_by_name(void *WEAVEC_OWNED p, size_t n) {
  void *q = realloc(p, n);
// expected-error@+1 {{returning while 'p' may still own its block [weavec-safe:owner-leak]}}
  return q;
}
void *WEAVEC_OWNED lost_in_an_arm(void *WEAVEC_OWNED p, size_t n) {
// expected-error@+1 {{returning while 'p' may still own its block [weavec-safe:owner-leak]}}
  return p ? realloc(p, n) : malloc(n);
}
// The caller keeps it then.
void *WEAVEC_OWNED told(void *WEAVEC_OWNED_IF(return != NULL) p, size_t n) {
  return realloc(p, n);
}
char *WEAVEC_OWNED released(char *WEAVEC_OWNED p, size_t n) {
  char *q = realloc(p, n);
  if (!q)
    free(p);
  return q;
}
// A member's block is gone where the result is not null.
char *WEAVEC_OWNED of_member(struct buffer *b, size_t n) {
// expected-error@+1 {{'b->data' is left moved when 'of_member' returns [weavec-safe:owner-moved]}}
  return realloc(b->data, n);
}
char *WEAVEC_OWNED of_member_by_name(struct buffer *b, size_t n) {
  char *q = realloc(b->data, n);
// expected-error@+1 {{'b->data' is left moved when 'of_member_by_name' returns [weavec-safe:owner-moved]}}
  return q;
}
// The functions of a file are read by their callers.
// expected-error@+2 {{the result of 'realloc' owns a block and 'grown' does not return an owner [weavec-safe:owner-leak]}}
// expected-error@+1 {{'p' is released by 'realloc' and is not an owner [weavec-safe:owner-source]}}
static void *grown(void *p, size_t n) { return realloc(p, n); }
int grow(struct buffer *b) {
  char *q = grown(b->data, b->size * 2);
  if (!q)
    return -1;
// expected-error@+2 {{'b->data' is an owner and 'q' is a borrow, not an owner [weavec-safe:owner-source]}}
// expected-error@+1 {{'b->data' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  b->data = q;
  b->size *= 2;
  return 0;
}
// expected-error@+2 {{'b->data' is an owner and 'grown(b->data, b->size * 2)' is not an owner [weavec-safe:owner-source]}}
// expected-error@+1 {{'b->data' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
void grow_and_lose(struct buffer *b) { b->data = grown(b->data, b->size * 2); }
