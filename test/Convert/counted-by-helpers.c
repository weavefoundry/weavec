// RFC 0064 amendment 15: a helper gives a share up, and says whether it was
// the last.
// RUN: %convert %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct obj;
struct obj *obj_new(const char *s);
struct obj *obj_ref(struct obj *o);
void obj_unref(struct obj *o);
const char *obj_text(const struct obj *o);
struct obj {
  int refs;
  char *text;
};
static void inc(struct obj *c) { c->refs++; }
static int dec(struct obj *c) {
  c->refs--;
  return c->refs == 0;
}
struct obj *obj_new(const char *s) {
  struct obj *o = malloc(sizeof *o);
  if (!o)
    abort();
  o->refs = 1;
  o->text = strdup(s);
  return o;
}
struct obj *obj_ref(struct obj *o) {
  inc(o);
  return o;
}
void obj_unref(struct obj *o) {
  if (o && dec(o)) {
    free(o->text);
    free(o);
  }
}
const char *obj_text(const struct obj *o) { return o->text; }
int main(void) {
  struct obj *a = obj_new("hello");
  struct obj *b = obj_ref(a);
  obj_unref(a);
  printf("%s\n", obj_text(b));
  obj_unref(b);
  return 0;
}
