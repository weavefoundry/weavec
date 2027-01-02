// Functions that call each other, some of which take nodes out of a list
// through its address, change nothing of what else they are given (RFC 0043,
// amendment 359).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <stdlib.h>
#include <weavec.h>
struct tok {
  struct tok *WEAVEC_OWNED next;
  int k;
};
struct mac {
  struct mac *WEAVEC_OWNED next;
  struct tok *WEAVEC_OWNED body;
  int busy;
};
struct st {
  struct mac *WEAVEC_OWNED macros;
};
static void tf(struct tok *WEAVEC_OWNED t) {
  while (t) {
    struct tok *n = t->next;
    free(t);
    t = n;
  }
}
static struct tok *WEAVEC_OWNED mk(int k) {
  struct tok *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  t->k = k;
  return t;
}
static struct mac *look(struct st *s, int k) {
  for (struct mac *m = s->macros; m; m = m->next)
    if (m->busy == k)
      return m;
  return NULL;
}
static struct tok *WEAVEC_OWNED expand(struct st *s,
                                       struct tok *WEAVEC_OWNED in);
static struct tok *WEAVEC_OWNED r1(struct st *s, struct mac *m) {
  struct tok *list = NULL, **end = &list;
  for (const struct tok *b = m->body; b; b = b->next) {
    *end = mk(b->k);
    while (*end)
      end = &(*end)->next;
  }
  m->busy = 1;
  list = expand(s, list);
  m->busy = 0;
  return list;
}
static struct tok *WEAVEC_OWNED r2(struct st *s, struct mac *m,
                                   struct tok * WEAVEC_OWNED * at) {
  struct tok *args[8] = {NULL};
  args[0] = *at;
  *at = NULL;
  for (int i = 0; i < 8; i++)
    tf(args[i]);
  return mk(m->body ? m->body->k : 0);
}
static int fill(struct tok * WEAVEC_OWNED * at,
                struct tok * WEAVEC_OWNED * WEAVEC_COUNTED_BY(max) args,
                int max) {
  args[0] = NULL;
  struct tok **end = &args[0];
  int n = 0;
  while (*at) {
    struct tok *t = *at;
    *at = t->next;
    t->next = NULL;
    if (t->k == 3 && n + 1 < max) {
      tf(t);
      n++;
      args[n] = NULL;
      end = &args[n];
      continue;
    }
    *end = t;
    end = &t->next;
  }
  return n + 1;
}
static struct tok *WEAVEC_OWNED r3(struct st *s, struct mac *m,
                                   struct tok * WEAVEC_OWNED * at) {
  struct tok *args[8] = {NULL};
  fill(at, args, 8);
  for (int i = 0; i < 8; i++)
    tf(args[i]);
  return mk(m->body ? m->body->k : 0);
}
static struct tok *WEAVEC_OWNED expand(struct st *s,
                                       struct tok *WEAVEC_OWNED in) {
  struct tok *out = NULL, **end = &out;
  while (in) {
    struct tok *t = in;
    in = t->next;
    t->next = NULL;
    struct mac *m = look(s, t->k);
    *end = t;
    if (m) {
      tf(r1(s, m));
      tf(r2(s, m, &in));
      tf(r3(s, m, &in));
    }
    while (*end)
      end = &(*end)->next;
  }
  return out;
}
void go(struct st *s) { tf(expand(s, mk(1))); }
