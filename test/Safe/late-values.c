// RFC 0041 amendment 50: locals that are declared first and get their value
// later, as C89 has them, and a test that a local keeps until the next
// statement.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
  int refs;
};
struct list {
  struct node *WEAVEC_OWNED head, *tail;
  int count;
};

// Every local declared first.
struct node *WEAVEC_OWNED make(const char *name) {
  struct node *n;
  char *copy;
  size_t len;

  len = strlen(name) + 1;
  copy = malloc(len);
  if (copy == NULL)
    return NULL;
  memcpy(copy, name, len);
  n = calloc(1, sizeof *n);
  if (n == NULL) {
    free(copy);
    return NULL;
  }
  n->name = copy;
  return n;
}
void append(struct list *l, struct node *WEAVEC_OWNED n) {
  struct node **at;
  at = l->tail ? &l->tail->next : &l->head;
  *at = n;
  l->tail = n;
}
struct node *WEAVEC_OWNED take_first(struct list *l) {
  struct node *n = NULL;
  n = l->head;
  if (n == NULL)
    return NULL;
  l->head = n->next;
  if (l->head == NULL)
    l->tail = NULL;
  n->next = NULL;
  return n;
}
int take_named(struct list *l, const char *name) {
  struct node **link, *n;
  for (link = &l->head; *link; link = &(*link)->next) {
    n = *link;
    if (strcmp(n->name, name) == 0) {
      *link = n->next;
      if (l->tail == n)
        l->tail = NULL;
      free(n->name);
      free(n);
      return 1;
    }
  }
  return 0;
}

// A test that a local keeps until the next statement.
int grow(struct node *n, size_t len) {
  char *larger = realloc(n->name, len);
  const bool failed = larger == NULL;
  if (failed)
    return -1;
  n->name = larger;
  return 0;
}
int is_empty(const struct list *l) {
  int empty;
  empty = l->head == NULL ? 1 : 0;
  return empty;
}
struct node *WEAVEC_OWNED checked(const char *name) {
  struct node *n = make(name);
  bool made = n != NULL ? true : false;
  if (!made)
    abort();
  return n;
}
