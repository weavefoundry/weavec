// Values counted by hand, one of which is never released, and a release through
// a pointer to a function (RFC 0064 amendment 9).
// RUN: %convert %s
#include <stdlib.h>
#define IMMORTAL ((size_t)-1)
struct value { int type; size_t refs; long i; };
static void (*do_free)(void *p) = free;
static struct value none = {0, IMMORTAL, 0};
struct value *value_none(void) { return &none; }
struct value *value_true(void) {
  static struct value yes = {.type = 1, .refs = IMMORTAL};
  return &yes;
}
struct value *value_new(long i) {
  struct value *v = malloc(sizeof *v);
  if (!v) return NULL;
  v->type = 2; v->refs = 1; v->i = i;
  return v;
}
struct value *value_ref(struct value *v) {
  if (v && v->refs != IMMORTAL) ++v->refs;
  return v;
}
void value_unref(struct value *v) {
  if (v && v->refs != IMMORTAL && --v->refs == 0) do_free(v);
}
static inline void unref2(struct value *v) {
  if (!v || v->refs == IMMORTAL) return;
  if (--v->refs == 0) free(v);
}
struct list { struct value *items[4]; int n; };
void list_put(struct list *l, struct value *v) {
  if (l->n < 4) l->items[l->n++] = value_ref(v);
}
void list_nones(struct list *l) {
  for (int i = 0; i < 4; i++) { value_unref(l->items[i]); l->items[i] = &none; }
}
#include <stdio.h>
int main(void) {
  struct list l = {0};
  struct value *a = value_new(7), *n = value_none();
  list_put(&l, a); list_put(&l, n); list_put(&l, a);
  value_unref(a); unref2(n);
  long sum = 0;
  for (int i = 0; i < l.n; i++) sum += l.items[i]->i;
  for (int i = 0; i < l.n; i++) { unref2(l.items[i]); l.items[i] = NULL; }
  list_nones(&l);
  for (int i = 0; i < 4; i++) { unref2(l.items[i]); l.items[i] = NULL; }
  printf("%ld\n", sum);
  return 0;
}
