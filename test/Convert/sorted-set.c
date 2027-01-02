// A sorted set: a skip list by score and a hash table by name over the same
// elements.
// RUN: %convert %s
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXLEVEL 8

typedef struct znode {
  char *name;
  double score;
  struct znode *back;
  struct znode *hnext;
  int height;
  struct {
    struct znode *next;
    unsigned span;
  } level[];
} znode;
typedef struct zset {
  znode *head, *tail;
  int height;
  unsigned length;
  znode **table;
  unsigned mask;
  unsigned long seed;
} zset;

static znode *znode_create(int height, double score, const char *name) {
  znode *n = calloc(1, sizeof(*n) + (size_t)height * sizeof(n->level[0]));
  if (!n)
    return NULL;
  n->height = height;
  n->score = score;
  if (name && !(n->name = strdup(name))) {
    free(n);
    return NULL;
  }
  return n;
}
static void znode_release(znode *n) {
  free(n->name);
  free(n);
}
static zset *zset_create(void) {
  zset *z = calloc(1, sizeof(*z));
  if (!z)
    return NULL;
  z->head = znode_create(MAXLEVEL, 0, NULL);
  z->mask = 7;
  z->table = calloc(z->mask + 1, sizeof(znode *));
  z->height = 1;
  z->seed = 1;
  if (!z->head || !z->table) {
    if (z->head)
      znode_release(z->head);
    free(z->table);
    free(z);
    return NULL;
  }
  return z;
}
static unsigned slot_of(const zset *z, const char *name) {
  unsigned h = 5381;
  while (*name)
    h = h * 33 + (unsigned char)*name++;
  return h & z->mask;
}
static int random_height(zset *z) {
  int h = 1;
  z->seed = z->seed * 1103515245 + 12345;
  for (unsigned long r = z->seed >> 16; h < MAXLEVEL && (r & 1); r >>= 1)
    h++;
  return h;
}
static bool before(const znode *n, double score, const char *name) {
  return n->score < score || (n->score == score && strcmp(n->name, name) < 0);
}
static znode *zset_find(const zset *z, const char *name) {
  znode *n = z->table[slot_of(z, name)];
  while (n && strcmp(n->name, name) != 0)
    n = n->hnext;
  return n;
}
static void unlink_node(zset *z, znode *n, znode **update) {
  for (int i = 0; i < z->height; i++) {
    if (update[i]->level[i].next == n) {
      update[i]->level[i].span += n->level[i].span - 1;
      update[i]->level[i].next = n->level[i].next;
    } else {
      update[i]->level[i].span -= 1;
    }
  }
  if (n->level[0].next)
    n->level[0].next->back = n->back;
  else
    z->tail = n->back;
  while (z->height > 1 && !z->head->level[z->height - 1].next)
    z->height--;
  z->length--;
}
static bool zset_delete(zset *z, const char *name) {
  znode **link = &z->table[slot_of(z, name)];
  while (*link && strcmp((*link)->name, name) != 0)
    link = &(*link)->hnext;
  znode *n = *link;
  if (!n)
    return false;
  *link = n->hnext;
  znode *update[MAXLEVEL], *x = z->head;
  for (int i = z->height - 1; i >= 0; i--) {
    while (x->level[i].next && before(x->level[i].next, n->score, name))
      x = x->level[i].next;
    update[i] = x;
  }
  unlink_node(z, n, update);
  znode_release(n);
  return true;
}
static bool zset_add(zset *z, double score, const char *name) {
  znode *old = zset_find(z, name);
  if (old) {
    if (old->score == score)
      return true;
    zset_delete(z, name);
  }
  znode *update[MAXLEVEL], *x = z->head;
  unsigned rank[MAXLEVEL];
  for (int i = z->height - 1; i >= 0; i--) {
    rank[i] = i == z->height - 1 ? 0 : rank[i + 1];
    while (x->level[i].next && before(x->level[i].next, score, name)) {
      rank[i] += x->level[i].span;
      x = x->level[i].next;
    }
    update[i] = x;
  }
  int height = random_height(z);
  for (int i = z->height; i < height; i++) {
    rank[i] = 0;
    update[i] = z->head;
    update[i]->level[i].span = z->length;
  }
  if (height > z->height)
    z->height = height;
  znode *n = znode_create(height, score, name);
  if (!n)
    return false;
  for (int i = 0; i < height; i++) {
    n->level[i].next = update[i]->level[i].next;
    update[i]->level[i].next = n;
    n->level[i].span = update[i]->level[i].span - (rank[0] - rank[i]);
    update[i]->level[i].span = rank[0] - rank[i] + 1;
  }
  for (int i = height; i < z->height; i++)
    update[i]->level[i].span++;
  n->back = update[0] == z->head ? NULL : update[0];
  if (n->level[0].next)
    n->level[0].next->back = n;
  else
    z->tail = n;
  z->length++;
  unsigned s = slot_of(z, name);
  n->hnext = z->table[s];
  z->table[s] = n;
  return true;
}
static unsigned zset_rank(const zset *z, const char *name) {
  const znode *n = zset_find(z, name), *x = z->head;
  unsigned rank = 0;
  if (!n)
    return 0;
  for (int i = z->height - 1; i >= 0; i--)
    while (x->level[i].next &&
           !before(n, x->level[i].next->score, x->level[i].next->name)) {
      rank += x->level[i].span;
      x = x->level[i].next;
    }
  return rank;
}
static const znode *zset_at(const zset *z, unsigned rank) {
  const znode *x = z->head;
  unsigned at = 0;
  for (int i = z->height - 1; i >= 0; i--) {
    while (x->level[i].next && at + x->level[i].span <= rank) {
      at += x->level[i].span;
      x = x->level[i].next;
    }
    if (at == rank)
      return x;
  }
  return NULL;
}
static void zset_free(zset *z) {
  for (unsigned i = 0; i <= z->mask; i++)
    while (z->table[i]) {
      znode *n = z->table[i];
      z->table[i] = n->hnext;
      znode_release(n);
    }
  assert(z->head->hnext == NULL); /* it is in no chain */
  znode_release(z->head);
  free(z->table);
  free(z);
}
int main(void) {
  zset *z = zset_create();
  if (!z)
    return 1;
  const char *const names[] = {"ada", "bob", "cyd", "dan", "eve",
                               "fay", "gus", "hal", "ivy", "jon"};
  for (int i = 0; i < 30; i++)
    zset_add(z, (i * 7 % 13) + i / 10, names[i % 10]);
  for (const znode *n = z->head->level[0].next; n; n = n->level[0].next)
    printf("%s:%g#%u ", n->name, n->score, zset_rank(z, n->name));
  printf("\n");
  for (int i = 0; i < 10; i += 3)
    printf("%d", zset_delete(z, names[i]));
  printf("%d\n", zset_delete(z, "zoe"));
  for (const znode *n = z->tail; n; n = n->back)
    printf("%s ", n->name);
  const znode *third = zset_at(z, 3);
  printf("| %s %u\n", third ? third->name : "-", z->length);
  zset_free(z);
  return 0;
}
