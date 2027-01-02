// RFC 0043 amendment 274: a function of the library that is given no pointer,
// 'toupper(c)' or 'rand()', changes and releases nothing of the program's.
// (test/Convert/assembler.c has a case of what stays null.)
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct node {
  char *WEAVEC_OWNED text;
  struct node *WEAVEC_OWNED next;
  int n;
};
struct list {
  struct node *WEAVEC_OWNED head;
  struct node *last;
};
struct list all;
static int shout(char *s, int n) {
  for (int i = 0; i < n; i++)
    s[i] = (char)toupper((unsigned char)s[i]);
  return rand();
}
int a1(int c) {
  struct node *h = all.head;
  if (!h)
    return 0;
  int k = toupper(c) + rand() + abs(c);
  return h->n + k;
}
int a4(struct list *l) {
  struct node *n = calloc(1, sizeof *n);
  if (!n)
    return 0;
  int k = (int)floor(sqrt(2.0)) + toupper(1);
  if (!l->head) {
    l->head = n;
    n = NULL;
    k = toupper(k);
  }
  free(n);
  return k;
}
int a5(struct list *l, char *s) {
  struct node *h = l->head;
  if (!h)
    return 0;
  shout(s, 3);
  return h->n;
}
void a6(struct list *l) {
  struct node *n = malloc(sizeof *n);
  if (!n)
    abort();
  n->text = NULL;
  n->next = NULL;
  n->n = toupper(3);
  if (!n->next)
    n->n = tolower(3);
  free(n);
}
int a7(struct list *l, int c) {
  struct node *h = l->head;
  if (!h)
    return 0;
  srand(1);
  int ok = l->last != NULL;
  (void)toupper(c);
  if (l->last)
    c++;
  return h->n + ok;
}
void a8(int c) {
  char *s = strdup("x");
  int k = isdigit(c);
  if (c)
    free(s);
  (void)toupper(k);
  if (!c)
    free(s);
}
struct state {
  struct node *WEAVEC_OWNED node;
  int line;
};
static void step(struct state *s, int c) {
  s->line += toupper(c);
  s->node->n = rand();
}
void a9(int c) {
  struct state s = {.node = calloc(1, sizeof(struct node))};
  if (!s.node)
    abort();
  step(&s, c);
  free(s.node);
}
void other(struct state *s, int c);
static void leap(struct state *s, int c) {
  s->line += toupper(c);
  other(s, c);
}
void b1(int c) {
  struct state s = {.node = calloc(1, sizeof(struct node))};
  if (!s.node)
    abort();
  leap(&s, c);
// expected-error@+2 {{'s.node->text' may still own its block when 's.node' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'s.node->next' may still own its block when 's.node' is released [weavec-safe:owner-leak]}}
  free(s.node);
}
