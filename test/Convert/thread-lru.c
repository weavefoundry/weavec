// A cache behind a lock, whose entries are in a chain that owns them and in a
// list by their last use. Helpers link and unlink an entry of it.
// RUN: %convert %s
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct entry {
  struct entry *chain;
  struct entry *next, *prev;
  char *text;
  int id;
};

struct cache {
  pthread_mutex_t lock;
  struct entry *chain;
  struct entry *first, *last;
  int hits;
};

static void unlink_use(struct cache *c, struct entry *e) {
  if (e->prev)
    e->prev->next = e->next;
  else
    c->first = e->next;
  if (e->next)
    e->next->prev = e->prev;
  else
    c->last = e->prev;
  e->prev = e->next = NULL;
}

static void link_use(struct cache *c, struct entry *e) {
  e->prev = c->last;
  e->next = NULL;
  if (c->last)
    c->last->next = e;
  else
    c->first = e;
  c->last = e;
}

static struct entry *find(struct cache *c, int id) {
  struct entry *e = c->chain;
  while (e && e->id != id)
    e = e->chain;
  return e;
}

static int cache_use(struct cache *c, int id) {
  int length = -1;
  pthread_mutex_lock(&c->lock);
  struct entry *e = find(c, id);
  if (e) {
    unlink_use(c, e);
    link_use(c, e);
    c->hits++;
    length = (int)strlen(e->text);
  }
  pthread_mutex_unlock(&c->lock);
  return length;
}

static int cache_add(struct cache *c, int id, const char *text) {
  struct entry *e = calloc(1, sizeof *e);
  if (!e)
    return -1;
  e->id = id;
  e->text = strdup(text);
  if (!e->text) {
    free(e);
    return -1;
  }
  pthread_mutex_lock(&c->lock);
  link_use(c, e);
  e->chain = c->chain;
  c->chain = e;
  pthread_mutex_unlock(&c->lock);
  return 0;
}

static void cache_clear(struct cache *c) {
  while (c->chain) {
    struct entry *e = c->chain;
    c->chain = e->chain;
    free(e->text);
    free(e);
  }
  c->first = c->last = NULL;
  pthread_mutex_destroy(&c->lock);
}

struct work {
  pthread_t thread;
  struct cache *cache;
  int from;
  int length;
};

static void *run(void *given) {
  struct work *w = given;
  for (int i = 0; i < 100; i++)
    w->length += cache_use(w->cache, (w->from + i) % 4);
  return NULL;
}

int main(void) {
  struct cache cache = {0};
  struct work works[3];
  pthread_mutex_init(&cache.lock, NULL);
  static const char *const texts[] = {"a", "bb", "ccc", "dddd"};
  for (int i = 0; i < 4; i++)
    if (cache_add(&cache, i, texts[i]) != 0) {
      cache_clear(&cache);
      return 1;
    }
  int started = 0;
  for (; started < 3; started++) {
    struct work *w = &works[started];
    w->cache = &cache;
    w->from = started;
    w->length = 0;
    if (pthread_create(&w->thread, NULL, run, w) != 0)
      break;
  }
  int sum = 0;
  for (int i = 0; i < started; i++) {
    struct work *w = &works[i];
    pthread_join(w->thread, NULL);
    sum += w->length;
  }
  cache_use(&cache, 2);
  printf("%d %d %d\n", sum, cache.hits, cache.last ? cache.last->id : -1);
  cache_clear(&cache);
  return 0;
}
