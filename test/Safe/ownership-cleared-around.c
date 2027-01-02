// What runs between the move out of an element and its clear does not name
// the array: RFC 0043, amendment 353.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct v {
  int k;
  struct v *WEAVEC_OWNED older;
};
struct row {
  struct v *WEAVEC_OWNED newest;
  struct row *WEAVEC_OWNED next;
};
struct st {
  struct row *WEAVEC_OWNED b[16];
  int n;
};
static void vfree(struct st *s, struct v *WEAVEC_OWNED v) {
  if (v->older)
    abort();
  free(v);
  s->n--;
}
static int first(struct st *s) { return s->b[0] ? s->b[0]->newest != NULL : 0; }
static void vfree2(struct st *s, struct v *WEAVEC_OWNED v) {
  s->n -= first(s);
  if (v->older)
    abort();
  free(v);
}
static void (*hook)(struct st *s);
static void vfree3(struct st *s, struct v *WEAVEC_OWNED v) {
  hook(s);
  if (v->older)
    abort();
  free(v);
}
void a1(struct st *s) {
  for (int i = 0; i < 16; i++) {
    struct row *r = s->b[i];
    while (r) {
      struct row *next = r->next;
      if (r->newest) {
        struct v *v = r->newest;
        r->newest = NULL;
        vfree(s, v);
      }
      free(r);
      r = next;
    }
    s->b[i] = NULL;
  }
}
void b1(struct st *s) {
  for (int i = 0; i < 16; i++) {
// expected-error@+1 {{'s->b[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    struct row *r = s->b[i];
    while (r) {
      struct row *next = r->next;
      if (r->newest) {
        struct v *v = r->newest;
        r->newest = NULL;
        vfree2(s, v);
      }
      free(r);
      r = next;
    }
    s->b[i] = NULL;
  }
}
void b2(struct st *s) {
  for (int i = 0; i < 16; i++) {
// expected-error@+1 {{'s->b[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    struct row *r = s->b[i];
    while (r) {
      struct row *next = r->next;
      if (r->newest) {
        struct v *v = r->newest;
        r->newest = NULL;
        vfree3(s, v);
      }
      free(r);
      r = next;
    }
    s->b[i] = NULL;
  }
}

void a2(struct st *s) {
  for (int i = 0; i < 16; i++) {
    struct row *r = s->b[i];
    while (r) {
      struct row *next = r->next;
      if (r->newest)
        abort();
      free(r);
      r = next;
    }
    s->b[i] = NULL;
  }
}
void a3(struct st *s) {
  for (int i = 0; i < 16; i++) {
    struct row *r = s->b[i];
    while (r) {
      struct row *next = r->next;
      if (r->newest) {
        if (r->newest->older)
          abort();
        free(r->newest);
      }
      free(r);
      r = next;
    }
    s->b[i] = NULL;
  }
}

/* One that copies all of it. */
static void vfree4(struct st *s, struct v *WEAVEC_OWNED v) {
  struct st was = *s;
  if (was.b[1])
    s->n--;
  if (v->older)
    abort();
  free(v);
// expected-error@+1 {{'s->b' is left moved when 'vfree4' returns [weavec-safe:owner-moved]}}
}
void b3(struct st *s) {
  for (int i = 0; i < 16; i++) {
// expected-error@+1 {{'s->b[i]' is moved out and still holds the pointer [weavec-safe:owner-slot]}}
    struct row *r = s->b[i];
    while (r) {
      struct row *next = r->next;
      if (r->newest) {
        struct v *v = r->newest;
        r->newest = NULL;
        vfree4(s, v);
      }
      free(r);
      r = next;
    }
    s->b[i] = NULL;
  }
}
