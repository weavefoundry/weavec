// RFC 0062, amendment 9: what an argument owns is held against a block that the
// call is given only where that block may own the argument's object.
// RUN: %weavec_cc -O2 -fweavec-safe -mllvm -weavec-print-held -c %s -o %t.o 2>&1 | FileCheck %s --check-prefix=HELD
// RUN: %weavec_cc -O0 -fweavec-safe -fweavec-safe-checks=bounds %s -o %t && %t | FileCheck %s
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct packet {
  int number;
};
struct host {
  int got;
  struct packet *WEAVEC_OWNED queue;
};
struct net {
  struct host *WEAVEC_OWNED host;
};
struct link {
  struct net *net;
};
#define OUT_OF_LINE __attribute__((noinline))

OUT_OF_LINE static struct packet *WEAVEC_OWNED make(int number) {
  struct packet *p = calloc(1, sizeof *p);
  if (!p)
    abort();
  p->number = number;
  return p;
}
OUT_OF_LINE static void input(struct host *h, struct packet *WEAVEC_OWNED p) {
  h->got += p->number;
  free(p);
}
OUT_OF_LINE static void end(const struct host *h, struct net *WEAVEC_OWNED n) {
  const struct packet *first = h->queue;
  if (n->host)
    free(n->host->queue);
  free(n->host);
  free(n);
  struct packet *other = make(9);
  if (first)
    printf("first %d\n", first->number);
  free(other);
}

// HELD-NOT: receive
// HELD-NOT: window
void trim(struct packet *p, int by);
OUT_OF_LINE static void window(struct host *h, struct packet *WEAVEC_OWNED p) {
  trim(p, h->got);
  if (h->queue) {
    free(p);
    return;
  }
  // (What takes the block does not make another pointer to it.)
  h->queue = NULL;
  h->queue = p;
}
void trim(struct packet *p, int by) { p->number -= by; }
OUT_OF_LINE static void receive(const struct link *l) {
  if (l->net->host)
    input(l->net->host, make(1));
}
// (The host is in what is given: no rule follows how 'l' leads there.)
// HELD: finish
OUT_OF_LINE static void finish(const struct link *l,
                               struct net *WEAVEC_OWNED n) {
  if (l->net->host)
    end(l->net->host, n);
  else
    abort();
}

int main(void) {
  struct net *n = calloc(1, sizeof *n);
  struct host *h = calloc(1, sizeof *h);
  if (!n || !h)
    abort();
  h->queue = make(7);
  n->host = h;
  struct link l = {.net = n};
  receive(&l);
  if (n->host)
    window(n->host, make(5));
  // CHECK: got 1
  printf("got %d\n", n->host ? n->host->got : -1);
  // CHECK: first 0
  finish(&l, n);
  return 0;
}
