// A store of sessions in a hash table and an order of use, which drops the
// oldest and the expired.
// RUN: %convert %s
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct attr {
  char *key, *value;
  struct attr *next;
} attr_t;
typedef struct session {
  char id[12];
  long seen;
  attr_t *attrs;
  struct session *chain;
  struct session *newer, *older;
} session_t;
typedef struct store {
  session_t **buckets;
  size_t n_buckets, n, limit;
  session_t *newest, *oldest;
  void (*on_drop)(void *ctx, const session_t *s, const char *why);
  void *ctx;
} store_t;

static unsigned hash(const char *s) {
  unsigned h = 2166136261u;
  for (; *s; s++)
    h = (h ^ (unsigned char)*s) * 16777619u;
  return h;
}
static store_t *store_create(size_t limit) {
  store_t *st = calloc(1, sizeof *st);
  if (st == NULL)
    return NULL;
  st->n_buckets = 8;
  st->limit = limit;
  st->buckets = calloc(st->n_buckets, sizeof *st->buckets);
  if (st->buckets == NULL) {
    free(st);
    return NULL;
  }
  return st;
}
static void unlink_use(store_t *st, session_t *s) {
  if (s->newer)
    s->newer->older = s->older;
  else
    st->newest = s->older;
  if (s->older)
    s->older->newer = s->newer;
  else
    st->oldest = s->newer;
  s->newer = s->older = NULL;
}
static void link_use(store_t *st, session_t *s) {
  s->older = st->newest;
  if (st->newest)
    st->newest->newer = s;
  st->newest = s;
  if (!st->oldest)
    st->oldest = s;
}
static void session_destroy(session_t *s) {
  while (s->attrs) {
    attr_t *a = s->attrs;
    s->attrs = a->next;
    free(a->key);
    free(a->value);
    free(a);
  }
  free(s);
}
static session_t **find_slot(store_t *st, const char *id) {
  session_t **at = &st->buckets[hash(id) % st->n_buckets];
  while (*at && strcmp((*at)->id, id) != 0)
    at = &(*at)->chain;
  return at;
}
static void drop(store_t *st, session_t *s, const char *why) {
  session_t **at = find_slot(st, s->id);
  if (*at != s)
    return;
  *at = s->chain;
  s->chain = NULL;
  st->n--;
  unlink_use(st, s);
  if (st->on_drop)
    st->on_drop(st->ctx, s, why);
  session_destroy(s);
}
static bool rehash(store_t *st) {
  size_t n = st->n_buckets * 2;
  session_t **buckets = calloc(n, sizeof *buckets);
  if (!buckets)
    return false;
  for (size_t i = 0; i < st->n_buckets; i++) {
    session_t *s = st->buckets[i];
    while (s) {
      session_t *chain = s->chain;
      size_t k = hash(s->id) % n;
      s->chain = buckets[k];
      buckets[k] = s;
      s = chain;
    }
  }
  free(st->buckets);
  st->buckets = buckets;
  st->n_buckets = n;
  return true;
}
static session_t *store_get(store_t *st, const char *id, long now) {
  session_t *s = *find_slot(st, id);
  if (s) {
    s->seen = now;
    unlink_use(st, s);
    link_use(st, s);
  }
  return s;
}
static session_t *store_open(store_t *st, const char *id, long now) {
  session_t *s = store_get(st, id, now);
  if (s)
    return s;
  if (st->n >= st->limit && st->oldest)
    drop(st, st->oldest, "full");
  if (st->n >= st->n_buckets)
    rehash(st);
  s = calloc(1, sizeof *s);
  if (!s)
    return NULL;
  snprintf(s->id, sizeof s->id, "%s", id);
  s->seen = now;
  session_t **at = &st->buckets[hash(s->id) % st->n_buckets];
  s->chain = *at;
  *at = s;
  st->n++;
  link_use(st, s);
  return s;
}
static bool session_set(session_t *s, const char *key, const char *fmt, ...) {
  char text[64];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof text, fmt, ap);
  va_end(ap);
  char *copy = strdup(text);
  if (!copy)
    return false;
  for (attr_t *a = s->attrs; a; a = a->next)
    if (strcmp(a->key, key) == 0) {
      free(a->value);
      a->value = copy;
      return true;
    }
  attr_t *a = malloc(sizeof *a);
  if (!a) {
    free(copy);
    return false;
  }
  a->key = strdup(key);
  a->value = copy;
  a->next = s->attrs;
  s->attrs = a;
  return a->key != NULL;
}
static const char *session_get(const session_t *s, const char *key) {
  for (const attr_t *a = s->attrs; a; a = a->next)
    if (strcmp(a->key, key) == 0)
      return a->value;
  return NULL;
}
static bool session_unset(session_t *s, const char *key) {
  for (attr_t **at = &s->attrs; *at; at = &(*at)->next)
    if (strcmp((*at)->key, key) == 0) {
      attr_t *gone = *at;
      *at = gone->next;
      free(gone->key);
      free(gone->value);
      free(gone);
      return true;
    }
  return false;
}
static size_t store_expire(store_t *st, long before) {
  size_t n = 0;
  while (st->oldest && st->oldest->seen < before) {
    drop(st, st->oldest, "expired");
    n++;
  }
  return n;
}
static char *store_snapshot(const store_t *st) {
  size_t size = 1;
  for (const session_t *s = st->newest; s; s = s->older) {
    size += strlen(s->id) + 2;
    for (const attr_t *a = s->attrs; a; a = a->next)
      size += strlen(a->key) + strlen(a->value) + 2;
  }
  char *text = malloc(size);
  if (!text)
    return NULL;
  size_t at = 0;
  text[0] = 0;
  for (const session_t *s = st->newest; s; s = s->older) {
    at += (size_t)snprintf(text + at, size - at, "%s:", s->id);
    for (const attr_t *a = s->attrs; a; a = a->next)
      at += (size_t)snprintf(text + at, size - at, "%s=%s;", a->key, a->value);
    at += (size_t)snprintf(text + at, size - at, "\n");
  }
  return text;
}
static void store_destroy(store_t *st) {
  if (!st)
    return;
  for (size_t i = 0; i < st->n_buckets; i++) {
    session_t *s = st->buckets[i];
    while (s) {
      session_t *next = s->chain;
      session_destroy(s);
      s = next;
    }
  }
  free(st->buckets);
  free(st);
}
static void log_drop(void *ctx, const session_t *s, const char *why) {
  int *count = ctx;
  ++*count;
  const char *user = session_get(s, "user");
  printf("drop %s (%s) user=%s\n", s->id, why, user ? user : "?");
}

int main(void) {
  int drops = 0;
  store_t *st = store_create(12);
  if (!st)
    return 1;
  st->on_drop = log_drop;
  st->ctx = &drops;
  for (int i = 0; i < 15; i++) {
    char id[12];
    snprintf(id, sizeof id, "s%d", i);
    session_t *s = store_open(st, id, i);
    if (!s)
      break;
    session_set(s, "user", "u%d", i * 7 % 5);
    session_set(s, "hits", "%d", i);
  }
  session_t *s = store_get(st, "s4", 20);
  if (s) {
    session_set(s, "hits", "%s+%d", session_get(s, "hits"), 1);
    bool first = session_unset(s, "user"), again = session_unset(s, "user");
    printf("unset %d %d\n", first, again);
  }
  size_t gone = store_expire(st, 11);
  printf("expired %zu, left %zu, buckets %zu, drops %d\n", gone, st->n,
         st->n_buckets, drops);
  char *text = store_snapshot(st);
  if (text)
    fputs(text, stdout);
  free(text);
  store_destroy(st);
  return 0;
}
