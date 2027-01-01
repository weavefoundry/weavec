// RFC 0061 amendments 84 and 85: a program that allocates from chunks of
// its own. The pointer that steps through a chunk owns nothing, and no null
// is written in it, for the function reads it the next time that it runs.
// What the allocator returned goes back by the function that is declared
// beside it, with the size that it was asked for, and not to 'free'.
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/main.c %t/pool.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/main.c --check-prefix=MAIN_C
// RUN: FileCheck %s --input-file=%t/pool.c --check-prefix=POOL_C
// RUN: %weavec_cc -O1 -fno-weavec %t/main.c %t/pool.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// FIX: errors before, 6 after
// OUT: {{^}}first second 32{{$}}
// OUT-NEXT: {{^}}1{{$}}
// MAIN_C: void cell_free(void *WEAVEC_OWNED p, size_t n);
// MAIN_C: cell_free(a, 2);
// POOL_C: static struct cell *avail;
// POOL_C: p = avail;
// POOL_C-NEXT: avail += n;
// POOL_C: free(p);
// POOL_C-NOT: = NULL;
//--- main.c
#include <stdio.h>
#include <string.h>
void *cell_alloc(size_t n);
void cell_free(void *p, size_t n);
int main(void) {
  char *a = cell_alloc(2), *b = cell_alloc(1);
  strcpy(a, "first");
  strcpy(b, "second");
  printf("%s %s %d\n", a, b, (int)(b - a));
  cell_free(b, 1);
  printf("%d\n", cell_alloc(1) == (void *)b);
}
//--- pool.c
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct cell { struct cell *link; long pad; };
static struct cell *pool[8];
void *cell_alloc(size_t n) {
  static size_t left;
  static struct cell *avail;
  struct cell *p;
  if (n > 8) {
    p = malloc(n * sizeof *p);
    if (!p) abort();
    return p;
  }
  if ((p = pool[n - 1]) != NULL) {
    pool[n - 1] = p->link;
    return p;
  }
  if (n > left) {
    if (!(avail = malloc(64 * sizeof *avail))) {
      left = 0;
      return NULL;
    }
    left = 64;
  }
  p = avail;
  avail += n;
  left -= n;
  return p;
}
void cell_free(void *p, size_t n) {
  struct cell *c = p;
  if (n > 8) {
    free(p);
    return;
  }
  c->link = pool[n - 1];
  pool[n - 1] = c;
}
