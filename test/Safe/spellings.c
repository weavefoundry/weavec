// RFC 0041 amendment 50: one spelling. A 'while' that counts, '(*p).n', a
// cast to 'void', commas, the blocks that macros write and the 'else' of an
// empty 'if' say what the usual form says.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct node {
  struct node *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
};
struct list {
  struct node *WEAVEC_OWNED head;
};
struct table {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(n) at;
  size_t n;
};

// A `while` that counts.
void drop_counted(struct table *WEAVEC_OWNED t) {
  size_t i = 0;
  while (i < t->n) {
    free(t->at[i]);
    i++;
  }
  free(t->at);
  free(t);
}
void drop_added(struct table *WEAVEC_OWNED t) {
  size_t i;
  i = 0;
  while (i < t->n) {
    free((void *)t->at[i]);
    i = i + 1;
  }
  free((void *)t->at);
  free((void *)t);
}
void drop_plus(struct table *WEAVEC_OWNED t) {
  for (size_t i = 0; i < t->n; i += 1)
    free(t->at[i]);
  free(t->at);
  free(t);
}
void drop_within(struct table *WEAVEC_OWNED t) {
  {
    size_t i = 0;
    while (i < t->n) {
      free(t->at[i]);
      ++i;
    }
  }
  free(t->at);
  free(t);
}

// Opening and closing a gap.
void insert_at(struct table *t, size_t i, char *WEAVEC_OWNED s) {
  size_t j = t->n - 1;
  while (j > i) {
    t->at[j] = t->at[j - 1];
    j = j - 1;
  }
  t->at[i] = s;
}

// `(*p).n`, and `(void)`.
void push(struct list *l, struct node *WEAVEC_OWNED n) {
  (*n).next = (*l).head;
  (void)(l->head = n);
}
void drop(struct list *l) {
  while ((*l).head) {
    struct node *n = (*l).head;
    (*l).head = (*n).next;
    (void)free((*n).name), free(n);
  }
}

// Assignments joined by commas, in a loop's body and behind a label.
void drop_commas(struct list *l) {
  struct node *n, *next;
  for (n = l->head; n; n = next)
    next = n->next, free(n->name), free(n);
  l->head = NULL;
}
void push_commas(struct list *l, struct node *WEAVEC_OWNED n, int k) {
  switch (k) {
  case 0:
    n->next = l->head, l->head = n;
    break;
  default:
    free(n->name), free(n);
  }
}

// What macros write.
#define PUSH(l, n)                                                             \
  do {                                                                         \
    (n)->next = (l)->head;                                                     \
    (l)->head = (n);                                                           \
  } while (0)
#define FREE(p)                                                                \
  do {                                                                         \
    free(p);                                                                   \
    (p) = NULL;                                                                \
  } while (0)
#define CHECK(c)                                                               \
  if (c)                                                                       \
    ;                                                                          \
  else                                                                         \
    abort()
void name_first(struct list *l, struct node *WEAVEC_OWNED n, const char *s) {
  if (n->name)
    FREE(n->name);
  PUSH(l, n);
  l->head->name = strdup(s);
}

// An empty `if`, whose `else` does it.
int pop(struct list *l, char *WEAVEC_OWNED *name) {
  struct node *n = l->head;
  if (!n)
    return 0;
  l->head = n->next;
  *name = n->name;
  free(n);
  return 1;
}
char *WEAVEC_OWNED copy(const char *s) {
  char *p = malloc(strlen(s) + 1);
  CHECK(p);
  strcpy(p, s);
  return p;
}
void drop_either(struct node *WEAVEC_OWNED n) {
  if (n == NULL)
    ;
  else {
    free(n->name);
    free(n);
  }
}
