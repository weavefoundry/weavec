// A cursor walks to where a list is cut, a second local has the last node
// that stays, and what is after it is released (RFC 0043, amendment 358).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct entry {
  int term;
  char *WEAVEC_OWNED key;
};
struct seg {
  struct seg *WEAVEC_OWNED next;
  int base, count;
  struct entry entries[4];
};
struct log {
  struct seg *WEAVEC_OWNED head, *tail;
};
static void clear(struct entry *e) {
  free(e->key);
  memset(e, 0, sizeof *e);
}
static void seg_free(struct seg *WEAVEC_OWNED s) {
  for (int i = 0; i < s->count; i++)
    clear(&s->entries[i]);
  free(s);
}
void truncates(struct log *l, int index) {
  struct seg **at = &l->head, *last = NULL;
  while (*at && (*at)->base + (*at)->count <= index) {
    last = *at;
    at = &(*at)->next;
  }
  struct seg *s = *at;
  if (s && s->base < index) {
    while (s->base + s->count > index)
      clear(&s->entries[--s->count]);
    last = s;
    at = &s->next;
  }
  while (*at) {
    struct seg *gone = *at;
    *at = gone->next;
    seg_free(gone);
  }
  l->tail = last;
}
void cuts(struct log *l, int index) {
  struct seg **at = &l->head, *last = NULL;
  while (*at && (*at)->base <= index) {
    last = *at;
    at = &(*at)->next;
  }
  struct seg *rest = *at;
  *at = NULL;
  l->tail = last;
  while (rest) {
    struct seg *next = rest->next;
    seg_free(rest);
    rest = next;
  }
}
int not_in_each_turn(struct log *l, int step) {
  struct seg **at = &l->head, *last = NULL;
  while (*at) {
    last = *at;
    if (step)
      at = &(*at)->next;
    if (last->base > step)
      break;
  }
  if (*at) {
    struct seg *gone = *at;
    *at = gone->next;
    free(gone);
  }
// expected-error@+1 {{'last' points into what '*at' owned before it was replaced [weavec-safe:stale-borrow]}}
  return last ? last->base : 0;
}
int one_too_far(struct log *l, int n) {
  struct seg **at = &l->head, *last = NULL;
  while (*at) {
    at = &(*at)->next;
    last = *at;
    if (n--)
      break;
  }
  if (*at) {
    struct seg *gone = *at;
    *at = gone->next;
    free(gone);
  }
// expected-error@+1 {{'last' points into what '*at' owned before it was replaced [weavec-safe:stale-borrow]}}
  return last ? last->base : 0;
}
int from_the_start(struct log *l, int n) {
  struct seg **at = &l->head, *last = NULL;
  while (*at) {
    last = *at;
    at = &(*at)->next;
    if (n--)
      break;
  }
  at = &l->head;
  if (*at) {
    struct seg *gone = *at;
    *at = gone->next;
    free(gone);
  }
// expected-error@+1 {{'last' points into what 'gone' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return last ? last->base : 0;
}
