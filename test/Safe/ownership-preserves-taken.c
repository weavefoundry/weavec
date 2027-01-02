// RFC 0066, amendment 9: a function that preserves what one parameter owns
// releases what it takes over.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct pkt {
  struct pkt *WEAVEC_OWNED next;
  char *WEAVEC_OWNED text;
};
struct dev {
  struct pkt *WEAVEC_OWNED txq;
  int count, limit;
};
void pkt_free(struct pkt *WEAVEC_OWNED p);
void pkt_drop(struct dev *WEAVEC_PRESERVES d, struct pkt *WEAVEC_OWNED p);
void note(struct dev *WEAVEC_PRESERVES d, int n);
void a1(struct dev *WEAVEC_PRESERVES d, struct pkt *WEAVEC_OWNED p) {
  if (d->count >= d->limit) {
    pkt_free(p);
    return;
  }
  p->next = d->txq;
  d->txq = p;
}
void a2(struct dev *WEAVEC_PRESERVES d, struct pkt *WEAVEC_OWNED p) {
  if (d->count >= d->limit) {
    pkt_drop(d, p);
    return;
  }
  p->next = d->txq;
  d->txq = p;
}
void b1(struct dev *WEAVEC_PRESERVES d, struct pkt *WEAVEC_OWNED p) {
  pkt_free(p->next);
  p->next = d->txq;
  d->txq = NULL;
// expected-error@+1 {{'d' is WEAVEC_PRESERVES, and 'b1' calls 'pkt_free', which may release what 'd' owns [weavec-safe:owner-path]}}
  pkt_free(p);
}
void b2(struct dev *WEAVEC_PRESERVES d, struct pkt *WEAVEC_OWNED p) {
  pkt_free(p->next);
  p->next = d->txq;
  d->txq = NULL;
// expected-error@+1 {{'d' is WEAVEC_PRESERVES, and 'b2' releases a 'struct pkt' that 'd' may own [weavec-safe:owner-path]}}
  pkt_drop(d, p);
}
void b3(struct dev *WEAVEC_PRESERVES d) {
  struct pkt *p = d->txq;
  if (!p)
    return;
  d->txq = p->next;
  p->next = NULL;
// expected-error@+1 {{'d' is WEAVEC_PRESERVES, and 'b3' releases a 'struct pkt' that 'd' may own [weavec-safe:owner-path]}}
  pkt_drop(d, p);
}
void b4(struct dev *WEAVEC_PRESERVES d) {
  struct pkt *p = d->txq;
  if (!p)
    return;
  d->txq = p->next;
  p->next = NULL;
// expected-error@+1 {{'d' is WEAVEC_PRESERVES, and 'b4' calls 'pkt_free', which may release what 'd' owns [weavec-safe:owner-path]}}
  pkt_free(p);
}
void b5(struct dev *WEAVEC_PRESERVES d, struct pkt *WEAVEC_OWNED p,
        struct dev *e) {
// expected-error@+1 {{'d' is WEAVEC_PRESERVES, and 'b5' calls 'pkt_free', which may release what 'd' owns [weavec-safe:owner-path]}}
  pkt_free(e->txq);
  e->txq = p;
}
void a3(struct dev *WEAVEC_PRESERVES d, struct pkt *WEAVEC_OWNED p) {
  note(d, 1);
  pkt_free(p);
}
void a4(struct dev *WEAVEC_PRESERVES d) {
  struct pkt *p = calloc(1, sizeof *p);
  if (p)
    pkt_drop(d, p);
}
static void put(struct dev *d, struct pkt *WEAVEC_OWNED p) {
  if (d->count > 3) {
    pkt_free(p);
    return;
  }
  p->next = d->txq;
  d->txq = p;
}
void a6(struct dev *WEAVEC_PRESERVES d, struct pkt *WEAVEC_OWNED p) {
  put(d, p);
}
int c1(struct dev *d, struct pkt *WEAVEC_OWNED p) {
  struct pkt *q = d->txq;
  if (!q) {
    pkt_free(p);
    return 0;
  }
  put(d, p);
  return q->text != NULL;
}
