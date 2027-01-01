// RFC 0041 amendment 50: the rules read each of these in one form, and the
// code does what the program says: loops that count with a 'while', locals
// that get their value late, tests that a local keeps, commas, and the blocks
// of macros.
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.0
// RUN: %t.0 | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.2
// RUN: %t.2 | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full %s -o %t.f
// RUN: %t.f | FileCheck %s
// RUN: not --crash %t.0 7 2>&1 | FileCheck %s --check-prefix=OUTSIDE
// RUN: not --crash %t.2 7 2>&1 | FileCheck %s --check-prefix=OUTSIDE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct table {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at;
  int n;
};
#define ADD(t, s)                                                              \
  do {                                                                         \
    int put = 0;                                                               \
    for (put = 0; put < (t)->n && (t)->at[put]; put++)                         \
      ;                                                                        \
    if (put < (t)->n)                                                          \
      (t)->at[put] = strdup(s);                                                \
  } while (0)

static int steps;
static int next_step(void) { return ++steps; }

static struct table *WEAVEC_OWNED make(int n) {
  struct table *t;
  int failed;
  t = calloc(1, sizeof *t);
  if (!t)
    abort();
  (*t).at = calloc((size_t)n, sizeof *t->at);
  failed = (*t).at == NULL ? 1 : 0;
  if (failed)
    abort();
  (*t).n = n;
  return t;
}
static void drop(struct table *WEAVEC_OWNED t) {
  int i, released = 0;
  i = 0;
  while (i < t->n) {
    released += t->at[i] != NULL;
    i = i + 1;
  }
  i = 0;
  while (i < t->n) {
    free((void *)t->at[i]);
    ++i;
  }
  free(t->at), free(t);
  printf("released %d, i is %d\n", released, i);
}

int main(int argc, char **argv) {
  struct table *t = make(3);
  int i, sum = 0, first, second;
  if (argc > 5)
    ;
  else
    ADD(t, "one");
  ADD(t, "two");

  // The step of a loop that 'continue' skips is the program's.
  i = 0;
  while (i < 10) {
    if (i == 4) {
      i += 3;
      continue;
    }
    sum += i;
    i++;
  }
  // CHECK: sum 30, i is 10
  printf("sum %d, i is %d\n", sum, i);

  // One value after the other, in the order of the program.
  first = next_step(), second = next_step();
  const int third = next_step();
  printf("%d %d %d\n", first, second, third);
  // CHECK: 1 2 3
  {
    int down = 3;
    while (down > 0) {
      printf("%d;", down);
      down -= 1;
    }
    printf("%d\n", down);
  }
  // CHECK: 3;2;1;0
  int again = 0;
  do
    again++;
  while (again < 3);
  printf("again %d\n", again);
  // CHECK: again 3

  i = argc > 1 ? atoi(argv[1]) : 0;
  const char *s = t->at[i];
  // OUTSIDE: weavec: pointer-out-of-bounds at {{.*}}spellings.c:[[@LINE-1]]:
  printf("%s\n", s ? s : "none");
  // CHECK: one
  drop(t);
  // CHECK: released 2, i is 3
  return 0;
}
