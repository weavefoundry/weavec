// RFC 0043 amendment 263: an owner in a block that a struct owns stays null
// across a call of a function that, with all it runs, assigns no member on
// the way to it.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
typedef struct Object {
  char *WEAVEC_OWNED name;
  struct Object *WEAVEC_OWNED next;
} Object;
typedef struct {
  Object *WEAVEC_OWNED obj;
  int errors;
} Asm;

static Object *WEAVEC_OWNED make(void) { return calloc(1, sizeof(Object)); }
static void name(Asm *a) {
  if (!a->obj)
    return;
  free(a->obj->name);
  a->obj->name = strdup("x");
  a->errors++;
}
static void link1(Asm *a) {
  if (a->obj && !a->obj->next)
    a->obj->next = make();
}
static void deep(Object *o) {
  if (!o->next)
    o->next = make();
}
static void link2(Asm *a) {
  if (a->obj)
    deep(a->obj);
}
static void at(Object * WEAVEC_OWNED * p) {
  if (!*p)
    *p = make();
}
static void link3(Asm *a) {
  if (a->obj)
    at(&a->obj->next);
}
static void whole(Asm *a, Object *WEAVEC_OWNED n) {
// expected-error@+2 {{'a->obj->name' may still own its block when 'a->obj' is released [weavec-safe:owner-leak]}}
// expected-error@+1 {{'a->obj->next' may still own its block when 'a->obj' is released [weavec-safe:owner-leak]}}
  free(a->obj);
  a->obj = n;
}
static void copy(Asm *a) {
  if (!a->obj || a->obj->name)
    return;
  Object n = {.next = make()};
  if (a->obj->next) {
    free(n.next);
    return;
  }
  *a->obj = n;
}
void unseen(Asm *a);
static void other(Asm *a) { unseen(a); }
static void call(Asm *a, void (*f)(Asm *)) { f(a); }
static void clear(Asm *a) {
  if (a->obj) {
    free(a->obj->name);
    a->obj->name = NULL;
  }
}
Object *WEAVEC_OWNED a0(void) {
  Asm a = {.obj = make()};
  if (!a.obj)
    return NULL;
  name(&a);
  clear(&a);
  name(&a);
  if (a.errors) {
    free(a.obj->name);
    free(a.obj);
    return NULL;
  }
  return a.obj;
}
Object *WEAVEC_OWNED a1(void) {
  Asm a = {.obj = make()};
  if (!a.obj)
    return NULL;
  link1(&a);
  if (a.errors) {
    free(a.obj->name);
// expected-error@+1 {{'a.obj->next' may still own its block when 'a.obj' is released [weavec-safe:owner-leak]}}
    free(a.obj);
    return NULL;
  }
  return a.obj;
}
Object *WEAVEC_OWNED a2(void) {
  Asm a = {.obj = make()};
  if (!a.obj)
    return NULL;
  link2(&a);
  if (a.errors) {
    free(a.obj->name);
// expected-error@+1 {{'a.obj->next' may still own its block when 'a.obj' is released [weavec-safe:owner-leak]}}
    free(a.obj);
    return NULL;
  }
  return a.obj;
}
Object *WEAVEC_OWNED a3(void) {
  Asm a = {.obj = make()};
  if (!a.obj)
    return NULL;
  link3(&a);
  if (a.errors) {
    free(a.obj->name);
// expected-error@+1 {{'a.obj->next' may still own its block when 'a.obj' is released [weavec-safe:owner-leak]}}
    free(a.obj);
    return NULL;
  }
  return a.obj;
}
Object *WEAVEC_OWNED a4(Object *WEAVEC_OWNED n) {
  Asm a = {.obj = make()};
  if (!a.obj)
// expected-error@+1 {{returning while 'n' may still own its block [weavec-safe:owner-leak]}}
    return NULL;
  whole(&a, n);
  if (a.errors) {
    free(a.obj->name);
// expected-error@+1 {{'a.obj->next' may still own its block when 'a.obj' is released [weavec-safe:owner-leak]}}
    free(a.obj);
    return NULL;
  }
  return a.obj;
}
Object *WEAVEC_OWNED a5(void) {
  Asm a = {.obj = make()};
  if (!a.obj)
    return NULL;
  copy(&a);
  if (a.errors) {
    free(a.obj->name);
// expected-error@+1 {{'a.obj->next' may still own its block when 'a.obj' is released [weavec-safe:owner-leak]}}
    free(a.obj);
    return NULL;
  }
  return a.obj;
}
Object *WEAVEC_OWNED a6(void) {
  Asm a = {.obj = make()};
  if (!a.obj)
    return NULL;
  other(&a);
  if (a.errors) {
    free(a.obj->name);
// expected-error@+1 {{'a.obj->next' may still own its block when 'a.obj' is released [weavec-safe:owner-leak]}}
    free(a.obj);
    return NULL;
  }
  return a.obj;
}
Object *WEAVEC_OWNED a7(void) {
  Asm a = {.obj = make()};
  if (!a.obj)
    return NULL;
  call(&a, link1);
  if (a.errors) {
    free(a.obj->name);
// expected-error@+1 {{'a.obj->next' may still own its block when 'a.obj' is released [weavec-safe:owner-leak]}}
    free(a.obj);
    return NULL;
  }
  return a.obj;
}
Object *WEAVEC_OWNED a8(int n) {
  Asm a = {.obj = make()};
  if (!a.obj)
    return NULL;
  while (n--)
    name(&a);
  if (a.errors) {
    free(a.obj->name);
    free(a.obj);
    return NULL;
  }
  return a.obj;
}
Object *WEAVEC_OWNED a9(void) {
  Asm a = {.obj = make()};
  if (!a.obj)
    return NULL;
  a.obj->next = make();
  name(&a);
  if (a.errors) {
    free(a.obj->name);
// expected-error@+1 {{'a.obj->next' may still own its block when 'a.obj' is released [weavec-safe:owner-leak]}}
    free(a.obj);
    return NULL;
  }
  return a.obj;
}
