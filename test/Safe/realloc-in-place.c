// RFC 0043 amendment 31: `x = realloc(x, n);` loses the block of `x` where it
// fails, which matters only if the program goes on: a test in the next
// statement that ends the program makes it no error. Where the function
// returns instead, the fix puts the result in a local first.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: %weavec fix %t/f.c
// RUN: FileCheck %s --check-prefix=AFTER --input-file=%t/f.c
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct buffer {
  char *WEAVEC_OWNED data;
  char *WEAVEC_OWNED *WEAVEC_OWNED names;
  size_t n, cap;
};

static void die(const char *why) {
  fprintf(stderr, "%s\n", why);
  exit(1);
}

void aborts(struct buffer *b) {
  b->data = realloc(b->data, b->cap);
  if (!b->data)
    abort();
}
void dies(struct buffer *b) {
  b->data = realloc(b->data, b->cap);
  if (b->data == NULL)
    die("no memory");
}
void says(struct buffer *b) {
  b->data = realloc(b->data, b->cap);
  if (NULL == b->data) {
    perror("realloc");
    exit(2);
  }
}

// The program goes on, with a block that nothing owns.
// (The empty braces keep these patterns from finding themselves.)
// AFTER: {{^}}  char *grown = realloc(b->data, b->cap);
// AFTER-NEXT: {{^}}  if (!grown)
// AFTER-NEXT: {{^}}    return -1;
// AFTER-NEXT: {{^}}  b->data = grown;
int returns(struct buffer *b) {
  b->data = realloc(b->data, b->cap); // expected-error {{'b->data' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  if (!b->data)
    return -1;
  return 0;
}
// AFTER: {{^}}  char *WEAVEC_OWNED *grown = realloc(b->names, b->cap * sizeof *b->names);
// AFTER-NEXT: {{^}}  if (grown == NULL) {
// AFTER: {{^}}  }
// AFTER-NEXT: {{^}}  b->names = grown;
int returns_more(struct buffer *b) {
  b->names = realloc(b->names, b->cap * sizeof *b->names); // expected-error {{'b->names' is assigned over}}
  if (b->names == NULL) {
    b->n = 0;
    return -1;
  }
  return 0;
}
void untested(struct buffer *b) {
  b->data = realloc(b->data, b->cap); // expected-error {{'b->data' is assigned over}}
}
void another(struct buffer *b) {
  b->data = realloc(b->data, b->cap); // expected-error {{'b->data' is assigned over}}
  if (!b->names)
    abort();
}
void sometimes(struct buffer *b) {
  b->data = realloc(b->data, b->cap); // expected-error {{'b->data' is assigned over}}
  if (!b->data) {
    if (b->n != 0)
      return;
    abort();
  }
}
void later(struct buffer *b) {
  b->data = realloc(b->data, b->cap); // expected-error {{'b->data' is assigned over}}
  puts("grown");
  if (!b->data)
    abort();
}
