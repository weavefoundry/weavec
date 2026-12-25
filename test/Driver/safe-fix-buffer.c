// RFC 0061 amendment 31: a function that fills a member of the struct it is
// given, and empties it only when it cannot grow it, does not leave it empty:
// no fix says that it does (a stop where "p.data" is not null, before each call,
// which would end the program that works).
//
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/buffer.c && cd %t
// RUN: %weavec fix buffer.c -- -fweavec-safe 2>&1 | FileCheck %s
// RUN: FileCheck %s --check-prefix=FIXED --input-file=%t/buffer.c \
// RUN:   --implicit-check-not='abort{{[(]}}'
// CHECK: weavec: fix: {{.*}} errors before
#include <stdlib.h>
#include <string.h>

struct buffer {
  char *data;
  size_t length;
  size_t offset;
  int fixed;
};

static char *ensure(struct buffer *b, size_t needed) {
  if (b->data == NULL)
    return NULL;
  needed += b->offset + 1;
  if (needed <= b->length)
    return b->data + b->offset;
  if (b->fixed)
    return NULL;
  char *larger = malloc(needed * 2);
  if (larger == NULL) {
    free(b->data);
    b->length = 0;
    b->data = NULL;
    return NULL;
  }
  memcpy(larger, b->data, b->offset + 1);
  free(b->data);
  b->length = needed * 2;
  b->data = larger;
  return larger + b->offset;
}

static int print_number(double value, struct buffer *b) {
  char *out = ensure(b, 1);
  if (out == NULL)
    return 0;
  out[0] = value < 0 ? '-' : '+';
  b->offset += 1;
  return 1;
}

// FIXED: print_all(
char *print_all(const double *values, size_t count) {
  struct buffer p = {0, 0, 0, 0};
  p.data = malloc(16);
  if (!p.data)
    return NULL;
  p.length = 16;
  for (size_t i = 0; i < count; i++)
    if (!print_number(values[i], &p)) {
      free(p.data);
      return NULL;
    }
  return p.data;
}
