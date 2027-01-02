// A node that takes the place of another in a list that is linked both ways,
// in the orders that programs write the links in (RFC 0043, amendments 336 to
// 340).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <stdlib.h>
#include <weavec.h>

struct node {
  int k;
  struct node *WEAVEC_OWNED first, *last;
  struct node *WEAVEC_OWNED next, *prev, *up;
};
static void node_free(struct node *WEAVEC_OWNED n) {
  if (!n)
    return;
  struct node *c = n->first;
  while (c) {
    struct node *next = c->next;
    node_free(c);
    c = next;
  }
  free(n);
}

// The links of the new node first, then those of its neighbors.
void replace1(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->up = p;
  with->prev = old->prev;
  with->next = old->next;
  if (old->prev)
    old->prev->next = with;
  else
    p->first = with;
  if (old->next)
    old->next->prev = with;
  else
    p->last = with;
  old->up = old->prev = old->next = NULL;
  node_free(old);
}
void replace2(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->next = old->next;
  if (old->next)
    old->next->prev = with;
  else
    p->last = with;
  with->prev = old->prev;
  if (old->prev)
    old->prev->next = with;
  else
    p->first = with;
  old->up = old->prev = old->next = NULL;
  node_free(old);
}
void replace3(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->next = old->next;
  if (with->next)
    with->next->prev = with;
  else
    p->last = with;
  with->prev = old->prev;
  if (with->prev)
    with->prev->next = with;
  else
    p->first = with;
  old->next = NULL;
  node_free(old);
}

// Where a loop walks the list, by a local that saved the next node.
int ren(struct node *s) {
  int n = 0;
  for (struct node *c = s->first, *next; c; c = next) {
    next = c->next;
    if (c->k == 3) {
      struct node *w = calloc(1, sizeof *w);
      if (!w)
        abort();
      w->next = c->next;
      w->prev = c->prev;
      if (c->prev)
        c->prev->next = w;
      else
        s->first = w;
      if (c->next)
        c->next->prev = w;
      else
        s->last = w;
      c->next = NULL;
      node_free(c);
      n++;
    }
  }
  return n;
}
int r0(struct node *s) {
  struct node *c = s->first;
  while (c && c->k != 3)
    c = c->next;
  if (!c)
    return 0;
  struct node *w = calloc(1, sizeof *w);
  if (!w)
    abort();
  w->next = c->next;
  w->prev = c->prev;
  if (c->prev)
    c->prev->next = w;
  else
    s->first = w;
  if (c->next)
    c->next->prev = w;
  else
    s->last = w;
  c->next = NULL;
  node_free(c);
  return 1;
}
int r1(struct node *s) {
  for (struct node *c = s->first, *next; c; c = next) {
    next = c->next;
    if (c->k == 3) {
      struct node *w = calloc(1, sizeof *w);
      if (!w)
        abort();
      w->next = c->next;
      w->prev = c->prev;
      if (c->prev)
        c->prev->next = w;
      else
        s->first = w;
      if (next)
        next->prev = w;
      else
        s->last = w;
      c->next = NULL;
      node_free(c);
    }
  }
  return 1;
}
int r2(struct node *s) {
  for (struct node *c = s->first, *next; c; c = next) {
    next = c->next;
    if (c->k == 3) {
      struct node *w = calloc(1, sizeof *w);
      if (!w)
        abort();
      w->next = next;
      w->prev = c->prev;
      if (c->prev)
        c->prev->next = w;
      else
        s->first = w;
      if (next)
        next->prev = w;
      else
        s->last = w;
      c->next = NULL;
      node_free(c);
    }
  }
  return 1;
}
int y1(struct node *s) {
  struct node *c = s->first;
  struct node *next = c->next;
  struct node *w = calloc(1, sizeof *w);
  if (!w)
    abort();
  w->next = next;
  s->first = w;
  c->next = NULL;
  node_free(c);
  return next ? next->k : 0;
}
int y2(struct node *s) {
  struct node *c = s->first;
  struct node *next = c->next;
  struct node *w = calloc(1, sizeof *w);
  if (!w)
    abort();
  w->next = next;
  s->first = w;
  if (next)
    next->prev = w;
  c->next = NULL;
  node_free(c);
  return 0;
}
int y3(struct node *s) {
  for (struct node *c = s->first, *next; c; c = next) {
    next = c->next;
    if (c->k == 3) {
      struct node *w = calloc(1, sizeof *w);
      if (!w)
        abort();
      w->next = next;
      if (c->prev)
        c->prev->next = w;
      else
        s->first = w;
      c->next = NULL;
      node_free(c);
    }
  }
  return 1;
}

// By a function.
static void repl(struct node *old, struct node *WEAVEC_OWNED with) {
  struct node *p = old->up;
  with->next = old->next;
  with->prev = old->prev;
  if (old->prev)
    old->prev->next = with;
  else
    p->first = with;
  if (old->next)
    old->next->prev = with;
  else
    p->last = with;
  old->next = NULL;
  node_free(old);
}
int ren2(struct node *s) {
  int n = 0;
  for (struct node *c = s->first, *next; c; c = next) {
    next = c->next;
    if (c->k == 3) {
      struct node *w = calloc(1, sizeof *w);
      if (!w)
        abort();
      repl(c, w);
      n++;
    }
  }
  return n;
}

// A node that a function took out of a tree that another one made.
static void app(struct node *WEAVEC_ESCAPES up,
                struct node *WEAVEC_OWNED child) {
  child->up = up;
  child->prev = up->last;
  if (up->last)
    up->last->next = child;
  else
    up->first = child;
  up->last = child;
}
static struct node *WEAVEC_OWNED parse(int n) {
  struct node *s = calloc(1, sizeof(struct node));
  if (!s)
    abort();
  for (; n; n--) {
    struct node *c = calloc(1, sizeof(struct node));
    if (!c)
      abort();
    app(s, c);
  }
  return s;
}
static void edit(struct node *s) {
  for (struct node *c = s->first; c; c = c->next)
    if (c->k) {
      struct node *d = c->next;
      c->next = NULL;
      node_free(d);
      return;
    }
}
int m1(void) {
  struct node *f = parse(3);
  node_free(f);
  return 0;
}
int m2(void) {
  struct node *f = parse(3);
  edit(f);
  node_free(f);
  return 0;
}
static struct node *WEAVEC_OWNED det(struct node *s) {
  struct node *p = s->up;
  if (!p)
    return NULL;
  if (s->prev)
    s->prev->next = s->next;
  else
    p->first = s->next;
  if (s->next)
    s->next->prev = s->prev;
  else
    p->last = s->prev;
  s->up = s->prev = s->next = NULL;
  return s;
}
int m4(void) {
  struct node *f = parse(3);
  if (!f)
    return 1;
  struct node *g = det(f->last);
  if (g)
    f->k = g->k;
  node_free(g);
  node_free(f);
  return 0;
}
int m5(struct node *f) {
  struct node *g = det(f->last);
  node_free(g);
  return 0;
}
