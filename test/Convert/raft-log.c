// A log in segments, cut at both ends, with snapshots, which is replayed
// into a table.
// RUN: %convert %s
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SEG 4
typedef struct entry {
  uint64_t term;
  char *key;
  char *value; /* null: a deletion */
} entry;
typedef struct segment {
  struct segment *next;
  uint64_t base;
  size_t count;
  entry entries[SEG];
} segment;
typedef struct kv {
  struct kv *next;
  char *key, *value;
} kv;
typedef struct state {
  kv *buckets[8];
  uint64_t applied;
} state;
typedef struct log {
  segment *head, *tail;
  uint64_t first, next;
  state *snapshot;
  uint64_t snapshot_term;
} raft_log;

static char *copy(const char *s) {
  if (!s)
    return NULL;
  size_t n = strlen(s) + 1;
  char *p = malloc(n);
  if (!p)
    abort();
  return memcpy(p, s, n);
}
static unsigned hash(const char *s) {
  unsigned h = 5381;
  for (; *s; s++)
    h = h * 33 + (unsigned char)*s;
  return h % 8;
}
static void state_apply(state *s, const entry *e) {
  kv **at = &s->buckets[hash(e->key)];
  while (*at && strcmp((*at)->key, e->key) != 0)
    at = &(*at)->next;
  kv *k = *at;
  if (!e->value) {
    if (k) {
      *at = k->next;
      free(k->key);
      free(k->value);
      free(k);
    }
  } else if (k) {
    char *v = copy(e->value);
    free(k->value);
    k->value = v;
  } else {
    k = calloc(1, sizeof *k);
    if (!k)
      abort();
    k->key = copy(e->key);
    k->value = copy(e->value);
    *at = k;
  }
  s->applied++;
}
static state *state_clone(const state *from) {
  state *s = calloc(1, sizeof *s);
  if (!s)
    abort();
  s->applied = from->applied;
  for (int i = 0; i < 8; i++) {
    kv **tail = &s->buckets[i];
    for (const kv *k = from->buckets[i]; k; k = k->next) {
      kv *c = calloc(1, sizeof *c);
      if (!c)
        abort();
      c->key = copy(k->key);
      c->value = copy(k->value);
      *tail = c;
      tail = &c->next;
    }
  }
  return s;
}
static void state_free(state *s) {
  if (!s)
    return;
  for (int i = 0; i < 8; i++)
    while (s->buckets[i]) {
      kv *k = s->buckets[i];
      s->buckets[i] = k->next;
      free(k->key);
      free(k->value);
      free(k);
    }
  free(s);
}
static void entry_clear(entry *e) {
  free(e->key);
  free(e->value);
  memset(e, 0, sizeof *e);
}
static void segment_free(segment *s) {
  for (size_t i = 0; i < s->count; i++)
    entry_clear(&s->entries[i]);
  free(s);
}
static uint64_t log_append(raft_log *l, uint64_t term, const char *key,
                           const char *value) {
  segment *t = l->tail;
  if (!t || t->count == SEG) {
    segment *s = calloc(1, sizeof *s);
    if (!s)
      abort();
    s->base = l->next;
    if (t)
      t->next = s;
    else
      l->head = s;
    l->tail = s;
    t = s;
  }
  t->entries[t->count++] =
      (entry){.term = term, .key = copy(key), .value = copy(value)};
  return l->next++;
}
static const entry *log_at(const raft_log *l, uint64_t index) {
  if (index < l->first || index >= l->next)
    return NULL;
  for (const segment *s = l->head; s; s = s->next)
    if (index < s->base + s->count && index >= s->base)
      return &s->entries[index - s->base];
  return NULL;
}
/* Drops everything from `index` on. */
static void log_truncate(raft_log *l, uint64_t index) {
  if (index >= l->next)
    return;
  segment **at = &l->head, *last = NULL;
  while (*at && (*at)->base + (*at)->count <= index) {
    last = *at;
    at = &(*at)->next;
  }
  segment *s = *at;
  if (s && s->base < index) {
    while (s->base + s->count > index)
      entry_clear(&s->entries[--s->count]);
    last = s;
    at = &s->next;
  }
  while (*at) {
    segment *gone = *at;
    *at = gone->next;
    segment_free(gone);
  }
  l->tail = last;
  l->next = index > l->first ? index : l->first;
}
/* Moves the state up to `index` into a snapshot, and frees whole segments
 * before it. */
static void log_compact(raft_log *l, const state *now, uint64_t index) {
  const entry *e = log_at(l, index);
  if (!e)
    return;
  l->snapshot_term = e->term;
  state *s = state_clone(now);
  state_free(l->snapshot);
  l->snapshot = s;
  l->first = index + 1;
  while (l->head && l->head->base + l->head->count <= l->first) {
    segment *gone = l->head;
    l->head = gone->next;
    if (!l->head)
      l->tail = NULL;
    segment_free(gone);
  }
}
static void log_free(raft_log *l) {
  while (l->head) {
    segment *s = l->head;
    l->head = s->next;
    segment_free(s);
  }
  l->tail = NULL;
  state_free(l->snapshot);
  l->snapshot = NULL;
}
static state *replay(const raft_log *l, uint64_t upto) {
  state *s = l->snapshot ? state_clone(l->snapshot) : calloc(1, sizeof *s);
  if (!s)
    abort();
  const entry *e;
  for (uint64_t i = l->first; i < upto && (e = log_at(l, i)); i++)
    state_apply(s, e);
  return s;
}
static void show(const char *what, const state *s) {
  printf("%s (%llu):", what, (unsigned long long)s->applied);
  for (int i = 0; i < 8; i++)
    for (const kv *k = s->buckets[i]; k; k = k->next)
      printf(" %s=%s", k->key, k->value);
  putchar('\n');
}

int main(void) {
  raft_log l = {.first = 1, .next = 1};
  static const char *const keys[] = {"a", "b", "c", "x", "yy"};
  char text[16];
  for (int i = 0; i < 11; i++) {
    snprintf(text, sizeof text, "v%d", i);
    log_append(&l, 1, keys[i * 3 % 5], i % 4 == 3 ? NULL : text);
  }
  state *s = replay(&l, l.next);
  show("all", s);
  state_free(s);
  s = replay(&l, 7);
  show("six", s);
  log_compact(&l, s, 6);
  state_free(s);
  log_truncate(&l, 9);
  log_append(&l, 2, "new", "1");
  log_append(&l, 2, "a", NULL);
  s = replay(&l, l.next);
  show("after", s);
  const entry *e = log_at(&l, 9);
  printf("%s %llu, first %llu, next %llu, %s\n", e ? e->key : "-",
         e ? (unsigned long long)e->term : 0, (unsigned long long)l.first,
         (unsigned long long)l.next, log_at(&l, 5) ? "there" : "gone");
  log_truncate(&l, 7);
  printf("%s, %s\n", l.tail ? "tail" : "empty", l.head ? "head" : "empty");
  log_append(&l, 3, "z", "9");
  state_free(s);
  s = replay(&l, l.next);
  show("end", s);
  state_free(s);
  log_free(&l);
  return 0;
}
