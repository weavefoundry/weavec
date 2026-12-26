// RFC 0056 amendment 47: `&p[0]` reaches what `p` does.
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe %s -o %t && %t
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe %s -o %t && %t
// RUN: not --crash %t 1 2>&1 | FileCheck %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct ints {
  int *WEAVEC_OWNED data;
  size_t len;
};

static void remove_first(struct ints *v) {
  memmove(&v->data[0], &v->data[1], (v->len - 1) * sizeof *v->data);
  v->len--;
}

static long sum(const int *from, size_t n) {
  const int *at = &from[0];
  long all = 0;
  for (size_t i = 0; i < n; i++)
    all += at[i];
  return all;
}

int main(int argc, char **argv) {
  (void)argv;
  struct ints v = {.data = malloc(8 * sizeof(int)), .len = 8};
  if (!v.data)
    return 1;
  for (int i = 0; i < 8; i++)
    v.data[i] = i;
  remove_first(&v);
  int bad = sum(&v.data[0], v.len) != 28;
  if (argc > 1)
    // CHECK: pointer-out-of-bounds at {{.*}}found-bounds-first.c:[[#@LINE+1]]:{{[0-9]+}}: write of 36 bytes
    memset(&v.data[0], 0, (v.len + 2) * sizeof *v.data);
  free(v.data);
  return bad;
}
