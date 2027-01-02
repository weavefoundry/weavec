// RFC 0043 amendment 123: a flag, or a test made twice, says which paths own a
// block.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct n { struct n *WEAVEC_OWNED next; struct n *prev; int v; };
struct l { struct n *WEAVEC_OWNED head; };
int use(const char *s);
int c1(const char *s) {
  char stack[64];
  char *buf = stack;
  bool heap = false;
  size_t n = strlen(s) + 1;
  if (n > sizeof stack) {
    buf = malloc(n);
    if (!buf) return -1;
    heap = true;
  }
  memcpy(buf, s, n);
  int r = use(buf);
  if (heap) free(buf);
  return r;
}
int c2(struct l *l, int v, bool front) {
  struct n *x = calloc(1, sizeof *x);
  if (!x) return -1;
  x->v = v;
  bool added = false;
  if (front && l->head == NULL) { l->head = x; added = true; }
  if (!added) free(x);
  return added;
}
char *WEAVEC_OWNED c3(const char *s, bool dup) {
  char *t = NULL;
  if (dup) t = strdup(s);
  if (dup && !t) return NULL;
  int r = use(dup ? t : s);
  if (r) { if (dup) free(t); return NULL; }
  return dup ? t : NULL;
}
int c4(int k) {
  int err = 0;
  char *a = malloc(10);
  if (!a) return -1;
  if (k == 3) { free(a); err = 1; }
  if (err) return err;
  a[0] = 1;
  free(a);
  return 0;
}
int c5(int k) {
  char *a = malloc(10);
  if (!a) return -1;
  if (k == 3) free(a);
  if (k != 3) { a[0] = 1; free(a); }
  return 0;
}
int c6(struct l *l, int v, bool own) {
  struct n *x = calloc(1, sizeof *x);
  if (!x) return -1;
  if (own) { struct n *f = l->head; x->next = f; l->head = x; }
  x->v = v;
  if (!own) free(x);
  return 0;
}

/// The node before is written under one test, and the head under its opposite.
struct t { struct t *WEAVEC_OWNED next; struct t *prev; struct t *WEAVEC_OWNED child; };
struct t *WEAVEC_OWNED detach(struct t *p, struct t *n) {
  if (n != p->child) n->prev->next = n->next;
  if (n->next != NULL) n->next->prev = n->prev;
  if (n == p->child) p->child = n->next;
  n->prev = NULL;
  n->next = NULL;
  return n;
}
int two(int kind) {
  char *name = NULL;
  char *text = malloc(4);
  if (!text) return -1;
  if (kind == 1) { name = text; }
  if (kind != 1) free(text);
  if (kind == 1) free(name);
  return 0;
}
int rounds(int n) {
  char *line = NULL;
  bool have = false;
  for (int i = 0; i < n; i++) {
    if (!have) {
      line = malloc(80);
      if (!line) return -1;
      have = true;
    }
    line[0] = (char)i;
    if (i % 3 == 0) { free(line); have = false; }
  }
  if (have) free(line);
  return 0;
}
