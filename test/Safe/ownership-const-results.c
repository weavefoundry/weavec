// RFC 0043 amendment 118: a function that is given a pointer to const and
// returns one that is not: what is reached through it is const where the
// argument was, so that no caller loses what it borrowed.
//
// RUN: %weavec_cc -fsyntax-only %s
// RUN: not %weavec_cc -fsyntax-only -DBAD %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:

#include <stdlib.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct node {
  char *WEAVEC_OWNED text;
  struct node *WEAVEC_OWNED next;
  int value;
};
struct table {
  struct node *WEAVEC_OWNED all;
};
void clear(struct node *n);
int length(const char *text);
struct node *WEAVEC_OWNED make(void);

#ifndef BAD

// A finder, for both of its callers.
struct node *find(const struct node *n, int value) {
  while (n && n->value != value)
    n = n->next;
  return (struct node *)n;
}
struct node *find_next(const struct node *n, int value) {
  struct node *found = find(n, value);
  return found ? found->next : NULL;
}
void clear_found(struct node *n) {
  struct node *found = find(n, 1);
  if (found)
    clear(found);
}
// What only reads needs no const.
int reads(const struct node *n) {
  struct node *found = find(n, 1);
  struct node *other;
  int sum = 0;
  other = found ? found->next : NULL;
  for (struct node *each = (struct node *)n; each != NULL; each = each->next)
    sum += each->value + length(each->text);
  if (found != NULL && found->text != NULL)
    sum += length(found->text);
  return sum + (other != NULL ? other->value : 0) + find(n, 2)->value;
}
const struct node *as_const(const struct node *n) { return find(n, 1); }
// A key is not what it finds.
struct node *look_up(struct table *t, const struct node *key) {
  return find(t->all, key->value);
}
void clear_key(struct table *t, const struct node *key) {
  struct node *found = look_up(t, key);
  if (found)
    clear(found);
}
struct node *of_first(const struct node *n WEAVEC_LIFETIMEBOUND,
                      struct node *other) {
  return n ? (struct node *)n : NULL;
}

#else

struct node *find(const struct node *n, int value);
static struct node *writable(const struct node *n) { return (struct node *)n; }

void through_local(const struct node *n) {
  // CHECK: ownership-const-results.c:[[@LINE+1]]:20: error: 'writable' returns a pointer to what 'n' points to, which is const, and the owners below it could change through it [weavec-safe:owner-path]
  struct node *m = writable(n);
  free(m->text);
  m->text = NULL;
}
void through_two(const struct node *n) {
  // CHECK: ownership-const-results.c:[[@LINE+1]]:20: error: 'find' returns a pointer to what 'n' points to, which is const, and the owners below it could change through it [weavec-safe:owner-path]
  struct node *m = find(n, 1);
  struct node *k = m->next;
  clear(k);
}
void in_place(const struct node *n) {
  // CHECK: ownership-const-results.c:[[@LINE+1]]:3: error: 'find' returns a pointer to what 'n' points to, which is const, and the owners below it could change through it [weavec-safe:owner-path]
  find(n, 1)->next->next = NULL;
  // CHECK: ownership-const-results.c:[[@LINE+1]]:9: error: 'find' returns a pointer to what 'n' points to, which is const, and the owners below it could change through it [weavec-safe:owner-path]
  clear(find(n, 2)->next);
}
// The result may be either's.
static struct node *either(const struct node *n, struct node *other) {
  return other ? other : (struct node *)n;
}
void through_either(const struct node *n, struct node *other) {
  // CHECK: ownership-const-results.c:[[@LINE+1]]:9: error: 'either' returns a pointer to what 'n' points to, which is const, and the owners below it could change through it [weavec-safe:owner-path]
  clear(either(n, other));
}

#endif
