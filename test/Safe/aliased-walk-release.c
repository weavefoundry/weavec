// RFC 0068, amendment 13: a walk over aliased nodes, of which a function
// releases some.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct stack;
struct WEAVEC_ALIASED conn {
  struct conn *WEAVEC_OWNED next;
  struct stack *stack;
  int port;
};
struct stack {
  struct conn *WEAVEC_OWNED conns;
};
void gone(struct stack *WEAVEC_ESCAPES st, int port);
static void conn_free(struct conn *c) {
  struct conn **link = &c->stack->conns;
  while (*link != c)
    link = &(*link)->next;
  *link = c->next;
  c->next = NULL;
  free(c);
}
static void drop(struct conn *c) {
  struct stack *st = c->stack;
  conn_free(c);
  gone(st, 1);
}
void close_port(struct stack *st, int port) {
  struct conn *c = st->conns;
  while (c) {
    struct conn *next = c->next;
    if (c->port == port)
      drop(c);
    c = next;
  }
}
/// What the function itself releases it does not use.
void close_first(struct stack *st);
void close_first(struct stack *st) {
  struct conn *c = st->conns;
  if (c == NULL)
    return;
  st->conns = c->next;
  c->next = NULL;
  free(c);
// expected-error@+2 {{'st' is borrowed for this call and cannot be passed to the escaping parameter 'st' [weavec-safe:escape]}}
// expected-error@+1 {{'c' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  gone(st, c->port);
}
