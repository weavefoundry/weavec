// Two blocks that each take nodes out of one list into a local of their own
// (RFC 0043, amendment 364).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct tok {
  struct tok *WEAVEC_OWNED next;
  int space, name;
} tok;
struct mac {
  tok *WEAVEC_OWNED body;
  int n;
};
static void tf(tok *WEAVEC_OWNED t) {
  while (t) {
    tok *n = t->next;
    free(t);
    t = n;
  }
}
void d1(struct mac *m, tok *WEAVEC_OWNED t) {
  tok *rest = t->next;
  t->next = NULL;
  tf(t);
  if (rest && !rest->space) {
    while (rest && rest->name) {
      tok *gone = rest;
      rest = rest->next;
      gone->next = NULL;
      tf(gone);
    }
    if (rest) {
      tok *gone = rest;
      rest = rest->next;
      gone->next = NULL;
      tf(gone);
    }
  }
  tf(m->body);
  m->body = rest;
}
void d2(struct mac *m, tok *WEAVEC_OWNED t) {
  tok *rest = t->next;
  t->next = NULL;
  tf(t);
  while (rest && rest->name) {
    tok *gone = rest;
    rest = rest->next;
    gone->next = NULL;
    tf(gone);
  }
  tf(m->body);
  m->body = rest;
}
void d3(struct mac *m, tok *WEAVEC_OWNED t) {
  tok *rest = t->next;
  t->next = NULL;
  tf(t);
  if (rest) {
    tok *gone = rest;
    rest = rest->next;
    gone->next = NULL;
    tf(gone);
  }
  tf(m->body);
  m->body = rest;
}
void d4(struct mac *m, tok *WEAVEC_OWNED t) {
  tok *rest = t->next;
  t->next = NULL;
  tf(t);
  if (rest && !rest->space) {
    m->n = 0;
    while (rest && rest->name) {
      tok *gone = rest;
      rest = rest->next;
      gone->next = NULL;
      tf(gone);
    }
  }
  tf(m->body);
  m->body = rest;
}
