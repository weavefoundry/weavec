// Cells whose tag only macros test: IS_CONS(v).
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
#define IS_CONS(v) ((v)->type == CONS)
#define IS_SYM(v) ((v)->type == SYM)
#define CAR(v) ((v)->u.cons.car)
#define CDR(v) ((v)->u.cons.cdr)
static void drop(val *v) {
  if (!v)
    return;
  if (IS_SYM(v))
    free(v->u.sym);
  if (IS_CONS(v)) {
    drop(CAR(v));
    drop(CDR(v));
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
  CAR(v) = a;
  CDR(v) = b;
  return v;
}
static int length(const val *v) {
  int n = 0;
  for (; v && IS_CONS(v); v = CDR(v))
    n++;
  return n;
}
int main(void) {
  val *v = cons(sym("a"), cons(sym("b"), NULL));
  int n = length(v);
  drop(v);
  return n == 2 ? 0 : 1;
}
