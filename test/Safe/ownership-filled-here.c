// RFC 0043 amendment 211: a function of the file that puts an owner into what
// it is given with some results, and leaves it alone with others: `while
// (pop(&queue, &job)) free(job.name);`.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <stdio.h>
#include <weavec.h>
struct job { int due; char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name; };
struct queue { struct job *WEAVEC_OWNED WEAVEC_COUNTED_BY(capacity) jobs; int count; int capacity; };
static bool pop(struct queue *q, struct job *out) {
  if (q->count == 0)
    return false;
  *out = q->jobs[--q->count];
  q->jobs[q->count].name = NULL;
  return true;
}
static bool pop2(struct queue *q, struct job *out) {
  if (q->count == 0)
    return false;
  out->name = q->jobs[--q->count].name;
  q->jobs[q->count].name = NULL;
  return true;
}
static bool pop3(struct queue *q, char *WEAVEC_OWNED *out) {
  if (q->count == 0)
    return false;
  *out = q->jobs[--q->count].name;
  q->jobs[q->count].name = NULL;
  return true;
}
void a(struct queue *q) {
  struct job job;
  if (pop(q, &job))
    free(job.name);
}
void b(struct queue *q) {
  struct job job;
  while (pop(q, &job))
    free(job.name);
}
void c(struct queue *q) {
  struct job job = {0};
  while (pop(q, &job))
    free(job.name);
}
void d(struct queue *q) {
  struct job job;
  while (pop(q, &job)) {
    puts(job.name);
    free(job.name);
    job.name = NULL;
  }
}
void e(struct queue *q) {
  for (;;) {
    struct job job;
    if (!pop(q, &job))
      break;
    free(job.name);
  }
}
void f(struct queue *q) {
  struct job job;
  while (true) {
    if (!pop(q, &job))
      return;
    free(job.name);
  }
}
void g(struct queue *q) {
  struct job job;
// expected-error@+1 {{'job.name' is initialized again by 'pop' while it may still own its block [weavec-safe:owner-leak]}}
  while (pop(q, &job)) {
    puts(job.name);
  }
// expected-error@+1 {{'job.name' goes out of scope while it may still own its block, when 'pop(q, &job)' is true [weavec-safe:owner-leak]}}
}
void h(struct queue *q) {
  struct job job;
  pop(q, &job);
// expected-error@+1 {{'job.name' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}

// With a result that says that nothing was put there, the owner is null: the
// compiler clears it before the call.
void again(struct queue *q) {
  struct job job;
  if (!pop(q, &job))
    return;
  free(job.name);
  pop(q, &job);
  free(job.name);
}
void againMember(struct queue *q) {
  struct job job = {0};
  if (!pop2(q, &job))
    return;
  free(job.name);
  pop2(q, &job);
  free(job.name);
}
void againPointer(struct queue *q) {
  char *name;
  if (!pop3(q, &name))
    return;
  free(name);
  pop3(q, &name);
  free(name);
}
void loopPointer(struct queue *q) {
  char *name;
  while (pop3(q, &name))
    free(name);
}
void loopMember(struct queue *q) {
  struct job job = {0};
  while (pop2(q, &job))
    free(job.name);
}
void after(struct queue *q) {
  struct job job;
  while (pop(q, &job))
    free(job.name);
  puts(job.name);
}
void twice(struct queue *q) {
  struct job job;
  while (pop(q, &job))
    free(job.name);
  if (pop(q, &job))
    free(job.name);
}
void afterPointer(struct queue *q) {
  char *name;
  while (pop3(q, &name))
    free(name);
  puts(name);
}
