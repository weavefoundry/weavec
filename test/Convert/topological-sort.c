// Build targets and what they depend on, parsed and sorted.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A build graph: targets by name in a hash table, dependencies, a topological
   order and the critical path. */
typedef struct Target Target;
struct Target {
  char *name;
  int cost;
  Target **deps;
  size_t ndeps, capdeps;
  int state;
  int finish;
  Target *hash_next;
};
typedef struct {
  Target **buckets;
  size_t nbuckets;
  Target **order;
  size_t norder, ntargets;
} Graph;

static unsigned long hash(const char *s) {
  unsigned long h = 5381;
  while (*s) h = h * 33 + (unsigned char)*s++;
  return h;
}
static Graph *graph_new(size_t nbuckets) {
  Graph *g = calloc(1, sizeof(*g));
  if (!g) return NULL;
  g->buckets = calloc(nbuckets, sizeof(Target *));
  if (!g->buckets) {
    free(g);
    return NULL;
  }
  g->nbuckets = nbuckets;
  return g;
}
static Target *graph_get(Graph *g, const char *name) {
  Target **slot = &g->buckets[hash(name) % g->nbuckets];
  for (Target *t = *slot; t; t = t->hash_next)
    if (!strcmp(t->name, name)) return t;
  Target *t = calloc(1, sizeof(*t));
  if (!t) return NULL;
  t->name = strdup(name);
  t->cost = 1;
  t->hash_next = *slot;
  *slot = t;
  g->ntargets++;
  return t;
}
static bool target_add(Target *t, Target *dep) {
  if (t->ndeps == t->capdeps) {
    size_t cap = t->capdeps ? 2 * t->capdeps : 2;
    Target **deps = realloc(t->deps, cap * sizeof(*deps));
    if (!deps) return false;
    t->deps = deps;
    t->capdeps = cap;
  }
  t->deps[t->ndeps++] = dep;
  return true;
}
static bool visit(Graph *g, Target *t) {
  if (t->state == 2) return true;
  if (t->state == 1) {
    printf("cycle at %s\n", t->name);
    return false;
  }
  t->state = 1;
  int start = 0;
  for (size_t i = 0; i < t->ndeps; i++) {
    if (!visit(g, t->deps[i])) return false;
    if (t->deps[i]->finish > start) start = t->deps[i]->finish;
  }
  t->finish = start + t->cost;
  t->state = 2;
  g->order[g->norder++] = t;
  return true;
}
static int by_name(const void *a, const void *b) {
  const Target *const *x = a, *const *y = b;
  return strcmp((*x)->name, (*y)->name);
}
static bool graph_sort(Graph *g) {
  free(g->order);
  g->norder = 0;
  g->order = calloc(g->ntargets ? g->ntargets : 1, sizeof(Target *));
  if (!g->order) return false;
  Target **all = calloc(g->ntargets ? g->ntargets : 1, sizeof *all);
  if (!all) return false;
  size_t n = 0;
  for (size_t i = 0; i < g->nbuckets; i++)
    for (Target *t = g->buckets[i]; t; t = t->hash_next) {
      t->state = 0;
      all[n++] = t;
    }
  qsort(all, n, sizeof *all, by_name);
  bool ok = true;
  for (size_t i = 0; ok && i < n; i++) ok = visit(g, all[i]);
  free(all);
  return ok;
}
static void graph_free(Graph *g) {
  if (!g) return;
  for (size_t i = 0; i < g->nbuckets; i++) {
    Target *t = g->buckets[i];
    while (t) {
      Target *next = t->hash_next;
      free(t->name);
      free(t->deps);
      free(t);
      t = next;
    }
  }
  free(g->buckets);
  free(g->order);
  free(g);
}
static bool parse(Graph *g, char *text) {
  char *save = NULL;
  for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
    char *colon = strchr(line, ':');
    if (!colon) return false;
    *colon = '\0';
    Target *t = graph_get(g, line);
    if (!t) return false;
    char *inner = NULL;
    for (char *w = strtok_r(colon + 1, " ", &inner); w; w = strtok_r(NULL, " ", &inner)) {
      if (w[0] == '=') {
        t->cost = atoi(w + 1);
        continue;
      }
      Target *dep = graph_get(g, w);
      if (!dep || !target_add(t, dep)) return false;
    }
  }
  return true;
}
int main(void) {
  char text[] = "app: =3 lib main.o\nlib: =2 a.o b.o\na.o: gen.h\nb.o: gen.h =4\nmain.o: gen.h";
  Graph *g = graph_new(7);
  if (!g) return 1;
  if (parse(g, text) && graph_sort(g))
    for (size_t i = 0; i < g->norder; i++) printf("%s %d\n", g->order[i]->name, g->order[i]->finish);
  Target *gen = graph_get(g, "gen.h"), *app = graph_get(g, "app");
  if (gen && app && target_add(gen, app)) printf("%d\n", graph_sort(g));
  graph_free(g);
  return 0;
}
