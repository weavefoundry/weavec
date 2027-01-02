// A function of the file releases the node that a cursor stands at: its link
// is compared with null when the program runs (RFC 0043, amendment 368).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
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
void l1(pool *p) {
  conn **at = &p->idle;
  while (*at && (*at)->next)
    at = &(*at)->next;
  if (*at) {
    free(*at);
    *at = NULL;
  }
}
void l2(pool *p) {
  conn **at = &p->idle;
  while (*at && (*at)->next)
    at = &(*at)->next;
  if (*at) {
    cf(*at);
    *at = NULL;
  }
}
void l3(pool *p) {
  conn **at = &p->idle;
  if (!*at)
    return;
  while ((*at)->next)
    at = &(*at)->next;
  free(*at);
  *at = NULL;
}
void l4(pool *p) {
  conn **at = &p->idle;
  if (!*at)
    return;
  while ((*at)->next)
    at = &(*at)->next;
  cf(*at);
  *at = NULL;
}
void l6(pool *p) {
  conn **at = &p->idle;
  while (*at && (*at)->next)
    at = &(*at)->next;
  conn *c = *at;
  if (c) {
    *at = NULL;
    free(c);
  }
}
void l7(pool *p) {
  conn **at = &p->idle;
  while (*at && (*at)->next)
    at = &(*at)->next;
  free(*at);
  *at = NULL;
}
void b1(pool *p) {
  conn **at = &p->idle;
  while (*at && (*at)->id)
    at = &(*at)->next;
  if (*at) {
    free(*at);
    *at = NULL;
  }
}
