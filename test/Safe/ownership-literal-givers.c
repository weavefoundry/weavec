// RFC 0043, amendment 256: the local whose block a struct literal takes
// points into what the struct owns then.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct c {
  int at;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL text;
  struct c *WEAVEC_OWNED next;
};
struct in {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL text;
  int n;
};
struct w {
  struct in a;
  struct in b[2];
};
void t1(struct c *c) {
  char *s = strdup("a");
  if (!s)
    return;
  free(c->text);
  c->text = s;
  c->at = (int)strlen(s);
} // one
void t2(struct c *c) {
  char *s = strdup("a");
  if (!s)
    return;
  free(c->text);
  *c = (struct c){1, s, c->next};
  c->at = (int)strlen(s);
} // one
void t3(struct in *c) {
  char *s = strdup("a");
  if (!s)
    return;
  free(c->text);
  *c = (struct in){.text = s};
  c->n = (int)strlen(s);
} // one
int t4(void) {
  char *s = strdup("a");
  if (!s)
    return 0;
  struct in c = {s, 1};
  c.n = (int)strlen(s);
  int n = c.n;
  free(c.text);
  return n;
} // one
int t5(void) {
  char *s = strdup("a");
  if (!s)
    return 0;
  struct in c = {s, 1};
  free(c.text);
// expected-error@+1 {{'s' points into what 'c.text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return (int)strlen(s);
}
void t6(struct in *c) {
  char *s = strdup("a");
  if (!s)
    return;
  free(c->text);
  *c = (struct in){.text = s};
  free(c->text);
  c->text = NULL;
// expected-error@+1 {{'s' points into what 'c->text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  c->n = (int)strlen(s);
}
void t7(struct w *c) {
  char *s = strdup("a");
  if (!s)
    return;
  free(c->a.text);
  c->a = (struct in){s, 1};
  c->a.n = (int)strlen(s);
} // one
void t8(struct w *c, int i) {
  char *s = strdup("a");
  if (!s)
    return;
  free(c->b[i & 1].text);
  c->b[i & 1] = (struct in){s, 1};
  c->a.n = (int)strlen(s);
} // one
void t9(struct w *c, int i) {
  char *s = strdup("a");
  if (!s)
    return;
  free(c->b[i & 1].text);
  c->b[i & 1] = (struct in){s, 1};
  free(c->b[i & 1].text);
  c->b[i & 1].text = NULL;
// expected-error@+1 {{'s' points into what 'c->b[...].text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  c->a.n = (int)strlen(s);
}
struct inb {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL text;
  int n;
};
struct nb {
  struct inb a;
  struct nb *WEAVEC_OWNED next;
};
struct lb {
  struct nb *WEAVEC_OWNED head;
  int n;
};
static void clearb(struct lb *l) {
  while (l->head) {
    struct nb *x = l->head;
    l->head = x->next;
    free(x->a.text);
    free(x);
  }
}
void ab(struct lb *l) {
  char *s = strdup("a");
  struct nb *n = calloc(1, sizeof *n);
  if (!s || !n)
    abort();
  *n = (struct nb){{s, 1}, l->head};
  l->head = n;
  l->n = (int)strlen(s);
} // one
void bb(struct lb *l) {
  char *s = strdup("a");
  struct nb *n = calloc(1, sizeof *n);
  if (!s || !n)
    abort();
  *n = (struct nb){{s, 1}, l->head};
  l->head = n;
  clearb(l);
// expected-error@+1 {{'s' was taken from 'l' before the call to 'clearb', which may release or replace what 'l' owns [weavec-safe:stale-borrow]}}
  l->n = (int)strlen(s);
}
void cb(struct lb *l) {
  char *s = strdup("a");
  struct nb *n = calloc(1, sizeof *n);
  if (!s || !n)
    abort();
  *n = (struct nb){{s, 1}, l->head};
  free(n->a.text);
  n->a.text = NULL;
  l->head = n;
// expected-error@+1 {{'s' points into what 'n->a.text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  l->n = (int)strlen(s);
}
void db(struct lb *l) {
  char *s = strdup("a");
  struct nb *n = calloc(1, sizeof *n);
  if (!s || !n)
    abort();
  *n = (struct nb){{s, 1}, l->head};
  l->head = n;
// expected-error@+1 {{'s' is given up again after it was moved into '*n' [weavec-safe:owner-moved]}}
  free(s);
}
void eb(struct lb *l) {
  char *s = strdup("a");
  if (!s)
    abort();
  struct inb v = {s, 1};
  v.n = (int)strlen(s);
  free(v.text);
  l->n = 0;
} // one
void fb(struct lb *l) {
  char *s = strdup("a");
  if (!s)
    abort();
  struct inb v = {s, 1};
  free(v.text);
  v = (struct inb){0};
// expected-error@+1 {{'s' points into what 'v.text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  l->n = (int)strlen(s);
}
void gb(struct lb *l) {
  char *s = strdup("a");
  if (!s)
    abort();
  struct inb v = {s, 1};
  struct inb w = v;
  l->n = (int)strlen(s);
  free(w.text);
} // one
void hb(struct lb *l) {
  char *s = strdup("a");
  if (!s)
    abort();
  struct inb v = {s, 1};
  struct inb w = v;
  free(w.text);
// expected-error@+1 {{'s' points into what 'w.text' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  l->n = (int)strlen(s);
}
void ib(struct lb *l) {
  char *s = strdup("a");
  if (!s)
    abort();
  struct inb v = {s, 1};
  s = NULL;
  free(v.text);
  l->n = 0;
} // one
void jb(struct lb *l) {
  char *s = strdup("a");
  if (!s)
    abort();
  struct inb v = {s, 1};
  s = strdup("b");
  if (s)
    l->n = (int)strlen(s);
  free(s);
  free(v.text);
} // one
