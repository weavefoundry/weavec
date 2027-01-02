// RFC 0043, amendment 256: a struct whose owner was moved out may be given to
// a function of the file that leaves that member alone; and a pointer to one
// of several named places is not in a block that another of them owns.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct c {
  int at;
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED_OR_NULL text;
  struct c *WEAVEC_OWNED next;
};
struct e {
  struct c *WEAVEC_OWNED undo, *WEAVEC_OWNED redo, *WEAVEC_OWNED third;
  int cur;
  const struct c *last;
};
static int reads(const struct c *c) { return c->next ? c->next->at : 0; }
static int via(const struct c *c) {
  const struct c *d = c;
  return d->next ? 1 : 0;
}
static int at(const struct c *c) { return c->at; }
static int at2(const struct c *c) { return at(c) + (c->text ? c->text[0] : 0); }
static void set(struct c *c) {
  c->at = 1;
  free(c->text);
  c->text = NULL;
}
static void setn(struct c *c) { c->next = NULL; }
static struct c *WEAVEC_OWNED get(struct e *e) {
  struct c *c = e->undo;
  if (c) {
    e->undo = c->next;
    c->next = NULL;
  }
  return c;
}
void a(struct e *e) {
  struct c *c = e->undo;
  if (!c)
    return;
  e->undo = c->next;
// expected-error@+1 {{'c' is passed to 'reads' while 'c->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  e->cur = reads(c);
  c->next = e->redo;
  e->redo = c;
}
void b(struct e *e) {
  struct c *c = e->undo;
  if (!c)
    return;
  e->undo = c->next;
// expected-error@+1 {{'c' is passed to 'via' while 'c->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  e->cur = via(c);
  c->next = e->redo;
  e->redo = c;
}
void f(struct e *e) {
  struct c *c = e->undo;
  if (!c)
    return;
  e->undo = c->next;
  e->cur = at2(c);
  c->next = e->redo;
  e->redo = c;
} // one
void g(struct e *e) {
  struct c *c = e->undo;
  if (!c)
    return;
  e->undo = c->next;
  set(c);
  c->next = e->redo;
  e->redo = c;
} // one
void h(struct e *e) {
  struct c *c = e->undo;
  if (!c)
    return;
  e->undo = c->next;
// expected-error@+1 {{'c' is passed to 'setn' while 'c->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  setn(c);
  c->next = e->redo;
  e->redo = c;
}
void j(struct e *e, bool u) {
  struct c **from = u ? &e->undo : &e->redo,
           **to = u ? &e->undo->next : &e->third;
  struct c *c = *from;
  if (!c)
    return;
  *from = NULL;
  free(c->text);
// expected-error@+2 {{'c->next->text' may still own its block when 'c->next' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'c->next->next' may still own its block when 'c->next' is released [weavec-safe:owner-leak]}}
  free(c->next);
  free(c);
// expected-error@+1 {{'to' points into what '*from' owned before it was replaced [weavec-safe:stale-borrow]}}
  if (*to)
    (*to)->at = 1;
}
void k(struct e *e, bool u) {
  struct c **from = u ? &e->undo : &e->redo,
           **to = u ? &e->undo->next : &e->third;
  struct c *c = *from;
  if (!c)
    return;
  *from = c->next;
  c->next = NULL;
  free(c->text);
  free(c);
// expected-error@+1 {{'to' points into what '*from' owned before it was replaced [weavec-safe:stale-borrow]}}
  if (*to)
    (*to)->at = 1;
}
void l(struct e *e, bool u) {
  struct c **from = u ? &e->undo : &e->redo, **to = &e->third;
  if (u)
    to = &(*from)->next;
  struct c *c = *from;
  if (!c)
    return;
  *from = c->next;
  c->next = NULL;
  free(c->text);
  free(c);
// expected-error@+1 {{'to' points into what '*from' owned before it was replaced [weavec-safe:stale-borrow]}}
  if (*to)
    (*to)->at = 1;
}
void n(struct e *e, bool u) {
  struct c **from = u ? &e->undo : &e->redo, **to = &e->undo;
  while (*to)
    to = &(*to)->next;
  struct c *c = *from;
  if (!c)
    return;
  *from = c->next;
  c->next = NULL;
  free(c->text);
  free(c);
// expected-error@+1 {{'to' points into what '*from' owned before it was replaced [weavec-safe:stale-borrow]}}
  if (*to)
    (*to)->at = 1;
}
void o(struct e *e, bool u) {
  struct c **from = u ? &e->undo : &e->redo;
  struct c *first = e->undo;
  struct c *c = *from;
  if (!c)
    return;
  *from = c->next;
  c->next = NULL;
  free(c->text);
  free(c);
  if (first)
// expected-error@+1 {{'first' points into what '*from' owned before it was replaced [weavec-safe:stale-borrow]}}
    first->at = 1;
}
void p(struct e *e, struct e *x, bool u) {
  struct c **from = u ? &e->undo : &e->redo,
           **to = u ? &x->undo->next : &x->redo;
  struct c *c = *from;
  if (!c)
    return;
  *from = c->next;
  c->next = NULL;
  free(c->text);
  free(c);
  if (*to)
    (*to)->at = 1;
}
struct changeb {
  int at;
  char *WEAVEC_OWNED text;
  struct changeb *WEAVEC_OWNED next;
};
struct edb {
  struct changeb *WEAVEC_OWNED undo, *WEAVEC_OWNED redo;
  int cur;
};
static void applyb(struct edb *e, const struct changeb *c, bool f) {
  e->cur = f ? c->at : -c->at;
}
void ab(struct edb *e) {
  struct changeb *c = e->undo;
  if (!c)
    return;
  e->undo = c->next;
  applyb(e, c, true);
  c->next = e->redo;
  e->redo = c;
} // one
void bb(struct edb *e, bool undo) {
  struct changeb **from = undo ? &e->undo : &e->redo,
                 **to = undo ? &e->redo : &e->undo;
  struct changeb *c = *from;
  if (!c)
    return;
  *from = c->next;
  c->next = *to;
  *to = c;
} // one
void cb(struct edb *e, bool undo) {
  struct changeb **from = undo ? &e->undo : &e->redo,
                 **to = undo ? &e->redo : &e->undo;
  struct changeb *c = *from;
  if (!c)
    return;
  *from = c->next;
  applyb(e, c, undo);
  c->next = *to;
  *to = c;
} // one
void db(struct edb *e) {
  struct changeb **from = &e->undo, **to = &e->redo;
  struct changeb *c = *from;
  if (!c)
    return;
  *from = c->next;
  c->next = *to;
  *to = c;
} // one
static int sizeb(const struct changeb *c) {
  int n = 0;
  for (; c; c = c->next)
    n++;
  return n;
}
void fb(struct edb *e) {
  struct changeb *c = e->undo;
  if (!c)
    return;
  e->undo = c->next;
// expected-error@+1 {{'c' is passed to 'sizeb' while 'c->next' was moved out of it and not assigned [weavec-safe:owner-moved]}}
  e->cur = sizeb(c);
  c->next = e->redo;
  e->redo = c;
}
static void dropb(struct edb *e) {
  struct changeb *c = e->undo;
  if (c) {
    e->undo = c->next;
    free(c->text);
    free(c);
  }
}
void gb(struct edb *e) {
  struct changeb *c = e->undo;
  if (!c)
    return;
  e->undo = c->next;
  dropb(e);
  c->next = e->redo;
  e->redo = c;
} // one
struct changec {
  int at;
  struct changec *WEAVEC_OWNED next;
};
struct edc {
  struct changec *WEAVEC_OWNED undo, *WEAVEC_OWNED redo;
  int cur;
};
void b1c(struct edc *e, bool u) {
  struct changec **from = u ? &e->undo : &e->redo,
                 **to = u ? &e->redo : &e->undo;
  struct changec *c = *from;
  if (!c)
    return;
  *from = c->next;
  c->next = NULL;
  c->next = *to;
  *to = c;
} // one
void b2c(struct edc *e, bool u) {
  struct changec **from = u ? &e->undo : &e->redo;
  struct changec **to = &e->redo;
  struct changec *c = *from;
  if (!c)
    return;
  *from = c->next;
  c->next = *to;
  *to = c;
} // one
void b3c(struct edc *e, bool u) {
  struct changec **from = &e->undo;
  struct changec **to = u ? &e->redo : &e->undo;
  struct changec *c = *from;
  if (!c)
    return;
  *from = c->next;
  c->next = *to;
  *to = c;
} // one
void b4c(struct edc *e, bool u) {
  struct changec **from = &e->undo;
  struct changec **to = u ? &e->redo : &e->undo->next;
  struct changec *c = *from;
  if (!c)
    return;
  *from = c->next;
  free(c);
// expected-error@+1 {{'to' points into what 'c' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  (*to)->at = 1;
}
