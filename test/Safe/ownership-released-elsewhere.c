// RFC 0043 amendment 194: what a function of the file releases through one of
// another file is known by the types of what it gives it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct job {
  int state;
  char *WEAVEC_OWNED result;
};
struct heap {
  struct job **WEAVEC_OWNED WEAVEC_COUNTED_BY(room) items;
  size_t room;
};
int heap_remove(struct heap *h, const struct job *job);
void unknown(struct job *j);
struct pool {
  struct job * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(room) jobs;
  size_t room;
  struct heap ready;
};
static void ok1(struct pool *p, struct job *job) {
  heap_remove(&p->ready, job);
  job->state = 1;
}
static void bad1(struct pool *p, struct job *job) {
  if (p->room) {
    free(p->jobs[0]->result);
    p->jobs[0]->result = NULL;
  }
  if (job->result)
    job->state = job->result[0];
}
static void bad2(struct pool *p, struct job *job) {
  if (p->room) {
    free(p->jobs[0]->result); // expected-error {{'p->jobs[0]->result' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(p->jobs[0]);
    p->jobs[0] = NULL;
  }
  job->state = 1;
}
static void bad3(struct pool *p, struct job *job) {
  if (p->room)
    unknown(p->jobs[0]);
  if (job->result)
    job->state = job->result[0];
}
static void bad4(struct pool *p, struct job *job) {
  char *r = job->result;
  if (p->room)
    unknown(p->jobs[0]);
  if (r)
    job->state = r[0];
}
static char *WEAVEC_OWNED take(struct pool *p, struct job *job) {
  char *r = job->result;
  job->result = NULL;
  if (p->room && p->jobs[0]->result)
    job->state = p->jobs[0]->result[0];
  return r;
}
static void preserving(struct pool *WEAVEC_PRESERVES p, struct job *job) {
  heap_remove(&p->ready, job); // expected-error {{'p' is WEAVEC_PRESERVES, and 'preserving' calls 'heap_remove', which may release what 'p' owns [weavec-safe:owner-path]}}
}
void uses(struct pool *p, int k) {
  if (p->room == 0)
    return;
  switch (k) {
  case 0:
    ok1(p, p->jobs[0]);
    break;
  case 1:
    bad1(p, p->jobs[0]); // expected-error {{'p->jobs[0]' and 'p' overlap, and 'bad1' may change owners through argument 1 [weavec-safe:call-alias]}}
    break;
  case 2:
    bad2(p, p->jobs[0]); // expected-error {{'p->jobs[0]' and 'p' overlap, and 'bad2' may change owners through argument 1 [weavec-safe:call-alias]}}
    break;
  case 3:
    bad3(p, p->jobs[0]); // expected-error {{'p->jobs[0]' and 'p' overlap, and 'bad3' may change owners through argument 1 [weavec-safe:call-alias]}}
    break;
  case 4:
    bad4(p, p->jobs[0]); // expected-error {{'p->jobs[0]' and 'p' overlap, and 'bad4' may change owners through argument 1 [weavec-safe:call-alias]}}
    break;
  case 5:
    free(take(p, p->jobs[0])); // expected-error {{'p' and 'p->jobs[0]' overlap, and 'take' may change owners through argument 2 [weavec-safe:call-alias]}}
    break;
  case 6:
    preserving(p, p->jobs[0]);
    break;
  }
}
/* The callee moves an owner through one, and reads it through the other. */
static void twice(struct pool *p, struct job *job, char *WEAVEC_OWNED *a,
                  char *WEAVEC_OWNED *b) {
  if (p->room) {
    *a = p->jobs[0]->result; // expected-error {{'p->jobs[0]->result' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    *b = job->result;
    p->jobs[0]->result = NULL;
    job->result = NULL;
  }
}
void uses_twice(struct pool *p) {
  char *a = NULL, *b = NULL;
  if (p->room)
    twice(p, p->jobs[0], &a, &b); // expected-error {{'p->jobs[0]' and 'p' overlap, and 'twice' may change owners through argument 1 [weavec-safe:call-alias]}}
  free(a);
  free(b);
}
