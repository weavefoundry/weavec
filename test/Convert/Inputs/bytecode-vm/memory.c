#include "memory.h"
#include <stdio.h>

void *xrealloc(void *p, size_t size) {
  void *result = realloc(p, size);
  if (result == NULL) {
    fprintf(stderr, "out of memory\n");
    exit(1);
  }
  return result;
}

void *xmalloc(size_t size) {
  void *result = malloc(size);
  if (result == NULL) {
    fprintf(stderr, "out of memory\n");
    exit(1);
  }
  return result;
}
