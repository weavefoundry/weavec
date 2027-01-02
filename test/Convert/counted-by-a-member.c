// RFC 0064 amendment 15: the count is a struct of its own, inside each
// object, as a kref is.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
  int refcount;
} kref_t;
static inline void kref_init(kref_t *k) { k->refcount = 1; }
static inline void kref_get(kref_t *k) { ++k->refcount; }
static inline int kref_put(kref_t *k) { return --k->refcount == 0; }
struct conn {
  kref_t ref;
  char *name;
};
static struct conn *conn_new(const char *name) {
  struct conn *c = malloc(sizeof *c);
  if (!c)
    return NULL;
  kref_init(&c->ref);
  c->name = strdup(name);
  return c;
}
static struct conn *conn_get(struct conn *c) {
  kref_get(&c->ref);
  return c;
}
static void conn_put(struct conn *c) {
  if (c && kref_put(&c->ref)) {
    free(c->name);
    free(c);
  }
}
int main(void) {
  struct conn *a = conn_new("one");
  if (!a)
    return 1;
  struct conn *b = conn_get(a);
  conn_put(a);
  puts(b->name);
  conn_put(b);
  return 0;
}
