// A function that releases what a container holds, which may be null (RFC
// 0043, amendment 342).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct task {
  void *WEAVEC_OWNED state;
  void (*drop)(void *WEAVEC_OWNED state);
  struct task *WEAVEC_OWNED next;
};
void task_free(struct task *WEAVEC_OWNED t) {
  if (t->drop)
    t->drop(t->state);
  free(t);
}
struct task *WEAVEC_OWNED spawn(void *WEAVEC_OWNED state,
                                void (*drop)(void *WEAVEC_OWNED state)) {
  struct task *t = calloc(1, sizeof *t);
  if (!t) {
    if (drop)
      drop(state);
    return NULL;
  }
  t->state = state;
  t->drop = drop;
  return t;
}
void set(struct task *t, void *WEAVEC_OWNED state) {
  if (t->drop != NULL)
    t->drop(t->state);
  t->state = state;
}
struct table {
  void *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) items;
  size_t n;
  void (*drop)(void *WEAVEC_OWNED);
};
void table_end(struct table *WEAVEC_DROPS t) {
  if (t->drop)
    for (size_t i = 0; i < t->n; i++)
      t->drop(t->items[i]);
  free(t->items);
  t->items = NULL;
  t->n = 0;
}
void table_end2(struct table *WEAVEC_DROPS t) {
  for (size_t i = 0; i < t->n; i++)
    if (t->drop)
      t->drop(t->items[i]);
  free(t->items);
  t->items = NULL;
  t->n = 0;
}
void list_end(struct task *WEAVEC_OWNED t) {
  while (t) {
    struct task *next = t->next;
    if (t->drop && t->state)
      (*t->drop)(t->state);
    free(t);
    t = next;
  }
}
struct map {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) keys;
  void *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) values;
  size_t n;
  void (*kdrop)(char *WEAVEC_OWNED);
  void (*vdrop)(void *WEAVEC_OWNED);
};
void map_end(struct map *WEAVEC_DROPS t) {
  if (t->kdrop)
    for (size_t i = 0; i < t->n; i++)
      t->kdrop(t->keys[i]);
  if (t->vdrop) {
    for (size_t i = 0; i < t->n; i++)
      t->vdrop(t->values[i]);
  }
  free(t->values);
  free(t->keys);
  t->n = 0;
  t->keys = NULL;
  t->values = NULL;
}
void map_end2(struct map *WEAVEC_DROPS t) {
  for (size_t i = 0; i < t->n; i++) {
    if (t->kdrop)
      t->kdrop(t->keys[i]);
    if (t->vdrop)
      t->vdrop(t->values[i]);
  }
  free(t->values);
  free(t->keys);
  *t = (struct map){0};
}
struct slot {
  char *WEAVEC_OWNED key;
  void *WEAVEC_OWNED value;
  struct slot *WEAVEC_OWNED next;
};
struct hash {
  struct slot * WEAVEC_OWNED * WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at;
  size_t n;
  void (*drop)(void *WEAVEC_OWNED);
};
void hash_end(struct hash *WEAVEC_DROPS h) {
  for (size_t i = 0; i < h->n; i++)
    for (struct slot *s = h->at[i], *next; s; s = next) {
      next = s->next;
      if (h->drop)
        h->drop(s->value);
      free(s->key);
      free(s);
    }
  free(h->at);
  h->at = NULL;
  h->n = 0;
}
void hash_put(struct hash *h, struct slot *s, void *WEAVEC_OWNED value) {
  if (h->drop != NULL)
    h->drop(s->value);
  s->value = value;
}
int hash_del(struct hash *h, size_t i) {
  struct slot *s = h->at[i];
  if (!s)
    return 0;
  h->at[i] = s->next;
  if (h->drop)
    h->drop(s->value);
  free(s->key);
  free(s);
  return 1;
}

// Released twice, or not at all.
void twice(void *WEAVEC_OWNED state, void (*drop)(void *WEAVEC_OWNED state)) {
  if (drop)
    drop(state);
// expected-error@+1 {{'state' is used after it may have been moved to 'drop' [weavec-safe:owner-moved]}}
  free(state);
}
void other(void *WEAVEC_OWNED state, void (*drop)(void *WEAVEC_OWNED state)) {
  if (drop)
    drop(state);
  else
    free(state);
// expected-error@+1 {{'state' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  free(state);
}
void none(void *WEAVEC_OWNED state, void (*drop)(void *WEAVEC_OWNED state),
          int n) {
  if (n)
    drop(state);
// expected-error@+1 {{returning while 'state' may still own its block [weavec-safe:owner-leak]}}
}
void map_end3(struct map *WEAVEC_DROPS t) {
  if (t->kdrop)
    for (size_t i = 0; i < t->n; i++)
// expected-error@+1 {{'t->keys[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
      t->kdrop(t->keys[i]);
  if (t->kdrop)
    for (size_t i = 0; i < t->n; i++)
      t->kdrop(t->keys[i]);
// expected-error@+1 {{the elements of 't->values' may still own blocks when 't->values' is released: 't->values[i]' [weavec-safe:owner-leak]}}
  free(t->values);
  free(t->keys);
  *t = (struct map){0};
}
