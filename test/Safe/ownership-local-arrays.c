// RFC 0043 amendment 97: a local array whose elements the function releases is
// an array of owners, with nothing declared; one whose elements it only reads
// is an array of borrows.
// RUN: %weavec_cc -O2 -fweavec-safe -DGOOD %s -o %t
// RUN: %t | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-checks=verify -DGOOD %s -o %t.v
// RUN: %t.v 2>&1 | FileCheck %s --check-prefix=OUT --implicit-check-not=weavec.proven
// RUN: %weavec_cc -O0 -fweavec-safe -DGOOD %s -o %t.0
// RUN: %t.0 | FileCheck %s --check-prefix=OUT
// RUN: not %weavec_cc -fweavec-safe -fsyntax-only %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct item {
  char *WEAVEC_OWNED name;
  int v;
};

static void item_free(struct item *WEAVEC_OWNED it) {
  if (it)
    free(it->name);
  free(it);
}

#ifdef GOOD
static int lines(int n) {
  char **all = malloc((size_t)n * sizeof *all);
  if (!all)
    return -1;
  int used = 0;
  for (int i = 0; i < n; i++) {
    char *copy = strdup("abc");
    if (!copy)
      break;
    all[used++] = copy;
  }
  int bytes = 0;
  for (int i = 0; i < used; i++)
    bytes += (int)strlen(all[i]);
  for (int i = 0; i < used; i++)
    free(all[i]);
  free(all);
  return bytes;
}

// An array in the frame ends with its elements.
static int fixed(void) {
  char *all[8] = {0};
  int bytes = 0;
  for (int i = 0; i < 8; i++)
    all[i] = strdup("abc");
  for (int i = 0; i < 8; i++)
    bytes += all[i] ? (int)strlen(all[i]) : 0;
  for (int i = 0; i < 8; i++)
    free(all[i]);
  return bytes;
}

// Through the larger array that `realloc` made, by a function that owns.
static int grown(int n) {
  struct item **all = NULL;
  size_t used = 0, cap = 0;
  for (int i = 0; i < n; i++) {
    if (used == cap) {
      size_t want = cap ? cap * 2 : 4;
      struct item **more = realloc(all, want * sizeof *more);
      if (!more)
        break;
      all = more;
      cap = want;
    }
    struct item *it = calloc(1, sizeof *it);
    if (!it)
      break;
    it->v = i;
    all[used++] = it;
  }
  int sum = 0;
  for (size_t i = 0; i < used; i++)
    sum += all[i]->v;
  for (size_t i = 0; i < used; i++)
    item_free(all[i]);
  free(all);
  return sum;
}

// Released through a local.
static int through(int n) {
  char **all = calloc((size_t)n, sizeof *all);
  int bytes = 0;
  if (!all)
    return -1;
  for (int i = 0; i < n; i++)
    all[i] = strdup("xy");
  for (int i = 0; i < n; i++) {
    char *one = all[i];
    bytes += one ? (int)strlen(one) : 0;
    free(one);
  }
  free(all);
  return bytes;
}

// Borrows: the elements are the caller's.
static int largest(const struct item *const *in, int n) {
  const struct item **sorted = malloc((size_t)n * sizeof *sorted);
  if (!sorted)
    return -1;
  for (int i = 0; i < n; i++)
    sorted[i] = in[i];
  int v = sorted[0]->v;
  for (int i = 1; i < n; i++)
    if (sorted[i]->v > v)
      v = sorted[i]->v;
  free(sorted);
  return v;
}

int main(void) {
  const struct item a = {NULL, 3}, b = {NULL, 5};
  const struct item *const both[] = {&a, &b};
  // OUT: 9 24 190 6 5
  printf("%d %d %d %d %d\n", lines(3), fixed(), grown(20), through(3),
         largest(both, 2));
  return 0;
}
#else
// The element is read after it was released.
int again(void) {
  char *all[8] = {0};
  for (int i = 0; i < 8; i++)
    all[i] = strdup("abc");
  for (int i = 0; i < 8; i++)
    // CHECK: [[#@LINE+1]]:10: error: 'all[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]
    free(all[i]);
  return all[0] ? 1 : 0;
}

// So may something that kept the array's address.
int kept(void) {
  char *all[8] = {0};
  char **at = all;
  for (int i = 0; i < 8; i++)
    all[i] = strdup("abc");
  for (int i = 0; i < 8; i++)
    free(all[i]);
  // CHECK: [[#@LINE+1]]:11: error: 'at' points into what 'all[...]' owned before it was released by 'free' [weavec-safe:stale-borrow]
  return *at ? 1 : 0;
  // CHECK: [[#@LINE-3]]:10: error: 'all[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]
}

// The elements of an array of the caller's own are not the array's.
void borrowed(struct item *const *in, int n) {
  struct item **all = malloc((size_t)n * sizeof *all);
  if (!all)
    return;
  for (int i = 0; i < n; i++)
    // CHECK: [[#@LINE+1]]:{{[0-9]+}}: error: {{.*}}[weavec-safe:owner-source]
    all[i] = in[i];
  for (int i = 0; i < n; i++)
    item_free(all[i]);
  free(all);
}
#endif
