// RFC 0043 amendment 208: a call of another file that is given a struct to empty
// (WEAVEC_DROPS) releases what the types say that struct owns, as any other
// call does, and leaves null there: a borrow of something else stays.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct buffer { struct buffer *WEAVEC_OWNED next; int size; };
struct queue { struct buffer *WEAVEC_OWNED head; };
void queue_purge(struct queue *WEAVEC_DROPS q);
struct table;
struct conn { struct conn *WEAVEC_OWNED next; struct table *table; struct queue out; int dead; };
struct table { struct conn *WEAVEC_OWNED head; };
int beside(struct conn *c) {
  struct conn *next = c->next;
  queue_purge(&c->out);
  return next != NULL ? next->dead : 0;
}
int its_buffer(struct conn *c) {
  struct buffer *b = c->out.head;
  queue_purge(&c->out);
  // expected-error@+1 {{'b' was taken from 'c->out' before the call to 'queue_purge', which may release or replace what 'c->out' owns [weavec-safe:stale-borrow]}}
  return b != NULL ? b->size : 0;
}
static void conn_free(struct conn *c) {
  struct conn **at = &c->table->head;
  while (*at != NULL && *at != c)
    at = &(*at)->next;
  if (*at == NULL)
    return;
  *at = c->next;
  queue_purge(&c->out);
  free(c);
}
void reap(struct table *t) {
  struct conn *c = t->head;
  while (c != NULL) {
    struct conn *next = c->next;
    if (c->dead)
      conn_free(c);
    c = next;
  }
}
int after(struct conn *c) {
  conn_free(c);
  // expected-error@+1 {{'c' is used after it was released by 'conn_free' [weavec-safe:stale-borrow]}}
  return c->dead;
}
int next_buffer(struct conn *c) {
  struct conn *next = c->next;
  struct buffer *b = next != NULL ? next->out.head : NULL;
  if (next != NULL)
    queue_purge(&next->out);
  // expected-error@+1 {{'b' was taken from 'c->next->out' before the call to 'queue_purge', which may release or replace what 'c->next->out' owns [weavec-safe:stale-borrow]}}
  return b != NULL ? b->size : 0;
}
