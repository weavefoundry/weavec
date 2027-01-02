// RFC 0043 §3: what a function returns as an owner is one, in a function that
// names no other owner too.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// expected-note@* 0+ {{}}
#include <stdlib.h>
#include <weavec.h>

struct msg {
  int id;
  struct msg *next;
};
struct queue {
  struct msg *head, *tail;
};

struct msg *WEAVEC_OWNED taken(struct queue *q) {
  struct msg *m = q->head;
  if (m == NULL)
    return NULL;
  q->head = m->next;
  return m; // expected-error {{'m' is a borrow, not an owner [weavec-safe:owner-source]}}
}

struct msg *WEAVEC_OWNED read_from(struct queue *q) {
  return q->head; // expected-error {{'q->head' is a reference, not an owner [weavec-safe:owner-source]}}
}

struct msg *WEAVEC_OWNED given_back(struct msg *m) {
  return m; // expected-error {{the result of 'given_back' is an owner and 'm' is borrowed for this call [weavec-safe:owner-source]}}
}

char *WEAVEC_OWNED literal(void) {
  return "text"; // expected-error {{a string literal is not a heap block [weavec-safe:owner-source]}}
}

char *WEAVEC_OWNED nothing(void) { return NULL; }
char *WEAVEC_OWNED made(void) { return malloc(1); }
