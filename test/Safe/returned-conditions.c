// What a function leaves in what it is given, where its result is chosen in
// the 'return' itself (RFC 0041, amendment 51).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
bool ready(int n);
static bool fill(char *WEAVEC_OWNED *out, int n) {
  char *p = malloc(8);
  if (!p)
    return false;
  p[0] = (char)n;
  *out = p;
  return true;
}
static bool a1(char *WEAVEC_OWNED *out, int n) { return fill(out, n); }
static bool a2(char *WEAVEC_OWNED *out, int n) {
  return ready(n) && fill(out, n);
}
static bool a3(char *WEAVEC_OWNED *out, int n) {
  if (!ready(n))
    return false;
  return fill(out, n);
}
static bool a4(char *WEAVEC_OWNED *out, int n) {
  return n > 2 && n < 9 && fill(out, n);
}
static bool a5(char *WEAVEC_OWNED *out, int n) {
  return ready(n) ? fill(out, n) : false;
}
static bool a6(char *WEAVEC_OWNED *out, int n) {
  return !ready(n) || !fill(out, n);
} // true: it failed
static bool a8(char *WEAVEC_OWNED *out, int n) {
  return fill(out, n) && ready(n);
} // may leave it
static int a9(char *WEAVEC_OWNED *out, int n) {
  return ready(n) && fill(out, n) ? 0 : -1;
}
static bool b1(char *WEAVEC_OWNED *out, int n) {
  return fill(out, n) || ready(n);
} // true: may be none
// (`ok`: how a caller asks.)
#define USE(f, ok)                                                             \
  void u_##f(int n) {                                                          \
    char *s = NULL;                                                            \
    if (ok f(&s, n)) {                                                         \
      s[0] = 1;                                                                \
      free(s);                                                                 \
    }                                                                          \
  }
USE(a1, )
USE(a2, )
USE(a3, )
USE(a4, )
USE(a5, )
USE(a6, !)
// expected-error@+1 {{'s' goes out of scope while it may still own its block [weavec-safe:owner-leak]}}
USE(a8, )
USE(a9, !)
USE(b1, )
typedef struct V {
  int type;
  char *WEAVEC_OWNED s;
} V;
static bool sfill(V *v, int n) {
  char *p = malloc(8);
  if (!p)
    return false;
  p[0] = (char)n;
  v->s = p;
  return true;
}
static bool c1(V *v, int n) { return ready(n) && sfill(v, n); }
static bool c2(V *v, int n) {
  switch (n) {
  case 1:
    return true;
  case 2:
    return ready(n) && sfill(v, n);
  default:
    return sfill(v, n + 1);
  }
}
void uc1(int n) {
  V v = {0};
  if (c1(&v, n))
    free(v.s);
}
void uc2(int n) {
  V v = {0};
  if (c2(&v, n))
    free(v.s);
}
