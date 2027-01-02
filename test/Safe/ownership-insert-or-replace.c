// RFC 0043, amendments 321 and 322: a node that is put in the place of
// another where there is one, and in front of the next where there is none.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
typedef struct seg {
  struct seg *WEAVEC_OWNED next;
  int seq, len;
} seg;
typedef struct {
  seg *WEAVEC_OWNED held;
} flow;
void c1(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *prev = NULL, *cur = f->held;
  while (cur && cur->seq < seq) {
    prev = cur;
    cur = cur->next;
  }
  if (cur && cur->seq == seq) {
    s->next = cur->next;
    if (prev)
      prev->next = s;
    else
      f->held = s;
    free(cur);
  } else
    free(s);
}
void c2(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *prev = NULL, *cur = f->held;
  while (cur && cur->seq < seq) {
    prev = cur;
    cur = cur->next;
  }
  s->next = cur;
  if (prev)
    prev->next = s;
  else
    f->held = s;
}
void c3(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *prev = NULL, *cur = f->held;
  while (cur && cur->seq < seq) {
    prev = cur;
    cur = cur->next;
  }
  if (cur && cur->seq == seq) {
    s->next = cur->next;
    if (prev)
      prev->next = s;
    else
      f->held = s;
    free(cur);
    return;
  }
  s->next = cur;
  if (prev)
    prev->next = s;
  else
    f->held = s;
}
void c4(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *prev = NULL, *cur = f->held;
  while (cur && cur->seq < seq) {
    prev = cur;
    cur = cur->next;
  }
  if (cur && cur->seq == seq) {
    s->next = cur->next;
    cur->next = NULL;
    if (prev)
      prev->next = s;
    else
      f->held = s;
    free(cur);
    return;
  }
  s->next = cur;
  if (prev)
    prev->next = s;
  else
    f->held = s;
}
void c5(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *prev = NULL, *cur = f->held;
  while (cur && cur->seq < seq) {
    prev = cur;
    cur = cur->next;
  }
  if (cur && cur->seq == seq) {
    seg *old = cur;
    s->next = old->next;
    if (prev)
      prev->next = s;
    else
      f->held = s;
    free(old);
    return;
  }
// expected-error@+1 {{'s->next' is an owner and 'cur' is a borrow, not an owner [weavec-safe:owner-source]}}
  s->next = cur;
  if (prev)
    prev->next = s;
  else
// expected-error@+1 {{'f->held' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    f->held = s;
}
void c6(flow *f, int seq, seg *WEAVEC_OWNED s) {
  if (!f->held || f->held->seq >= seq) {
    s->next = f->held;
    f->held = s;
    return;
  }
  seg *cur = f->held;
  while (cur->next && cur->next->seq < seq)
    cur = cur->next;
  s->next = cur->next;
  cur->next = s;
}
int b1(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *prev = NULL, *cur = f->held;
  while (cur && cur->seq < seq) {
    prev = cur;
    cur = cur->next;
  }
  if (cur && cur->seq == seq) {
    s->next = cur->next;
    if (prev)
      prev->next = s;
    else
      f->held = s;
    free(cur);
// expected-error@+1 {{'cur' is used after it was released by 'free' [weavec-safe:owner-moved]}}
    return cur->len;
  }
  s->next = cur;
  if (prev)
    prev->next = s;
  else
    f->held = s;
  return 0;
}
void b2(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *prev = NULL, *cur = f->held;
  while (cur && cur->seq < seq) {
    prev = cur;
    cur = cur->next;
  }
  if (cur && cur->seq == seq) {
    if (prev)
      prev->next = s;
    else
      f->held = s;
// expected-error@+1 {{'cur->next' may still own its block when 'cur' is released [weavec-safe:owner-leak]}}
    free(cur);
    return;
  }
  s->next = cur;
  if (prev)
    prev->next = s;
  else
    f->held = s;
}
void b3(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at && (*at)->seq == seq) {
    seg *old = *at;
    *at = s;
// expected-error@+1 {{'old->next' may still own its block when 'old' is released [weavec-safe:owner-leak]}}
    free(old);
  } else {
    s->next = *at;
    *at = s;
  }
}
void b4(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at && (*at)->seq == seq) {
    seg *old = *at;
    s->next = old->next;
    *at = s;
    free(old);
// expected-error@+1 {{'s->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    free(s->next);
  } else {
    s->next = *at;
    *at = s;
  }
}
int b5(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *prev = NULL, *cur = f->held;
  while (cur && cur->seq < seq) {
    prev = cur;
    cur = cur->next;
  }
  if (cur && cur->seq == seq) {
// expected-error@+1 {{'cur->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    s->next = cur->next;
    if (prev)
      prev->next = s;
    else
      f->held = s;
    int n = cur->next->len;
    free(cur);
    return n;
  }
  free(s);
  return 0;
}
void b6(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *prev = NULL, *cur = f->held;
  while (cur && cur->seq < seq) {
    prev = cur;
    cur = cur->next;
  }
  if (cur && cur->seq == seq) {
// expected-error@+1 {{'cur->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    s->next = cur->next;
    if (prev)
      prev->next = s;
    else
      f->held = s;
    free(cur->next);
    free(cur);
  } else
    free(s);
}
void b7(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  seg *old;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  old = *at;
  if (old && old->seq == seq)
    s->next = old->next;
  else
    s->next = *at;
  *at = s;
// expected-error@+2 {{'old' points into what '*at' owned before it was moved into 's->next' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'old' is given up while '*at' still owns its block [weavec-safe:owner-moved]}}
  free(old);
}
void b8(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  seg *old = f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at && (*at)->seq == seq) {
    old = *at;
    s->next = old->next;
  } else
    s->next = *at;
  *at = s;
