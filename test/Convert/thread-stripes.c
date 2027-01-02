// A table with a lock for each part (RFC 0067).
// RUN: %convert %s
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define STRIPES 8
struct node { struct node *next; unsigned key; int value; };
struct stripe { pthread_mutex_t lock; struct node *head; size_t count; };
struct map { struct stripe stripes[STRIPES]; };
static struct stripe *stripe_of(struct map *m, unsigned key) { return &m->stripes[key % STRIPES]; }
static int map_init(struct map *m) {
  for (int i = 0; i < STRIPES; i++) {
    if (pthread_mutex_init(&m->stripes[i].lock, NULL) != 0) return -1;
    m->stripes[i].head = NULL;
    m->stripes[i].count = 0;
  }
  return 0;
}
static int map_put(struct map *m, unsigned key, int value) {
  struct stripe *s = stripe_of(m, key);
  int result = 0;
  pthread_mutex_lock(&s->lock);
  struct node *n = s->head;
  while (n != NULL && n->key != key) n = n->next;
  if (n != NULL) n->value = value;
  else {
    n = malloc(sizeof *n);
    if (n == NULL) result = -1;
    else { n->key = key; n->value = value; n->next = s->head; s->head = n; s->count++; }
  }
  pthread_mutex_unlock(&s->lock);
  return result;
}
static int map_get(struct map *m, unsigned key, int *out) {
  struct stripe *s = &m->stripes[key % STRIPES];
  int found = 0;
  pthread_mutex_lock(&s->lock);
  for (struct node *n = s->head; n != NULL; n = n->next)
    if (n->key == key) { *out = n->value; found = 1; break; }
  pthread_mutex_unlock(&s->lock);
  return found;
}
static void map_clear(struct map *m) {
  for (int i = 0; i < STRIPES; i++) {
    struct stripe *s = &m->stripes[i];
    struct node *n = s->head;
    s->head = NULL;
    while (n != NULL) { struct node *next = n->next; free(n); n = next; }
    pthread_mutex_destroy(&s->lock);
  }
}
struct work { struct map *map; unsigned from; };
static void *fill(void *arg) {
  struct work *w = arg;
  for (unsigned i = 0; i < 100; i++) map_put(w->map, w->from + i, (int)i);
  return NULL;
}
int main(void) {
  struct map map;
  if (map_init(&map) != 0) return 1;
  pthread_t threads[4];
  struct work works[4];
  int n = 0;
  for (int i = 0; i < 4; i++) {
    works[i].map = &map; works[i].from = (unsigned)i * 100;
    if (pthread_create(&threads[i], NULL, fill, &works[i]) != 0) break;
    n++;
  }
  for (int i = 0; i < n; i++) pthread_join(threads[i], NULL);
  int v = 0, sum = 0;
  for (unsigned k = 0; k < 400; k++) if (map_get(&map, k, &v)) sum += v;
  printf("%d\n", sum);
  map_clear(&map);
  return 0;
}
