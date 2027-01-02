// RFC 0064: a struct that counts its owners, in the ways that counting is
// written: none of this has an error.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -Werror %s
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct obj {
  int WEAVEC_REFCOUNT refs;
  char *WEAVEC_OWNED name;
};
struct holder {
  struct obj *WEAVEC_OWNED obj;
  struct holder *WEAVEC_OWNED next;
};
struct obj *WEAVEC_OWNED obj_new(const char *name) {
  struct obj *o = malloc(sizeof *o);
  if (!o)
    return NULL;
  o->refs = 1;
  o->name = strdup(name);
  if (!o->name) {
    free(o);
    return NULL;
  }
  return o;
}
struct obj *WEAVEC_OWNED obj_ref(struct obj *o) {
  o->refs++;
  return o;
}
struct obj *WEAVEC_OWNED obj_ref2(struct obj *o) {
  if (o)
    o->refs++;
  return o;
}
struct obj *WEAVEC_OWNED obj_ref3(struct obj *o) {
  if (!o)
    return NULL;
  ++o->refs;
  return o;
}
void obj_unref(struct obj *WEAVEC_OWNED o) {
  if (--o->refs == 0) {
    free(o->name);
    free(o);
  }
}
void obj_unref2(struct obj *WEAVEC_OWNED o) {
  if (o && --o->refs == 0) {
    free(o->name);
    free(o);
  }
}
void obj_unref3(struct obj *WEAVEC_OWNED o) {
  if (!o)
    return;
  if (--o->refs > 0)
    return;
  free(o->name);
  free(o);
}
void obj_unref4(struct obj *WEAVEC_OWNED o) {
  if (o->refs-- == 1) {
    free(o->name);
    free(o);
  }
}
void obj_unref5(struct obj *WEAVEC_OWNED o) {
  o->refs--;
  if (o->refs == 0) {
    free(o->name);
    free(o);
  }
}
void obj_unref6(struct obj *WEAVEC_OWNED o) {
  if (o->refs == 1) {
    free(o->name);
    free(o);
  } else {
    o->refs--;
  }
}
void obj_unref7(struct obj *WEAVEC_OWNED o) {
  if (o->refs > 1) {
    o->refs -= 1;
    return;
  }
  free(o->name);
  free(o);
}
void obj_unref8(struct obj *WEAVEC_OWNED o) {
  int left = --o->refs;
  if (left == 0) {
    free(o->name);
    free(o);
  }
}
void obj_unref9(struct obj *WEAVEC_OWNED o) {
  if (!--o->refs) {
    free(o->name);
    free(o);
  }
}
static void destroy(struct obj *WEAVEC_OWNED o) {
  free(o->name);
  free(o);
}
void obj_unref10(struct obj *WEAVEC_OWNED o) {
  if (--o->refs)
    return;
  destroy(o);
}
void hold1(struct holder *h, struct obj *o) {
  obj_unref(h->obj);
  h->obj = o;
  o->refs++;
}
void hold2(struct holder *h, struct obj *o) {
  obj_unref(h->obj);
  h->obj = obj_ref(o);
}
void hold3(struct holder *h, struct obj *o) {
  o->refs++;
  obj_unref2(h->obj);
  h->obj = o;
}
void hold4(struct holder *h, struct obj *o) {
  obj_unref2(h->obj);
  h->obj = o;
  h->obj->refs++;
}
void hold5(struct holder *h, struct obj *o) {
  obj_unref2(h->obj);
  h->obj = o;
  if (o)
    o->refs++;
}
struct holder *WEAVEC_OWNED hold6(struct holder *WEAVEC_OWNED next,
                                  struct obj *o) {
  struct holder *h = malloc(sizeof *h);
  if (!h)
    abort();
  h->obj = o;
  h->next = next;
  o->refs++;
  return h;
}
void both(struct holder *a, struct holder *b, struct obj *o) {
  obj_unref2(a->obj);
  obj_unref2(b->obj);
  o->refs += 2;
  a->obj = o;
  b->obj = o;
}
#define INCREF(o)                                                              \
  do {                                                                         \
    (o)->refs++;                                                               \
  } while (0)
#define DECREF(o)                                                              \
  do {                                                                         \
    if (--(o)->refs == 0)                                                      \
      destroy(o);                                                              \
  } while (0)
void hold7(struct holder *h, struct obj *o) {
  INCREF(o);
  obj_unref2(h->obj);
  h->obj = o;
}
void drop7(struct holder *h) {
  DECREF(h->obj);
  h->obj = NULL;
}
void incref(struct obj *WEAVEC_SHARES o) {
  o->refs++;
}
static void incref2(struct obj *o) {
  if (o)
    o->refs++;
}
void hold8(struct holder *h, struct obj *o) {
  incref(o);
  obj_unref2(h->obj);
  h->obj = o;
}
void hold9(struct holder *h, struct obj *o) {
  obj_unref2(h->obj);
  h->obj = o;
  incref2(o);
}
struct obj *WEAVEC_OWNED get(struct holder *h) {
  struct obj *o = h->obj;
  o->refs++;
  return o;
}
struct obj *WEAVEC_OWNED get2(struct holder *h) {
  h->obj->refs++;
  return h->obj;
}
struct at {
  atomic_int WEAVEC_REFCOUNT refs;
  int v;
};
struct older {
  int WEAVEC_REFCOUNT refs;
};
struct at *WEAVEC_OWNED at_ref(struct at *a) {
  atomic_fetch_add_explicit(&a->refs, 1, memory_order_relaxed);
  return a;
}
void at_unref(struct at *WEAVEC_OWNED a) {
  if (atomic_fetch_sub(&a->refs, 1) == 1)
    free(a);
}
struct at *WEAVEC_OWNED at_new(void) {
  struct at *a = calloc(1, sizeof *a);
  if (!a)
    return NULL;
  atomic_init(&a->refs, 1);
  return a;
}
void older_unref(struct older *WEAVEC_OWNED a) {
  if (__atomic_sub_fetch(&a->refs, 1, __ATOMIC_ACQ_REL) == 0)
    free(a);
}
struct header {
  unsigned WEAVEC_REFCOUNT refs;
  int type;
};
struct str {
  struct header h;
  size_t len;
  char *WEAVEC_OWNED text;
};
struct str *WEAVEC_OWNED str_ref(struct str *s) {
  s->h.refs++;
  return s;
}
void str_unref(struct str *WEAVEC_OWNED s) {
  if (--s->h.refs == 0) {
    free(s->text);
    free(s);
  }
}
struct str *WEAVEC_OWNED str_new(const char *t) {
  struct str *s = calloc(1, sizeof *s);
  if (!s)
    abort();
  *s = (struct str){.h = {.refs = 1}, .text = strdup(t)};
  return s;
}
