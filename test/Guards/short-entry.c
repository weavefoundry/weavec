// RFC 0042 amendment 28: a directory entry is only as long as its name, so a
// pointer to one is not checked for the whole struct: each access is, in the
// last entry of the C library's buffer and in one that code that is not safe
// made too small.
// RUN: rm -rf %t.d && mkdir %t.d
// RUN: %weavec_cc -O0 -fweavec-safe -D_GNU_SOURCE %s -o %t.0
// RUN: %weavec_cc -O2 -fweavec-safe -D_GNU_SOURCE %s -o %t.2
// RUN: %weavec_cc -O2 -fweavec-safe -fweavec-safe-checks=full -D_GNU_SOURCE %s -o %t.full
// RUN: %t.0 %t.d make | FileCheck %s
// RUN: %t.2 %t.d | FileCheck %s
// RUN: %t.full %t.d | FileCheck %s
// RUN: rm -rf %t.d
// RUN: not --crash %t.0 short 2>&1 | FileCheck %s --check-prefix=SHORT
// RUN: not --crash %t.2 short 2>&1 | FileCheck %s --check-prefix=SHORT
// RUN: not --crash %t.full short 2>&1 | FileCheck %s --check-prefix=SHORT
// CHECK: 1500
#include <dirent.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct walk {
  struct dirent *last;
  int seen;
};

__attribute__((noinline)) static int hidden(const struct dirent *e) {
  // SHORT: weavec: heap-buffer-overflow at {{.*}}short-entry.c:[[@LINE+1]]:{{[0-9]+}}: read of 1 bytes at
  return e->d_name[0] == '.';
}
__attribute__((noinline)) static struct dirent *next(DIR *d, struct walk *w) {
  struct dirent *e = readdir(d);
  w->last = e;
  if (e != NULL && !hidden(e) && w->last->d_name[1] != 0)
    ++w->seen;
  return e;
}

WEAVEC_GUARDED static void make(const char *directory) {
  for (int i = 0; i < 1500; ++i) {
    char path[4096];
    snprintf(path, sizeof path, "%s/f%d", directory, i);
    FILE *file = fopen(path, "w");
    if (file != NULL)
      fclose(file);
  }
}
WEAVEC_GUARDED static int made_short(void) {
  struct dirent *e = malloc(offsetof(struct dirent, d_name));
  int result = hidden(e);
  free(e);
  return result;
}

int main(int argc, char **argv) {
  if (argc < 2)
    return 1;
  if (strcmp(argv[1], "short") == 0)
    return made_short();
  if (argc > 2)
    make(argv[1]);
  DIR *d = opendir(argv[1]);
  if (d == NULL)
    return 1;
  struct walk w = {0};
  while (next(d, &w) != NULL)
    ;
  closedir(d);
  printf("%d\n", w.seen);
  return 0;
}
