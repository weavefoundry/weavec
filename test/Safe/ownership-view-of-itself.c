// RFC 0043 amendment 144 and RFC 0042 amendment 33: what a pointer that a
// function returned may point to, by the types: the struct it was given, or a
// block that the struct owns.
// RUN: %weavec_cc -fweavec-safe -fsyntax-only -Xclang -verify %s
#include <stdlib.h>
#include <weavec.h>

struct entry {
  struct entry *WEAVEC_OWNED chain;
  int v;
};
struct options {
  int depth;
};
struct store {
  char *WEAVEC_OWNED text;
  struct entry *WEAVEC_OWNED head;
  struct entry *newest;
  struct options options;
  const struct options *chosen;
};
struct session {
  struct store *WEAVEC_BORROWED store;
  int started;
};
struct reader {
  const struct entry *WEAVEC_BORROWED at;
};
struct session session_new(struct store *store WEAVEC_LIFETIMEBOUND);
void session_run(struct session *s);
struct store *store_checked(struct store *store WEAVEC_LIFETIMEBOUND);
struct options *options_of(struct store *store WEAVEC_LIFETIMEBOUND);
struct reader reader_new(struct store *store WEAVEC_LIFETIMEBOUND);
int reader_next(struct reader *r);
struct entry *find(struct store *s WEAVEC_LIFETIMEBOUND, int v);
void tick(struct store *store); // expected-note {{choice: declare it 'struct store *WEAVEC_PRESERVES store' if 'tick' releases nothing of it}}
void store_clear(struct store *WEAVEC_DROPS store);
void store_free(struct store *WEAVEC_OWNED store);

// It holds the store, not what the store owns.
void serve(struct store *store) {
  struct session s = session_new(store);
  tick(store);
  session_run(&s);
}
int checked(struct store *store) {
  struct store *same = store_checked(store);
  tick(store);
  same->newest = NULL;
  return same->options.depth;
}
void on_the_stack(void) {
  struct store store = {0};
  struct session s = session_new(&store);
  tick(&store);
  session_run(&s);
  store_clear(&store);
}
// It holds an entry.
int read_on(struct store *store) {
  struct reader r = reader_new(store);
  tick(store);
  return reader_next(&r); // expected-error {{'r' was taken from 'store' before the call to 'tick', which may release or replace what 'store' owns [weavec-safe:stale-borrow]}} expected-note {{explains this rule}}
}
// The store itself is gone.
void freed(struct store *WEAVEC_OWNED store) {
  struct session s = session_new(store);
  store_free(store);
  session_run(&s); // expected-error {{'s' points into what 'store' owned before it was moved to 'store_free' [weavec-safe:stale-borrow]}} expected-note@-1 {{the block was given up here}}
}

// An entry is in a block, which the store owns: the store may refer to it.
struct entry *get(struct store *s WEAVEC_LIFETIMEBOUND, int v) {
  struct entry *e = find(s, v);
  if (e)
    s->newest = e;
  return e;
}
// Options are in the store, which may be on a stack.
void choose(struct store *s) {
  const struct options *o = options_of(s);
  s->chosen = o; // expected-error {{'s' is borrowed for this call and cannot be stored where it outlives the call [weavec-safe:escape]}} expected-note@-2 {{declare it 'struct store *WEAVEC_ESCAPES s'}}
}
// expected-note@* {{1 of}}
