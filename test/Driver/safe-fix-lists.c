// A project's own copy of <sys/queue.h>: 'weavec fix' includes the lists of
// WeaveC in its place, where a node that they own is the error (RFC 0043,
// amendment 151). A file with no such error keeps its include.
// RUN: rm -rf %t && split-file %s %t
// RUN: not %weavec_cc -fsyntax-only -fweavec-safe %t/jobs.c 2>&1 | FileCheck %s --check-prefix=ERROR
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . -- -std=gnu11 | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --check-prefix=JOBS < %t/jobs.c
// RUN: FileCheck %s --check-prefix=MARKS < %t/marks.c
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec check . -- -std=gnu11
// RUN: %weavec_cc -std=gnu11 -O2 -fweavec-safe %t/jobs.c %t/marks.c -o %t/jobs && %t/jobs | FileCheck %s --check-prefix=OUT
// ERROR: fix (likely): include <weavec/queue.h> in place of "compat/queue.h"; its lists own their nodes, and '{{[a-z]+}}' is one
// FIX: errors before, 0 after
// JOBS: #include <weavec/queue.h>
// JOBS-NOT: compat/queue.h
// MARKS: #include "compat/queue.h"
// OUT: 0 1 2
// OUT-NEXT: 7
//--- compat/queue.h
#ifndef COMPAT_QUEUE_H
#define COMPAT_QUEUE_H
#define TAILQ_HEAD(name, type)                                                 \
  struct name {                                                                \
    struct type *tqh_first;                                                    \
    struct type **tqh_last;                                                    \
  }
#define TAILQ_ENTRY(type)                                                      \
  struct {                                                                     \
    struct type *tqe_next;                                                     \
    struct type **tqe_prev;                                                    \
  }
#define TAILQ_FIRST(head) ((head)->tqh_first)
#define TAILQ_INIT(head)                                                       \
  do {                                                                         \
    (head)->tqh_first = NULL;                                                  \
    (head)->tqh_last = &(head)->tqh_first;                                     \
  } while (0)
#define TAILQ_INSERT_TAIL(head, elm, field)                                    \
  do {                                                                         \
    (elm)->field.tqe_next = NULL;                                              \
    (elm)->field.tqe_prev = (head)->tqh_last;                                  \
    *(head)->tqh_last = (elm);                                                 \
    (head)->tqh_last = &(elm)->field.tqe_next;                                 \
  } while (0)
#define TAILQ_REMOVE(head, elm, field)                                         \
  do {                                                                         \
    if ((elm)->field.tqe_next != NULL)                                         \
      (elm)->field.tqe_next->field.tqe_prev = (elm)->field.tqe_prev;           \
    else                                                                       \
      (head)->tqh_last = (elm)->field.tqe_prev;                                \
    *(elm)->field.tqe_prev = (elm)->field.tqe_next;                            \
  } while (0)
#endif
//--- jobs.c
#include <stdio.h>
#include <stdlib.h>
#include "compat/queue.h"
struct job {
  int id;
  TAILQ_ENTRY(job) link;
};
TAILQ_HEAD(jobs, job);
int marked(void);
static void add(struct jobs *all, int id) {
  struct job *j = malloc(sizeof *j);
  if (j == NULL)
    abort();
  j->id = id;
  TAILQ_INSERT_TAIL(all, j, link);
}
int main(void) {
  static struct jobs all;
  TAILQ_INIT(&all);
  for (int i = 0; i < 3; i++)
    add(&all, i);
  struct job *j;
  while ((j = TAILQ_FIRST(&all)) != NULL) {
    TAILQ_REMOVE(&all, j, link);
    printf("%d%s", j->id, TAILQ_FIRST(&all) != NULL ? " " : "\n");
    free(j);
  }
  printf("%d\n", marked());
}
//--- marks.c
#include <stddef.h>
#include "compat/queue.h"
int marked(void);
int marked(void) { return 7; }
