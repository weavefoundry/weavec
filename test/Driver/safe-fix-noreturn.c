// RFC 0043 amendment 184: `weavec fix` declares a function that never returns
// so, where the rules follow a call of it in another file.
// RUN: rm -rf %t && split-file %s %t && cd %t
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec fix . -- -std=c17
// RUN: FileCheck %s --check-prefix=HEADER < die.h
// RUN: FileCheck %s --check-prefix=SOURCE < die.c
// RUN: env WEAVEC_CACHE_DIR=%t/cache %weavec check . -- -std=c17
// HEADER: __attribute__((noreturn)) void die(const char *what);
// SOURCE: {{^}}void die(const char *what) {

//--- die.h
void die(const char *what);
//--- die.c
#include "die.h"
#include <stdio.h>
#include <stdlib.h>
void die(const char *what) {
  fputs(what, stderr);
  exit(1);
}
//--- use.c
#include "die.h"
#include <stdlib.h>
struct buffer {
  char *data;
  size_t cap;
};
void grow(struct buffer *b, size_t cap) {
  char *data = realloc(b->data, cap);
  if (data == NULL)
    die("out of memory\n");
  b->data = data;
  b->cap = cap;
}
void drop(struct buffer *b) {
  free(b->data);
  b->data = NULL;
}
