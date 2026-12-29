// RFC 0043 amendment 211: an owner in a struct that gave its block up is null
// when a function of the file is given the struct to fill it again, so that
// what it leaves alone is freed once.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t.fast
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t.plain
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-checks=verify %s -o %t.verify
// RUN: %t.fast | FileCheck %s
// RUN: %t.plain | FileCheck %s
// RUN: %t.verify | FileCheck %s
// RUN: not --crash %t.plain past 2>&1 | FileCheck %s --check-prefix=PAST
// CHECK: again again again again again again done
// PAST: weavec: null-dereference at {{.*}}filled-struct.c:[[@LINE+50]]
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <weavec.h>
struct job { int due; char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name; };
struct two { int x; struct job a, b; };
static int left;
__attribute__((noinline)) static bool pop(struct job *out) {
  if (left-- <= 0)
    return false;
  out->name = strdup("again");
  return true;
}
__attribute__((noinline)) static bool popp(char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED *out) {
  if (left-- <= 0)
    return false;
  *out = strdup("again");
  return true;
}
static void run(int count) {
  struct two t = {0};
  char *name;
  left = count;
  while (pop(&t.b)) {
    printf("%s ", t.b.name);
    free(t.b.name);
  }
  left = count;
  while (popp(&name)) {
    printf("%s ", name);
    free(name);
  }
  left = 1;
  popp(&name);
  free(name);
  popp(&name);
  free(name);
  pop(&t.b);
  free(t.b.name);
  pop(&t.b);
  free(t.b.name);
  puts("done");
}
static void past(void) {
  struct job j = {0};
  left = 1;
  while (pop(&j))
    free(j.name);
  printf("%c\n", j.name[0]);
}
int main(int argc, char **argv) {
  if (argc > 1)
    past();
  else
    run(3);
  return 0;
}
