// A function of the file is given the node that a cursor stands at, and its
// link is compared with null when it is released (RFC 0043, amendment 368).
// RUN: %weavec_cc -std=gnu17 -O2 -g -fweavec-safe %s -o %t
// RUN: not --crash %t 2>&1 | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct conn {
  int id;
  struct conn *WEAVEC_OWNED next;
} conn;
typedef struct pool {
  conn *WEAVEC_OWNED idle;
  int n;
} pool;
static void cf(conn *WEAVEC_OWNED c) { free(c); }
void l2(pool *p) {
  conn **at = &p->idle;
  while (*at && (*at)->next)
    at = &(*at)->next;
  if (*at) {
    cf(*at);
    *at = NULL;
  }
}
/* Ends at a node whose id is 0. */
void b1(pool *p) {
  conn **at = &p->idle;
  while (*at && (*at)->id)
    at = &(*at)->next;
  if (*at) {
    cf(*at);
    *at = NULL;
  }
}
static void add(pool *p, int id) {
  conn *c = calloc(1, sizeof *c);
  if (!c)
    return;
  c->id = id;
  c->next = p->idle;
  p->idle = c;
}
int main(void) {
  pool p = {0};
  add(&p, 1);
  add(&p, 3);
  add(&p, 2);
  l2(&p);
  printf("%d %d\n", p.idle->id, p.idle->next->id);
  fflush(stdout);
  b1(&p);
  puts("none");
  fflush(stdout);
  add(&p, 0);
  add(&p, 7);
  b1(&p);
  puts("y");
  while (p.idle) {
    conn *c = p.idle;
    p.idle = c->next;
    c->next = NULL;
    cf(c);
  }
  return 0;
}

// CHECK: 2 3
// CHECK: none
// CHECK: weavec: owner-leak at {{.*}}released-at-cursor.c:16{{(:[0-9]+)?}}: 'c' is released while 'c->next' owns a block
