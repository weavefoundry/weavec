// RFC 0069 §4: what a function asks of its callers, or does for them, the type
// of a pointer that it is given to says too: a share that it counts, a struct
// that it only looks at or takes over, a lock that is held.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <pthread.h>
#include <stdlib.h>
#include <weavec.h>
struct words {
  char *WEAVEC_OWNED *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) list;
  int count;
};
struct object {
  WEAVEC_REFCOUNT int refs;
  char *WEAVEC_OWNED name;
};
struct value {
  char *WEAVEC_OWNED text;
  int kind;
};
struct table {
  pthread_mutex_t lock;
  int count;
};

// It empties what it is given: a caller that does not know sees an empty one.
void words_free(struct words *WEAVEC_DROPS w);
void words_sort(struct words *w);
void (*const dropped)(struct words *WEAVEC_DROPS) = words_free;
void (*const emptied)(struct words *) = words_free;
// expected-error@+1 {{'words_sort' does not say that it releases what is owned in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-leak]}}
void (*const never)(struct words *WEAVEC_DROPS) = words_sort;

void object_ref(struct object *WEAVEC_SHARES o) { o->refs++; }
void object_show(const struct object *o);
void (*const counted)(struct object *WEAVEC_SHARES) = object_ref;
// expected-error@+1 {{'object_ref' counts a share of parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-count]}}
void (*const uncounted)(struct object *) = object_ref;

int value_show(struct value WEAVEC_BORROWED v) { return v.kind; }
int value_free(struct value v) {
  free(v.text);
  return v.kind;
}
int (*const shown)(struct value WEAVEC_BORROWED) = value_show;
int (*const freed)(struct value) = value_free;
// expected-error@+1 {{'value_show' leaves to its callers what they own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
int (*const leaked)(struct value) = value_show;
// expected-error@+1 {{'value_free' takes over what its callers own in parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:owner-source]}}
int (*const twice)(struct value WEAVEC_BORROWED) = value_free;

void table_add(struct table *WEAVEC_LOCKED t) { t->count++; }
void table_init(struct table *WEAVEC_UNSHARED t) {
  pthread_mutex_init(&t->lock, NULL);
  t->count = 0;
}
int table_size(struct table *t) {
  pthread_mutex_lock(&t->lock);
  const int n = t->count;
  pthread_mutex_unlock(&t->lock);
  return n;
}
void (*const under)(struct table *WEAVEC_LOCKED) = table_add;
void (*const alone)(struct table *WEAVEC_UNSHARED) = table_init;
int (*const more)(struct table *) = table_size;
// expected-error@+1 {{'table_add' is for callers that hold the lock of parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:lock-held]}}
void (*const unlocked)(struct table *) = table_add;
// expected-error@+1 {{'table_init' is for callers that share with no thread what is given as parameter 1, and the type of the function pointer it is given to says otherwise [weavec-safe:thread-share]}}
void (*const shared)(struct table *) = table_init;
