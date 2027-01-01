// RFC 0064 amendment 10: the count in a base that a helper sets, and a share
// of what a lookup returned.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -Xclang -verify %s
#include <stdlib.h>
#include <weavec.h>
struct object {
  int type;
  int WEAVEC_REFCOUNT refs;
};
struct real {
  struct object base;
  double v;
};
static void object_init(struct object *o, int type) {
  o->type = type;
  o->refs = 1;
}
struct object *WEAVEC_OWNED real_new(double v) {
  struct real *r = malloc(sizeof *r);
  if (!r)
    return NULL;
  object_init(&r->base, 1);
  r->v = v;
  return &r->base;
}
struct object *WEAVEC_OWNED real_uncounted(double v) {
  struct real *r = malloc(sizeof *r);
  if (!r)
    return NULL;
  r->base.type = 1;
  r->v = v;
  return &r->base; // expected-error {{the new block of '&r->base' is returned before its count is set [weavec-safe:owner-count]}} expected-note {{count its first owner: 'r->base.refs = 1;'}} expected-note {{explains this rule}}
}

struct list {
  struct object *WEAVEC_OWNED items[4];
};
struct bytes {
  char data[64];
};
struct object *list_get(const struct list *l WEAVEC_LIFETIMEBOUND, int i);
struct object *bytes_get(struct bytes *b WEAVEC_LIFETIMEBOUND);
struct object *WEAVEC_OWNED object_ref(struct object *o);
struct object *WEAVEC_OWNED first(const struct list *from) {
  return object_ref(list_get(from, 0));
}
// The object may be in the struct's bytes.
struct object *WEAVEC_OWNED within(struct bytes *b) { // expected-note {{declare it 'struct bytes *WEAVEC_ESCAPES b'}}
  return object_ref(bytes_get(b)); // expected-error {{'b' is borrowed for this call, and 'object_ref' may keep what it is given as one of its owners, which 'struct object' counts [weavec-safe:escape]}}
}
// expected-note@* {{1 of 2 errors carry a fix}}
