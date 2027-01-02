// A map under a lock for readers and writers (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct entry { char *key; char *value; };
struct table { pthread_rwlock_t lock; struct entry *entries; size_t count, cap; };
static struct table *table_new(void) { struct table *t = calloc(1, sizeof *t); if (t) pthread_rwlock_init(&t->lock, NULL); return t; }
static struct entry *find(struct table *t, const char *key) { for (size_t i = 0; i < t->count; i++) if (strcmp(t->entries[i].key, key) == 0) return &t->entries[i]; return NULL; }
static int table_set(struct table *t, const char *key, const char *value) {
  char *v = strdup(value); if (!v) return -1;
  pthread_rwlock_wrlock(&t->lock);
  struct entry *e = find(t, key);
  if (e) { free(e->value); e->value = v; pthread_rwlock_unlock(&t->lock); return 0; }
  if (t->count == t->cap) {
    size_t cap = t->cap ? t->cap * 2 : 4;
    struct entry *n = realloc(t->entries, cap * sizeof *n);
    if (!n) { pthread_rwlock_unlock(&t->lock); free(v); return -1; }
    t->entries = n; t->cap = cap;
  }
  char *k = strdup(key);
  if (!k) { pthread_rwlock_unlock(&t->lock); free(v); return -1; }
  t->entries[t->count].key = k; t->entries[t->count].value = v; t->count++;
  pthread_rwlock_unlock(&t->lock);
  return 0;
}
static char *table_get(struct table *t, const char *key) {
  char *copy = NULL;
  pthread_rwlock_rdlock(&t->lock);
  struct entry *e = find(t, key);
  if (e) copy = strdup(e->value);
  pthread_rwlock_unlock(&t->lock);
  return copy;
}
static void table_free(struct table *t) { for (size_t i = 0; i < t->count; i++) { free(t->entries[i].key); free(t->entries[i].value); } free(t->entries); pthread_rwlock_destroy(&t->lock); free(t); }
struct job { struct table *table; int id; };
static void *work(void *arg) {
  struct job *j = arg; char k[16], v[16];
  for (int i = 0; i < 50; i++) { snprintf(k, sizeof k, "k%d", i % 10 + j->id * 10); snprintf(v, sizeof v, "%d", i); table_set(j->table, k, v); char *g = table_get(j->table, k); free(g); }
  return NULL;
}
int main(void) {
  struct table *t = table_new(); if (!t) return 1;
  pthread_t th[4]; struct job jobs[4]; int n = 0;
  for (int i = 0; i < 4; i++) { jobs[i].table = t; jobs[i].id = i; if (pthread_create(&th[i], NULL, work, &jobs[i])) break; n++; }
  for (int i = 0; i < n; i++) pthread_join(th[i], NULL);
  char *v = table_get(t, "k9"); printf("%zu %s\n", t->count, v ? v : "-"); free(v);
  table_free(t);
}
