// RFC 0061: directed graphs: vertices by name in a table, edges in lists,
// shortest paths, components and a spanning tree.
//
// RUN: %convert %s

/* Graphs: adjacency lists, shortest paths, strongly connected components,
 * topological order, minimum spanning tree. */
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Edge {
  int to;
  long weight;
  struct Edge *next;
} Edge;
typedef struct {
  char *name;
  Edge *out;
  int in_degree;
} Vertex;
typedef struct {
  Vertex *vertices;
  int count, room;
  int edges;
} Graph;
typedef struct {
  int vertex;
  long distance;
} HeapItem;
typedef struct {
  HeapItem *items;
  int count, room;
} Heap;

static void die(const char *what) {
  fprintf(stderr, "%s\n", what);
  exit(1);
}
static void *xcalloc(size_t n, size_t size) {
  void *p = calloc(n ? n : 1, size);
  if (!p)
    die("out of memory");
  return p;
}

static int graph_vertex(Graph *g, const char *name) {
  for (int i = 0; i < g->count; i++)
    if (strcmp(g->vertices[i].name, name) == 0)
      return i;
  if (g->count == g->room) {
    int room = g->room ? g->room * 2 : 8;
    Vertex *v = realloc(g->vertices, room * sizeof *v);
    if (!v)
      die("out of memory");
    g->vertices = v;
    g->room = room;
  }
  Vertex *v = &g->vertices[g->count];
  v->name = strdup(name);
  if (!v->name)
    die("out of memory");
  v->out = NULL;
  v->in_degree = 0;
  return g->count++;
}
static void graph_edge(Graph *g, const char *from, const char *to,
                       long weight) {
  int a = graph_vertex(g, from), b = graph_vertex(g, to);
  Edge *e = xcalloc(1, sizeof *e);
  e->to = b;
  e->weight = weight;
  Edge **at = &g->vertices[a].out;
  while (*at && (*at)->to < b)
    at = &(*at)->next;
  e->next = *at;
  *at = e;
  g->vertices[b].in_degree++;
  g->edges++;
}
static bool graph_remove_edge(Graph *g, int a, int b) {
  for (Edge **at = &g->vertices[a].out; *at; at = &(*at)->next)
    if ((*at)->to == b) {
      Edge *e = *at;
      *at = e->next;
      free(e);
      g->vertices[b].in_degree--;
      g->edges--;
      return true;
    }
  return false;
}
static void graph_free(Graph *g) {
  for (int i = 0; i < g->count; i++) {
    free(g->vertices[i].name);
    while (g->vertices[i].out) {
      Edge *e = g->vertices[i].out;
      g->vertices[i].out = e->next;
      free(e);
    }
  }
  free(g->vertices);
  memset(g, 0, sizeof *g);
}
static void heap_push(Heap *h, int vertex, long distance) {
  if (h->count == h->room) {
    h->room = h->room ? h->room * 2 : 16;
    HeapItem *p = realloc(h->items, h->room * sizeof *p);
    if (!p)
      die("out of memory");
    h->items = p;
  }
  int i = h->count++;
  for (; i > 0 && h->items[(i - 1) / 2].distance > distance; i = (i - 1) / 2)
    h->items[i] = h->items[(i - 1) / 2];
  h->items[i] = (HeapItem){vertex, distance};
}
static bool heap_pop(Heap *h, HeapItem *out) {
  if (!h->count)
    return false;
  *out = h->items[0];
  HeapItem last = h->items[--h->count];
  int i = 0;
  for (int kid; (kid = 2 * i + 1) < h->count; i = kid) {
    if (kid + 1 < h->count &&
        h->items[kid + 1].distance < h->items[kid].distance)
      kid++;
    if (h->items[kid].distance >= last.distance)
      break;
    h->items[i] = h->items[kid];
  }
  h->items[i] = last;
  return true;
}
/* The distances from `from`, LONG_MAX where there is no way, and each vertex's
 * predecessor. */
static long *shortest(const Graph *g, int from, int **before) {
  long *distance = xcalloc(g->count, sizeof *distance);
  int *previous = xcalloc(g->count, sizeof *previous);
  for (int i = 0; i < g->count; i++) {
    distance[i] = LONG_MAX;
    previous[i] = -1;
  }
  Heap heap = {0};
  HeapItem item;
  distance[from] = 0;
  heap_push(&heap, from, 0);
  while (heap_pop(&heap, &item)) {
    if (item.distance > distance[item.vertex])
      continue;
    for (const Edge *e = g->vertices[item.vertex].out; e; e = e->next) {
      long d = item.distance + e->weight;
      if (d < distance[e->to]) {
        distance[e->to] = d;
        previous[e->to] = item.vertex;
        heap_push(&heap, e->to, d);
      }
    }
  }
  free(heap.items);
  *before = previous;
  return distance;
}
static void print_path(const Graph *g, const int *before, int to) {
  if (before[to] >= 0) {
    print_path(g, before, before[to]);
    printf(" > ");
  }
  printf("%s", g->vertices[to].name);
}

