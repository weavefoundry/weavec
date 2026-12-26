// Heap blocks that nothing points to when the program ends (RFC 0065).
// RUN: %weavec_cc -g -O1 -fno-inline %s -o %t -lpthread
// RUN: %t few
// RUN: not env WEAVEC_RT_LEAKS=1 %t few 2>&1 | FileCheck %s --check-prefix=FEW
// RUN: env WEAVEC_RT_LEAKS=1 %t none 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: env WEAVEC_RT_LEAKS=1 %t ignored 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: not env WEAVEC_RT_LEAKS=1 %t list 2>&1 | FileCheck %s --check-prefix=LIST
// RUN: not env WEAVEC_RT_LEAKS=1 %t ring 2>&1 | FileCheck %s --check-prefix=RING
// RUN: not env WEAVEC_RT_LEAKS=1 %t huge 2>&1 | FileCheck %s --check-prefix=HUGE
// RUN: env WEAVEC_RT_LEAKS=1 %t thread 2>&1 | FileCheck %s --check-prefix=NONE
// RUN: %t now 2>&1 | FileCheck %s --check-prefix=NOW
// RUN: not env WEAVEC_RT_LEAKS=1 WEAVEC_RT_REPORT_FORMAT=json %t list 2>&1 | FileCheck %s --check-prefix=JSON
#include <pthread.h>
#include <sanitizer/lsan_interface.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

struct node {
  struct node *next;
  char *name;
};

static struct node *kept;
static char *volatile sink;

static struct node *node_new(struct node *next, const char *name) {
  struct node *n = malloc(sizeof *n);
  if (!n)
    abort();
  n->next = next;
  n->name = strdup(name);
  return n;
}

// Leaves nothing of the pointers that a call had on the stack.
static void forget(void) {
  char wide[1 << 16];
  memset(wide, 0, sizeof wide);
  sink = wide;
  sink = NULL;
}

static void few(void) {
  for (int i = 0; i < 3; i++)
    sink = malloc(10);
}
static void list(void) {
  struct node *n = NULL;
  for (int i = 0; i < 4; i++)
    n = node_new(n, "abc");
}
static void ring(void) {
  struct node *a = node_new(NULL, "a");
  a->next = node_new(a, "b");
}
// (Not of 4 GB: a pair of small numbers can look like a pointer into that.)
// (Several: the address of the last may be left on the stack.)
static void huge(void) {
  for (int i = 0; i < 4; i++)
    sink = malloc((size_t)1 << 22);
}
static void ignored(void) {
  struct node *a = node_new(NULL, "a");
  a->next = node_new(a, "b");
  __lsan_ignore_object(a);
  __lsan_disable();
  sink = malloc(20);
  __lsan_enable();
}

// A thread that runs when the program ends holds its blocks, in a local and in
// a variable of its own.
static _Thread_local struct node *own;
static int ready[2];
static void *hold(void *none) {
  struct node *volatile mine = node_new(NULL, "a");
  own = node_new(NULL, "b");
  if (write(ready[1], "x", 1) == 1)
    for (;;)
      pause();
  return mine;
}
static void thread(void) {
  pthread_t t;
  char c;
  if (pipe(ready) != 0 || pthread_create(&t, NULL, hold, NULL) != 0 ||
      read(ready[0], &c, 1) != 1)
    abort();
}

int main(int argc, char **argv) {
  const char *what = argc > 1 ? argv[1] : "";
  kept = node_new(node_new(NULL, "one"), "two");
  if (strcmp(what, "few") == 0)
    few();
  else if (strcmp(what, "list") == 0)
    list();
  else if (strcmp(what, "ring") == 0)
    ring();
  else if (strcmp(what, "huge") == 0)
    huge();
  else if (strcmp(what, "ignored") == 0)
    ignored();
  else if (strcmp(what, "thread") == 0)
    thread();
  else if (strcmp(what, "now") == 0) {
    few();
    sink = NULL;
    forget();
    // The program goes on, and is not checked again when it ends.
    printf("found: %d\n", __lsan_do_recoverable_leak_check());
    fflush(stdout);
  }
  sink = NULL;
  forget();
  puts("the output is written");
  return 0;
}

// FEW: the output is written
// FEW-NEXT: weavec: leak at {{.*}}leaks.c:[[#@LINE-76]]{{(:12)?}}: 3 blocks (30 bytes) of type 'char' are never released
// FEW-NEXT: #0 {{.*}} in few {{.*}}leaks.c
// FEW: weavec: summary: leak at {{.*}}leaks.c:{{.*}} in few (thread T0
// FEW-NEXT: weavec: 3 blocks (30 bytes) leaked, from 1 place

// NONE-NOT: weavec
// NONE: the output is written
// NONE-NOT: weavec

// LIST: weavec: leak at {{.*}}leaks.c:{{.*}}: 1 block (16 bytes) of type 'struct node' is never released, and 7 blocks (64 bytes) that only it points to
// LIST: in node_new
// LIST: in list
// LIST: weavec: 8 blocks (80 bytes) leaked, from 1 place

// RING: weavec: leak at {{.*}}leaks.c:{{.*}}: 1 block (16 bytes) of type 'struct node' is never released, and 3 blocks (20 bytes) that only it points to
// RING: weavec: 4 blocks (36 bytes) leaked, from 1 place

// HUGE: weavec: leak at {{.*}}: {{[34]}} blocks ({{12582912|16777216}} bytes) of type 'char' {{.*}}never released
// HUGE: in huge

// NOW: weavec: 3 blocks (30 bytes) leaked, from 1 place
// NOW-NEXT: found: 1
// NOW-NEXT: the output is written
// NOW-NOT: weavec

// JSON: {"weavec":{{[0-9]+}},"kind":"leak","proven":false,"site":{"file":"{{.*}}leaks.c","line":{{[0-9]+}},{{.*}}"leak":{"blocks":1,"bytes":16,"below":7,"belowBytes":64,"type":"struct node"}
