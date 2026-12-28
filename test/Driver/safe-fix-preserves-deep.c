// RFC 0043, amendment 202: the function that may release what a pointer points
// into is in another file, and is called by one of this file: the note names it,
// and 'weavec fix' writes WEAVEC_PRESERVES there.
// RUN: rm -rf %t && split-file %s %t
// RUN: cd %t && not env WEAVEC_CACHE_DIR=%t/cache %weavec check . -- -std=gnu11 | FileCheck %s --check-prefix=CHECK --implicit-check-not=error:
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . -- -std=gnu11 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=OUT < %t/out.h
// CHECK: use.c:{{[0-9]+}}:{{[0-9]+}}: error: 'f' was taken from 'ld' before the call to 'split', which may release or replace what 'ld' owns
// CHECK: note: choice: declare it 'struct linker *WEAVEC_PRESERVES ld' if 'section_get' releases nothing of it ('split' calls it)
// FIX: 1 error before, 0 after
// OUT: struct section *section_get(struct linker *WEAVEC_PRESERVES ld WEAVEC_LIFETIMEBOUND, int n);
//--- out.h
#ifndef OUT_H
#define OUT_H
#include <weavec.h>
struct section {
  struct section *WEAVEC_OWNED next;
  int n;
};
struct file {
  struct file *WEAVEC_OWNED next;
  int n;
};
struct linker {
  struct section *WEAVEC_OWNED sections;
  struct file *WEAVEC_OWNED files;
};
struct section *section_get(struct linker *ld WEAVEC_LIFETIMEBOUND, int n);
#endif
//--- out.c
#include "out.h"
#include <stdlib.h>
WEAVEC_SAFE_FILE
struct section *section_get(struct linker *ld, int n) {
  for (struct section *s = ld->sections; s; s = s->next)
    if (s->n == n)
      return s;
  struct section *s = calloc(1, sizeof *s);
  if (!s)
    abort();
  s->n = n;
  s->next = ld->sections;
  ld->sections = s;
  return s;
}
//--- use.c
#include "out.h"
WEAVEC_SAFE_FILE
static void put(struct linker *ld, int n) {
  section_get(ld, n)->n++;
}
static void split(struct linker *ld, int n) {
  put(ld, n);
}
void merge(struct linker *ld) {
  for (struct file *f = ld->files; f; f = f->next)
    split(ld, f->n);
}
