// What was null in a node that a function takes out of its list and does not
// write (RFC 0043, amendment 367).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct unit unit;
typedef struct chunk {
  int cx;
  unit *WEAVEC_OWNED here;
  struct chunk *WEAVEC_OWNED newer, *older, *next_in_bucket;
} chunk;
struct unit {
  int id;
  chunk *in;
  unit *WEAVEC_OWNED next, *prev;
};
typedef struct world {
  chunk *buckets[16];
  chunk *newest, *WEAVEC_OWNED oldest;
  size_t loaded;
} world;
static void unlink_age(world *w, chunk *c) {
  if (c->newer)
    c->newer->older = c->older;
  else
    w->newest = c->older;
  if (c->older)
    c->older->newer = c->newer;
  else
    w->oldest = c->newer;
  c->newer = NULL;
  c->older = NULL;
}
void h1(world *w) {
  chunk *c = w->oldest;
  if (!c || c->here)
    return;
  unlink_age(w, c);
  free(c);
}
void h2(world *w) {
  chunk *c = w->oldest;
  if (!c || c->here)
    return;
  w->oldest = c->newer;
  c->newer = NULL;
  free(c);
}
void h3(world *w) {
  chunk *c = w->oldest;
  if (!c || c->here)
    return;
  if (c->older)
    c->older->newer = c->newer;
  else
    w->oldest = c->newer;
  c->newer = NULL;
  free(c);
}
void h4(world *w) {
  chunk *c = w->oldest;
  while (c && c->cx)
    c = c->newer;
  if (!c || c->here)
    return;
  if (c->older)
    c->older->newer = c->newer;
  else
    w->oldest = c->newer;
  c->newer = NULL;
  free(c);
}
void h5(world *w) {
  chunk *c = w->oldest;
  while (c && c->cx)
    c = c->newer;
  if (!c || c->here)
    return;
  unlink_age(w, c);
  free(c);
}
static void un2(world *w, chunk *c) {
  if (c->older)
    c->older->newer = c->newer;
  else
    w->oldest = c->newer;
  c->newer = NULL;
}
static void un3(world *w, chunk *c) {
  if (c->older)
    c->older->newer = c->newer;
  else
    w->oldest = c->newer;
  if (c->newer)
    c->newer->older = c->older;
  c->newer = NULL;
}
void h6(world *w) {
  chunk *c = w->oldest;
  while (c && c->cx)
    c = c->newer;
  if (!c || c->here)
    return;
  un2(w, c);
  free(c);
}
void h7(world *w) {
  chunk *c = w->oldest;
  while (c && c->cx)
    c = c->newer;
  if (!c || c->here)
    return;
  un3(w, c);
  free(c);
}
void h8(world *w, chunk *c) {
  if (c->here)
    return;
  unlink_age(w, c);
  free(c);
}
void h9(world *w, chunk *c) {
  if (c->here)
    return;
  un2(w, c);
  free(c);
}
/* These write it, or what may be it. */
static void un5(world *w, chunk *c, unit *WEAVEC_OWNED u) {
  if (c->older)
    c->older->newer = c->newer;
  else
    w->oldest = c->newer;
  c->newer = NULL;
  if (c->here)
    abort();
  c->here = u;
}
static void fill(chunk *WEAVEC_ESCAPES c, unit *WEAVEC_OWNED u) {
  if (c->here)
    abort();
  c->here = u;
  u->in = c;
}
static void un6(world *w, chunk *c, unit *WEAVEC_OWNED u) {
  if (c->older)
    c->older->newer = c->newer;
  else
    w->oldest = c->newer;
  if (c->newer)
// expected-error@+1 {{'c->newer' is used after it was moved into 'w->oldest' [weavec-safe:owner-moved]}}
    fill(c->newer, u);
  else
// expected-error@+1 {{'u->next' may still own its block when 'u' is released [weavec-safe:owner-leak]}}
    free(u);
  c->newer = NULL;
}
void i1(world *w, chunk *c, unit *WEAVEC_OWNED u) {
  if (c->here) {
    free(u);
    return;
  }
  un5(w, c, u);
// expected-error@+1 {{'c->here' may still own its block when 'c' is released [weavec-safe:owner-leak]}}
  free(c);
}
void i2(world *w, chunk *c, unit *WEAVEC_OWNED u) {
  if (c->here) {
    free(u);
    return;
  }
  un6(w, c, u);
// expected-error@+1 {{'c->here' may still own its block when 'c' is released [weavec-safe:owner-leak]}}
  free(c);
}
void i3(world *w, chunk *c) {
  un2(w, c);
// expected-error@+1 {{'c->here' may still own its block when 'c' is released [weavec-safe:owner-leak]}}
  free(c);
}
