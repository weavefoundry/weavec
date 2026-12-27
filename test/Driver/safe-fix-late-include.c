// RFC 0061 amendment 47: the file includes weavec.h below a declaration that the
// fix is for: the fixer includes it above that one too.
// RUN: rm -rf %t && mkdir %t && cp %s %t/late.c
// RUN: cd %t && %weavec fix late.c -- -std=gnu11 | FileCheck %s --check-prefix=FIX
// RUN: grep -v "CHECK\|RUN\|TEXT" %t/late.c | FileCheck %s --check-prefix=TEXT
// RUN: cd %t && %weavec check late.c -- -std=gnu11
// FIX: weavec: fix: nothing is left
// TEXT: #include <stdlib.h>
// TEXT-NEXT: #include <weavec.h>
// TEXT-NEXT: void *WEAVEC_OWNED get(size_t n);
#include <stdlib.h>
void *get(size_t n);
void put(void *p);

#include <weavec.h>

void *get(size_t n) { return malloc(n); }
void put(void *p) { free(p); }
int main(void) {
  put(get(4));
  return 0;
}
