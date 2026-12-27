// RFC 0061 amendment 39: fixes that the fixer does not write, because the
// program would no longer do what it did.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && cp cursors.c cursors-before.c && %weavec fix --bounds=likely cursors.c -- -std=gnu17
// RUN: FileCheck %s --check-prefix=CURSOR < %t/cursors.c
// RUN: %weavec_cc -std=gnu17 -O1 -fweavec-safe %t/cursors.c -o %t/cursors && %t/cursors | FileCheck %s --check-prefix=OUT
// RUN: cd %t && cp views.c views-before.c && %weavec fix views.c -- -std=gnu17
// RUN: diff %t/views.c %t/views-before.c
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %t/views.c 2>&1 | FileCheck %s --check-prefix=VIEW
// RUN: not %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe %t/again.c 2>&1 | FileCheck %s --check-prefix=AGAIN
//
// A count seen at a cursor counts a part, and one of bytes is a size.
// CURSOR: static void decode(struct meta *m, const unsigned char *page)
// CURSOR: static void halves(struct meta *m, const unsigned char *page, size_t width)
// CURSOR: static int fill(void *WEAVEC_SIZED_BY(len) data, size_t len)
// CURSOR: static unsigned sum(const unsigned char *WEAVEC_COUNTED_BY(left) at, size_t left)
// OUT: a name
// OUT-NEXT: 0 0
//
// A struct with a pointer to 'const', given by value, is as well a view.
// VIEW: error: '(void *)s.data' is released by 'free' and is not an owner
// VIEW: choice: declare 'slice::data' 'WEAVEC_OWNED' if each such struct owns its block, or release the block through its owner, if the struct is a view of it
//
// The loop reads what null would replace.
// AGAIN: error: 'key' is copied while 'key.data' was moved out of it
// AGAIN-NOT: write 'key.data = NULL;' next
//--- cursors.c
#include <stdio.h>
#include <string.h>

struct meta {
  char names[2][8];
};
static void decode(struct meta *m, const unsigned char *page) {
  const unsigned char *p = page + 16;
  for (int i = 0; i < 2; i++) {
    memcpy(m->names[i], p, 8);
    p += 8;
  }
}
static void halves(struct meta *m, const unsigned char *page, size_t width) {
  for (int i = 0; i < 2; i++) {
    memcpy(m->names[i], page, width);
    page += width;
  }
}
static int fill(void *data, size_t len) {
  char *p = data;
  size_t done = 0;
  while (done < len) {
    memset(p + done, 0, 1);
    done++;
  }
  memset(p, 0, len);
  return p[0];
}
static unsigned sum(const unsigned char *at, size_t left) {
  unsigned char part[4] = {0};
  unsigned total = 0;
  while (left > 0) {
    size_t n = left < 4 ? left : 4;
    if (memchr(at, 255, left))
      break;
    memcpy(part, at, n);
    total += part[0];
    at += n;
    left -= n;
  }
  return total;
}
int main(void) {
  unsigned char page[32] = {0};
  struct meta m;
  memcpy(page + 16, "a name", 7);
  halves(&m, page, 8);
  decode(&m, page);
  puts(m.names[0]);
  printf("%d %u\n", fill(page, sizeof page), sum(page, sizeof page));
  return 0;
}
//--- views.c
#include <stdlib.h>
struct slice {
  const char *data;
  size_t len;
};
struct entry {
  struct slice key;
};
static void free_slice(struct slice s) { free((void *)s.data); }
void entry_clear(struct entry *e) { free_slice(e->key); }
//--- again.c
#include <stddef.h>
#include <weavec.h>
struct slice {
  const char *WEAVEC_OWNED data;
  size_t len;
};
int slice_compare(struct slice a, struct slice b);
struct slice key_at(int i);
int search(int count, struct slice key) {
  int lo = 0, hi = count;
  while (lo < hi) {
    int mid = lo + (hi - lo) / 2;
    int order = slice_compare(key_at(mid), key);
    if (order < 0)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo;
}
