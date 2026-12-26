// The address of a pointer field, kept in memory (RFC 0043, amendment 148).
// RUN: %weavec_cc -fweavec-safe -Xclang -verify -c %s -o %t.o
#include <stdlib.h>
#include <weavec.h>

struct job {
  int id;
  struct job *WEAVEC_OWNED next;
  struct job *previous;
  char *WEAVEC_COUNTED_BY(size) bytes;
  size_t size;
};
struct queue {
  struct job *WEAVEC_OWNED head;
  struct job *WEAVEC_OWNED *tail;
};
struct others {
  struct job **any; // expected-note 0+ {{fix (likely): declare it 'struct job *WEAVEC_OWNED *any'}}
  char **text;
  size_t size;
  char *WEAVEC_COUNTED_BY(size) *counted;
};

struct queue jobs = {NULL, &jobs.head};

void init(struct queue *WEAVEC_ESCAPES q) {
  *q = (struct queue){NULL, &q->head};
  q->tail = &q->head;
}
void push(struct queue *q, struct job *WEAVEC_OWNED job) {
  job->next = NULL;
  *q->tail = job;
  q->tail = &job->next;
}
struct job *WEAVEC_OWNED pop(struct queue *WEAVEC_ESCAPES q) {
  struct job *job = q->head;
  if (job == NULL)
    return NULL;
  q->head = job->next;
  if (q->head == NULL)
    q->tail = &q->head;
  job->next = NULL;
  return job;
}

// A reference's place, for one that says no more.
void reference(struct others *o, struct job *WEAVEC_ESCAPES job) {
  o->any = &job->previous;
}
void owner(struct others *o, struct job *WEAVEC_ESCAPES job) {
  o->any = &job->next; // expected-error {{'&job->next' points to owners and 'o->any' does not say so: one could be overwritten through it [weavec-safe:owner-source]}}
}
void notOwner(struct queue *q, struct job *WEAVEC_ESCAPES job) {
  q->tail = &job->previous; // expected-note@9 {{fix (likely): declare it 'struct job *WEAVEC_OWNED previous'}} expected-error {{the address of a pointer field cannot leave a safe function [weavec-safe:field-address]}} expected-note {{pass the struct that holds the field}} expected-error {{'q->tail' points to owners, and what '&job->previous' points to are references}}
}

// With a count, which nothing finds from there.
void text(struct others *o, struct job *WEAVEC_ESCAPES job) {
  o->text = &job->bytes; // expected-error {{the address of a pointer field cannot leave a safe function}} expected-note {{pass the struct that holds the field}}
}
void counted(struct others *o, struct job *WEAVEC_ESCAPES job) {
  o->counted = &job->bytes; // expected-error {{the address of a pointer field cannot leave a safe function}} expected-note {{pass the struct that holds the field}}
}

// What is stored through it is in 'head'.
int lost(void) {
  struct queue q = {0};
  q.tail = &q.head;
  *q.tail = calloc(1, sizeof(struct job)); // expected-note {{'q.head' owns a block since here}}
  return 0; // expected-error {{returning while 'q.head' may still own its block [weavec-safe:owner-leak]}}
}
int kept(void) {
  struct queue q = {0};
  q.tail = &q.head;
  *q.tail = calloc(1, sizeof(struct job));
  if (q.head != NULL && q.head->next != NULL)
    abort();
  free(q.head);
  q.head = NULL;
  return 0;
}
// expected-note@* 1+ {{explains this rule}}
// expected-note@* 0+ {{carry a fix}}
