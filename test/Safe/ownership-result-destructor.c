// RFC 0063, amendment 10: a destructor that may refuse, and an initializer
// that has inputs.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <weavec.h>
struct state {
  int kind;
};
struct stream {
  int level;
  struct state *WEAVEC_OWNED state;
  char *WEAVEC_OWNED name;
};
int stream_init(struct stream WEAVEC_OWNED_IF(return == 0) * s);
int stream_init(struct stream *s) {
  s->state = NULL;
  s->name = NULL;
  struct state *p = malloc(sizeof *p);
  if (p == NULL)
    return -1;
  p->kind = s->level;
  s->state = p;
  return 0;
}
int stream_end(struct stream WEAVEC_OWNED_IF(return != 0) * WEAVEC_DROPS s);
int stream_end(struct stream *s) {
  if (s->state != NULL && s->state->kind != 1)
    return -2;
  free(s->state);
  s->state = NULL;
  free(s->name);
  s->name = NULL;
  return 0;
}
int bad_end(struct stream WEAVEC_OWNED_IF(return != 0) * WEAVEC_DROPS s);
int bad_end(struct stream *s) {
  if (s->level == 3)
// expected-error@+1 {{returning 0 while 's->state' may still own its block, and with 'WEAVEC_OWNED_IF(return != 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
    return 0;
  free(s->state);
  s->state = NULL;
  free(s->name);
  s->name = NULL;
  return 0;
}
int bad_init(struct stream WEAVEC_OWNED_IF(return == 0) * s);
int bad_init(struct stream *s) {
  s->state = calloc(1, sizeof *s->state);
  s->name = malloc(8);
  if (!s->state || !s->name)
// expected-error@+2 {{returning a negative number while 's->state' may own a block, and with 'WEAVEC_OWNED_IF(return == 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
// expected-error@+1 {{returning a negative number while 's->name' may own a block, and with 'WEAVEC_OWNED_IF(return == 0)' the caller does not look for one then [weavec-safe:owner-leak]}}
    return -1;
  return 0;
}
int bad_twice(struct stream WEAVEC_OWNED_IF(return == 0) * s);
int bad_twice(struct stream *s) {
  s->state = calloc(1, sizeof *s->state);
// expected-error@+1 {{'s->state' is assigned over while it may still own its block [weavec-safe:owner-leak]}}
  s->state = calloc(1, sizeof *s->state);
  s->name = NULL;
  if (!s->state)
    return -1;
  return 0;
}
int use(void) {
  struct stream s = {.level = 1};
  if (stream_init(&s) != 0)
    return 1;
  if (stream_end(&s) != 0) {
    free(s.state);
    free(s.name);
    return 2;
  }
  return 0;
}
int misuse(void) {
  struct stream s = {.level = 1};
  if (stream_init(&s) != 0)
    return 1;
  stream_end(&s);
// expected-error@+2 {{returning while 's.state' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{returning while 's.name' may still own its block [weavec-safe:owner-leak]}}
  return 0;
}
int other_init(struct stream WEAVEC_OWNED_IF(return == 0) * s);
int other_end(struct stream WEAVEC_OWNED_IF(return != 0) * WEAVEC_DROPS s);
int use2(void) {
  struct stream s = {.level = 1};
  if (other_init(&s) != 0)
    return 1;
  int r = other_end(&s);
  if (r) {
    free(s.state);
    free(s.name);
  }
  return r;
}
int misuse2(void) {
  struct stream s = {.level = 1};
  if (other_init(&s) != 0)
    return 1;
  if (other_end(&s) == 0)
    return 0;
// expected-error@+2 {{returning while 's.state' may still own its block [weavec-safe:owner-leak]}}
// expected-error@+1 {{returning while 's.name' may still own its block [weavec-safe:owner-leak]}}
  return 3;
}
