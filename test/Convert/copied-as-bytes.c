// Objects copied with memcpy, which are then given blocks of their own.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct item {
  int id;
  char *name;
  struct item *next;
};
struct item *item_copy(const struct item *i) {
  struct item *n = malloc(sizeof *n);
  if (!n)
    return NULL;
  memcpy(n, i, sizeof *n);
  n->next = NULL;
  n->name = strdup(i->name);
  if (!n->name) {
    free(n);
    return NULL;
  }
  return n;
}
struct item *list_copy(const struct item *i) {
  struct item *head = NULL, **tail = &head;
  for (; i; i = i->next) {
    *tail = item_copy(i);
    if (!*tail)
      break;
    tail = &(*tail)->next;
  }
  return head;
}
void item_free(struct item *i) {
  free(i->name);
  free(i);
}
void list_free(struct item *i) {
  while (i) {
    struct item *n = i->next;
    item_free(i);
    i = n;
  }
}
struct item *push(struct item *l, int id, const char *name) {
  struct item *n = malloc(sizeof(struct item));
  if (!n)
    exit(1);
  struct item made = {id, strdup(name), l};
  memcpy(n, &made, sizeof(struct item));
  return n;
}
int main(void) {
  struct item *l = push(push(push(NULL, 1, "one"), 2, "two"), 3, "three");
  struct item *c = list_copy(l);
  free(l->name);
  l->name = strdup("changed");
  for (struct item *i = c; i; i = i->next)
    printf("%d %s\n", i->id, i->name);
  list_free(l);
  list_free(c);
  return 0;
}
