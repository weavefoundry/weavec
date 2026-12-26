// A node of <weavec/queue.h> is taken out of the place whose address it keeps,
// and the program tests that the place owns it (RFC 0043, amendment 151).
// RUN: %weavec_cc -O2 -g -fweavec-safe %s -o %t && %t 2>&1 | FileCheck %s --check-prefix=FINE
// RUN: not --crash %t elsewhere 2>&1 | FileCheck %s
// RUN: not --crash %t twice 2>&1 | FileCheck %s --check-prefix=TWICE
// RUN: %weavec_cc -O0 -fweavec-safe %s -o %t && not --crash %t elsewhere 2>&1 | FileCheck %s
// FINE: before
// FINE-NEXT: after
// CHECK: before
// CHECK-NEXT: weavec: owner-leak at {{.*}}queue-elsewhere.c:[[#LINE:]]{{(:27)?}}: 't' is taken out of '*(t)->link.tqe_at', which owns no block
// TWICE: before
// TWICE-NEXT: weavec: {{null-dereference|memory-fault}} at
// TWICE-NOT: after
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec/queue.h>

struct task {
  int id;
  TAILQ_ENTRY(task) link;
};
TAILQ_HEAD(tasks, task);
struct conn {
  int id;
  LIST_ENTRY(conn) link;
};
LIST_HEAD(conns, conn);

static struct tasks ready = TAILQ_HEAD_INITIALIZER(ready);
static struct tasks waiting = TAILQ_HEAD_INITIALIZER(waiting);
static struct conns open_ones = LIST_HEAD_INITIALIZER(open_ones);

static void add_task(int id) {
  struct task *t = calloc(1, sizeof *t);
  if (t == NULL)
    abort();
  t->id = id;
  TAILQ_INSERT_TAIL(&ready, t, link);
}
static void add_conn(int id) {
  struct conn *c = calloc(1, sizeof *c);
  if (c == NULL)
    abort();
  c->id = id;
  LIST_INSERT_HEAD(&open_ones, c, link);
}

int main(int argc, char **argv) {
  const char *what = argc > 1 ? argv[1] : "";
  add_task(1);
  add_task(2);
  add_conn(1);
  add_conn(2);
  struct task *t = TAILQ_FIRST(&ready);
  struct conn *c = LIST_FIRST(&open_ones);
  if (t == NULL || c == NULL)
    abort();
  // Its address is of a list that it is not in.
  if (strcmp(what, "elsewhere") == 0)
    t->link.tqe_at = &waiting.tqh_first;
  // It was taken out before.
  if (strcmp(what, "twice") == 0) {
    LIST_REMOVE(c, link);
    LIST_INSERT_HEAD(&open_ones, c, link);
    c->link.le_prev = NULL;
  }
  puts("before");
  fflush(stdout);
  TAILQ_REMOVE(&ready, t, link);
  free(t);
  LIST_REMOVE(c, link);
  free(c);
  puts("after");
}
