// RFC 0061: a network of nodes and links, with packets in queues, in flight and
// in events of a heap.
//
// RUN: %convert %s

/* A packet network simulator: nodes, links with queues, routing tables and an
 * event heap. */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct Packet {
  int id, src, dst, size, ttl;
  double born;
  char *note;
  struct Packet *next;
} Packet;
typedef struct {
  Packet *head, *tail;
  int len, limit;
} Queue;
typedef struct Link {
  int from, to;
  double rate, delay;
  Queue queue;
  bool busy;
  Packet *flying;
  struct Link *next_out;
} Link;
typedef struct Node {
  char *name;
  Link *out;
  int *next_hop;
  int delivered, dropped, forwarded;
  double latency;
} Node;
typedef enum { EV_ARRIVE, EV_SENT, EV_GENERATE } EventKind;
typedef struct Event {
  double at;
  long seq;
  EventKind kind;
  int node;
  Link *link;
  Packet *packet;
} Event;
typedef struct {
  Event **items;
  size_t count, cap;
  long seq;
} Heap;
typedef struct {
  Node *nodes;
  int nnodes;
  Heap events;
  double now;
  int next_id;
} Net;

static void *xcalloc(size_t n, size_t size) {
  void *p = calloc(n ? n : 1, size);
  if (!p) {
    fputs("out of memory\n", stderr);
    exit(1);
  }
  return p;
}
static char *copy(const char *s) {
  char *d = xcalloc(strlen(s) + 1, 1);
  strcpy(d, s);
  return d;
}
static bool before(const Event *a, const Event *b) {
  return a->at < b->at || (a->at == b->at && a->seq < b->seq);
}
static void heap_push(Heap *h, Event *e) {
  if (h->count == h->cap) {
    size_t cap = h->cap ? h->cap * 2 : 8;
    Event **items = realloc(h->items, cap * sizeof *items);
    if (!items)
      exit(1);
    h->items = items;
    h->cap = cap;
  }
  e->seq = h->seq++;
  size_t i = h->count++;
  while (i > 0) {
    size_t up = (i - 1) / 2;
    if (!before(e, h->items[up]))
      break;
    h->items[i] = h->items[up];
    i = up;
  }
  h->items[i] = e;
}
static Event *heap_pop(Heap *h) {
  if (h->count == 0)
    return NULL;
  Event *top = h->items[0];
  Event *last = h->items[--h->count];
  size_t i = 0;
  if (h->count == 0)
    return top;
  for (;;) {
    size_t kid = 2 * i + 1;
    if (kid >= h->count)
      break;
    if (kid + 1 < h->count && before(h->items[kid + 1], h->items[kid]))
      kid++;
    if (!before(h->items[kid], last))
      break;
    h->items[i] = h->items[kid];
    i = kid;
  }
  h->items[i] = last;
  return top;
}
static void packet_free(Packet *p) {
  if (!p)
    return;
  if (p->next)
    abort();
  free(p->note);
  free(p);
}
static bool queue_put(Queue *q, Packet *p) {
  if (q->len >= q->limit)
    return false;
  p->next = NULL;
  if (q->tail)
    q->tail->next = p;
  else
    q->head = p;
  q->tail = p;
  q->len++;
  return true;
}
static Packet *queue_get(Queue *q) {
  Packet *p = q->head;
  if (!p)
    return NULL;
  q->head = p->next;
  if (!q->head)
    q->tail = NULL;
  p->next = NULL;
  q->len--;
  return p;
}
static void net_init(Net *net, const char *const *names, int n) {
  memset(net, 0, sizeof *net);
  net->nodes = xcalloc(n, sizeof *net->nodes);
  net->nnodes = n;
  for (int i = 0; i < n; i++) {
    net->nodes[i].name = copy(names[i]);
    net->nodes[i].next_hop = xcalloc(n, sizeof(int));
    for (int j = 0; j < n; j++)
      net->nodes[i].next_hop[j] = -1;
  }
}
static Link *connect(Net *net, int a, int b, double rate, double delay,
                     int limit) {
  Link *l = xcalloc(1, sizeof *l);
  l->from = a;
  l->to = b;
  l->rate = rate;
  l->delay = delay;
  l->queue.limit = limit;
  l->next_out = net->nodes[a].out;
  net->nodes[a].out = l;
  return l;
}
static void route(Net *net, int src) {
  int n = net->nnodes;
  double *dist = xcalloc(n, sizeof *dist);
  int *first = xcalloc(n, sizeof *first);
  bool *done = xcalloc(n, sizeof *done);
  for (int i = 0; i < n; i++) {
    dist[i] = 1e18;
    first[i] = -1;
  }
  dist[src] = 0;
  for (int round = 0; round < n; round++) {
    int best = -1;
    for (int i = 0; i < n; i++)
      if (!done[i] && (best < 0 || dist[i] < dist[best]))
        best = i;
    if (best < 0 || dist[best] >= 1e18)
      break;
    done[best] = true;
    for (const Link *l = net->nodes[best].out; l; l = l->next_out) {
      double d = dist[best] + l->delay + 100 / l->rate;
      if (d < dist[l->to]) {
        dist[l->to] = d;
        first[l->to] = best == src ? l->to : first[best];
      }
    }
  }
  memcpy(net->nodes[src].next_hop, first, n * sizeof *first);
  free(dist);
  free(first);
  free(done);
}
static void schedule(Net *net, double at, EventKind kind, int node, Link *link,
                     Packet *packet) {
  Event *e = xcalloc(1, sizeof *e);
  e->at = at;
  e->kind = kind;
  e->node = node;
  e->link = link;
  e->packet = packet;
  heap_push(&net->events, e);
}
static void start(Net *net, Link *l) {
  if (l->busy)
    return;
  Packet *p = queue_get(&l->queue);
  if (!p)
    return;
  l->busy = true;
  double took = p->size / l->rate;
  if (l->flying)
    abort();
  l->flying = p;
  schedule(net, net->now + took, EV_SENT, l->from, l, NULL);
}
static Link *link_to(Node *node, int to) {
  for (Link *l = node->out; l; l = l->next_out)
    if (l->to == to)
      return l;
  return NULL;
}
static void deliver(Net *net, int at, Packet *p) {
  Node *node = &net->nodes[at];
  if (p->dst == at) {
    node->delivered++;
    node->latency += net->now - p->born;
    if (p->note)
      printf("%8.3f %s got #%d: %s\n", net->now, node->name, p->id, p->note);
    packet_free(p);
    return;
  }
  int hop = node->next_hop[p->dst];
  Link *l = hop < 0 ? NULL : link_to(node, hop);
  if (!l || --p->ttl <= 0) {
    node->dropped++;
    packet_free(p);
    return;
  }
  if (!queue_put(&l->queue, p)) {
    node->dropped++;
    packet_free(p);
    return;
  }
  node->forwarded++;
  start(net, l);
}
static void send(Net *net, int src, int dst, int size, const char *note) {
  Packet *p = xcalloc(1, sizeof *p);
  p->id = net->next_id++;
  p->src = src;
  p->dst = dst;
  p->size = size;
  p->ttl = 8;
  p->born = net->now;
  p->note = note ? copy(note) : NULL;
  deliver(net, src, p);
}
static void step(Net *net, Event *e) {
  net->now = e->at;
  switch (e->kind) {
  case EV_ARRIVE: {
    Packet *p = e->packet;
    e->packet = NULL;
    deliver(net, e->node, p);
    break;
  }
  case EV_SENT: {
    Link *l = e->link;
    Packet *p = l->flying;
    l->flying = NULL;
    l->busy = false;
    schedule(net, net->now + l->delay, EV_ARRIVE, l->to, NULL, p);
    start(net, l);
    break;
  }
  case EV_GENERATE:
    send(net, e->node, (e->node + 2) % net->nnodes, 60 + e->node * 10, NULL);
    if (net->now < 5)
      schedule(net, net->now + 0.25, EV_GENERATE, e->node, NULL, NULL);
    break;
  }
}
static void run(Net *net, double until) {
  while (net->events.count && net->events.items[0]->at <= until) {
    Event *e = heap_pop(&net->events);
    step(net, e);
    packet_free(e->packet);
    free(e);
  }
}
static void net_free(Net *net) {
  for (int i = 0; i < net->nnodes; i++) {
    Node *n = &net->nodes[i];
    while (n->out) {
      Link *l = n->out;
      n->out = l->next_out;
      Packet *p;
      while ((p = queue_get(&l->queue)))
        packet_free(p);
      packet_free(l->flying);
      free(l);
    }
    free(n->name);
    free(n->next_hop);
  }
  free(net->nodes);
  for (size_t i = 0; i < net->events.count; i++) {
    packet_free(net->events.items[i]->packet);
    free(net->events.items[i]);
  }
  free(net->events.items);
}
int main(void) {
  static const char *const names[] = {"ant", "bee", "cat", "dog", "elk"};
  Net net;
  net_init(&net, names, 5);
  for (int i = 0; i < 5; i++) {
    connect(&net, i, (i + 1) % 5, 400, 0.01, 4);
    connect(&net, (i + 1) % 5, i, 300, 0.02, 4);
  }
  connect(&net, 0, 2, 100, 0.2, 2);
  for (int i = 0; i < 5; i++)
    route(&net, i);
  for (int i = 0; i < 5; i++)
    schedule(&net, 0.1 * i, EV_GENERATE, i, NULL, NULL);
  send(&net, 0, 3, 900, "a large one");
  send(&net, 4, 1, 40, "a small one");
  for (int i = 0; i < 9; i++)
    send(&net, 2, 0, 200, i == 8 ? "the last" : NULL);
  run(&net, 4);
  for (int i = 0; i < net.nnodes; i++) {
    const Node *n = &net.nodes[i];
    printf("%s: %d delivered (%.3f), %d dropped, %d forwarded\n", n->name,
           n->delivered, n->delivered ? n->latency / n->delivered : 0,
           n->dropped, n->forwarded);
  }
  printf("%zu events left\n", net.events.count);
  net_free(&net);
}
