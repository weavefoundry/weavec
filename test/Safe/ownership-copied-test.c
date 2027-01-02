// RFC 0043 amendments 121 and 122: a null test of a local that was read from an
// owner's place is one of the place, and a `const` struct with no owners gives
// none away.
// RUN: not %weavec_cc -fweavec-safe -fsyntax-only %s 2>&1 | FileCheck %s --implicit-check-not=error:
#include <stdlib.h>
#include <weavec.h>
struct p { struct p *WEAVEC_OWNED next; struct p *prev; struct p *WEAVEC_OWNED child; };
struct t { struct t *WEAVEC_OWNED next; struct t *prev; int type;
  union { struct t *WEAVEC_OWNED child WEAVEC_WHEN(0); struct t *ref WEAVEC_WHEN(1); } WEAVEC_TAGGED_BY(type, 1); };
void plain_append(struct p *a, struct p *WEAVEC_OWNED i) {
  struct p *c = a->child;
  if (c == NULL) { a->child = i; i->prev = i; }
  else { c->prev->next = i; c->prev = i; }
}
void tagged_append(struct t *a, struct t *WEAVEC_OWNED i) {
  if (a->type & 1) abort();
  struct t *c = a->child;
  if (c == NULL) { a->child = i; i->prev = i; }
  else { c->prev->next = i; c->prev = i; }
}
struct c { char *WEAVEC_OWNED s; };
void plain_text(struct c *i, char *WEAVEC_OWNED t) {
  char *old = i->s;
  if (old == NULL) i->s = t; else free(t);
}
void other(struct c *i);
void changed(struct c *i, char *WEAVEC_OWNED t) {
  char *old = i->s;
  other(i);
  // CHECK: [[@LINE+1]]:{{.*}}error: 'i->s' is assigned over while it may still own its block
  if (old == NULL) i->s = t; else free(t);
}
void stored(struct c *i, struct c *j, char *WEAVEC_OWNED t, char *WEAVEC_OWNED u) {
  char *old = i->s;
  free(j->s);
  j->s = u;
  // CHECK: [[@LINE+1]]:{{.*}}error: 'i->s' is assigned over while it may still own its block
  if (old == NULL) i->s = t; else free(t);
}
struct s { char *WEAVEC_OWNED text; int v; };
void set(struct s *to, struct s from) { free(to->text); *to = from; }
void clear(struct s *to) {
  static const struct s empty = { NULL, 0 };
  set(to, empty);
}
void full(struct s *to, char *WEAVEC_OWNED text) {
  const struct s one = { text, 0 };
  set(to, one);
  // CHECK: [[@LINE+1]]:{{.*}}error: 'one' is copied while 'one.text' was moved out of it
  set(to, one);
}
