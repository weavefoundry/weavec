// RFC 0043 amendment 191: what a function of the file returns is below its
// parameter, whether that is a pointer to `const` or not: a lookup says so as
// it is mostly written.
// RUN: %weavec_cc -std=gnu17 -fsyntax-only -fweavec-safe -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct entry {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED key;
  int value;
  struct entry *WEAVEC_OWNED next;
};
struct map {
  struct entry *WEAVEC_OWNED buckets[8];
  int count;
};

static unsigned hash(const char *WEAVEC_NULL_TERMINATED s) {
  unsigned h = 5381;
  while (*s)
    h = h * 33 + (unsigned char)*s++;
  return h;
}
static const struct entry *find(const struct map *m,
                                const char *WEAVEC_NULL_TERMINATED key) {
  for (const struct entry *e = m->buckets[hash(key) % 8]; e; e = e->next)
    if (!strcmp(e->key, key))
      return e;
  return NULL;
}
static const char *WEAVEC_NULL_TERMINATED name(const struct entry *e) {
  return e ? e->key : "none";
}
static void clear(struct map *m) {
  for (int i = 0; i < 8; i++)
    while (m->buckets[i]) {
      struct entry *e = m->buckets[i];
      m->buckets[i] = e->next;
      free(e->key);
      free(e);
    }
  m->count = 0;
}

int entryAfterClear(struct map *m) {
  const struct entry *e = find(m, "a");
  if (!e)
    return 0;
  clear(m);
  return e->value; // expected-error {{'e' was taken from 'm' before the call to 'clear', which may release or replace what 'm' owns [weavec-safe:stale-borrow]}}
}
int textAfterClear(struct map *m) {
  const char *text = name(find(m, "a"));
  clear(m);
  return text[0]; // expected-error {{'text' was taken from 'm' before the call to 'clear', which may release or replace what 'm' owns [weavec-safe:stale-borrow]}}
}

// Its members may change, and another lookup starts again.
static int get(const struct map *m, const char *WEAVEC_NULL_TERMINATED key) {
  const struct entry *e = find(m, key);
  return e ? e->value : 0;
}
static void put(struct map *m, const char *WEAVEC_NULL_TERMINATED key, int v) {
  const struct entry *old = find(m, key);
  if (old)
    printf("had %d\n", old->value);
  const unsigned at = hash(key) % 8;
  for (struct entry *e = m->buckets[at]; e; e = e->next)
    if (!strcmp(e->key, key)) {
      e->value = v;
      return;
    }
  struct entry *e = calloc(1, sizeof *e);
  if (!e)
    exit(1);
  e->key = strdup(key);
  if (!e->key)
    exit(1);
  e->value = v;
  e->next = m->buckets[at];
  m->buckets[at] = e;
  m->count++;
}
void bump(struct map *m, const char *WEAVEC_NULL_TERMINATED key) {
  const struct entry *e = find(m, key);
  if (e == NULL)
    put(m, key, 1);
  else
    put(m, key, e->value + 1);
  e = find(m, key);
  m->count += e ? e->value : get(m, "b");
}

// A second call of a function in an index may give another one.
void push(struct map *m, const char *WEAVEC_NULL_TERMINATED key) {
  struct entry *e = calloc(1, sizeof *e);
  if (!e)
    exit(1);
  e->next = m->buckets[hash(key) % 8]; // expected-error {{'m->buckets[hash(key) % 8]' is moved out and still holds the pointer [weavec-safe:owner-slot]}} expected-note {{the next statement assigns the same place only if 'hash(key)' gives the same index again: keep the index in a local, and use it in both}}
  m->buckets[hash(key) % 8] = e;
}

// A pointer to `const` that walks may still be given to what changes the
// objects: the function was not given a pointer to `const` itself.
struct index;
struct index_node {
  struct index *WEAVEC_OWNED index;
  struct index_node *WEAVEC_OWNED next;
};
int index_update(struct index *index, int key);
int updateAll(struct index_node *all, int key) {
  for (const struct index_node *n = all; n; n = n->next)
    if (index_update(n->index, key))
      return -1;
  return 0;
}

// What a member refers to is not below the struct.
struct scope {
  char *WEAVEC_OWNED WEAVEC_NULL_TERMINATED name;
  const struct scope *parent;
};
static const char *WEAVEC_NULL_TERMINATED outermost(const struct scope *s) {
  const struct scope *p = s;
  while (p->parent)
    p = p->parent;
  return p->name;
}
int outer(struct scope *s) {
  const char *text = outermost(s);
  free(s->name);
  s->name = NULL;
  return text ? text[0] : 0;
}
