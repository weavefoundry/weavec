// The input of found-bounds.c: safe functions that index pointers with no
// declared bound, and one function that is not marked.
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct buffer {
  int *data;
  int count;
};

WEAVEC_SAFE int sum(const int *values, int n) {
  int total = 0;
  for (int i = 0; i < n; ++i)
    total += values[i];
  return total;
}

WEAVEC_SAFE int total(const struct buffer *b) {
  int all = 0;
  for (int i = 0; i < b->count; ++i)
    all += b->data[i];
  return all;
}

WEAVEC_SAFE int last(const struct buffer *b) { return b->data[b->count - 1]; }

WEAVEC_SAFE int third(const int *p) { return p[2]; }

WEAVEC_SAFE size_t length(const char *text) { return strlen(text); }

int peek(const int *p, int i) { return p[i]; }

int main(void) {
  int four[4] = {1, 2, 3, 4};
  struct buffer b = {four, 4};
  return sum(four, 4) + total(&b) + last(&b) + third(four) + (int)length("abc") +
         peek(four, 0) - 31;
}
