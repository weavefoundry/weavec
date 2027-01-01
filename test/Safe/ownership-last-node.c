// The last node is taken out of a list that is linked both ways, from the tail
// (RFC 0043, amendment 152), and the first is put in where the tail says that
// there is none (amendment 153). The program tests both.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
#include <stdlib.h>
#include <weavec.h>

struct job {
  int id;
  struct job *WEAVEC_OWNED next;
  struct job *prev;
};
struct dq {
  struct job *WEAVEC_OWNED head;
  struct job *tail;
  int n;
};

// Its neighbor first, or the end first.
void by_node(struct dq *q) {
  struct job *j = q->tail;
  if (!j)
    return;
  q->tail = j->prev;
  if (j->prev)
    j->prev->next = NULL;
  else
    q->head = NULL;
  free(j);
}
void by_tail(struct dq *q) {
  struct job *j = q->tail;
  if (!j)
    return;
  q->tail = j->prev;
  if (q->tail)
    q->tail->next = NULL;
  else
    q->head = NULL;
  free(j);
}
void by_local(struct dq *q) {
  struct job *j = q->tail, *prev;
  if (!j)
    return;
  prev = j->prev;
  if (prev == NULL) {
    q->head = NULL;
  } else {
    prev->next = NULL;
  }
  q->tail = prev;
  free(j);
}
void by_ends(struct dq *q) {
  struct job *j = q->tail;
  if (!j)
    return;
  if (q->head == q->tail) {
    q->head = q->tail = NULL;
  } else {
    q->tail = j->prev;
    q->tail->next = NULL;
  }
  free(j);
}

// Given to the caller, whose release is tested too.
static struct job *WEAVEC_OWNED pop(struct dq *q) {
  struct job *j = q->tail;
  if (!j)
    return NULL;
  if (j->prev) {
    j->prev->next = NULL;
    q->tail = j->prev;
  } else {
    q->head = q->tail = NULL;
  }
  return j;
}
void drain(struct dq *q) {
  struct job *j;
  while ((j = pop(q)) != NULL)
    free(j);
}

// To the front.
void rotate(struct dq *q) {
  struct job *j = q->tail;
  if (!j || j == q->head)
    return;
  j->prev->next = NULL;
  q->tail = j->prev;
  j->prev = NULL;
  j->next = q->head;
  q->head->prev = j;
  q->head = j;
}

void lost(struct dq *q) {
  struct job *j = q->tail;
  q->tail = j->prev;
  if (j->prev)
    j->prev->next = NULL;
  else
    q->head = NULL; // expected-note {{'j' owns a block since here; release it, return it as a 'WEAVEC_OWNED' result, or store it in an owner before this}}
} // expected-error {{'j' goes out of scope while it may still own its block [weavec-safe:owner-leak]}} expected-note@* 1+ {{explains this rule}}

void again(struct dq *q) {
  struct job *j = q->tail;
  q->tail = j->prev;
  if (j->prev)
    j->prev->next = NULL;
  else
    q->head = NULL;
  free(j); // expected-note {{released here; use it before this, or keep what you need from it in a local first}}
  j->id = 1; // expected-error {{'j' is used after it was released by 'free' [weavec-safe:owner-moved]}}
}

void one_way(struct dq *q) {
  struct job *j = q->tail; // expected-note {{it borrows from here; give it a copy on this path too, or keep the block in an owner of its own, null where there is none, and release that one}}
  q->tail = j->prev;
  if (j->prev)
    j->prev->next = NULL;
  free(j); // expected-error {{'j' owns its block on some paths that lead here and only borrows one on others [weavec-safe:owner-moved]}}
}

void all(struct dq *q) {
  q->head = NULL; // expected-error {{'q->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}} expected-note {{'q->head' may have a block from before; release it first ('free(q->head);'), move it into another owner, or, if it is always null here, say so: 'if (q->head) abort();'}}
  q->tail = NULL;
}

// The first of a list.
void push(struct dq *q, struct job *WEAVEC_OWNED j) {
  j->prev = q->tail;
  if (q->tail)
    q->tail->next = j;
  else
    q->head = j;
  q->tail = j;
}
void push_counted(struct dq *q, struct job *WEAVEC_OWNED j) {
  if (q->n++ == 0) {
    q->head = q->tail = j;
  } else {
    j->prev = q->tail;
    q->tail->next = j;
    q->tail = j;
  }
}

void push_first(struct dq *q, struct job *WEAVEC_OWNED j) {
  if (!q->tail) {
    q->head = q->tail = j;
    return;
  }
  j->prev = q->tail;
  q->tail->next = j;
  q->tail = j;
}
void push_after(struct dq *q, struct job *WEAVEC_OWNED j) {
  struct job *last = q->tail;
  j->prev = last;
  q->tail = j;
  if (last)
    last->next = j;
  else
    q->head = j;
}

void push_wrong(struct dq *q, struct job *WEAVEC_OWNED j) {
  if (q->head)
    q->head = j; // expected-error {{'q->head' is assigned over while it may still own its block [weavec-safe:owner-leak]}} expected-note {{'q->head' may have a block from before; release it first ('free(q->head);'), move it into another owner, or, if it is always null here, say so: 'if (q->head) abort();'}}
  else
    q->tail->next = j;
}