// expected-error@+2 {{'old' points into what '*at' owned before it was moved into 's->next' [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'old' is given up while 'f->held' still owns its block [weavec-safe:owner-moved]}}
  free(old);
}
void b9(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  seg *old = NULL;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at && (*at)->seq == seq) {
    old = *at;
    s->next = old->next;
  }
  *at = s;
  free(old);
}
void c7(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  seg *old = NULL;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at && (*at)->seq == seq) {
    old = *at;
    s->next = old->next;
  } else
    s->next = *at;
  *at = s;
  free(old);
}
void c8(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  seg *old = NULL;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  s->next = *at;
  if (*at && (*at)->seq == seq) {
    old = *at;
// expected-error@+1 {{'s->next' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    s->next = old->next;
  }
  *at = s;
  free(old);
}
void c9(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *prev = NULL, *cur = f->held, *old = NULL;
  while (cur && cur->seq < seq) {
    prev = cur;
    cur = cur->next;
  }
  if (cur && cur->seq == seq) {
    old = cur;
// expected-error@+1 {{'cur->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    s->next = cur->next;
  } else
// expected-error@+1 {{'s->next' is an owner and 'cur' is a borrow, not an owner [weavec-safe:owner-source]}}
    s->next = cur;
  if (prev)
    prev->next = s;
  else
// expected-error@+1 {{'f->held' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    f->held = s;
// expected-error@+2 {{'old' points into what 'f->held' owned before it was replaced [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'old' is given up and only borrows 's' [weavec-safe:owner-source]}}
  free(old);
}
void d1(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at && (*at)->seq == seq) {
    seg *old = *at;
    s->next = old->next;
    free(old);
  } else
    s->next = *at;
  *at = s;
}
void d2(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
  s->next = *at;
  if (*at && (*at)->seq == seq) {
    seg *old = *at;
// expected-error@+1 {{'s->next' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
    s->next = old->next;
    old->next = NULL;
    free(old);
  }
  *at = s;
}
void d3(flow *f, seg *WEAVEC_OWNED s) {
  if (f->held) {
    seg *old = f->held;
    s->next = old->next;
    free(old);
  }
  f->held = s;
}
void d4(flow *f, seg *WEAVEC_OWNED s) {
  if (f->held) {
    seg *old = f->held;
    s->next = old->next;
  }
// expected-error@+1 {{'f->held' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  f->held = s;
}
void r1(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at && (*at)->seq == seq) {
    seg *old = *at;
    s->next = old->next;
    free(old);
  } else
    s->next = *at;
  *at = s;
}
void d11(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  if (*at && (*at)->seq == seq) {
    seg *old = *at;
    s->next = old->next;
    free(old);
  }
// expected-error@+1 {{'f->held' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  *at = s;
}
void d12(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at) {
    seg *old = *at;
    s->next = old->next;
    free(old);
  }
  *at = s;
}
void d13(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  if (seq) {
// expected-error@+1 {{'s->next->next' may still own its block when 's->next' is released [weavec-safe:owner-leak]}}
    free(s->next);
    s->next = NULL;
  } else
    s->next = *at;
// expected-error@+1 {{'f->held' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  *at = s;
}
void d14(flow *f, int seq, seg *WEAVEC_OWNED s) {
  if (f->held && f->held->seq == seq) {
    seg *old = f->held;
    s->next = old->next;
    free(old);
  } else
    s->next = f->held;
  f->held = s;
}
void d15(flow *f, int seq, seg *WEAVEC_OWNED s) {
  if (!f->held || f->held->seq != seq)
    s->next = f->held;
  else {
    seg *old = f->held;
    s->next = old->next;
    free(old);
  }
  f->held = s;
}
void d16(flow *f, int seq, seg *WEAVEC_OWNED s) {
  if (!f->held || f->held->seq != seq) {
    s->next = f->held;
    f->held = s;
  } else {
    seg *old = f->held;
    s->next = old->next;
    free(old);
    f->held = s;
  }
}
void e1(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at) {
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    seg *old = *at;
// expected-error@+1 {{'(*at)->next' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    s->next = (*at)->next;
// expected-error@+1 {{'old->next' may still own its block when 'old' is released [weavec-safe:owner-leak]}}
    free(old);
    s->len = (*at)->len;
  }
  *at = s;
}
void e2(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at) {
    seg *old = *at;
    s->next = old->next;
    free(old);
// expected-error@+1 {{'old' is used after it was released by 'free' [weavec-safe:owner-moved]}}
    s->len = old->len;
  }
  *at = s;
}
void e3(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at) {
    seg *old = *at;
// expected-error@+1 {{'old->next' may still own its block when 'old' is released [weavec-safe:owner-leak]}}
    free(old);
// expected-error@+1 {{'old' is used after it was released by 'free' [weavec-safe:owner-moved]}}
    s->next = old->next;
  }
  *at = s;
}
int e4(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at) {
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    seg *old = *at;
    s->next = old->next;
    free(old);
    if (seq) {
// expected-error@+1 {{'s->next' may still own its block when 's' is released [weavec-safe:owner-leak]}}
      free(s);
      return 1;
    }
  }
  *at = s;
  return 0;
}
int e5(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at) {
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    seg *old = *at;
    s->next = old->next;
    free(old);
    s->len = f->held->len;
  }
  *at = s;
  return 0;
}
void g1(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at) {
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    seg *old = *at;
    s->next = old->next;
    free(old);
    s->len = f->held->len;
  }
  *at = s;
}
void g2(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at) {
// expected-error@+1 {{'*at' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    seg *old = *at;
    s->next = old->next;
    free(old);
    seg *n = f->held;
    s->len = n->len;
  }
  *at = s;
}
void g3(flow *f, int seq, seg *WEAVEC_OWNED s) {
  seg *WEAVEC_OWNED *at = &f->held;
  if (*at) {
    seg *old = *at;
    s->next = old->next;
    free(old);
// expected-error@+1 {{'f->held' is used after it was moved into 'old' [weavec-safe:owner-moved]}}
    s->len = f->held->len;
  }
  *at = s;
}
