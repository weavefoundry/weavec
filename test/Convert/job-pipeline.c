// Jobs that wait for others, run by priority, with the results that they
// give handed on.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct blob {
  size_t size;
  unsigned char bytes[];
} blob;
struct job;
typedef blob *(*job_fn)(struct job *self, blob *const *inputs, size_t n);
typedef struct edge {
  struct job *to;
  size_t input;
  struct edge *next;
} edge;
typedef struct job {
  char *name;
  int priority;
  job_fn run;
  size_t ninputs, missing;
  blob **inputs;
  edge *out;
  blob *result;
  struct job *next_all;
} job;
typedef struct runner {
  job *all;
  job **ready;
  size_t nready, cap;
  int ran;
} runner;
static blob *blob_make(const void *bytes, size_t size) {
  blob *b = malloc(sizeof *b + size);
  if (!b)
    return NULL;
  b->size = size;
  if (size)
    memcpy(b->bytes, bytes, size);
  return b;
}
static void job_free(job *j) {
  for (size_t i = 0; i < j->ninputs; i++)
    free(j->inputs[i]);
  free(j->inputs);
  for (edge *e = j->out; e;) {
    edge *next = e->next;
    free(e);
    e = next;
  }
  free(j->result);
  free(j->name);
  free(j);
}
static job *job_add(runner *r, const char *name, int priority, job_fn run,
                    size_t ninputs) {
  job *j = calloc(1, sizeof *j);
  if (!j)
    return NULL;
  j->name = strdup(name);
  j->inputs = calloc(ninputs ? ninputs : 1, sizeof *j->inputs);
  if (!j->name || !j->inputs) {
    job_free(j);
    return NULL;
  }
  j->priority = priority;
  j->run = run;
  j->ninputs = j->missing = ninputs;
  j->next_all = r->all;
  r->all = j;
  return j;
}
static bool connect(job *from, job *to, size_t input) {
  if (!from || !to || input >= to->ninputs)
    return false;
  edge *e = malloc(sizeof *e);
  if (!e)
    return false;
  *e = (edge){.to = to, .input = input, .next = from->out};
  from->out = e;
  return true;
}
static bool push(runner *r, job *j) {
  if (r->nready == r->cap) {
    size_t cap = r->cap ? r->cap * 2 : 2;
    job **ready = realloc(r->ready, cap * sizeof *ready);
    if (!ready)
      return false;
    r->ready = ready;
    r->cap = cap;
  }
  size_t i = r->nready++;
  while (i > 0 && r->ready[(i - 1) / 2]->priority < j->priority) {
    r->ready[i] = r->ready[(i - 1) / 2];
    i = (i - 1) / 2;
  }
  r->ready[i] = j;
  return true;
}
static job *pop(runner *r) {
  if (r->nready == 0)
    return NULL;
  job *top = r->ready[0];
  job *last = r->ready[--r->nready];
  size_t i = 0;
  for (;;) {
    size_t c = 2 * i + 1;
    if (c >= r->nready)
      break;
    if (c + 1 < r->nready && r->ready[c + 1]->priority > r->ready[c]->priority)
      c++;
    if (r->ready[c]->priority <= last->priority)
      break;
    r->ready[i] = r->ready[c];
    i = c;
  }
  r->ready[i] = last;
  return top;
}
static bool deliver(runner *r, job *to, size_t input, blob *b) {
  free(to->inputs[input]);
  to->inputs[input] = b;
  return --to->missing > 0 || push(r, to);
}
static bool run_all(runner *r) {
  for (job *j = r->all; j; j = j->next_all)
    if (j->missing == 0 && !push(r, j))
      return false;
  for (job *j; (j = pop(r));) {
    blob *b = j->run(j, j->inputs, j->ninputs);
    if (!b)
      return false;
    r->ran++;
    printf("%s: %.*s\n", j->name, (int)b->size, (const char *)b->bytes);
    for (edge *e = j->out; e; e = e->next) {
      blob *c = blob_make(b->bytes, b->size);
      if (!c || !deliver(r, e->to, e->input, c)) {
        free(b);
        return false;
      }
    }
    free(j->result);
    j->result = b;
    for (size_t i = 0; i < j->ninputs; i++) {
      free(j->inputs[i]);
      j->inputs[i] = NULL;
    }
  }
  return true;
}
static void runner_clear(runner *r) {
  while (r->all) {
    job *j = r->all;
    r->all = j->next_all;
    job_free(j);
  }
  free(r->ready);
  r->ready = NULL;
  r->nready = r->cap = 0;
}
static blob *own_name(job *self, blob *const *inputs, size_t n) {
  (void)inputs;
  (void)n;
  return blob_make(self->name, strlen(self->name));
}
static blob *join(job *self, blob *const *inputs, size_t n) {
  size_t size = 2;
  for (size_t i = 0; i < n; i++)
    size += inputs[i]->size;
  blob *b = malloc(sizeof *b + size);
  if (!b)
    return NULL;
  (void)self;
  b->size = 0;
  b->bytes[b->size++] = '(';
  for (size_t i = 0; i < n; i++) {
    memcpy(b->bytes + b->size, inputs[i]->bytes, inputs[i]->size);
    b->size += inputs[i]->size;
  }
  b->bytes[b->size++] = ')';
  return b;
}
static blob *reverse(job *self, blob *const *inputs, size_t n) {
  blob *b = n ? blob_make(inputs[0]->bytes, inputs[0]->size) : NULL;
  (void)self;
  for (size_t i = 0; b && i < b->size / 2; i++) {
    unsigned char c = b->bytes[i];
    b->bytes[i] = b->bytes[b->size - 1 - i];
    b->bytes[b->size - 1 - i] = c;
  }
  return b;
}
int main(void) {
  runner r = {0};
  job *a = job_add(&r, "abc", 1, own_name, 0);
  job *b = job_add(&r, "de", 5, own_name, 0);
  job *rev = job_add(&r, "rev", 9, reverse, 1);
  job *both = job_add(&r, "both", 3, join, 2);
  job *all = job_add(&r, "all", 2, join, 3);
  bool ok = connect(a, rev, 0) && connect(a, both, 0) && connect(b, both, 1) &&
            connect(rev, all, 0) && connect(both, all, 1) && connect(b, all, 2);
  ok = ok && !connect(a, rev, 4) && run_all(&r);
  printf("%s %d\n", ok ? "done" : "failed", r.ran);
  if (all && all->result)
    printf("%zu\n", all->result->size);
  runner_clear(&r);
  return 0;
}
