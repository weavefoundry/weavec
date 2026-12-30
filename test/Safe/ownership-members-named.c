// RFC 0043 amendment 103: two arguments that reach one struct, where the
// callee names members through one of them that the other does not reach.
//
// RUN: %weavec_cc -DACCEPT -fsyntax-only %s
// RUN: not %weavec_cc -fsyntax-only %s 2>&1 | FileCheck %s \
// RUN:   --implicit-check-not=error:
#include <stdlib.h>
#include <string.h>
#include <weavec.h>

WEAVEC_SAFE_FILE

struct list {
  int *WEAVEC_OWNED items;
  int count;
};
struct machine {
  struct list lists[2];
  const char *WEAVEC_BORROWED text;
  size_t length;
  int failed;
};
struct buffer {
  char *WEAVEC_OWNED data;
  size_t length;
};
struct entry {
  char *WEAVEC_OWNED name;
  int size;
};
struct writer {
  struct buffer out;
  struct entry *WEAVEC_OWNED WEAVEC_COUNTED_BY(count) entries;
  size_t count;
};
extern int put(struct buffer *b, const char *s, size_t n);
extern void look(struct machine *m);

static void add(struct machine *m, struct list *l, int value) {
  int *items = realloc(l->items, (size_t)(l->count + 1) * sizeof(int));
  if (!items) {
    m->failed = 1;
    return;
  }
  l->items = items;
  if (m->length > 0)
    l->items[l->count++] = value;
}
void run(struct machine *m, int turn) {
  struct list *now = &m->lists[turn % 2];
  add(m, &m->lists[(turn + 1) % 2], 1);
  now->count = 0;
}
int run_local(const char *text, int turns) {
  struct machine m = {0};
  m.text = text;
  for (int turn = 0; turn < turns && !m.failed; turn++) {
    struct list *now = &m.lists[turn % 2];
    struct list *next = &m.lists[(turn + 1) % 2];
    add(&m, now, 1);
    for (int i = 0; i < now->count; i++)
      add(&m, next, i);
  }
  int n = m.lists[0].count;
  free(m.lists[0].items);
  m.lists[0].items = NULL;
  free(m.lists[1].items);
  m.lists[1].items = NULL;
  return n;
}
static int write_entry(struct buffer *out, const struct entry *e) {
  return e->name && put(out, e->name, strlen(e->name)) < 0;
}
int write_all(struct writer *w) {
  for (size_t i = 0; i < w->count; i++)
    if (write_entry(&w->out, &w->entries[i]))
      return -1;
  return 0;
}

#ifndef ACCEPT
// It names the lists, too.
static void add_first(struct machine *m, struct list *l) {
  int *first = m->lists[0].items;
  free(l->items);
  l->items = NULL;
  if (first)
    m->lists[0].count = first[0];
}
void same(struct machine *m, int turn) {
  // CHECK: :[[#@LINE+1]]:13: error: {{.*}} overlap, and 'add_first' may change owners {{.*}} [weavec-safe:call-alias]
  add_first(m, &m->lists[turn % 2]);
}
// It gives the struct to a function that is not known.
static void add_looked(struct machine *m, struct list *l) {
  int *items = l->items;
  look(m);
  l->count = items ? items[0] : 0;
}
void looked(struct machine *m, int turn) {
  // CHECK: :[[#@LINE+1]]:17: error: {{.*}} overlap, and 'add_looked' may change owners {{.*}} [weavec-safe:call-alias]
  add_looked(m, &m->lists[turn % 2]);
}
// It keeps the struct in a local.
static void add_through(struct machine *m, struct list *l) {
  struct machine *same = m;
  int *first = same->lists[0].items;
  free(l->items);
  l->items = NULL;
  same->failed = first && first[0];
}
void through(struct machine *m, int turn) {
  // CHECK: :[[#@LINE+1]]:15: error: {{.*}} overlap, and 'add_through' may change owners {{.*}} [weavec-safe:call-alias]
  add_through(m, &m->lists[turn % 2]);
}
// Two elements of one array may be one.
static void copy_name(struct entry *to, const struct entry *from) {
  free(to->name);
  to->name = from->name ? strdup(from->name) : NULL;
}
void elements(struct writer *w, size_t i, size_t j) {
  if (i < w->count && j < w->count)
    // CHECK: :[[#@LINE+1]]:31: error: {{.*}} overlap, and 'copy_name' may change owners {{.*}} [weavec-safe:call-alias]
    copy_name(&w->entries[i], &w->entries[j]);
}
#endif