typedef struct {
  const Graph *g;
  int *index, *low, *stack;
  bool *on;
  int depth, next, components;
} Tarjan;
static void connect(Tarjan *t, int v) {
  t->index[v] = t->low[v] = ++t->next;
  t->stack[t->depth++] = v;
  t->on[v] = true;
  for (const Edge *e = t->g->vertices[v].out; e; e = e->next) {
    if (!t->index[e->to]) {
      connect(t, e->to);
      if (t->low[e->to] < t->low[v])
        t->low[v] = t->low[e->to];
    } else if (t->on[e->to] && t->index[e->to] < t->low[v])
      t->low[v] = t->index[e->to];
  }
  if (t->low[v] == t->index[v]) {
    printf("  {");
    int w;
    do {
      w = t->stack[--t->depth];
      t->on[w] = false;
      printf(" %s", t->g->vertices[w].name);
    } while (w != v);
    printf(" }\n");
    t->components++;
  }
}
static int components(const Graph *g) {
  Tarjan t = {.g = g,
              .index = xcalloc(g->count, sizeof(int)),
              .low = xcalloc(g->count, sizeof(int)),
              .stack = xcalloc(g->count, sizeof(int)),
              .on = xcalloc(g->count, sizeof(bool))};
  for (int v = 0; v < g->count; v++)
    if (!t.index[v])
      connect(&t, v);
  free(t.index);
  free(t.low);
  free(t.stack);
  free(t.on);
  return t.components;
}
static int *topological(const Graph *g, int *found) {
  int *order = xcalloc(g->count, sizeof *order),
      *degree = xcalloc(g->count, sizeof *degree), head = 0, tail = 0;
  for (int i = 0; i < g->count; i++)
    if ((degree[i] = g->vertices[i].in_degree) == 0)
      order[tail++] = i;
  while (head < tail)
    for (const Edge *e = g->vertices[order[head++]].out; e; e = e->next)
      if (--degree[e->to] == 0)
        order[tail++] = e->to;
  free(degree);
  *found = tail;
  if (tail < g->count) {
    free(order);
    return NULL;
  }
  return order;
}
typedef struct {
  int a, b;
  long weight;
} Pair;
static int by_weight(const void *x, const void *y) {
  const Pair *p = x, *q = y;
  return p->weight != q->weight
             ? (p->weight > q->weight) - (p->weight < q->weight)
         : p->a != q->a ? p->a - q->a
                        : p->b - q->b;
}
static int root_of(int *parent, int v) {
  while (parent[v] != v)
    v = parent[v] = parent[parent[v]];
  return v;
}
static long spanning(const Graph *g) {
  Pair *pairs = xcalloc(g->edges, sizeof *pairs);
  int n = 0;
  int *parent = xcalloc(g->count, sizeof *parent);
  long total = 0;
  for (int v = 0; v < g->count; v++) {
    parent[v] = v;
    for (const Edge *e = g->vertices[v].out; e; e = e->next)
      pairs[n++] = (Pair){v, e->to, e->weight};
  }
  qsort(pairs, n, sizeof *pairs, by_weight);
  for (int i = 0; i < n; i++) {
    int a = root_of(parent, pairs[i].a), b = root_of(parent, pairs[i].b);
    if (a != b) {
      parent[a] = b;
      total += pairs[i].weight;
    }
  }
  free(pairs);
  free(parent);
  return total;
}
static bool graph_parse(Graph *g, char *text) {
  for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
    char from[32], to[32];
    long weight;
    int got = sscanf(line, "%31s -> %31s %ld", from, to, &weight);
    if (got == 3)
      graph_edge(g, from, to, weight);
    else if (got == 1)
      graph_vertex(g, from);
    else
      return false;
  }
  return true;
}
int main(void) {
  char text[] = "a -> b 4\na -> c 1\nc -> b 2\nb -> d 5\nc -> d 8\nd -> e 3\ne "
                "-> c 7\nf -> a 1\nlonely\n";
  Graph g = {0};
  if (!graph_parse(&g, text))
    die("bad input");
  int *before;
  int a = graph_vertex(&g, "a");
  long *distance = shortest(&g, a, &before);
  for (int i = 0; i < g.count; i++) {
    if (distance[i] == LONG_MAX) {
      printf("%s: no way\n", g.vertices[i].name);
      continue;
    }
    printf("%s: %ld, ", g.vertices[i].name, distance[i]);
    print_path(&g, before, i);
    putchar('\n');
  }
  free(distance);
  free(before);
  int n = components(&g);
  printf("%d components\n", n);
  int found;
  int *order = topological(&g, &found);
  printf("order: %s, %d\n", order ? "yes" : "no", found);
  free(order);
  printf("removed %d\n",
         graph_remove_edge(&g, graph_vertex(&g, "e"), graph_vertex(&g, "c")));
  order = topological(&g, &found);
  if (order) {
    for (int i = 0; i < found; i++)
      printf("%s ", g.vertices[order[i]].name);
    putchar('\n');
  }
  free(order);
  printf("spanning %ld\n", spanning(&g));
  graph_free(&g);
  return 0;
}
