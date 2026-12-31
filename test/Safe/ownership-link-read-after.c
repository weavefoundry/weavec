// RFC 0043 amendment 283: a link whose block was just stored in the place
// before it is read once more, into a pointer that owns nothing: that one
// borrows from where the block is.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct Song {
  int v;
  struct Song *prev, *WEAVEC_OWNED next;
} Song;
typedef struct {
  Song *WEAVEC_OWNED first;
  Song *last, *now;
  int count;
} Playlist;
int a1(Playlist *p) {
  Song *s = p->first;
  if (!s)
    return 0;
  p->first = s->next;
  Song *n = s->next;
  free(s);
  return n ? n->v : 0;
}
int a2(Playlist *p) {
  Song *s = p->first;
  if (!s)
    return 0;
  p->first = s->next;
  p->now = s->next;
  Song *n = s->next;
  free(s);
  return n ? n->v : 0;
}
int a3(Playlist *p) {
  Song *s = p->first;
  if (!s)
    return 0;
  p->first = s->next;
  Song *n = s->next;
  int v = s->v;
  free(s);
  return n ? n->v + v : 0;
}
int a4(Playlist *p, Song *s) {
  if (s->prev)
    s->prev->next = s->next;
  else
    p->first = s->next;
  Song *n = s->next;
  free(s);
  return n ? n->v : 0;
}
int a5(Playlist *p, Song *s) {
  s->prev->next = s->next;
  Song *n = s->next;
  free(s);
  return n ? n->v : 0;
}
int b4(Playlist *p, Song *s) {
  if (s->prev)
    s->prev->next = s->next;
  else
    p->first = s->next;
  Song *n = s->next;
  free(s);
  Song *g = p->first;
  if (g) {
    p->first = g->next;
    free(g);
  }
// expected-error@+1 {{'n' points into what 'g' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return n ? n->v : 0;
}
int b5(Playlist *p, Song *s) {
  s->prev->next = s->next;
  Song *n = s->next;
  free(s);
  Song *g = p->first;
  if (g) {
    p->first = g->next;
    free(g);
  }
  return n ? n->v : 0;
}
int c5(Playlist *p, Song *s) {
  Song *before = s->prev;
  before->next = s->next;
  Song *n = before->next;
  free(s);
  Song *g = p->first;
  if (g) {
    p->first = g->next;
    free(g);
  }
  return n ? n->v : 0;
}
int c6(Playlist *p, Song *s) {
  Song *before = s->prev;
  before->next = s->next;
  Song *n = before->next;
  free(s);
  if (n) {
    before->next = n->next;
    free(n);
  }
// expected-error@+1 {{'n' is used after it may have been moved [weavec-safe:owner-moved]}}
  return n ? n->v : 0;
}
int b6(Playlist *p, Song *s) {
  s->prev->next = s->next;
  Song *n = s->next;
  Song *before = s->prev;
  free(s);
  Song *g = before->next;
  if (g) {
    before->next = g->next;
    free(g);
  }
  return n ? n->v : 0;
}
void filter1(Playlist *p, int v) {
  Song *before = NULL;
  for (Song *s = p->first; s;) {
    if (s->v == v) {
      if (before)
        before->next = s->next;
      else
        p->first = s->next;
      Song *n = s->next;
      free(s);
      s = n;
    } else {
      before = s;
      s = s->next;
    }
  }
}
void filter2(Playlist *p, int v) {
  Song *before = NULL;
  for (Song *s = p->first; s;) {
    Song *n = s->next;
    if (s->v == v) {
      if (before)
        before->next = s->next;
      else
        p->first = s->next;
      free(s);
    } else
      before = s;
    s = n;
  }
}
void filter3(Playlist *p, int v) {
  Song *before = NULL, *s = p->first;
  while (s) {
    if (s->v == v) {
      if (before)
        before->next = s->next;
      else
        p->first = s->next;
      free(s);
      s = before ? before->next : p->first;
    } else {
      before = s;
      s = s->next;
    }
  }
}
void filter4(Playlist *p, int v) {
  for (Song *s = p->first; s;) {
    if (s->v == v) {
      if (s->prev)
        s->prev->next = s->next;
      else
        p->first = s->next;
      if (s->next)
        s->next->prev = s->prev;
      else
        p->last = s->prev;
      Song *n = s->next;
      free(s);
      s = n;
    } else
      s = s->next;
  }
}
void filter5(Playlist *p, int v) {
  Song *n;
  for (Song *s = p->first; s; s = n) {
    n = s->next;
    if (s->v == v) {
      if (s->prev)
        s->prev->next = s->next;
      else
        p->first = s->next;
      if (s->next)
        s->next->prev = s->prev;
      else
        p->last = s->prev;
      free(s);
    }
  }
}
void ext(Playlist *p);
void two(Song *WEAVEC_OWNED s);
static void add(Playlist *p, Song *WEAVEC_OWNED s) {
  s->prev = NULL;
  s->next = p->first;
  if (p->first)
    p->first->prev = s;
  else
    p->last = s;
  p->first = s;
}
static int ok1(Playlist *p, Song *s) {
  if (s->prev)
    s->prev->next = s->next;
  else
    p->first = s->next;
  if (s->next)
    s->next->prev = s->prev;
  else
    p->last = s->prev;
  Song *n = s->next;
  s->next = NULL;
  free(s);
  return n ? n->v : 0;
}
static int bad1(Playlist *p, Song *s) {
  if (s->prev)
    s->prev->next = s->next;
  else
    p->first = s->next;
  if (s->next)
    s->next->prev = s->prev;
  else
    p->last = s->prev;
// expected-error@+1 {{'s->next' is used after it was moved into 'p->first' [weavec-safe:owner-moved]}}
  Song *n = s->next;
  free(s);
  if (n) {
    if (n->prev)
      n->prev->next = NULL;
    else
// expected-error@+1 {{'p->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
      p->first = NULL;
// expected-error@+1 {{'n->next' may still own its block when 'n' is released [weavec-safe:owner-leak]}}
    free(n);
  }
// expected-error@+1 {{'n' is used after it may have been released by 'free' [weavec-safe:owner-moved]}}
  return n ? n->v : 0;
}
static int bad2(Playlist *p) {
  Song *s = p->first;
  if (!s)
    return 0;
  p->first = s->next;
  Song *n = s->next;
  free(s);
  Song *g = p->first;
  if (g) {
    p->first = g->next;
    free(g);
  }
// expected-error@+1 {{'n' points into what 'g' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return n ? n->v : 0;
}
static int bad3(Playlist *p) {
  Song *s = p->first;
  if (!s)
    return 0;
  p->first = s->next;
  Song *n = s->next;
  free(s);
  ext(p);
// expected-error@+1 {{'n' was taken from 'p' before the call to 'ext', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
  return n ? n->v : 0;
}
static void bad4(Playlist *p) {
  Song *s = p->first;
  if (!s)
    return;
  p->first = s->next;
// expected-error@+1 {{'s->next' is used after it was moved into 'p->first' [weavec-safe:owner-moved]}}
  Song *n = s->next;
  free(s);
  two(n);
}
static void bad5(Playlist *p, Playlist *q) {
  Song *s = p->first;
  if (!s)
    return;
  p->first = s->next;
// expected-error@+1 {{'s->next' is used after it was moved into 'p->first' [weavec-safe:owner-moved]}}
  q->first = s->next;
  free(s);
}
static int bad6(Playlist *p) {
  Song *s = p->first;
  if (!s)
    return 0;
  p->first = s->next;
  ext(p);
// expected-error@+1 {{'s->next' is used after it was moved into 'p->first' [weavec-safe:owner-moved]}}
  Song *n = s->next;
  free(s);
// expected-error@+1 {{'n' points into what 's' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return n ? n->v : 0;
}
static int ok2(Playlist *p) {
  Song *s = p->first;
  if (!s)
    return 0;
  p->first = s->next;
  p->now = s->next;
  Song *n = s->next;
  int v = s->v;
  free(s);
  return n ? n->v + v : 0;
}
static void clear(Playlist *p) {
  while (p->first) {
    Song *s = p->first;
    p->first = s->next;
    Song *n = s->next;
    free(s);
    if (n)
      n->prev = NULL;
  }
}
static void filter(Playlist *p, int v) {
  Song *before = NULL;
  for (Song *s = p->first; s;) {
    if (s->v == v) {
      if (before)
        before->next = s->next;
      else
        p->first = s->next;
      Song *n = s->next;
      free(s);
      s = n;
    } else {
      before = s;
      s = s->next;
    }
  }
}
static int bad7(Playlist *p, int v) {
  Song *before = NULL;
  for (Song *s = p->first; s;) {
    if (s->v == v) {
      if (before)
// expected-error@+1 {{'before' was taken from 'p' before the call to 'clear', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
        before->next = s->next;
      else
        p->first = s->next;
      Song *n = s->next;
      free(s);
      clear(p);
// expected-error@+1 {{'n' was taken from 'p' before the call to 'clear', which may release or replace what 'p' owns [weavec-safe:stale-borrow]}}
      s = n;
    } else {
      before = s;
      s = s->next;
    }
  }
  return 0;
}
static Song *next_of(Playlist *p, Song *s) {
  if (s->prev)
    s->prev->next = s->next;
  else
    p->first = s->next;
  if (s->next)
    s->next->prev = s->prev;
  else
    p->last = s->prev;
  Song *n = s->next;
  free(s);
  return n;
}
static void walk(Playlist *p) {
  for (Song *s = p->first; s;)
    s = s->v ? next_of(p, s) : s->next;
}
void uses_all(void) {
  Playlist p = {0}, q = {0};
  for (int i = 0; i < 9; i++) {
    Song *s = calloc(1, sizeof *s);
    if (!s)
      abort();
    s->v = i % 3;
    add(&p, s);
  }
  ok1(&p, p.first);
  bad1(&p, p.first);
  bad2(&p);
  bad3(&p);
  bad4(&p);
  bad5(&p, &q);
  bad6(&p);
  ok2(&p);
  filter(&p, 1);
  bad7(&p, 2);
  walk(&p);
  clear(&p);
  clear(&q);
}
struct node {
  int value;
  struct node *WEAVEC_OWNED next;
  struct node *prev;
};
struct ref {
  struct node *WEAVEC_BORROWED at;
};
struct node *cur;
void k1(struct node *at, struct node *n, struct node **out) {
  at->next = n->next;
  *out = at->next;
  n->next = NULL;
}
void k2(struct node *at, struct node *n, struct node **out) {
  at->next = n->next;
  *out = n->next;
  n->next = NULL;
}
void k3(struct node *at, struct node *n, struct ref *out) {
  at->next = n->next;
  out->at = n->next;
  n->next = NULL;
}
void k4(struct node *at, struct node *n) {
  at->next = n->next;
  cur = n->next;
  n->next = NULL;
}
struct node *k5(struct node *at, struct node *n) {
  at->next = n->next;
// expected-error@+1 {{'n->next' is left moved when 'k5' returns [weavec-safe:owner-moved]}}
  return n->next;
}
void k6(struct node *at, struct node *n, struct node * WEAVEC_OWNED * out) {
  at->next = n->next;
// expected-error@+1 {{'(*out)->next' may still own its block when '*out' is released [weavec-safe:owner-leak]}}
  free(*out);
// expected-error@+1 {{'n->next' is used after it was moved into 'at->next' [weavec-safe:owner-moved]}}
  *out = n->next;
  n->next = NULL;
}
int k7(struct node *at, struct node *n) {
  at->next = n->next;
  struct node *a = n->next, *b = n->next;
  n->next = NULL;
  return (a ? a->value : 0) + (b != NULL);
}
int k8(struct node *at, struct node *n) {
  at->next = n->next;
  struct node *a;
  n->next = NULL;
  a = n->next;
  return a ? a->value : 0;
}
int k9(struct node *at, struct node *n) {
  at->next = n->next;
// expected-error@+1 {{'n->next' is used after it was moved into 'at->next' [weavec-safe:owner-moved]}}
  struct ref r = {n->next};
  n->next = NULL;
  return r.at ? r.at->value : 0;
}
int kA(struct node *at, struct node *n) {
  at->next = n->next;
// expected-error@+1 {{'n->next' is used after it was moved into 'at->next' [weavec-safe:owner-moved]}}
  struct node *w[2] = {n->next, at};
  n->next = NULL;
  return w[0] ? w[0]->value : 0;
}
int kB(struct node *at, struct node *n) {
  at->next = n->next;
  struct node *t = n->next ? n->next : at;
  n->next = NULL;
  return t->value;
}
int kC(struct node *at, struct node *n) {
  at->next = n->next;
  struct ref r;
  r.at = n->next;
// expected-error@+1 {{'at->next->next' may still own its block when 'at->next' is released [weavec-safe:owner-leak]}}
  free(at->next);
  at->next = NULL;
  n->next = NULL;
// expected-error@+1 {{'r.at' points into what 'at->next' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return r.at ? r.at->value : 0;
}
void j3(struct node *at, struct node *n, struct ref *out) {
  at->next = n->next;
  out->at = at->next;
  n->next = NULL;
}
struct node *j5(struct node *at, struct node *n) {
  at->next = n->next;
// expected-error@+1 {{'n->next' is left moved when 'j5' returns [weavec-safe:owner-moved]}}
  return at->next;
}
int j9(struct node *at, struct node *n) {
  at->next = n->next;
  struct ref r = {at->next};
  n->next = NULL;
  return r.at ? r.at->value : 0;
}
int jC(struct node *at, struct node *n) {
  at->next = n->next;
// expected-error@+1 {{'n->next' is used after it was moved into 'at->next' [weavec-safe:owner-moved]}}
  free(n->next ? n->next : NULL);
  n->next = NULL;
  return 0;
}
static Song *WEAVEC_OWNED detach1(Playlist *p, Song *s) {
  if (s->prev)
    s->prev->next = s->next;
  else
    p->first = s->next;
  if (s->next)
    s->next->prev = s->prev;
  else
    p->last = s->prev;
  if (p->now == s)
    p->now = s->next;
  s->prev = s->next = NULL;
  p->count--;
  return s;
}
static void detach2(Playlist *p, Song *s) {
  if (s->prev)
    s->prev->next = s->next;
  else
    p->first = s->next;
  if (s->next)
    s->next->prev = s->prev;
  else
    p->last = s->prev;
  if (p->now == s)
    p->now = s->next;
  free(s);
}
static void detach3(Playlist *p, Song *s) {
  if (p->now == s)
    p->now = s->next;
  if (s->prev)
    s->prev->next = s->next;
  else
    p->first = s->next;
  if (s->next)
    s->next->prev = s->prev;
  else
    p->last = s->prev;
  free(s);
}
static Song *detach4(Playlist *p, Song *s) {
  if (s->prev)
    s->prev->next = s->next;
  else
    p->first = s->next;
  if (s->next)
    s->next->prev = s->prev;
  else
    p->last = s->prev;
  Song *n = s->next;
  free(s);
  return n;
}
static void detach5(Playlist *p, Song *s) {
  if (s->prev)
    s->prev->next = s->next;
// expected-error@+1 {{'s' is used after it was taken out of the place that owns it on some paths only [weavec-safe:owner-moved]}}
  if (s->next)
    s->next->prev = s->prev;
  if (p->first == s)
// expected-error@+1 {{'p->first' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    p->first = s->next;
  if (p->last == s)
    p->last = s->prev;
  if (p->now == s)
// expected-error@+1 {{'s->next' is used after it may have been moved into 'p->first' [weavec-safe:owner-moved]}}
    p->now = s->next;
  free(s);
}
void uses_detach(void) {
  Playlist p = {0};
  Song *s = calloc(1, sizeof *s);
  if (!s)
    abort();
  add(&p, s);
  free(detach1(&p, p.first));
  detach2(&p, p.first);
  detach3(&p, p.first);
  detach4(&p, p.first);
  detach5(&p, p.first);
// expected-error@+1 {{'p.first' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
}
