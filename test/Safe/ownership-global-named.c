// RFC 0043 amendment 106: a function changes owners below a global by its
// name, while what it is given reaches them too.
// RUN: %weavec_cc -fsyntax-only -fweavec-safe -ferror-limit=0 -Xclang -verify %s
// expected-note@* 0+ {{}}
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

struct entry {
  int key;
  struct entry *WEAVEC_OWNED next;
};
struct list {
  struct entry *WEAVEC_OWNED head;
  char *WEAVEC_OWNED title;
  int length;
};
static struct list all;
static struct entry *WEAVEC_OWNED spare;

static void forget(void) {
  while (all.head) {
    struct entry *next = all.head->next;
    all.head->next = NULL;
    free(all.head);
    all.head = next;
  }
}
static void rename_all(const char *title) {
  free(all.title);
  all.title = strdup(title);
}

// What the callee does itself, or lets another do.
static int first(const struct list *l) {
  forget();
  return l->head ? l->head->key : 0;
}
static int last(struct list *l) {
  const struct entry *at = l->head;
  int key = 0;
  first(&(struct list){0});
  for (; at; at = at->next)
    key = at->key;
  return key;
}
int through_address(void) {
  return first(&all); // expected-error {{'&all' reaches into the global 'all', whose owners 'first' may change [weavec-safe:call-alias]}}
}
int through_another(void) {
  return last(&all); // expected-error {{whose owners 'last' may change [weavec-safe:call-alias]}}
}
static int key_of(const struct entry *e) {
  forget();
  return e->key;
}
int through_a_block(void) {
  return all.head ? key_of(all.head) : 0; // expected-error {{'all.head' reaches into the global 'all'}}
}
static int drop_spare(const struct entry *e) {
  free(spare);
  spare = NULL;
  return e->key;
}
int through_a_pointer(void) {
  return spare ? drop_spare(spare) : 0; // expected-error {{'spare' reaches into the global 'spare'}}
}

// Another object, another member, or a change through what is given.
int another_list(const struct list *l) { return first(l) + last(&(struct list){0}); }
static int count(const struct list *l) {
  rename_all("counted");
  int n = 0;
  for (const struct entry *e = l->head; e; e = e->next)
    n++;
  return n;
}
int another_member(void) { return count(&all); }
static int another_global(void) { return all.head ? drop_spare(all.head) : 0; }
static void add(struct list *l, int key) {
  struct entry *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  e->key = key;
  e->next = l->head;
  l->head = e;
  l->length++;
}
int main(void) {
  add(&all, 1);
  add(&all, 2);
  rename_all("all");
  int n = another_member() + another_global();
  forget();
  return n + (spare ? 1 : 0);
}
