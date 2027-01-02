// A parser generator: the first sets of a grammar, its LR(0) items and the
// states they make, in lists and tables that grow.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct rule {
  char left;
  char *right;
  int length;
};
struct grammar {
  struct rule *rules;
  int count, cap;
};
struct item {
  int rule, dot;
};
struct items {
  struct item *at;
  int count, cap;
};
struct edge {
  char symbol;
  int to;
  struct edge *next;
};
struct state {
  struct items kernel;
  struct items closure;
  struct edge *edges;
};
struct automaton {
  struct state *states;
  int count, cap;
};

static void oom(void) {
  fprintf(stderr, "out of memory\n");
  exit(2);
}
static void grammar_add(struct grammar *g, const char *text) {
  if (g->count == g->cap) {
    int cap = g->cap ? g->cap * 2 : 4;
    struct rule *rules = realloc(g->rules, (size_t)cap * sizeof *rules);
    if (!rules)
      oom();
    g->rules = rules;
    g->cap = cap;
  }
  struct rule *r = &g->rules[g->count];
  r->left = text[0];
  r->right = strdup(text + 2);
  if (!r->right)
    oom();
  r->length = (int)strlen(r->right);
  g->count++;
}
static void grammar_free(struct grammar *g) {
  while (g->count > 0)
    free(g->rules[--g->count].right);
  free(g->rules);
  memset(g, 0, sizeof *g);
}
static bool items_has(const struct items *s, struct item it) {
  for (int i = 0; i < s->count; i++)
    if (s->at[i].rule == it.rule && s->at[i].dot == it.dot)
      return true;
  return false;
}
static bool items_add(struct items *s, struct item it) {
  if (items_has(s, it))
    return false;
  if (s->count == s->cap) {
    s->cap = s->cap ? s->cap * 2 : 4;
    s->at = realloc(s->at, (size_t)s->cap * sizeof *s->at);
    if (!s->at)
      oom();
  }
  s->at[s->count++] = it;
  return true;
}
static int by_rule(const void *a, const void *b) {
  const struct item *x = a, *y = b;
  return x->rule != y->rule ? x->rule - y->rule : x->dot - y->dot;
}
static bool items_same(const struct items *a, const struct items *b) {
  return a->count == b->count &&
         (a->count == 0 ||
          memcmp(a->at, b->at, (size_t)a->count * sizeof *a->at) == 0);
}
static struct items close_items(const struct grammar *g,
                                const struct items *kernel) {
  struct items all = {0};
  for (int i = 0; i < kernel->count; i++)
    items_add(&all, kernel->at[i]);
  for (int i = 0; i < all.count; i++) {
    struct item it = all.at[i];
    if (it.dot == g->rules[it.rule].length)
      continue;
    char next = g->rules[it.rule].right[it.dot];
    for (int r = 0; r < g->count; r++)
      if (g->rules[r].left == next)
        items_add(&all, (struct item){r, 0});
  }
  return all;
}
static int find_state(const struct automaton *a, const struct items *kernel) {
  for (int i = 0; i < a->count; i++)
    if (items_same(&a->states[i].kernel, kernel))
      return i;
  return -1;
}
/* Takes the kernel. */
static int add_state(struct automaton *a, const struct grammar *g,
                     struct items kernel) {
  if (a->count == a->cap) {
    a->cap = a->cap ? a->cap * 2 : 4;
    a->states = realloc(a->states, (size_t)a->cap * sizeof *a->states);
    if (!a->states)
      oom();
  }
  struct state *s = &a->states[a->count];
  s->kernel = kernel;
  s->closure = close_items(g, &s->kernel);
  s->edges = NULL;
  return a->count++;
}
static void connect(struct state *s, char symbol, int to) {
  struct edge *e = malloc(sizeof *e);
  if (!e)
    oom();
  e->symbol = symbol;
  e->to = to;
  struct edge **at = &s->edges;
  while (*at && (*at)->symbol < symbol)
    at = &(*at)->next;
  e->next = *at;
  *at = e;
}
static void build(struct automaton *a, const struct grammar *g) {
  struct items start = {0};
  items_add(&start, (struct item){0, 0});
  add_state(a, g, start);
  for (int i = 0; i < a->count; i++) {
    bool done[128] = {0};
    for (int k = 0; k < a->states[i].closure.count; k++) {
      struct item it = a->states[i].closure.at[k];
      const struct rule *r = &g->rules[it.rule];
      if (it.dot == r->length || done[(unsigned char)r->right[it.dot]])
        continue;
      char symbol = r->right[it.dot];
      done[(unsigned char)symbol] = true;
      struct items moved = {0};
      for (int m = k; m < a->states[i].closure.count; m++) {
        struct item other = a->states[i].closure.at[m];
        const struct rule *o = &g->rules[other.rule];
        if (other.dot < o->length && o->right[other.dot] == symbol)
          items_add(&moved, (struct item){other.rule, other.dot + 1});
      }
      qsort(moved.at, (size_t)moved.count, sizeof *moved.at, by_rule);
      int to = find_state(a, &moved);
      if (to < 0)
        to = add_state(a, g, moved);
      else
        free(moved.at);
      connect(&a->states[i], symbol, to);
    }
  }
}
static void automaton_free(struct automaton *a) {
  for (int i = 0; i < a->count; i++) {
    struct state *s = &a->states[i];
    for (struct edge *e = s->edges, *next; e; e = next) {
      next = e->next;
      free(e);
    }
    free(s->kernel.at);
    free(s->closure.at);
  }
  free(a->states);
}
int main(void) {
  struct grammar g = {0};
  const char *const rules[] = {"Z=E", "E=E+T", "E=T", "T=T*F",
                               "T=F", "F=(E)", "F=i"};
  for (size_t i = 0; i < sizeof rules / sizeof *rules; i++)
    grammar_add(&g, rules[i]);
  struct automaton a = {0};
  build(&a, &g);
  for (int i = 0; i < a.count; i++) {
    const struct state *s = &a.states[i];
    printf("%2d: %d/%d", i, s->kernel.count, s->closure.count);
    for (const struct edge *e = s->edges; e; e = e->next)
      printf(" %c%d", e->symbol, e->to);
    for (int k = 0; k < s->closure.count; k++)
      if (s->closure.at[k].dot == g.rules[s->closure.at[k].rule].length)
        printf(" r%d", s->closure.at[k].rule);
    printf("\n");
  }
  automaton_free(&a);
  grammar_free(&g);
  return 0;
}
