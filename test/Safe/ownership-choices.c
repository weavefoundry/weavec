// RFC 0043 amendment 159: `if (!(take(t) ? 1 : (p->error = 1, 0)))`. The arm
// that gave the value says how `take` went.
// RUN: %weavec_cc -std=gnu11 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct parser {
  int error;
};
int take(char *WEAVEC_OWNED_IF(return != 0) t);
#define FAILED(p) ((p)->error = 1, 0)
#define TAKE(p, t) (take(t) ? 1 : FAILED(p))

int allocated(struct parser *p, int n) {
  char *t = malloc(4);
  if (!(t ? 1 : FAILED(p)))
    return 0;
  t[0] = (char)n;
  free(t);
  return 1;
}
int by_or(struct parser *p, int n) {
  char *t = NULL;
  if (!((t = malloc(4)) != NULL || FAILED(p)))
    return 0;
  t[0] = (char)n;
  free(t);
  return 1;
}
int taken(struct parser *p) {
  char *t = malloc(4);
  if (!TAKE(p, t)) {
    free(t);
    return 0;
  }
  return 1;
}
int in_a_flag(struct parser *p) {
  char *t = malloc(4);
  int ok = TAKE(p, t);
  if (!ok)
    free(t);
  return ok;
}
int or_failed(struct parser *p) {
  char *t = malloc(4);
  if (take(t) || FAILED(p))
    return 1;
  free(t);
  return 0;
}
int and_noted(struct parser *p) {
  char *t = malloc(4);
  if (take(t) && (p->error = 0, 1))
    return 1;
  free(t);
  return 0;
}

int the_wrong_way(struct parser *p) {
  char *t = malloc(4);
  if (!(take(t) ? 0 : (p->error = 1, 1))) {
    free(t); // expected-error {{'t' is used after it may have been moved to 'take' [weavec-safe:owner-moved]}}
    return 0;
  }
  return 1; // expected-error {{returning while 't' may still own its block, when 'take(t)' is 0 [weavec-safe:owner-leak]}}
}
int either_way(struct parser *p) {
  char *t = malloc(4);
  if (!(take(t) ? 1 : (p->error = 1, 1)))
    return 0;
  return 1; // expected-error {{returning while 't' may still own its block, when 'take(t)' is 0 [weavec-safe:owner-leak]}}
}
int again(struct parser *p) {
  char *t = malloc(4);
  char *u = malloc(4);
  int ok = TAKE(p, t);
  ok = TAKE(p, u);
  if (!ok) {
    free(u);
    return 0; // expected-error {{returning while 't' may still own its block [weavec-safe:owner-leak]}}
  }
  return 1; // expected-error {{returning while 't' may still own its block [weavec-safe:owner-leak]}}
}
