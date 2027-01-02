// RFC 0043: a linked list, edited through a pointer to a link, written as a C programmer would,
// with no annotation but the owners and the counts; it runs clean.
// CLEAN
// FLAGS: -O2 -fweavec-safe
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>

struct node {
  int value;
  struct node *WEAVEC_OWNED next;
};
struct list {
  struct node *WEAVEC_OWNED head;
  size_t len;
};

int list_push(struct list *l, int value) {
  struct node *n = malloc(sizeof *n);
  if (n == NULL)
    return -1;
  n->value = value;
  n->next = l->head;
  l->head = n;
  l->len++;
  return 0;
}

int list_append(struct list *l, int value) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return -1;
  n->value = value;
  struct node *WEAVEC_OWNED *tail = &l->head;
  while (*tail)
    tail = &(*tail)->next;
  *tail = n;
  l->len++;
  return 0;
}

int list_pop(struct list *l, int *out) {
  struct node *WEAVEC_OWNED n = l->head;
  if (!n)
    return 0;
  *out = n->value;
  l->head = n->next;
  free(n);
  l->len--;
  return 1;
}

void list_reverse(struct list *l) {
  struct node *WEAVEC_OWNED prev = NULL;
  struct node *WEAVEC_OWNED cur = l->head;
  while (cur) {
    struct node *WEAVEC_OWNED next = cur->next;
    cur->next = prev;
    prev = cur;
    cur = next;
  }
  l->head = prev;
}

int list_remove(struct list *l, int value) {
  int removed = 0;
  struct node *WEAVEC_OWNED *link = &l->head;
  while (*link != NULL) {
    if ((*link)->value == value) {
      struct node *WEAVEC_OWNED dead = *link;
      *link = dead->next;
      free(dead);
      l->len--;
      removed++;
    } else {
      link = &(*link)->next;
    }
  }
  return removed;
}

void list_insert_sorted(struct list *l, struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  if (n->next)
    abort();
  struct node *WEAVEC_OWNED *link = &l->head;
  while (*link && (*link)->value < n->value)
    link = &(*link)->next;
  n->next = *link;
  *link = n;
}

void list_free(struct list *WEAVEC_DROPS l) {
  struct node *WEAVEC_OWNED n = l->head;
  l->head = NULL;
  while (n) {
    struct node *WEAVEC_OWNED next = n->next;
    free(n);
    n = next;
  }
  l->len = 0;
}

int main(void) {
  struct list l = {0};
  for (int i = 0; i < 5; i++)
    if (list_push(&l, i) || list_append(&l, i * 10))
      goto out;
  list_reverse(&l);
  list_remove(&l, 3);
  int x = 0;
  if (list_pop(&l, &x))
    printf("%d %zu\n", x, l.len);
  for (const struct node *n = l.head; n; n = n->next)
    printf("%d ", n->value);
  puts("");
out:
  list_free(&l);
  return 0;
}
