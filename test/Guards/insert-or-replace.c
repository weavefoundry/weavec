// RFC 0043, amendment 321: a node that is put in the place of another where
// there is one, and in front of the next one where there is none.
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O0 -g %s -o %t0
// RUN: %t0 | FileCheck %s --implicit-check-not=:
// RUN: not --crash %t0 lost 2>&1 | FileCheck %s --check-prefix=LOST
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -O2 -g %s -o %t2
// RUN: %t2 | FileCheck %s --implicit-check-not=:
// RUN: not --crash %t2 lost 2>&1 | FileCheck %s --check-prefix=LOST
// RUN: %weavec_cc -std=gnu17 -fweavec-safe -fweavec-safe-checks=full -O2 -g %s -o %tf
// RUN: %tf | FileCheck %s --implicit-check-not=:
// CHECK-COUNT-7: 0:39 1:30 2:23 3:36 4:19 5:27 6:18 7:26 8:37 10:33 11:21
// LOST: weavec: owner-leak at {{.*}}insert-or-replace.c:154{{(:[0-9]+)?}}: 'old' is taken out of '*at', which owns another block
#include <stdio.h>
#include <stdlib.h>
#include <weavec.h>
typedef struct seg {
  struct seg *WEAVEC_OWNED next;
  int seq, len;
} seg;
typedef struct {
  seg *WEAVEC_OWNED held;
} flow;
static seg *WEAVEC_OWNED mk(int seq, int len) {
  seg *s = calloc(1, sizeof *s);
  if (!s)
    abort();
  s->seq = seq;
  s->len = len;
  return s;
}
static void a(flow *f, int seq, int len) {
  seg *s = mk(seq, len), *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at && (*at)->seq == seq) {
    seg *old = *at;
    s->next = old->next;
    *at = s;
    free(old);
  } else {
    s->next = *at;
    *at = s;
  }
}
static void b(flow *f, int seq, int len) {
  seg *s = mk(seq, len), *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at && (*at)->seq == seq) {
    seg *old = *at;
    s->next = old->next;
    *at = s;
    free(old);
    return;
  }
  s->next = *at;
  *at = s;
}
static void c(flow *f, int seq, int len) {
  seg *s = mk(seq, len), *prev = NULL, *cur = f->held;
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
  } else {
    s->next = cur;
    if (prev)
      prev->next = s;
    else
      f->held = s;
  }
}
static void d(flow *f, int seq, int len) {
  seg *s = mk(seq, len), *WEAVEC_OWNED *at = &f->held;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (!*at || (*at)->seq != seq) {
    s->next = *at;
    *at = s;
    return;
  }
  seg *old = *at;
  s->next = old->next;
  *at = s;
  free(old);
}
static void e(flow *f, int seq, int len) {
  seg *s = mk(seq, len), *WEAVEC_OWNED *at = &f->held, *old = NULL;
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
static void g(flow *f, int seq, int len) {
  seg *s = mk(seq, len);
  if (!f->held || f->held->seq > seq) {
    s->next = f->held;
    f->held = s;
    return;
  }
  if (f->held->seq == seq) {
    seg *old = f->held;
    s->next = old->next;
    f->held = s;
    free(old);
    return;
  }
  seg *p = f->held;
  while (p->next && p->next->seq < seq)
    p = p->next;
  if (p->next && p->next->seq == seq) {
    seg *old = p->next;
    s->next = old->next;
    p->next = s;
    free(old);
  } else {
    s->next = p->next;
    p->next = s;
  }
}
static void h(flow *f, int seq, int len) {
  seg *s = mk(seq, len), *WEAVEC_OWNED *at = &f->held;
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
// Where nothing is replaced, what `*at` had goes nowhere.
static void lost(flow *f, int seq, int len) {
  seg *s = mk(seq, len), *WEAVEC_OWNED *at = &f->held, *old = NULL;
  while (*at && (*at)->seq < seq)
    at = &(*at)->next;
  if (*at && (*at)->seq == seq) {
    old = *at;
    s->next = old->next;
  }
  *at = s;
  free(old);
}
int main(int argc, char **argv) {
  (void)argv;
  void (*all[])(flow *, int, int) = {a, b, c, d, e, g, h};
  for (int k = 0; k < 7; k++) {
    flow f = {0};
    unsigned x = 7;
    for (int i = 0; i < 40; i++) {
      x = x * 1103515245u + 12345u;
      all[k](&f, (int)(x >> 16) % 12, i);
    }
    for (seg *s = f.held; s; s = s->next)
      printf("%d:%d ", s->seq, s->len);
    puts("");
    if (argc > 1)
      lost(&f, 9, 0);
    while (f.held) {
      seg *s = f.held;
      f.held = s->next;
      free(s);
    }
  }
}
