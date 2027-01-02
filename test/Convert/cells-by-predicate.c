// A tag that only functions test, is_cons(v) (RFC 0061, amendment 100)
// RUN: %convert %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
typedef enum { NUM, SYM, CONS } type;
typedef struct val {
  type type;
  union {
    double num;
    char *sym;
    struct {
      struct val *car, *cdr;
    } cons;
  } u;
} val;
static bool is_cons(const val *v) { return v->type == CONS; }
static bool is_sym(const val *v) { return v && v->type == SYM; }
static void drop(val *v) {
  if (!v)
    return;
  if (is_sym(v))
    free(v->u.sym);
  if (is_cons(v)) {
    drop(v->u.cons.car);
    drop(v->u.cons.cdr);
  }
  free(v);
}
static val *mk(type t) {
  val *v = calloc(1, sizeof *v);
  if (!v)
    abort();
  v->type = t;
  return v;
}
static val *sym(const char *s) {
  val *v = mk(SYM);
  v->u.sym = strdup(s);
  return v;
}
static val *cons(val *a, val *b) {
  val *v = mk(CONS);
  v->u.cons.car = a;
  v->u.cons.cdr = b;
  return v;
}
static int length(const val *v) {
  int n = 0;
  for (; v && is_cons(v); v = v->u.cons.cdr)
    n++;
  return n;
}
int main(void) {
  val *v = cons(sym("a"), cons(sym("b"), NULL));
  int n = length(v);
  drop(v);
  return n == 2 ? 0 : 1;
}
