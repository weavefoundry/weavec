// A block that a function keeps below another argument with the results with
// which it takes it (RFC 0063, amendment 12).
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>
struct slot {
  char *WEAVEC_OWNED key;
  void *WEAVEC_OWNED value;
};
struct hash {
  struct slot slots[16];
};
bool hash_set(struct hash *h, const char *key,
              void *WEAVEC_OWNED_IF(return) value);
bool hash_set2(struct hash *h, const char *key,
               void *WEAVEC_OWNED_IF(return) WEAVEC_ESCAPES value);
void *hash_get(const struct hash *h WEAVEC_LIFETIMEBOUND, const char *key);
struct topic {
  char *WEAVEC_OWNED name;
};
struct topic *WEAVEC_OWNED topic_new(const char *name);
void topic_free(struct topic *WEAVEC_OWNED t);
struct topic *t1(struct hash *h WEAVEC_LIFETIMEBOUND, const char *name) {
  struct topic *t = hash_get(h, name);
  if (!t) {
    t = topic_new(name);
    if (t && !hash_set(h, name, t)) {
      topic_free(t);
      return NULL;
    }
  }
// expected-error@+1 {{'t' is used after it may have been moved [weavec-safe:owner-moved]}}
  return t;
}
struct topic *t2(struct hash *h WEAVEC_LIFETIMEBOUND, const char *name) {
  struct topic *t = hash_get(h, name);
  if (!t) {
    t = topic_new(name);
    if (t && !hash_set2(h, name, t)) {
      topic_free(t);
      return NULL;
    }
  }
  return t;
}
struct topic *t3(struct hash *h WEAVEC_LIFETIMEBOUND, const char *name) {
  struct topic *t = topic_new(name);
  if (!t)
    return NULL;
  if (!hash_set2(h, name, t)) {
    topic_free(t);
    return NULL;
  }
  return t;
}
void n1(struct hash *h, const char *name) {
  struct topic *t = topic_new(name);
  if (!t)
    return;
  hash_set2(h, name, t);
// expected-error@+1 {{'t' goes out of scope while it may still own its block, which 'hash_set2' takes only with some results [weavec-safe:owner-leak]}}
}
char n2(struct hash *h, const char *name) {
  struct topic *t = topic_new(name);
  if (!t)
    return 0;
  if (!hash_set2(h, name, t)) {
    topic_free(t);
    return 0;
  }
  hash_set2(h, name, NULL);
// expected-error@+1 {{'t' was taken from 'h' before the call to 'hash_set2', which may release or replace what 'h' owns [weavec-safe:stale-borrow]}}
  return t->name[0];
}
char n3(struct hash *h, const char *name) {
  struct topic *t = topic_new(name);
  if (!t)
    return 0;
  bool ok = hash_set2(h, name, t);
// expected-error@+1 {{'t' is used after it may have been moved to 'hash_set2' [weavec-safe:owner-moved]}}
  char c = t->name ? t->name[0] : 0;
  if (!ok)
    topic_free(t);
  return c;
}
char n4(struct hash *h, const char *name) {
  struct topic *t = topic_new(name);
  if (!t)
    return 0;
  if (hash_set2(h, name, t)) {
// expected-error@+1 {{'t' is given up again after it was moved to 'hash_set2' [weavec-safe:owner-moved]}}
    topic_free(t);
    return 0;
  }
  topic_free(t);
  return 0;
}
bool d1(struct hash *h, void *WEAVEC_OWNED_IF(return) WEAVEC_ESCAPES value) {
  if (h->slots[0].value)
    return false;
  h->slots[0].value = value;
  return true;
}
// expected-error@+1 {{'value' is declared WEAVEC_OWNED WEAVEC_ESCAPES, and is not below another parameter on every path when 'd2' returns [weavec-safe:escape]}}
bool d2(struct hash *h, void *WEAVEC_OWNED_IF(return) WEAVEC_ESCAPES value) {
  if (h->slots[0].value)
    return false;
  free(value);
  return true;
}
bool d3(struct hash *h, int c,
// expected-error@+1 {{'value' is declared WEAVEC_OWNED WEAVEC_ESCAPES, and is not below another parameter on every path when 'd3' returns [weavec-safe:escape]}}
        void *WEAVEC_OWNED_IF(return) WEAVEC_ESCAPES value) {
  if (h->slots[0].value)
    return false;
  if (c)
    free(value);
  else
    h->slots[0].value = value;
  return true;
}
