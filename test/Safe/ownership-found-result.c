// RFC 0043 amendment 139: a function whose body the file has returns a borrow
// of what it walked, with no WEAVEC_LIFETIMEBOUND, and only a call that may
// release a block that the borrow could be in ends it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED text;
  int value;
};
struct tag {
  int id;
};
struct list {
  struct node *WEAVEC_OWNED head;
  struct tag *WEAVEC_COUNTED_BY(ntags) WEAVEC_OWNED tags;
  size_t ntags;
};

struct node *find(struct list *l, int value) {
  struct node *n = l->head;
  while (n && n->value != value)
    n = n->next;
  return n;
}
// Releases a node on the way out, and that one it made itself.
int add(struct list *l, int value, const char *text) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return -1;
  n->text = strdup(text);
  if (!n->text) {
    free(n);
    return -1;
  }
  n->value = value;
  n->next = l->head;
  l->head = n;
  return 0;
}
// Releases characters: no node was in them.
int set_text(struct node *n, const char *text) {
  char *copy = strdup(text);
  if (!copy)
    return -1;
  free(n->text);
  n->text = copy;
  return 0;
}
int grow(struct list *l) {
  struct tag *tags = realloc(l->tags, (l->ntags + 1) * sizeof *tags);
  if (!tags)
    return -1;
  l->tags = tags;
  tags[l->ntags++] = (struct tag){0};
  return 0;
}
void drop_first(struct list *l) {
  struct node *n = l->head;
  if (n) {
    l->head = n->next;
    free(n->text);
    free(n);
  }
}
// What it made holds what the list did when it is released.
static void put(struct node *n, struct list *l) {
  n->next = l->head;
  l->head = NULL;
}
static int second(struct list *l) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return 0;
  put(n, l);
  struct node *old = n->next;
  if (old) {
    n->next = old->next;
    free(old->text);
    free(old);
  }
  l->head = n;
  return 1;
}

int after_add(struct list *l) {
  struct node *n = find(l, 1);
  add(l, 2, "x");
  return n ? n->value : 0;
}
int after_text(struct list *l) {
  struct node *n = find(l, 1);
  if (l->head)
    set_text(l->head, "x");
  return n ? n->value : 0;
}
int after_grow(struct list *l) {
  struct node *n = find(l, 1);
  grow(l);
  return n ? n->value : 0;
}
int after_drop(struct list *l) {
  struct node *n = find(l, 1);
  drop_first(l);
  return n ? n->value : 0; // expected-error {{'n' was taken from 'l' before the call to 'drop_first', which may release or replace what 'l' owns}}
}
int after_second(struct list *l) {
  struct node *n = find(l, 1);
  second(l);
  return n ? n->value : 0; // expected-error {{'n' was taken from 'l' before the call to 'second', which may release or replace what 'l' owns}}
}
int text_after_text(struct list *l) {
  struct node *n = find(l, 1);
  if (!n)
    return 0;
  const char *text = n->text;
  set_text(n, "x");
  return text[0]; // expected-error {{'text' was taken from 'n' before the call to 'set_text', which may release or replace what 'n' owns}}
}
int tag_after_grow(struct list *l) {
  struct tag *tag = &l->tags[0];
  grow(l);
  return tag->id; // expected-error {{'tag' was taken from 'l' before the call to 'grow', which may release or replace what 'l' owns}}
}
