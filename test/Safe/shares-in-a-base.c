// RFC 0064 amendment 15: the count is in the object that another begins with.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
#include <stdlib.h>
#include <weavec.h>
typedef struct Object {
  int WEAVEC_REFCOUNT rc;
  int type;
} Object;
typedef struct List {
  Object obj;
  int len;
} List;
void dealloc(Object *WEAVEC_OWNED o);
List *WEAVEC_OWNED list_new(void);
void a(void) {
  List *l = list_new();
  if (--l->obj.rc == 0)
    dealloc(&l->obj);
}
void b(void) {
  List *l = list_new();
  if (--l->obj.rc == 0)
    dealloc((Object *)l);
}
void c(void) {
  List *l = list_new();
  if (--(&l->obj)->rc == 0)
    dealloc(&l->obj);
}
void d(List *WEAVEC_OWNED l) {
  if (--(&l->obj)->rc == 0)
    dealloc(&l->obj);
}
void e(List *WEAVEC_OWNED l) { dealloc(&l->obj); }
void f(List *WEAVEC_OWNED l) {
  if (--l->obj.rc == 0)
    dealloc(&l->obj);
}
