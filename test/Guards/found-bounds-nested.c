// RFC 0056, amendment 58: arrays in the elements of an array member, and in a
// tagged union, seen from a file that knows nothing of them.
// RUN: split-file %s %t
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -I %t %t/main.c %t/ends.c -o %t/fast
// RUN: %t/fast | FileCheck %t/main.c
// RUN: %weavec_cc -std=gnu17 -O0 -fweavec-safe -I %t %t/main.c %t/ends.c -o %t/checked
// RUN: %t/checked | FileCheck %t/main.c
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -DPAST -I %t %t/main.c %t/ends.c -o %t/past
// RUN: not --crash %t/past 2>&1 | FileCheck --check-prefix=PAST %t/main.c
// RUN: %weavec_cc -std=gnu17 -O2 -fweavec-safe -DCELLS -I %t %t/main.c %t/ends.c -o %t/cells
// RUN: not --crash %t/cells 2>&1 | FileCheck --check-prefix=CELLS %t/main.c

//--- nested.h
#include <weavec.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct cell { int v; const char *label; };
struct row { char name[16]; int marks[8]; const char *words[3]; struct cell cells[4]; int n; };
struct sheet { int k; struct row rows[3]; };
struct value { int kind; union { const char *text WEAVEC_WHEN(1); char own[24] WEAVEC_WHEN(2); } as WEAVEC_TAGGED_BY(kind); };
int length(const char *p);
int sum(const int *p, int n);
int cells(const struct cell *p, int n);
void fill(char *p, int n);

//--- main.c
#include "nested.h"
int main(void) {
  struct sheet *s = calloc(1, sizeof *s);
  if (!s) return 1;
  struct row *r = &s->rows[1];
  strcpy(r->name, "ToDo");
  for (int i = 0; i < 8; i++) r->marks[i] = i;
  for (int i = 0; i < 4; i++) { r->cells[i].v = i; r->cells[i].label = "xy"; }
  // CHECK: 4
  printf("%d\n", length(r->name));
  // CHECK: 28
  printf("%d\n", sum(r->marks, 8));
  // CHECK: 14
  printf("%d\n", cells(r->cells, 4));
  // CHECK: 9
  printf("%d\n", cells(&r->cells[2], 2));
  struct value v = { .kind = 2 };
  snprintf(v.as.own, sizeof v.as.own, "own text");
  // CHECK: 8
  printf("%d\n", length(v.as.own));
  fill(r->name, 16);
  // CHECK: 28
  printf("%d\n", sum(r->marks, 8));
  fflush(stdout);
#ifdef PAST
  // PAST: weavec: pointer-out-of-bounds at {{.*}}ends.c:{{.*}}: write of 1 bytes
  fill(r->name, 17);
#endif
#ifdef CELLS
  // CELLS: weavec: pointer-out-of-bounds at {{.*}}ends.c:{{.*}}: read of 4 bytes
  printf("%d\n", cells(r->cells, 5));
#endif
  free(s);
}

//--- ends.c
#include "nested.h"
int length(const char *p) { int n = 0; while (*p) { ++p; ++n; } return n; }
int sum(const int *p, int n) { int s = 0; for (int i = 0; i < n; i++) s += p[i]; return s; }
int cells(const struct cell *p, int n) { int s = 0; for (int i = 0; i < n; i++) s += p[i].v + (int)strlen(p[i].label); return s; }
void fill(char *p, int n) { for (int i = 0; i < n; i++) p[i] = 'a'; }
