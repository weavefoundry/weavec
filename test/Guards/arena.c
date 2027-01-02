// RFC 0066 §5: what <weavec/arena.h> makes, in each mode: objects of one site
// share arrays, and each array and string is a block of its own.
// RUN: %weavec_cc -fweavec-safe -O2 -o %t %s && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -fweavec-safe -O0 -o %t %s && env WEAVEC_RT_LEAKS=1 %t | FileCheck %s
// RUN: %weavec_cc -fweavec-safe -fweavec-safe-checks=full -O2 -o %t %s && %t | FileCheck %s
// RUN: %weavec_cc -fweavec-safe -fweavec-checks=verify -O2 -o %t %s && %t | FileCheck %s
// RUN: %weavec_cc -O2 -o %t %s && %t | FileCheck %s
// RUN: not --crash %t over 2>&1 | FileCheck %s --check-prefix=GUARD
// RUN: %weavec_cc -fweavec-safe -O2 -o %t %s
// RUN: not --crash %t over 2>&1 | FileCheck %s --check-prefix=OVER
// RUN: not --crash %t stale 2>&1 | FileCheck %s --check-prefix=STALE
// CHECK: 2000 names, 7 of 's5', sum 45, 100 large
// CHECK-NEXT: empty 1
// GUARD: heap-buffer-overflow at {{.*}}arena.c
// OVER: pointer-out-of-bounds at {{.*}}arena.c
// STALE: heap-use-after-free at {{.*}}arena.c
#include <stdio.h>

#include <weavec/arena.h>

struct name {
  const char *text;
  int uses;
  struct name *next;
};
struct large {
  char bytes[100000];
};
static struct name *kept;

static struct name *find(struct name *names, const char *text) {
  for (struct name *n = names; n; n = n->next)
    if (strcmp(n->text, text) == 0)
      return n;
  return NULL;
}
static int last(const int *WEAVEC_COUNTED_BY(n) values, int n) {
  return values[n - 1];
}

int main(int argc, char **argv) {
  struct weavec_arena a = {0};
  struct name *names = NULL;
  int made = 0;
  for (int i = 0; i < 2000; i++) {
    char text[16];
    snprintf(text, sizeof text, "s%d", i);
    struct name *n = weavec_arena_new(&a, struct name);
    n->text = weavec_arena_strdup(&a, text);
    n->next = names;
    names = n;
    made++;
  }
  struct name *five = find(names, "s5");
  if (five)
    five->uses += 7;
  int *values = weavec_arena_array(&a, int, 10);
  for (int i = 0; i < 10; i++)
    values[i] = i;
  int sum = 0;
  for (int i = 0; i < 10; i++)
    sum += values[i];
  int large = 0;
  for (int i = 0; i < 100; i++) {
    struct large *l = weavec_arena_new(&a, struct large);
    l->bytes[i] = 1;
    large += l->bytes[i] + l->bytes[99999];
  }
  printf("%d names, %d of 's5', sum %d, %d large\n", made,
         five ? five->uses : 0, sum, large);
  if (argc > 1 && strcmp(argv[1], "over") == 0)
    printf("%d\n", values[argc + 8]);
  kept = names;
  weavec_arena_free(&a);
  if (argc > 1 && strcmp(argv[1], "stale") == 0)
    printf("%d\n", kept->uses);
  kept = NULL;
  printf("empty %d\n", a.used == 0 && last((int[]){1, 2, 1}, 3));
  return 0;
}
