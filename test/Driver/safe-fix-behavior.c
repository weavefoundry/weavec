// RFC 0061 amendment 35: what the fixer writes with certainty, or as likely,
// does not change what the program does. A slot is not cleared before a loop
// that reads it through another pointer, and a flag that the function is given
// is not the owner's being null.
// RUN: rm -rf %t && mkdir -p %t && cp %s %t/f.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix f.c | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/f.c
// RUN: %weavec_cc -O2 %s -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O2 %t/f.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before,
// OUT: {{^}}b c 2 3{{$}}
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct info {
  char *name;
  int drop;
};
static struct info *info_new(const char *name, int drop) {
  struct info *made = malloc(sizeof *made);
  if (!made)
    abort();
  made->name = strdup(name);
  made->drop = drop;
  return made;
}
static void info_free(struct info *i) {
  free(i->name);
  free(i);
}

// CHECK-LABEL: static void prune(
// CHECK: {{^}}      xp = *dir;{{$}}
// CHECK-NEXT: {{^}}      for (p = dir; *p; p++)
static void prune(struct info **dir) {
  struct info *xp, **p;
  while (*dir) {
    if ((*dir)->drop) {
      xp = *dir;
      for (p = dir; *p; p++)
        *p = *(p + 1);
      info_free(xp);
      continue;
    }
    dir++;
  }
}

static struct info **list(int n) {
  struct info **made = calloc((size_t)n + 1, sizeof *made);
  if (!made)
    abort();
  for (int i = 0; i < n; i++)
    made[i] = info_new((const char *[]){"a", "b", "c"}[i % 3], i % 3 == 0);
  return made;
}

// CHECK-LABEL: static int count(
// CHECK: {{^}}    if (more){{$}}
static int count(int more) {
  int found = 0;
  struct info **dir = NULL;
  for (int turn = 0; turn < 1; turn++) {
    if (more)
      dir = list(3);
    else
      dir = list(2);
    while (dir[found])
      found++;
    if (dir) {
      for (int i = 0; dir[i]; i++)
        info_free(dir[i]);
      free(dir);
      dir = NULL;
    }
  }
  return found;
}

int main(void) {
  struct info **dir = list(3);
  prune(dir);
  printf("%s %s ", dir[0]->name, dir[1]->name);
  printf("%d %d\n", count(0), count(1));
  for (int i = 0; dir[i]; i++)
    info_free(dir[i]);
  free(dir);
  return 0;
}
