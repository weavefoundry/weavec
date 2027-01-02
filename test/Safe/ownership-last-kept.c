// The last node that a loop with a cursor kept is above the cursor (RFC 0043
// amendment 288).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct S {
  struct S *WEAVEC_OWNED next;
  int used;
} S;
typedef struct T {
  S *WEAVEC_OWNED first;
  S *last;
} T;
void f1(T *t) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    S *s = *at;
    if (s->used == 0) {
      *at = s->next;
      free(s);
    } else {
      last = s;
      at = &s->next;
    }
  }
  t->last = last;
}
int f2(T *t) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    S *s = *at;
    if (s->used == 0) {
      *at = s->next;
      free(s);
    } else {
      last = s;
      at = &s->next;
    }
  }
  return last ? last->used : 0;
}
int f3(T *t) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    S *s = *at;
    if (s->used == 0) {
      *at = s->next;
      free(s);
      continue;
    }
    last = s;
    at = &s->next;
  }
  return last ? last->used : 0;
}
int f4(T *t) {
  S **at = &t->first;
  S *last = NULL;
  S *s;
  while ((s = *at) != NULL) {
    if (s->used == 0) {
      *at = s->next;
      free(s);
    } else {
      last = s;
      at = &s->next;
    }
  }
  return last ? last->used : 0;
}
int f5(T *t) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    S *s = *at;
    if (s->used == 0) {
      *at = s->next;
      free(s);
    } else {
      at = &s->next;
      last = s;
    }
  }
  return last ? last->used : 0;
}
int f7(T *t) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    S *s = *at;
    if (s->used == 0) {
      *at = s->next;
      s->next = NULL;
      free(s);
    } else {
      last = s;
      at = &s->next;
    }
  }
  return last ? last->used : 0;
}
int b1(T *t) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    S *s = *at;
    last = s;
    if (s->used == 0) {
      *at = s->next;
      free(s);
    } else {
      at = &s->next;
    }
  }
// expected-error@+1 {{'last' points into what 's' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return last ? last->used : 0;
}
int b2(T *t) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    S *s = *at;
    if (s->used == 0) {
      *at = s->next;
      free(s);
    } else {
      last = s->next;
      at = &s->next;
    }
  }
// expected-error@+1 {{'last' points into what '*at' owned before it was replaced [weavec-safe:stale-borrow]}}
  return last ? last->used : 0;
}
static void drop_all(S *WEAVEC_OWNED s) {
  if (!s)
    return;
  drop_all(s->next);
  free(s);
}
/* The last kept node is above the cursor. */
int f21(T *t) {
  S **at = &t->first;
  S *last = NULL, *best = NULL;
  while (*at) {
    S *s = *at;
    if (s->used == 0) {
      *at = s->next;
      free(s);
    } else {
      if (!best || s->used > best->used)
        best = s;
      last = s;
      at = &s->next;
    }
  }
  return (last ? last->used : 0) + (best ? best->used : 0);
}
int f22(T *t) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    S *s = *at;
    if (s->used == 0) {
      *at = s->next;
      free(s);
    } else {
      S *k = s;
      at = &s->next;
      last = k;
    }
  }
  return last ? last->used : 0;
}
void f23(T *t, S *WEAVEC_OWNED n) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    last = *at;
    at = &(*at)->next;
  }
  *at = n;
  if (last)
    last->used = 1;
}
void f24(T *t) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    last = *at;
    at = &last->next;
  }
  if (last) {
    last->used = 1;
  }
}
/* The last is what comes after, or the cursor went back. */
int b21(T *t) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    S *s = *at;
    last = s->next;
    if (s->used == 0) {
      *at = NULL;
      drop_all(s);
    } else {
      at = &s->next;
    }
  }
// expected-error@+1 {{'last' points into what 's' owned before it was moved to 'drop_all' [weavec-safe:stale-borrow]}}
  return last ? last->used : 0;
}
int b22(T *t) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    S *s = *at;
    if (s->used == 0) {
      *at = s->next;
      free(s);
    } else {
      last = s;
      at = &s->next;
    }
  }
  drop_all(t->first);
  t->first = NULL;
// expected-error@+1 {{'last' points into what 't->first' owned before it was moved to 'drop_all' [weavec-safe:stale-borrow]}}
  return last ? last->used : 0;
}
int b23(T *t) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    S *s = *at;
    if (s->used == 0) {
      *at = s->next;
      free(s);
      at = &t->first;
    } else {
      last = s;
      at = &s->next;
    }
  }
// expected-error@+1 {{'last' points into what '*at' owned before it was replaced [weavec-safe:stale-borrow]}}
  return last ? last->used : 0;
}
int b24(T *t) {
  S *s = t->first;
  if (!s)
    return 0;
  S *last = s;
  S **at = &s->next;
  last = *at;
  s = *at;
  if (!s)
    return 0;
  *at = s->next;
  free(s);
// expected-error@+1 {{'last' points into what 's' owned before it was released by 'free' [weavec-safe:stale-borrow]}}
  return last->used;
}
int b25(T *t) {
  S *s = t->first;
  if (!s)
    return 0;
  S **at = &s->next;
  s = s->next;
  S *last = s;
  if (!s)
    return 0;
// expected-error@+1 {{'t->first->next' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  *at = s->next;
// expected-error@+2 {{'s' points into what 't->first->next' owned before it was replaced [weavec-safe:stale-borrow]}}
// expected-error@+1 {{'s' is given up while 's->next' still owns its block [weavec-safe:owner-moved]}}
  free(s);
// expected-error@+1 {{'last' points into what 't->first->next' owned before it was replaced [weavec-safe:stale-borrow]}}
  return last->used;
}
int b26(T *t) {
  S *s = t->first;
  if (!s)
    return 0;
  S *last = s;
  S **at = &s->next;
  s = *at;
  if (!s)
    return 0;
  at = &t->first;
  S *q = *at;
  *at = NULL;
  drop_all(q);
// expected-error@+1 {{'last' points into what 'q' owned before it was moved to 'drop_all' [weavec-safe:stale-borrow]}}
  return last->used;
}
int b27(T *t, S **o) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    S *s = *at;
    last = s;
    at = &s->next;
  }
  last = *o;
  S *q = *at;
  *at = NULL;
  drop_all(q);
  return last ? last->used : 0;
}
int g21(T *t) {
  S *s = t->first;
  if (!s)
    return 0;
  S *last = s;
  S **at = &s->next;
  s = *at;
  if (!s)
    return last->used;
  *at = s->next;
  free(s);
  return last->used;
}
int g22(T *t) {
  S **at = &t->first;
  S *last = NULL;
  while (*at) {
    S *s = *at;
    last = s;
    at = &s->next;
  }
  S *q = *at;
  *at = NULL;
  drop_all(q);
  return last ? last->used : 0;
}
