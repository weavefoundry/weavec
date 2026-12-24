// RFC 0043: a ring buffer of messages, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct msg { int id; char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL body; };
struct ring {
  struct msg *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) slots;
  size_t cap, head, count;
};

bool ring_init(struct ring *WEAVEC_DROPS r, size_t cap) {
  (void)cap;
  for (size_t i = 0; i < r->cap; i++)
    free(r->slots[i].body);
  free(r->slots);
  r->slots = NULL;
  r->cap = r->head = r->count = 0;
  return true;
}

struct ring *WEAVEC_OWNED ring_new(size_t cap) {
  struct ring *r = malloc(sizeof *r);
  if (!r)
    return NULL;
  r->slots = calloc(cap, sizeof *r->slots);
  if (!r->slots) {
    free(r);
    return NULL;
  }
  r->cap = cap;
  r->head = 0;
  r->count = 0;
  return r;
}

bool ring_push(struct ring *r, int id, const char *WEAVEC_NULL_TERMINATED body) {
  if (r->count == r->cap)
    return false;
  char *copy = strdup(body);
  if (!copy)
    return false;
  struct msg *m = &r->slots[(r->head + r->count) % r->cap];
  m->id = id;
  m->body = copy;
  r->count++;
  return true;
}

bool ring_pop(struct ring *r, struct msg *WEAVEC_DROPS out) {
  free(out->body);
  out->body = NULL;
  if (r->count == 0)
    return false;
  struct msg *m = &r->slots[r->head];
  out->id = m->id;
  r->head = (r->head + 1) % r->cap;
  r->count--;
  return true;
}

struct msg ring_take(struct ring *r) {
  struct msg m = r->slots[r->head];
  r->slots[r->head].body = NULL;
  r->head = (r->head + 1) % r->cap;
  r->count--;
  return m;
}

void ring_free(struct ring *WEAVEC_OWNED r) {
  if (!r)
    return;
  while (r->count) {
    struct msg m = ring_take(r);
    free(m.body);
  }
  free(r->slots);
  free(r);
}

int main(void) {
  struct ring *r = ring_new(4);
  if (!r)
    return 1;
  ring_push(r, 1, "a");
  ring_push(r, 2, "b");
  struct msg m = ring_take(r);
  if (m.body)
    printf("%d %s\n", m.id, m.body);
  free(m.body);
  ring_free(r);
  return 0;
}
