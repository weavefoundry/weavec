// RFC 0043 amendment 91: a call ends the borrows below the members of its
// argument through which the callee changes owners, not those below others.
// RUN: %weavec_cc -fsyntax-only -Xclang -verify -Xclang -verify-ignore-unexpected=note %s
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE;

struct entry {
  struct entry *WEAVEC_OWNED next;
  struct entry *prev;
  char *WEAVEC_OWNED key;
  int hits;
};
struct change {
  struct change *WEAVEC_OWNED next;
  char *WEAVEC_OWNED key;
};
struct store {
  struct entry *WEAVEC_OWNED table[8];
  struct change *WEAVEC_OWNED log;
  struct entry *recent;
  int recording;
};

static int record(struct store *s, const char *key) {
  if (!s->recording)
    return 0;
  struct change *u = calloc(1, sizeof *u);
  if (!u)
    return -1;
  u->key = strdup(key);
  u->next = s->log;
  s->log = u;
  return 0;
}
// Through another function of the file.
static int note(struct store *s, const char *key) {
  s->recording = 1;
  return record(s, key);
}
static void forget(struct store *s) {
  struct entry *e = s->table[0];
  if (!e)
    return;
  s->table[0] = e->next;
  free(e->key);
  free(e);
}
static struct entry *WEAVEC_OWNED *find(struct store *s, const char *key) {
  struct entry **link = &s->table[key[0] & 7];
  while (*link && ((*link)->key == NULL || strcmp((*link)->key, key) != 0))
    link = &(*link)->next;
  return link;
}
static struct entry *look(struct store *s WEAVEC_LIFETIMEBOUND,
                          const char *key) {
  return *find(s, key);
}
static struct entry *latest(struct store *s WEAVEC_LIFETIMEBOUND) {
  return s->recent;
}

int hit(struct store *s, const char *key) {
  struct entry *e = look(s, key);
  if (!e || note(s, key) < 0)
    return 0;
  return ++e->hits;
}
int removed(struct store *s, const char *key) {
  struct entry **link = find(s, key);
  struct entry *e = *link;
  if (!e || note(s, e->key ? e->key : "") < 0)
    return 0;
  *link = e->next;
  free(e->key);
  free(e);
  return 1;
}
int first(struct store *s) {
  struct entry *e = s->table[0];
  if (!e || record(s, "first") < 0)
    return 0;
  return e->hits;
}
int each(struct store *s) {
  int hits = 0;
  for (struct entry *e = s->table[1]; e; e = e->next) {
    record(s, "each");
    hits += e->hits;
  }
  return hits;
}

// The callee changes what it was found in.
int stale(struct store *s, const char *key) {
  struct entry *e = look(s, key);
  if (!e)
    return 0;
  forget(s);
  return e->hits; // expected-error {{'e' was taken from 's' before the call to 'forget', which may release or replace what 's' owns [weavec-safe:stale-borrow]}}
}
int staleElement(struct store *s) {
  struct entry *e = s->table[0];
  if (!e)
    return 0;
  forget(s);
  return e->hits; // expected-error {{'e' was taken from 's' before the call to 'forget', which may release or replace what 's' owns [weavec-safe:stale-borrow]}}
}
int staleWalk(struct store *s) {
  int hits = 0;
  for (struct entry *e = s->table[1]; e; e = e->next) { // expected-error {{'e' was taken from 's' before the call to 'forget', which may release or replace what 's' owns [weavec-safe:stale-borrow]}}
    hits += e->hits;
    forget(s);
  }
  return hits;
}
// A reference may lead anywhere.
int staleReference(struct store *s) {
  struct entry *e = latest(s);
  if (!e)
    return 0;
  forget(s);
  return e->hits; // expected-error {{'e' was taken from 's' before the call to 'forget', which may release or replace what 's' owns [weavec-safe:stale-borrow]}}
}
// A function of another file changes anything.
void other(struct store *s);
int unknown(struct store *s, const char *key) {
  struct entry *e = look(s, key);
  if (!e)
    return 0;
  other(s);
  return e->hits; // expected-error {{'e' was taken from 's' before the call to 'other', which may release or replace what 's' owns [weavec-safe:stale-borrow]}}
}
