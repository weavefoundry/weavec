// RFC 0043 amendment 123: flags and tests that do not say what they seem to.
// RUN: not %weavec_cc -ferror-limit=0 -fweavec-safe -fsyntax-only %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <weavec.h>
struct n { struct n *WEAVEC_OWNED next; struct n *prev; int v; int f; };
struct l { struct n *WEAVEC_OWNED head; int flag; };
int use(const char *s);
void touch(struct l *l);
void set(bool *b);
// flag set on the wrong side
void x1(struct l *l, bool front) {
  struct n *x = calloc(1, sizeof *x);
  if (!x) return;
  bool added = true;
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'l->head->next' may still own its block when 'l->head' is released [weavec-safe:owner-leak]
  if (front) { free(l->head); l->head = x; added = false; }
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'x' is used after it may have been moved into 'l->head' [weavec-safe:owner-moved]
  if (!added) free(x);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'x' goes out of scope while it may still own its block, when 'front' is false [weavec-safe:owner-leak]
}
// flag changed between
void x2(int k) {
  char *a = malloc(10);
  if (!a) return;
  if (k == 3) free(a);
  k = use("a");
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' is used after it may have been released by 'free' [weavec-safe:owner-moved]
  if (k != 3) free(a);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' goes out of scope while it may still own its block, when 'k == 3' is false [weavec-safe:owner-leak]
}
// flag in memory, changed by a call
void x3(struct l *l) {
  char *a = malloc(10);
  if (!a) return;
  if (l->flag) free(a);
  touch(l);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' is used after it may have been released by 'free' [weavec-safe:owner-moved]
  if (!l->flag) free(a);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' goes out of scope while it may still own its block, when 'l->flag' is 0 [weavec-safe:owner-leak]
}
// flag's address is given away
void x4(void) {
  char *a = malloc(10);
  bool done = false;
  if (!a) return;
  if (use("x")) { free(a); done = true; }
  set(&done);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' is used after it may have been released by 'free' [weavec-safe:owner-moved]
  if (!done) free(a);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' goes out of scope while it may still own its block, when 'use("x")' is 0 [weavec-safe:owner-leak]
}
// memory flag, changed through another pointer
void x5(struct l *l, struct l *m) {
  char *a = malloc(10);
  if (!a) return;
  if (l->flag) free(a);
  m->flag = 1;
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' is used after it may have been released by 'free' [weavec-safe:owner-moved]
  if (!l->flag) free(a);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' goes out of scope while it may still own its block, when 'l->flag' is 0 [weavec-safe:owner-leak]
}
// loop: freed in one round, used in the next
void x6(int n) {
  char *a = malloc(10);
  if (!a) return;
  bool freed = false;
  for (int i = 0; i < n; i++) {
    if (i == 2) { free(a); freed = false; }
    // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' is used after it was released by 'free' [weavec-safe:owner-moved]
    if (!freed) a[0] = 1;
  }
  if (!freed) free(a);
}
// narrowing
void x7(int k) {
  char *a = malloc(10);
  if (!a) return;
  int big = 256;
  unsigned char c = big;
  if (c) free(a);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' goes out of scope while it may still own its block, when 'c' is 0 [weavec-safe:owner-leak]
}
// comparison signedness
void x8(void) {
  char *a = malloc(10);
  if (!a) return;
  int s = -1;
  unsigned u = 1;
  if (s < u) free(a);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' goes out of scope while it may still own its block, when 's < u' is false [weavec-safe:owner-leak]
}
// compound assignment
void x9(void) {
  char *a = malloc(10);
  if (!a) return;
  int s = 1;
  s &= 2;
  if (s) free(a);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' goes out of scope while it may still own its block, when 's' is 0 [weavec-safe:owner-leak]
}
void x10(int m) {
  char *a = malloc(10);
  if (!a) return;
  if (m == 1) free(a);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' is used after it may have been released by 'free' [weavec-safe:owner-moved]
  if (m == 2) free(a);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' goes out of scope while it may still own its block, when 'm == 1' is false [weavec-safe:owner-leak]
}
void x11(int *p, int *q) {
  char *a = malloc(10);
  if (!a) return;
  if (*p) free(a);
  *q = 1;
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' is used after it may have been released by 'free' [weavec-safe:owner-moved]
  if (!*p) free(a);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' goes out of scope while it may still own its block, when '*p' is 0 [weavec-safe:owner-leak]
}
static int g;
void x12(void) {
  char *a = malloc(10);
  if (!a) return;
  if (g) free(a);
  use("q");
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' is used after it may have been released by 'free' [weavec-safe:owner-moved]
  if (!g) free(a);
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' goes out of scope while it may still own its block, when 'g' is 0 [weavec-safe:owner-leak]
}
void x13(int k) {
  char *a = malloc(10);
  if (!a) return;
  if (k == 3) free(a);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' is used after it may have been released by 'free' [weavec-safe:owner-moved]
  a[1] = 1;
  if (k != 3) free(a);
}
void x14(int n) {
  char *a = malloc(10);
  if (!a) return;
  bool own = true;
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' is used after it may have been released by 'free' [weavec-safe:owner-moved]
  while (n--) { if (own) { free(a); } }
// CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' goes out of scope while it may still own its block, when 'a' is not null [weavec-safe:owner-leak]
}
void x15(unsigned char k) {
  char *a = malloc(10);
  if (!a) return;
  if (k < 200) free(a);
  // CHECK-DAG: [[@LINE+1]]:{{[0-9]+}}: error: 'a' is used after it was released by 'free' [weavec-safe:owner-moved]
  if (k < 201) a[0] = 0;
  if (k >= 200) free(a);
}
