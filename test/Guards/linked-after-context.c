// RFC 0043, amendment 300: a node that was given to another file as a `void *`
// is linked afterwards, and the program compares its link with null.
//
// RUN: split-file %s %t
// RUN: %weavec_cc -O2 -fweavec-safe %t/a.c %t/b.c -o %t/a
// RUN: %t/a | FileCheck %s
// RUN: not --crash %t/a set 2>&1 | FileCheck %s --check-prefix=SET
// RUN: %weavec_cc -fweavec-safe %t/a.c %t/b.c -o %t/plain
// RUN: %t/plain | FileCheck %s
// RUN: not --crash %t/plain set 2>&1 | FileCheck %s --check-prefix=SET
// CHECK: 2 1
// SET: weavec: owner-leak at {{.*}}a.c{{.*}}: 'c->next' is assigned over while it owns a block

//--- a.h
#include <stdlib.h>
#include <weavec.h>
struct conn {
  struct conn *WEAVEC_OWNED next;
  int id;
};
int watch(int fd, void *WEAVEC_ESCAPES context);

//--- b.c
#include "a.h"
int watch(int fd, void *context) {
  if (fd > 10) {
    struct conn *c = context;
    c->next = calloc(1, sizeof *c);
  }
  return fd;
}

//--- a.c
#include "a.h"
#include <stdio.h>
struct server {
  struct conn *WEAVEC_OWNED conns;
};
static void incoming(struct server *server, int fd) {
  struct conn *c = calloc(1, sizeof *c);
  if (!c)
    return;
  c->id = watch(fd, c);
  c->next = server->conns;
  server->conns = c;
}
int main(int argc, char **argv) {
  (void)argv;
  struct server s = {0};
  incoming(&s, 1);
  incoming(&s, argc * 10 - 8 - (argc == 2));
  for (struct conn *c = s.conns; c; c = c->next)
    printf("%d%s", c->id, c->next ? " " : "\n");
  while (s.conns) {
    struct conn *next = s.conns->next;
    s.conns->next = NULL;
    free(s.conns);
    s.conns = next;
  }
}
