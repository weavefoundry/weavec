// RFC 0043 amendment 137: an owner in an element, or in a struct that a
// reference names, is stored over with nothing between the two stores that
// could have taken the first block.
// RUN: %weavec_cc -fsyntax-only -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
WEAVEC_SAFE_FILE

struct item {
  char *WEAVEC_OWNED title;
  char *WEAVEC_OWNED body;
  int kind;
};
struct list {
  struct item *WEAVEC_OWNED items;
  int n;
  struct item *cur;
  char *WEAVEC_OWNED *WEAVEC_OWNED names;
};
void reset(void);
void item_clear(struct item *it);
static char *WEAVEC_OWNED dup(const char *s) {
  char *t = malloc(strlen(s) + 1);
  if (!t)
    abort();
  strcpy(t, s);
  return t;
}

// Something is between the two, or only one of them runs.

int tested(struct list *l) {
  struct item *it = l->cur;
  it->title = strdup("a");
  if (!it->title)
    it->title = strdup("b");
  return it->title != NULL;
}

void released(struct list *l) {
  struct item *it = l->cur;
  it->title = strdup("a");
  free(it->title);
  it->title = strdup("b");
}

void other_function(struct list *l) {
  struct item *it = l->cur;
  it->title = strdup("a");
  reset();
  it->title = strdup("b");
}

void given_away(struct list *l) {
  struct item *it = l->cur;
  it->title = strdup("a");
  item_clear(it);
  it->title = strdup("b");
}

void stepped(struct list *l) {
  struct item *it = l->cur;
  it->title = strdup("a");
  it++;
  it->title = strdup("b");
}

void other_index(struct list *l, int i) {
  l->items[i].title = strdup("a");
  i++;
  l->items[i].title = strdup("b");
}

void appended(struct list *l) {
  l->names[l->n++] = strdup("a");
  l->names[l->n++] = strdup("b");
}

void counted(struct list *l) {
  l->names[l->n] = strdup("a");
  l->n++;
  l->names[l->n] = strdup("b");
}

void other_item(struct list *l) {
  l->cur->title = strdup("a");
  l->cur = &l->items[1];
  l->cur->title = strdup("b");
}

void other_member(struct list *l) {
  struct item *it = l->cur;
  it->title = strdup("a");
  it->body = strdup("b");
  it->title[0] = 'x';
}

void fallback(struct list *l) {
  struct item *it = l->cur;
  if (!(it->title = strdup("a")))
    it->title = dup("b");
}

void compared(struct list *l) {
  struct item *it = l->cur;
  if ((it->title = strdup("a")) == NULL) {
    it->title = dup("b");
    return;
  }
  it->body = dup(it->title);
}

void taken(struct list *l) {
  struct item *it = l->cur;
  it->title = strdup("a");
  char *t = it->title;
  it->title = strdup("b");
  free(t);
}

void each(struct list *l) {
  for (int i = 0; i < l->n; i++)
    l->items[i].title = strdup("x");
}

void branches(struct list *l, int k) {
  if (k)
    l->items[0].title = strdup("x");
  else
    l->items[0].title = strdup("y");
}

void cases(struct list *l, int k) {
  switch (k) {
  case 0:
    l->items[0].title = strdup("x");
    break;
  default:
    l->items[0].title = strdup("y");
  }
}

void copied(struct list *l) {
  struct item *it = l->cur;
  it->title = strdup("a");
  struct item old = *it;
  *it = (struct item){0};
  it->title = strdup("b");
  free(old.title);
  free(old.body);
}

void zeroed(struct list *l) {
  struct item *it = l->cur;
  it->title = strdup("a");
  memset(it, 0, sizeof *it);
  it->title = strdup("b");
}

// The first block is lost.
void printed(struct list *l) {
  struct item *it = l->cur;
  it->title = dup("a");
  printf("%s\n", it->title);
  // expected-error@+1 {{'it->title' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  it->title = dup("b");
}

int on_success(struct list *l) {
  struct item *it = l->cur;
  it->title = strdup("a");
  if (!it->title)
    return -1;
  // expected-error@+1 {{'it->title' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  it->title = strdup("b");
  return 0;
}

int one_of_two(struct list *l) {
  struct item *it = &l->items[l->n++];
  it->title = strdup("a");
  it->body = strdup("a");
  if (!it->title || !it->body)
    return -1;
  it->kind = 1;
  // expected-error@+1 {{'it->title' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  it->title = strdup("b");
  return 0;
}

void element(struct list *l) {
  l->names[0] = dup("a");
  // expected-error@+1 {{'l->names[0]' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  l->names[0] = dup("b");
}

void cleared(struct list *l, char *WEAVEC_OWNED t) {
  struct item *it = l->cur;
  it->title = t;
  // expected-error@+1 {{'it->title' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  it->title = NULL;
}
