// The three shapes of a list whose nodes move (a cache that keeps the last
// used first) that resources/safe/agents.md gives: the nodes in one array, a
// node taken out by looking for its owner, and by one guarded function.
// RUN: %weavec_cc -O2 -fweavec-safe %s -o %t && %t | FileCheck %s
// CHECK: {{^}}array 10 -1 30{{$}}
// CHECK: {{^}}walk 10 -1 30{{$}}
// CHECK: {{^}}guarded 10 -1 30{{$}}
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

// One owner for all the nodes; every link is a plain pointer into the array.
struct slot {
  int key, value;
  struct slot *prev, *next;
};
struct cache {
  struct slot *WEAVEC_OWNED WEAVEC_COUNTED_BY(cap) slots;
  int cap;
  int used;
  struct slot *first, *last;
};
static void slot_unlink(struct cache *c, struct slot *s) {
  if (s->prev)
    s->prev->next = s->next;
  else
    c->first = s->next;
  if (s->next)
    s->next->prev = s->prev;
  else
    c->last = s->prev;
  s->prev = s->next = NULL;
}
static void slot_push(struct cache *c, struct slot *WEAVEC_ESCAPES s) {
  s->prev = NULL;
  s->next = c->first;
  if (c->first)
    c->first->prev = s;
  else
    c->last = s;
  c->first = s;
}
static int slot_get(struct cache *c, int key) {
  for (struct slot *s = c->first; s; s = s->next)
    if (s->key == key) {
      slot_unlink(c, s);
      slot_push(c, s);
      return s->value;
    }
  return -1;
}
static void slot_put(struct cache *c, int key, int value) {
  struct slot *s;
  if (c->used < c->cap) {
    s = &c->slots[c->used++];
  } else {
    s = c->last;
    if (!s)
      return;
    slot_unlink(c, s);
  }
  s->key = key;
  s->value = value;
  slot_push(c, s);
}

// Each node on the heap: `next` owns, `prev` and `last` are references.
struct node {
  int key, value;
  struct node *prev;
  struct node *WEAVEC_OWNED next;
};
struct list {
  struct node *WEAVEC_OWNED first;
  struct node *last;
  int used, cap;
};
// Goes from the head to the link that owns the node.
static struct node *WEAVEC_OWNED take(struct list *l, const struct node *n) {
  struct node **link = &l->first;
  while (*link && *link != n)
    link = &(*link)->next;
  struct node *taken = *link;
  if (!taken)
    return NULL;
  *link = taken->next;
  taken->next = NULL;
  if (*link)
    (*link)->prev = taken->prev;
  else
    l->last = taken->prev;
  return taken;
}
// In constant time: the checks when it runs find what it does wrong.
WEAVEC_GUARDED static struct node *WEAVEC_OWNED
take_at_once(struct list *l, const struct node *n) {
  struct node *taken = n->prev ? n->prev->next : l->first;
  if (n->prev)
    n->prev->next = n->next;
  else
    l->first = n->next;
  if (n->next)
    n->next->prev = n->prev;
  else
    l->last = n->prev;
  taken->next = NULL;
  return taken;
}
static void push(struct list *l, struct node *WEAVEC_OWNED n) {
  if (n->next)
    abort();
  n->prev = NULL;
  if (l->first)
    l->first->prev = n;
  else
    l->last = n;
  n->next = l->first;
  l->first = n;
}
static int get(struct list *l, int key, int guarded) {
  for (struct node *n = l->first; n; n = n->next)
    if (n->key == key) {
      int value = n->value;
      struct node *taken;
      if (guarded)
        taken = take_at_once(l, n);
      else
        taken = take(l, n);
      if (taken)
        push(l, taken);
      return value;
    }
  return -1;
}
static void put(struct list *l, int key, int value) {
  if (l->used == l->cap && l->last) {
    free(take(l, l->last));
    l->used--;
  }
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    abort();
  n->key = key;
  n->value = value;
  push(l, n);
  l->used++;
}
static void list_free(struct list *WEAVEC_DROPS l) {
  while (l->first) {
    struct node *n = l->first;
    l->first = n->next;
    free(n);
  }
  l->last = NULL;
}

int main(void) {
  struct cache c = {.slots = calloc(2, sizeof(struct slot)), .cap = 2};
  if (!c.slots)
    return 1;
  slot_put(&c, 1, 10);
  slot_put(&c, 2, 20);
  slot_get(&c, 1);
  slot_put(&c, 3, 30);
  printf("array %d %d %d\n", slot_get(&c, 1), slot_get(&c, 2),
         slot_get(&c, 3));
  free(c.slots);
  for (int guarded = 0; guarded < 2; guarded++) {
    struct list l = {.cap = 2};
    put(&l, 1, 10);
    put(&l, 2, 20);
    get(&l, 1, guarded);
    put(&l, 3, 30);
    int a = get(&l, 1, guarded);
    int b = get(&l, 2, guarded);
    int d = get(&l, 3, guarded);
    printf("%s %d %d %d\n", guarded ? "guarded" : "walk", a, b, d);
    list_free(&l);
  }
  return 0;
}
