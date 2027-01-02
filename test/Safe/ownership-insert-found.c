// A node goes before the one that a comparison found in its place: that gives
// up its block to the new node, and the new one takes the place (RFC 0043,
// amendment 344).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct span {
  int x, y, width;
  struct span *WEAVEC_OWNED next;
};
struct page {
  struct span *WEAVEC_OWNED skyline;
};
int fits(const struct span *s);
bool a1(struct page *p, struct span *WEAVEC_OWNED top) {
  struct span *best = NULL;
  for (struct span *s = p->skyline; s; s = s->next)
    if (fits(s)) {
      best = s;
      break;
    }
  if (!best) {
    free(top);
    return false;
  }
  struct span **link = &p->skyline;
  while (*link != best)
    link = &(*link)->next;
  top->next = best;
  *link = top;
  return true;
}
bool a2(struct page *p, struct span *WEAVEC_OWNED top) {
  struct span *best = NULL;
  for (struct span *s = p->skyline; s; s = s->next)
    if (fits(s)) {
      best = s;
    }
  if (!best) {
    free(top);
    return false;
  }
  struct span **link = &p->skyline;
  while (*link != best)
    link = &(*link)->next;
  *link = top;
  top->next = best;
  return true;
}
bool a3(struct page *p, struct span *WEAVEC_OWNED top, struct span *best) {
  struct span **link = &p->skyline;
  while (*link && *link != best)
    link = &(*link)->next;
// expected-error@+1 {{'best' is given up while '*link' still owns its block [weavec-safe:owner-moved]}}
  top->next = best;
  *link = top;
  return true;
}
bool a4(struct page *p, struct span *WEAVEC_OWNED top, struct span *best) {
  struct span *prev = p->skyline;
  while (prev->next != best)
    prev = prev->next;
  top->next = best;
  prev->next = top;
  return true;
}
bool a5(struct page *p, struct span *WEAVEC_OWNED top, struct span *best) {
  if (p->skyline != best) {
    free(top);
    return false;
  }
  top->next = best;
  p->skyline = top;
  return true;
}
int test(struct span *s);
void b1(struct page *p, struct span *WEAVEC_OWNED top) {
  struct span *best = NULL;
  for (struct span *s = p->skyline; s; s = s->next)
    if (fits(s))
      best = s;
  struct span **link = &p->skyline;
  while (*link != best)
    link = &(*link)->next;
// expected-error@+1 {{'best' is given up while '*link' still owns its block [weavec-safe:owner-moved]}}
  top->next = best;
  free(*link);
  *link = top;
}
void b2(struct page *p, struct span *WEAVEC_OWNED top) {
  struct span *best = NULL;
  for (struct span *s = p->skyline; s; s = s->next)
    if (fits(s))
      best = s;
  struct span **link = &p->skyline;
  while (*link && *link != best)
    link = &(*link)->next;
// expected-error@+1 {{'best' is given up while 's' still owns its block [weavec-safe:owner-moved]}}
  top->next = best;
  *link = top;
}
void b3(struct page *p, struct page *q, struct span *WEAVEC_OWNED top,
        struct span *best) {
  struct span **link = &p->skyline;
  while (*link != best)
    link = &(*link)->next;
// expected-error@+1 {{'best' is given up while '*link' still owns its block [weavec-safe:owner-moved]}}
  top->next = best;
  q->skyline = top;
}
bool b4(struct page *p, struct span *best) {
  if (p->skyline != best)
    return false;
// expected-error@+1 {{'best->next' may still own its block when 'best' is released [weavec-safe:owner-leak]}}
  free(best);
// expected-error@+1 {{'best' is used after it was released by 'free' [weavec-safe:owner-moved]}}
  p->skyline = best->next;
  return true;
}
bool b5(struct page *p, struct span *WEAVEC_OWNED top, struct span *best) {
  if (p->skyline == best) {
    free(top);
    return false;
  }
// expected-error@+1 {{'top->next' is an owner and 'best' is borrowed for this call [weavec-safe:owner-source]}}
  top->next = best;
// expected-error@+1 {{'p->skyline' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  p->skyline = top;
  return true;
}
bool b6(struct page *p, struct page *q, struct span *WEAVEC_OWNED top,
        struct span *best) {
  if (p->skyline != best) {
    free(top);
    return false;
  }
// expected-error@+1 {{'p->skyline->next' may still own its block when 'p->skyline' is released [weavec-safe:owner-leak]}}
  free(p->skyline);
  p->skyline = NULL;
// expected-error@+2 {{'best' points into what 'p->skyline' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'best' is given up while 'p->skyline' still owns its block [weavec-safe:owner-moved]}}
  top->next = best;
// expected-error@+1 {{'q->skyline->next' may still own its block when 'q->skyline' is released [weavec-safe:owner-leak]}}
  free(q->skyline);
  q->skyline = top;
  return true;
}
bool b7(struct page *p, struct span *WEAVEC_OWNED top, struct span *best) {
  if (p->skyline != best) {
    free(top);
    return false;
  }
  top->next = best;
  p->skyline = top;
// expected-error@+1 {{'best' is given up again after it was moved into 'top->next' [weavec-safe:owner-moved]}}
  free(best);
  return true;
}
bool b8(struct page *p, struct span *WEAVEC_OWNED top, struct span *best) {
  if (p->skyline != best) {
    free(top);
    return false;
  }
  top->next = best;
  p->skyline = top;
  best->width = 1;
  return true;
}
