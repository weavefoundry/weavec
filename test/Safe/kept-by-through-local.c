// RFC 0069, amendment 9: a struct that a local points to is in what the
// parameter's struct owns, and declarations may name parameters as they like.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <weavec.h>
struct hd {
  int done;
};
struct state {
  int kind;
  struct hd *WEAVEC_BORROWED head;
};
struct stream {
  struct state *WEAVEC_OWNED state;
};
static void put(struct stream *, struct hd *);
static void put(struct stream *s, struct hd *h) {
  struct state *st = s->state;
  st->head = h;
}
void set(struct stream *s, struct hd *WEAVEC_KEPT_BY(s) h);
void set(struct stream *s, struct hd *h) {
  struct state *st = s->state;
  st->head = h;
}
void two(struct stream *s, struct stream *o, struct hd *WEAVEC_KEPT_BY(s) h);
void two(struct stream *s, struct stream *o, struct hd *h) {
  struct state *st = s ? s->state : o->state;
// expected-error@+1 {{'h' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}}
  st->head = h;
}
int user(void) {
  struct stream s = {.state = calloc(1, sizeof(struct state))};
  if (!s.state)
    return 1;
  int r;
  {
    struct hd h = {3};
    put(&s, &h);
    r = s.state->head->done;
  }
// expected-error@+1 {{'s.state->head' points to 'h', which is gone: its scope has ended [weavec-safe:stale-borrow]}}
  r += s.state->head->done;
  free(s.state);
  return r;
}
int user2(void) {
  struct hd h = {3};
  struct stream s = {.state = calloc(1, sizeof(struct state))};
  if (!s.state)
    return 1;
  struct state *st = s.state;
  st->head = &h;
  int r = s.state->head->done;
  free(s.state);
  return r;
}
