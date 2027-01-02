// A neighbor cache: hash chains, a list by use, timers, and packets that
// wait for an answer.
// RUN: %convert %s
/* A neighbor cache with timers: hash chains, an LRU list and queued packets. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BUCKETS = 8, LIMIT = 4, QUEUE = 3 };
enum state { INCOMPLETE, REACHABLE, STALE };
struct packet {
  struct packet *next;
  size_t length;
  unsigned char data[];
};
struct neighbor {
  struct neighbor *chain;
  struct neighbor *older, *newer;
  uint32_t address;
  unsigned char mac[6];
  enum state state;
  unsigned expires, retries;
  struct packet *head, **tail;
  int queued;
};
struct cache {
  struct neighbor *buckets[BUCKETS];
  struct neighbor *oldest, *newest;
  int count;
  unsigned now;
  void (*send)(void *context, uint32_t address, const unsigned char *data,
               size_t length);
  void (*ask)(void *context, uint32_t address);
  void *context;
};
static struct neighbor **slot(struct cache *c, uint32_t address) {
  struct neighbor **at = &c->buckets[address % BUCKETS];
  while (*at && (*at)->address != address)
    at = &(*at)->chain;
  return at;
}
static void lru_out(struct cache *c, struct neighbor *n) {
  if (n->older)
    n->older->newer = n->newer;
  else
    c->oldest = n->newer;
  if (n->newer)
    n->newer->older = n->older;
  else
    c->newest = n->older;
}
static void lru_in(struct cache *c, struct neighbor *n) {
  n->newer = NULL;
  n->older = c->newest;
  if (c->newest)
    c->newest->newer = n;
  else
    c->oldest = n;
  c->newest = n;
}
static int drop_queue(struct neighbor *n) {
  int dropped = 0;
  while (n->head) {
    struct packet *p = n->head;
    n->head = p->next;
    free(p);
    dropped++;
  }
  n->tail = &n->head;
  n->queued = 0;
  return dropped;
}
static int forget(struct cache *c, uint32_t address) {
  struct neighbor **at = slot(c, address);
  struct neighbor *n = *at;
  if (!n)
    return 0;
  *at = n->chain;
  lru_out(c, n);
  int dropped = drop_queue(n);
  free(n);
  c->count--;
  return dropped;
}
static struct neighbor *obtain(struct cache *c, uint32_t address) {
  struct neighbor **at = slot(c, address);
  if (*at) {
    lru_out(c, *at);
    lru_in(c, *at);
    return *at;
  }
  if (c->count == LIMIT) {
    forget(c, c->oldest->address);
    at = slot(c, address);
  }
  struct neighbor *n = calloc(1, sizeof *n);
  if (!n)
    return NULL;
  n->address = address;
  n->tail = &n->head;
  n->state = INCOMPLETE;
  *at = n;
  lru_in(c, n);
  c->count++;
  return n;
}
static bool queue(struct neighbor *n, const void *data, size_t length) {
  struct packet *p = malloc(sizeof *p + length);
  if (!p)
    return false;
  p->next = NULL;
  p->length = length;
  memcpy(p->data, data, length);
  if (n->queued == QUEUE) {
    struct packet *first = n->head;
    n->head = first->next;
    if (!n->head)
      n->tail = &n->head;
    free(first);
    n->queued--;
  }
  *n->tail = p;
  n->tail = &p->next;
  n->queued++;
  return true;
}
static void output(struct cache *c, uint32_t address, const void *data,
                   size_t length) {
  struct neighbor *n = obtain(c, address);
  if (!n)
    return;
  if (n->state == INCOMPLETE) {
    if (n->retries == 0) {
      n->retries = 1;
      n->expires = c->now + 1;
      c->ask(c->context, address);
    }
    queue(n, data, length);
    return;
  }
  c->send(c->context, address, data, length);
}
static void reply(struct cache *c, uint32_t address,
                  const unsigned char mac[6]) {
  struct neighbor *n = *slot(c, address);
  if (!n)
    return;
  memcpy(n->mac, mac, 6);
  n->state = REACHABLE;
  n->expires = c->now + 5;
  while (n->head) {
    struct packet *p = n->head;
    n->head = p->next;
    c->send(c->context, address, p->data, p->length);
    free(p);
  }
  n->tail = &n->head;
  n->queued = 0;
}
static int tick(struct cache *c) {
  int dropped = 0;
  c->now++;
  for (struct neighbor *n = c->oldest, *next; n; n = next) {
    next = n->newer;
    if (n->expires > c->now)
      continue;
    switch (n->state) {
    case INCOMPLETE:
      if (n->retries++ < 3) {
        n->expires = c->now + n->retries;
        c->ask(c->context, n->address);
      } else
        dropped += forget(c, n->address);
      break;
    case REACHABLE:
      n->state = STALE;
      n->expires = c->now + 5;
      break;
    case STALE:
      dropped += forget(c, n->address);
      break;
    }
  }
  return dropped;
}
struct log {
  int sent, asked;
  size_t bytes;
};
static void on_send(void *context, uint32_t address, const unsigned char *data,
                    size_t length) {
  struct log *log = context;
  log->sent++;
  log->bytes += length;
  printf("send %u: %.*s\n", address, (int)length, (const char *)data);
}
static void on_ask(void *context, uint32_t address) {
  struct log *log = context;
  log->asked++;
  printf("who has %u?\n", address);
}
int main(void) {
  struct log log = {0};
  struct cache c = {.send = on_send, .ask = on_ask, .context = &log};
  static const unsigned char mac[6] = {2, 0, 0, 0, 0, 9};
  output(&c, 9, "one", 3);
  output(&c, 9, "two", 3);
  output(&c, 9, "three", 5);
  output(&c, 9, "four", 4);
  output(&c, 17, "hello", 5);
  reply(&c, 9, mac);
  output(&c, 9, "five", 4);
  for (uint32_t i = 1; i <= 3; i++)
    output(&c, i, "x", 1);
  printf("%d neighbors\n", c.count);
  for (int i = 0; i < 12; i++) {
    int dropped = tick(&c);
    if (dropped)
      printf("tick %u dropped %d\n", c.now, dropped);
    if (i == 2)
      reply(&c, 2, mac);
  }
  printf("%d neighbors, %d sent, %zu bytes, %d asked\n", c.count, log.sent,
         log.bytes, log.asked);
  while (c.oldest)
    forget(&c, c.oldest->address);
  printf("%d neighbors\n", c.count);
  return 0;
}
