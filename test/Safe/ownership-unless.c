// RFC 0043 amendment 75: a static function takes the block it is given when it
// succeeds, and leaves it to its caller when it fails.
// RUN: %weavec_cc -DACCEPT -fsyntax-only %s
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

struct row {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) cells;
  int count;
};
struct node {
  struct node *WEAVEC_OWNED next;
  int key;
};
struct list {
  struct node *WEAVEC_OWNED head;
  int count, limit;
};

void list_free(struct node *WEAVEC_OWNED n);

static int row_add(struct row *row, char *WEAVEC_OWNED cell) {
  char **cells = realloc(row->cells, sizeof(char *) * (size_t)(row->count + 1));
  if (!cells)
    return -1;
  cells[row->count++] = cell;
  row->cells = cells;
  return 0;
}
int row_text(struct row *row, const char *text) {
  char *cell = strdup(text);
  if (!cell || row_add(row, cell) != 0) {
    free(cell);
    return -1;
  }
  return 0;
}
// The result in a local, and a function that hands the answer on.
static bool list_add(struct list *l, struct node *WEAVEC_OWNED n) {
  if (l->count >= l->limit)
    return false;
  n->next = l->head;
  l->head = n;
  l->count++;
  return true;
}
static bool add_key(struct list *l, struct node *WEAVEC_OWNED n, int key) {
  n->key = key;
  return list_add(l, n);
}
int insert(struct list *l, int key) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return -1;
  bool added = add_key(l, n, key);
  if (!added)
    free(n);
  return added ? 0 : -1;
}

#ifndef ACCEPT
int ignored(struct list *l) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return -1;
  list_add(l, n);
  return 0; // expected-error {{returning while 'n' may still own its block, which 'list_add' takes only with some results [weavec-safe:owner-leak]}}
}
int wrong(struct list *l) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return -1;
  if (list_add(l, n)) {
    free(n); // expected-error {{'n' is given up again after it was moved to 'list_add' [weavec-safe:owner-moved]}}
    return 0;
  }
  return -1; // expected-error {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
}
static struct node *WEAVEC_OWNED make(void) {
  return calloc(1, sizeof(struct node));
}
int direct(struct list *l) {
  return list_add(l, make()) ? 0 : -1; // expected-error {{'list_add' does not take the block of 'make()' with some results, and nothing owns it then [weavec-safe:owner-leak]}}
}
// Another file may call it: its declaration says that it takes the node.
bool shared(struct list *l, struct node *WEAVEC_OWNED n) {
  if (l->count >= l->limit)
    return false; // expected-error {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
  n->next = l->head;
  l->head = n;
  l->count++;
  return true;
}
// What the block owns may be another then.
static bool add_linked(struct list *l, struct node *WEAVEC_OWNED n) {
  n->next = calloc(1, sizeof *n);
  return list_add(l, n); // expected-error {{'n->next' is assigned over by 'list_add' while it may still own its block}}
}
void fills(struct list *l) {
  struct node *n = calloc(1, sizeof *n);
  if (n && !add_linked(l, n))
    free(n); // expected-error {{'n->next' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
}
// One result says both.
static bool unclear(struct list *l, struct node *WEAVEC_OWNED n) {
  if (l->limit == 0) {
    list_free(n);
    return false;
  }
  if (l->count >= l->limit)
    return false; // expected-error {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
  n->next = l->head;
  l->head = n;
  return true;
}
void use_unclear(struct list *l, struct node *WEAVEC_OWNED n) {
  unclear(l, n);
}
#endif
