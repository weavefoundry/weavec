// A table that several threads share, with a lock for readers and writers (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
struct entry {
  struct entry *next;
  char key[32];
  int value;
};
struct cache {
  pthread_rwlock_t lock;
  struct entry *heads[16];
  size_t count;
};
static size_t hash(const char *s) {
  size_t h = 5381;
  for (; *s != '\0'; s++)
    h = h * 33 + (unsigned char)*s;
  return h % 16;
}
static struct entry *find(struct cache *c, const char *key) {
  for (struct entry *e = c->heads[hash(key)]; e != NULL; e = e->next)
    if (strcmp(e->key, key) == 0)
      return e;
  return NULL;
}
bool cache_get(struct cache *c, const char *key, int *out) {
  pthread_rwlock_rdlock(&c->lock);
  const struct entry *e = find(c, key);
  bool found = e != NULL;
  if (found)
    *out = e->value;
  pthread_rwlock_unlock(&c->lock);
  return found;
}
bool cache_put(struct cache *c, const char *key, int value) {
  bool ok = true;
  pthread_rwlock_wrlock(&c->lock);
  struct entry *e = find(c, key);
  if (e != NULL)
    e->value = value;
  else if ((e = calloc(1, sizeof *e)) == NULL)
    ok = false;
  else {
    snprintf(e->key, sizeof e->key, "%s", key);
    e->value = value;
    size_t h = hash(key);
    e->next = c->heads[h];
    c->heads[h] = e;
    c->count++;
  }
  pthread_rwlock_unlock(&c->lock);
  return ok;
}
static void cache_free(struct cache *c) {
  for (size_t i = 0; i < 16; i++)
    while (c->heads[i] != NULL) {
      struct entry *e = c->heads[i];
      c->heads[i] = e->next;
      free(e);
    }
  pthread_rwlock_destroy(&c->lock);
}
static void *fill(void *arg) {
  struct cache *c = arg;
  for (int i = 0; i < 100; i++) {
    char key[16];
    snprintf(key, sizeof key, "k%d", i);
    cache_put(c, key, i);
  }
  return NULL;
}
int main(void) {
  struct cache c = {0};
  pthread_t threads[3];
  int started = 0;
  if (pthread_rwlock_init(&c.lock, NULL) != 0)
    return 1;
  for (int i = 0; i < 3; i++)
    if (pthread_create(&threads[started], NULL, fill, &c) == 0)
      started++;
  for (int i = 0; i < started; i++)
    pthread_join(threads[i], NULL);
  int value = 0;
  bool found = cache_get(&c, "k42", &value);
  printf("%d %d %zu\n", found, value, c.count);
  cache_free(&c);
  return 0;
}
