// RFC 0043 amendment 209: a function that takes a node out of its list and frees
// it, if it finds it there, released it for its callers: also where its paths
// are read together, and one of them did not find it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct pn { struct pn *WEAVEC_OWNED next; struct ptab *table; int dead; };
struct ptab { struct pn *WEAVEC_OWNED head; };
static void f0(struct ptab *t, struct pn *c) {
  if (t->head != c) return;
  t->head = c->next;
  free(c);
}
static void f1(struct ptab *t, struct pn *c) {
  struct pn **at = &t->head;
  while (*at != NULL && *at != c) at = &(*at)->next;
  if (*at == NULL) return;
  *at = c->next;
  free(c);
}
static int f2(struct ptab *t, struct pn *c) {
  struct pn **at = &t->head;
  while (*at != NULL && *at != c) at = &(*at)->next;
  if (*at == NULL) return 0;
  *at = c->next;
  free(c);
  return 1;
}
static void f3(struct ptab *t, struct pn *c) {
  struct pn **at = &t->head;
  while (*at != NULL && *at != c) at = &(*at)->next;
  if (*at != NULL) {
    *at = c->next;
    free(c);
  }
}
static void f4(struct ptab *t, struct pn *c) {
  for (struct pn **at = &t->head; *at; at = &(*at)->next)
    if (*at == c) { *at = c->next; free(c); return; }
}
// expected-error@+1 {{'c' is used after it was released by 'f0' [weavec-safe:stale-borrow]}}
int a0(struct ptab *t, struct pn *c) { f0(t, c); return c->dead; }
// expected-error@+1 {{'c' is used after it was released by 'f1' [weavec-safe:stale-borrow]}}
int a1(struct ptab *t, struct pn *c) { f1(t, c); return c->dead; }
// expected-error@+1 {{'c' is used after it was released by 'f2' [weavec-safe:stale-borrow]}}
int a2(struct ptab *t, struct pn *c) { f2(t, c); return c->dead; }
// expected-error@+1 {{'c' is used after it was released by 'f3' [weavec-safe:stale-borrow]}}
int a3(struct ptab *t, struct pn *c) { f3(t, c); return c->dead; }
// expected-error@+1 {{'c' is used after it was released by 'f4' [weavec-safe:stale-borrow]}}
int a4(struct ptab *t, struct pn *c) { f4(t, c); return c->dead; }
int a5(struct ptab *t, struct pn *c) { if (f2(t, c)) return 0; return c->dead; }
