// RFC 0056 amendment 56, RFC 0054 amendment 31: a block of a wrapper's, with no
// type, that is converted to a struct with a last member that runs on is one
// object and that member's elements, as a block of `malloc` is; and a struct
// is not found in those elements.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.o0
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.full
// RUN: %t.o0 12345678901234 | FileCheck %s
// RUN: %t.fast 12345678901234 | FileCheck %s
// RUN: %t.full 12345678901234 | FileCheck %s
// RUN: not --crash %t.o0 12345678901234 past 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t.fast 12345678901234 past 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t.full 12345678901234 past 2>&1 | FileCheck %s --check-prefix=PAST
// RUN: not --crash %t.o0 12345678901234567890 cast it 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.fast 12345678901234567890 cast it 2>&1 | FileCheck %s --check-prefix=CAST
// RUN: not --crash %t.full 12345678901234567890 cast it 2>&1 | FileCheck %s --check-prefix=CAST
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

void *WEAVEC_OWNED xmalloc(size_t n);
struct pair {
  size_t length;
  int *mark;
  char key[];
};
struct old {
  int *mark;
  char key[1];
};
static struct pair *WEAVEC_OWNED pair_new(const char *key, size_t length) {
  struct pair *p = xmalloc(sizeof *p + length + 1);
  if (!p)
    return NULL;
  p->length = length;
  p->mark = NULL;
  memcpy(p->key, key, length);
  p->key[length] = 0;
  return p;
}
static struct old *WEAVEC_OWNED old_new(const char *key, size_t length) {
  struct old *p = xmalloc(offsetof(struct old, key) + length + 1);
  if (!p)
    return NULL;
  p->mark = NULL;
  memcpy(p->key, key, length + 1);
  return p;
}
static void *same(void *p WEAVEC_LIFETIMEBOUND) { return p; }
int main(int argc, char **argv) {
  if (argc < 2)
    return 0;
  size_t length = strlen(argv[1]);
  struct pair *p = pair_new(argv[1], length);
  struct old *q = old_new(argv[1], length);
  if (p && q) {
    // CHECK: 12345678901234 12345678901234
    printf("%s %s\n", p->key, q->key);
    // PAST: weavec: {{pointer-out-of-bounds|heap-buffer-overflow}} at {{.*}}cast-trailing.c:[[#@LINE+2]]:
    if (argc == 3)
      p->key[length + 1] = 'x';
    if (argc == 4) {
      void *raw = same(q->key + 8);
      // CAST: weavec: bad-cast at {{.*}}cast-trailing.c:[[#@LINE+1]]:{{[0-9]+}}: 0x{{[0-9a-f]+}} is not a 'struct old'
      struct old *forged = raw;
      printf("%p\n", (void *)forged->mark);
    }
  }
  free(p);
  free(q);
  return 0;
}
void *WEAVEC_OWNED xmalloc(size_t n) { return malloc(n); }
