// The library of foreign-lib.h, compiled with -fno-weavec.
#include "foreign-lib.h"
#include <stdlib.h>
#include <string.h>

int lib_fill(char *out, size_t n) {
  memset(out, 'x', n);
  return (int)n;
}

int lib_fill_past(char *out, size_t n, size_t extra) {
  volatile char *bytes = out;
  for (size_t i = 0; i < n + extra; ++i)
    bytes[i] = 'y';
  return (int)n;
}

int lib_pack(unsigned char *out, unsigned long *out_len, const unsigned char *in, unsigned long in_len) {
  unsigned long n = in_len < *out_len ? in_len : *out_len;
  memcpy(out, in, n);
  *out_len = n;
  return 0;
}

size_t lib_measure(const char *text) { return strlen(text); }

char *lib_block(size_t n, int honest) { return calloc(honest ? n : n / 2, 1); }

void lib_record_make(struct lib_record *record, size_t n) {
  record->data = calloc(n, 1);
  record->len = n;
}

size_t lib_sum_past(const char *in, size_t n, size_t extra) {
  size_t sum = 0;
  for (size_t i = 0; i < n; ++i)
    sum += (unsigned char)in[i];
  volatile char *bytes = (char *)in;
  for (size_t i = n; i < n + extra; ++i)
    bytes[i] = 0;
  return sum;
}

int lib_fill_to(char *begin, char *end) {
  int written = 0;
  for (volatile char *at = begin; at != end; ++at, ++written)
    *at = 'e';
  return written;
}

int lib_slice_sum(const struct lib_slice *slice) {
  int sum = 0;
  for (int i = 0; i < slice->len; ++i)
    sum += slice->data[i];
  return sum;
}
