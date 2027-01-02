// RFC 0043 amendment 184: a function of the file whose body never reaches its
// end is taken not to return, though it does not say so.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct buffer {
  char *WEAVEC_OWNED data;
  size_t cap;
};

__attribute__((format(printf, 1, 2))) static void die(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  exit(1);
}
// Through another, by either branch, and by a loop with no way out.
static void fail(int code) {
  if (code > 0)
    die("code %d\n", code);
  else
    abort();
}
static void hang(void) {
  for (;;)
    ;
}
// This one may return.
static void maybe(int code) {
  if (code > 0)
    die("code %d\n", code);
}
static void later(void);

void grow(struct buffer *b, size_t cap) {
  char *data = realloc(b->data, cap);
  if (data == NULL)
    die("out of memory\n");
  b->data = data;
  b->cap = cap;
}
void grow2(struct buffer *b, size_t cap) {
  char *data = realloc(b->data, cap);
  if (data == NULL)
    fail(1);
  b->data = data;
}
void grow3(struct buffer *b, size_t cap) {
  char *data = realloc(b->data, cap);
  if (data == NULL)
    hang();
  b->data = data;
}
void grow4(struct buffer *b, size_t cap) {
  char *data = realloc(b->data, cap);
  if (data == NULL)
    later();
  b->data = data;
}
void grow5(struct buffer *b, size_t cap) {
  char *data = realloc(b->data, cap);
  if (data == NULL)
    maybe(1);
  b->data = data; // expected-error {{'b->data' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
}
static void later(void) { die("later\n"); }
