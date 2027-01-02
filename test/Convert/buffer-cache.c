// The buffer cache of a file system: a hash of blocks, a clock hand, pins
// and blocks that are written back.
// RUN: %convert %s
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BLOCK = 16, SLOTS = 4, HASH = 7 };
struct disk {
  unsigned char *bytes;
  uint32_t blocks;
  int reads, writes;
};
struct buffer {
  uint32_t block;
  int pins;
  bool valid, dirty, used;
  unsigned char *data;
  struct buffer *chain;
};
struct cache {
  struct disk *disk;
  struct buffer slots[SLOTS];
  struct buffer *hash[HASH];
  int hand;
  int hits, misses;
};

static bool disk_open(struct disk *d, uint32_t blocks) {
  *d = (struct disk){.bytes = calloc(blocks, BLOCK), .blocks = blocks};
  return d->bytes != NULL;
}
static void disk_read(struct disk *d, uint32_t block, unsigned char *to) {
  memcpy(to, d->bytes + (size_t)block * BLOCK, BLOCK);
  d->reads++;
}
static void disk_write(struct disk *d, uint32_t block,
                       const unsigned char *from) {
  memcpy(d->bytes + (size_t)block * BLOCK, from, BLOCK);
  d->writes++;
}

static void cache_close(struct cache *c);
static bool cache_open(struct cache *c, struct disk *d) {
  memset(c, 0, sizeof *c);
  c->disk = d;
  for (int i = 0; i < SLOTS; i++) {
    c->slots[i].data = malloc(BLOCK);
    if (!c->slots[i].data) {
      cache_close(c);
      return false;
    }
  }
  return true;
}
static struct buffer **chain_of(struct cache *c, uint32_t block) {
  return &c->hash[block % HASH];
}
static void unchain(struct cache *c, struct buffer *b) {
  struct buffer **at = chain_of(c, b->block);
  while (*at && *at != b)
    at = &(*at)->chain;
  if (*at)
    *at = b->chain;
  b->chain = NULL;
}
static void flush(struct cache *c, struct buffer *b) {
  if (b->valid && b->dirty) {
    disk_write(c->disk, b->block, b->data);
    b->dirty = false;
  }
}
static struct buffer *victim(struct cache *c) {
  for (int turn = 0; turn < 2 * SLOTS; turn++) {
    struct buffer *b = &c->slots[c->hand];
    c->hand = (c->hand + 1) % SLOTS;
    if (b->pins > 0)
      continue;
    if (b->valid && b->used) {
      b->used = false;
      continue;
    }
    return b;
  }
  return NULL;
}
static struct buffer *get(struct cache *c, uint32_t block) {
  if (block >= c->disk->blocks)
    return NULL;
  for (struct buffer *b = *chain_of(c, block); b; b = b->chain)
    if (b->block == block) {
      b->pins++;
      b->used = true;
      c->hits++;
      return b;
    }
  struct buffer *b = victim(c);
  if (!b)
    return NULL;
  if (b->valid) {
    flush(c, b);
    unchain(c, b);
  }
  c->misses++;
  disk_read(c->disk, block, b->data);
  b->block = block;
  b->valid = b->used = true;
  b->pins = 1;
  struct buffer **head = chain_of(c, block);
  b->chain = *head;
  *head = b;
  return b;
}
static void put(struct buffer *b, bool dirty) {
  b->dirty = b->dirty || dirty;
  b->pins--;
}
static void cache_close(struct cache *c) {
  for (int i = 0; i < SLOTS; i++) {
    flush(c, &c->slots[i]);
    free(c->slots[i].data);
    c->slots[i].data = NULL;
  }
}
static int append(struct cache *c, uint32_t start, const char *text) {
  size_t left = strlen(text);
  int blocks = 0;
  while (left) {
    struct buffer *b = get(c, start++);
    if (!b)
      return -1;
    size_t n = left < BLOCK ? left : BLOCK;
    memcpy(b->data, text, n);
    memset(b->data + n, 0, BLOCK - n);
    put(b, true);
    text += n;
    left -= n;
    blocks++;
  }
  return blocks;
}
static void show(struct cache *c, uint32_t start, int blocks) {
  for (int i = 0; i < blocks; i++) {
    struct buffer *b = get(c, start + (uint32_t)i);
    if (!b)
      return;
    printf("%.*s", BLOCK, (const char *)b->data);
    put(b, false);
  }
  printf("\n");
}
int main(void) {
  struct disk d;
  struct cache c;
  if (!disk_open(&d, 32))
    return 1;
  if (!cache_open(&c, &d)) {
    free(d.bytes);
    return 1;
  }
  const char *const texts[] = {"the quick brown fox jumps over the lazy dog",
                               "pack my box with five dozen liquor jugs",
                               "short"};
  uint32_t starts[3], next = 1;
  int lengths[3];
  for (int i = 0; i < 3; i++) {
    starts[i] = next;
    lengths[i] = append(&c, next, texts[i]);
    next += (uint32_t)lengths[i];
  }
  for (int i = 2; i >= 0; i--)
    show(&c, starts[i], lengths[i]);
  struct buffer *held[SLOTS];
  int n = 0;
  while (n < SLOTS && (held[n] = get(&c, 20 + (uint32_t)n)) != NULL)
    n++;
  printf("%d held, one more: %s\n", n, get(&c, 30) ? "yes" : "no");
  while (n > 0)
    put(held[--n], false);
  printf("past the end: %s\n", get(&c, 32) ? "yes" : "no");
  cache_close(&c);
  printf("%d hits, %d misses, %d reads, %d writes\n", c.hits, c.misses, d.reads,
         d.writes);
  printf("%.5s\n", (const char *)d.bytes + BLOCK);
  free(d.bytes);
  return 0;
}
