// A pool of connections: borrowed and given back, waiters served in order,
// idle ones evicted, broken ones replaced.
// RUN: %convert %s
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct pool;
struct conn {
  int id;
  char *peer;
  bool broken;
  long idle_since;
  int uses;
  struct conn *prev, *next; /* the idle list, newest first */
  struct pool *pool;
};
typedef void (*ready_fn)(struct conn *c, void *arg);
struct waiter {
  ready_fn ready;
  void *arg;
  long deadline;
  struct waiter *next;
};
struct pool {
  char *peer;
  struct conn *idle_head, *idle_tail;
  struct waiter *first, **last;
  int open, limit, next_id, created, closed;
  long now, max_idle;
};

static struct pool *pool_new(const char *peer, int limit, long max_idle) {
  struct pool *p = calloc(1, sizeof *p);
  if (!p)
    return NULL;
  p->peer = strdup(peer);
  if (!p->peer) {
    free(p);
    return NULL;
  }
  p->limit = limit;
  p->max_idle = max_idle;
  p->last = &p->first;
  return p;
}

static struct conn *conn_open(struct pool *p) {
  struct conn *c = calloc(1, sizeof *c);
  if (!c)
    abort();
  c->id = ++p->next_id;
  size_t n = strlen(p->peer) + 16;
  c->peer = malloc(n);
  if (!c->peer)
    abort();
  snprintf(c->peer, n, "%s#%d", p->peer, c->id);
  c->pool = p;
  p->open++;
  p->created++;
  return c;
}

static void conn_close(struct conn *c) {
  c->pool->open--;
  c->pool->closed++;
  free(c->peer);
  free(c);
}

static void idle_push(struct pool *p, struct conn *c) {
  c->idle_since = p->now;
  c->prev = NULL;
  c->next = p->idle_head;
  if (p->idle_head)
    p->idle_head->prev = c;
  else
    p->idle_tail = c;
  p->idle_head = c;
}

static struct conn *idle_pop(struct pool *p) {
  struct conn *c = p->idle_head;
  if (!c)
    return NULL;
  p->idle_head = c->next;
  if (p->idle_head)
    p->idle_head->prev = NULL;
  else
    p->idle_tail = NULL;
  c->next = NULL;
  return c;
}

static struct conn *pool_get(struct pool *p) {
  struct conn *c;
  while ((c = idle_pop(p)) != NULL) {
    if (!c->broken) {
      c->uses++;
      return c;
    }
    conn_close(c);
  }
  if (p->open >= p->limit)
    return NULL;
  c = conn_open(p);
  c->uses++;
  return c;
}

static void pool_wait(struct pool *p, ready_fn ready, void *arg, long timeout) {
  struct conn *c = pool_get(p);
  if (c) {
    ready(c, arg);
    return;
  }
  struct waiter *w = malloc(sizeof *w);
  if (!w)
    abort();
  w->ready = ready;
  w->arg = arg;
  w->deadline = p->now + timeout;
  w->next = NULL;
  *p->last = w;
  p->last = &w->next;
}

static struct waiter *next_waiter(struct pool *p) {
  struct waiter *w = p->first;
  if (w) {
    p->first = w->next;
    if (!p->first)
      p->last = &p->first;
  }
  return w;
}

static void pool_put(struct conn *c) {
  struct pool *p = c->pool;
  if (c->broken) {
    conn_close(c);
    c = p->first ? conn_open(p) : NULL;
    if (!c)
      return;
  }
  struct waiter *w = next_waiter(p);
  if (!w) {
    idle_push(p, c);
    return;
  }
  c->uses++;
  w->ready(c, w->arg);
  free(w);
}

static int pool_tick(struct pool *p, long now) {
  int gone = 0;
  p->now = now;
  while (p->idle_tail && now - p->idle_tail->idle_since > p->max_idle) {
    struct conn *c = p->idle_tail;
    p->idle_tail = c->prev;
    if (p->idle_tail)
      p->idle_tail->next = NULL;
    else
      p->idle_head = NULL;
    conn_close(c);
    gone++;
  }
  struct waiter **at = &p->first;
  while (*at) {
    struct waiter *w = *at;
    if (w->deadline > now) {
      at = &w->next;
      continue;
    }
    *at = w->next;
    w->ready(NULL, w->arg);
    free(w);
  }
  p->last = at;
  return gone;
}

static void pool_free(struct pool *p) {
  struct conn *c;
  while ((c = idle_pop(p)))
    conn_close(c);
  struct waiter *w;
  while ((w = next_waiter(p))) {
    w->ready(NULL, w->arg);
    free(w);
  }
  assert(p->open == 0);
  free(p->peer);
  free(p);
}

struct client {
  const char *name;
  struct conn *conn;
  int refused;
};
static void got(struct conn *c, void *arg) {
  struct client *client = arg;
  if (!c) {
    client->refused++;
    printf("  %s: timed out\n", client->name);
    return;
  }
  assert(!client->conn);
  client->conn = c;
  printf("  %s: %s (use %d)\n", client->name, c->peer, c->uses);
}
static void done(struct client *client) {
  struct conn *c = client->conn;
  assert(c && !c->next);
  client->conn = NULL;
  pool_put(c);
}

int main(void) {
  struct pool *p = pool_new("db", 2, 50);
  if (!p)
    return 1;
  struct client all[5] = {{"ann"}, {"ben"}, {"cat"}, {"dan"}, {"eve"}};
  for (int i = 0; i < 4; i++)
    pool_wait(p, got, &all[i], 10 * (i + 1));
  done(&all[0]);
  all[1].conn->broken = true;
  done(&all[1]);
  pool_wait(p, got, &all[4], 5);
  pool_wait(p, got, &all[0], 100);
  printf("tick: %d\n", pool_tick(p, 20));
  done(&all[2]);
  done(&all[3]);
  printf("open %d\n", p->open);
  done(&all[0]);
  printf("tick: %d\n", pool_tick(p, 60));
  struct conn *c = pool_get(p);
  printf("%s\n", c ? c->peer : "none");
  if (c)
    pool_put(c);
  printf("tick: %d\n", pool_tick(p, 200));
  printf("open %d created %d closed %d\n", p->open, p->created, p->closed);
  pool_free(p);
  return 0;
}
