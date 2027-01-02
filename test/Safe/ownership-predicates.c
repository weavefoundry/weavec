// What a function that only tests says to its callers: 'if (is_empty(s))'
// (RFC 0043, amendment 354).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct q {
  int k;
  struct q *WEAVEC_OWNED next;
};
struct t {
  struct t *WEAVEC_OWNED kids, *WEAVEC_OWNED next;
  struct q *WEAVEC_OWNED subs;
  char *WEAVEC_OWNED name;
};
static bool empty1(const struct t *t) {
  return !t->kids && !t->subs && !t->name;
}
static bool empty2(const struct t *t) {
  return t->kids == NULL && t->subs == NULL && t->name == NULL;
}
static bool busy(const struct t *t) { return t->kids || t->subs || t->name; }
static bool part(const struct t *t) { return !t->kids && !t->subs; }
static bool empty3(const struct t *t) {
  if (t->kids || t->subs || t->name)
    return false;
  return true;
}
int p1(struct t *t) {
  int n = 0;
  for (struct t **at = &t->kids; *at;) {
    struct t *k = *at;
    if (empty1(k)) {
      *at = k->next;
      free(k);
      n++;
    } else
      at = &k->next;
  }
  return n;
}
int p2(struct t *t) {
  int n = 0;
  for (struct t **at = &t->kids; *at;) {
    struct t *k = *at;
    if (!empty2(k)) {
      at = &k->next;
      continue;
    }
    *at = k->next;
    free(k);
    n++;
  }
  return n;
}
int p3(struct t *t) {
  int n = 0;
  for (struct t **at = &t->kids; *at;) {
    struct t *k = *at;
    if (!busy(k)) {
      *at = k->next;
      free(k);
      n++;
    } else
      at = &k->next;
  }
  return n;
}
int b1(struct t *t) {
  int n = 0;
  for (struct t **at = &t->kids; *at;) {
    struct t *k = *at;
    if (part(k)) {
      *at = k->next;
// expected-error@+1 {{'k->name' may still own its block when 'k' is released [weavec-safe:owner-leak]}}
      free(k);
      n++;
    } else
      at = &k->next;
  }
  return n;
}
int b2(struct t *t) {
  int n = 0;
  for (struct t **at = &t->kids; *at;) {
    struct t *k = *at;
    if (busy(k)) {
      *at = k->next;
// expected-error@+3 {{'k->kids' may still own its block when 'k' is released [weavec-safe:owner-leak]}}
// expected-error@+2 {{'k->subs' may still own its block when 'k' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'k->name' may still own its block when 'k' is released [weavec-safe:owner-leak]}}
      free(k);
      n++;
    } else
      at = &k->next;
  }
  return n;
}
void p4(struct t *WEAVEC_OWNED t) {
  if (!t)
    return;
  if (!empty1(t))
    abort();
  if (t->next)
    abort();
  free(t);
}
int p5(struct t *t) {
  int n = 0;
  for (struct t **at = &t->kids; *at;) {
    struct t *k = *at;
    if (empty3(k)) {
      *at = k->next;
      free(k);
      n++;
    } else
      at = &k->next;
  }
  return n;
}
enum { NIL, INT, STR, LIST };
struct val {
  int kind;
  union {
    char *WEAVEC_OWNED s WEAVEC_WHEN(STR);
    struct val *WEAVEC_OWNED l WEAVEC_WHEN(LIST);
  } u WEAVEC_TAGGED_BY(kind);
};
struct item {
  struct item *WEAVEC_OWNED next;
  char *WEAVEC_OWNED name;
  int n;
};
struct stack {
  struct item *WEAVEC_OWNED top;
  int n;
};
static bool holds(const struct val *v) {
  return v->kind == STR || v->kind == LIST;
}
static bool is_str(const struct val *v) { return v->kind == STR; }
static bool is_empty(const struct stack *s) {
  assert(s != NULL);
  return s->top == NULL;
}
static bool is_empty2(const struct stack *s) { return !s || !s->top; }
static int has(const struct stack *s) {
  if (s->top)
    return 1;
  return 0;
}
static bool counted(const struct stack *s) { return s->n == 0; }
static bool leaf(const struct item *l) {
  if (l->next) {
    return false;
  } else {
    return l->name == NULL;
  }
}
static bool wrap(const struct stack *s) { return s->n == 0 && is_empty(s); }
static bool odd(const struct item *l) {
  for (const struct item *a = l; a; a = a->next)
    if (a->n > 3)
      return false;
  return !l->name;
}
void a1(struct stack *WEAVEC_OWNED s) {
  if (is_empty(s))
    free(s);
  else
    abort();
}
void a2(struct stack *WEAVEC_OWNED s) {
  if (!is_empty2(s))
    abort();
  free(s);
}
void a3(struct stack *WEAVEC_OWNED s) {
  if (has(s))
    abort();
  free(s);
}
void a4(struct stack *WEAVEC_OWNED s) {
  if (!wrap(s))
    abort();
  free(s);
}
void a5(struct item *WEAVEC_OWNED l) {
  if (!leaf(l))
    abort();
  free(l);
}
void a6(struct val *v) {
  if (holds(v))
    abort();
  v->kind = INT;
}
void a7(struct val *WEAVEC_OWNED v) {
  if (is_str(v)) {
    free(v->u.s);
    free(v);
  } else {
    abort();
  }
}
void a8(struct item *WEAVEC_OWNED l) {
  if (l->next || !odd(l))
    abort();
  free(l);
}
void a9(struct stack *WEAVEC_OWNED s) {
  if (is_empty(s) == false)
    abort();
  free(s);
}
void a10(struct stack *WEAVEC_OWNED s) {
  if (has(s) != 0)
    abort();
  free(s);
}
void a11(struct stack *WEAVEC_OWNED s) {
  bool e = is_empty(s);
  if (!e)
    abort();
  free(s);
}
void a12(struct stack *s, struct item *WEAVEC_OWNED l) {
  assert(is_empty(s));
  s->top = l;
}
void w1(struct stack *WEAVEC_OWNED s) {
  if (!is_empty(s))
// expected-error@+1 {{'s->top' may still own its block when 's' is released [weavec-safe:owner-leak]}}
    free(s);
  else
    abort();
}
void w2(struct stack *WEAVEC_OWNED s) {
  if (counted(s))
// expected-error@+1 {{'s->top' may still own its block when 's' is released [weavec-safe:owner-leak]}}
    free(s);
  else
    abort();
}
void w3(struct val *WEAVEC_OWNED v) {
  if (!is_str(v)) {
    free(v);
  } else {
    abort();
  }
}
void w4(struct item *WEAVEC_OWNED l) {
  if (!odd(l))
    abort();
  free(l);
}
void w5(struct stack *WEAVEC_OWNED s, struct stack *t) {
  if (is_empty(t))
// expected-error@+1 {{'s->top' may still own its block when 's' is released [weavec-safe:owner-leak]}}
    free(s);
  else
    abort();
}
/* A struct that an array of characters begins is in no block of characters. */
struct tagged {
  char name[16];
  int n;
  struct tagged *WEAVEC_OWNED next;
};
struct holder {
  char *WEAVEC_OWNED text;
  struct tagged *WEAVEC_OWNED all;
};
static void clear_text(struct holder *h) {
  free(h->text);
  h->text = NULL;
}
int first(struct holder *h) {
  struct tagged *t = h->all;
  if (!t)
    return 0;
  clear_text(h);
  return t->n;
}
