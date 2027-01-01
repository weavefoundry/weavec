// RFC 0054 amendment 59: the tag of a struct that was just assigned, in the
// condition of a loop or a branch.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
// expected-no-diagnostics
/* One real cause (the last 'v' is not released when the loop ends) gives two
   errors; the second,
   "'v' is copied while 'v.u.p' was moved out of it and not assigned", is false:
   the condition assigns 'v' before each use. With 'v = next()' in the body it
   is not said. */
#include <weavec.h>
typedef struct {
  int kind;
  union {
    int *WEAVEC_OWNED p WEAVEC_WHEN(1);
    double d WEAVEC_WHEN(0);
  } u WEAVEC_TAGGED_BY(kind);
} val;
val next(void);
int errors(void);
void use(val v);
void run2(void) {
  val v;
  while ((v = next()).kind)
    use(v);
}
void run3(void) {
  val v;
  while (errors() == 0 && (v = next()).kind)
    use(v);
}
void run(void) {
  val v;
  while (errors() == 0 && ((v = next()).kind || errors()))
    use(v);
}
