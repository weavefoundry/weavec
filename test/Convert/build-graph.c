// A build graph with edges both ways, cycle reports, levels and dirty
// targets.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct target;
struct edge {
  struct edge *next;
  struct target *to;
};
struct target {
  struct target *next;  /* in the hash chain */
  struct target *order; /* in the topological order */
  char *name;
  char **cmds;
  size_t n_cmds;
  struct edge *deps, *users;
  int level, waiting;
  enum { NEW, OPEN, DONE } mark;
  bool dirty;
};
struct graph {
  struct target *table[16];
  struct target *first, **last;
  size_t n;
};
struct strbuf {
  char *s;
  size_t n, cap;
};

static void die(const char *what) {
  fprintf(stderr, "make: %s\n", what);
  exit(2);
}
static void *grow(void *p, size_t n) {
  p = realloc(p, n);
  if (!p)
    die("out of memory");
  return p;
}
static void sb_add(struct strbuf *b, const char *s) {
  size_t n = strlen(s);
  if (b->n + n >= b->cap) {
    b->cap = (b->n + n + 1) * 2;
    b->s = grow(b->s, b->cap);
  }
  memcpy(b->s + b->n, s, n + 1);
  b->n += n;
}
static char *sb_take(struct strbuf *b) {
  char *s = b->s ? b->s : calloc(1, 1);
  *b = (struct strbuf){0};
  return s;
}
static struct target *intern(struct graph *g, const char *name, size_t len) {
  unsigned h = 0;
  for (size_t i = 0; i < len; i++)
    h = h * 31 + (unsigned char)name[i];
  struct target **at = &g->table[h % 16];
  for (; *at; at = &(*at)->next)
    if (strlen((*at)->name) == len && memcmp((*at)->name, name, len) == 0)
      return *at;
  struct target *t = calloc(1, sizeof *t);
  if (!t)
    die("out of memory");
  t->name = grow(NULL, len + 1);
  memcpy(t->name, name, len);
  t->name[len] = 0;
  *at = t;
  g->n++;
  return t;
}
static void connect(struct target *from, struct target *to) {
  for (struct edge *e = from->deps; e; e = e->next)
    if (e->to == to)
      return;
  struct edge *e = grow(NULL, sizeof *e), *back = grow(NULL, sizeof *back);
  e->to = to;
  e->next = from->deps;
  from->deps = e;
  back->to = from;
  back->next = to->users;
  to->users = back;
}
static void parse(struct graph *g, const char *text) {
  struct target *now = NULL;
  while (*text) {
    size_t n = strcspn(text, "\n");
    if (*text == '\t' && now) {
      now->cmds = grow(now->cmds, (now->n_cmds + 1) * sizeof *now->cmds);
      char *cmd = grow(NULL, n);
      memcpy(cmd, text + 1, n - 1);
      cmd[n - 1] = 0;
      now->cmds[now->n_cmds++] = cmd;
    } else {
      const char *end = text + n, *at = text;
      now = NULL;
      while (at < end) {
        size_t w = strcspn(at, " :\n");
        if (w) {
          struct target *t = intern(g, at, w);
          if (now)
            connect(now, t);
          else
            now = t;
        }
        at += w;
        while (at < end && (*at == ' ' || *at == ':'))
          at++;
      }
    }
    text += n + (text[n] == '\n');
  }
}
static bool visit(struct graph *g, struct target *t, struct strbuf *cycle) {
  if (t->mark == DONE)
    return true;
  if (t->mark == OPEN) {
    sb_add(cycle, t->name);
    return false;
  }
  t->mark = OPEN;
  for (struct edge *e = t->deps; e; e = e->next) {
    if (!visit(g, e->to, cycle)) {
      if (e->to->mark == OPEN) {
        sb_add(cycle, " <- ");
        sb_add(cycle, t->name);
      }
      return false;
    }
    if (e->to->level + 1 > t->level)
      t->level = e->to->level + 1;
  }
  t->mark = DONE;
  t->order = NULL;
  *g->last = t;
  g->last = &t->order;
  return true;
}
static char *sort(struct graph *g) {
  struct strbuf cycle = {0};
  g->first = NULL;
  g->last = &g->first;
  for (int i = 0; i < 16; i++)
    for (struct target *t = g->table[i]; t; t = t->next) {
      t->mark = NEW;
      t->level = 0;
    }
  for (int i = 0; i < 16; i++)
    for (struct target *t = g->table[i]; t; t = t->next)
      if (!visit(g, t, &cycle))
        return sb_take(&cycle);
  return NULL;
}
static void touch(struct target *t) {
  if (t->dirty)
    return;
  t->dirty = true;
  for (const struct edge *e = t->users; e; e = e->next)
    touch(e->to);
}
static int by_level(const void *a, const void *b) {
  const struct target *const *x = a, *const *y = b;
  if ((*x)->level != (*y)->level)
    return (*x)->level - (*y)->level;
  return strcmp((*x)->name, (*y)->name);
}
static void build(struct graph *g) {
  struct target **all = grow(NULL, g->n * sizeof *all);
  size_t n = 0;
  for (struct target *t = g->first; t; t = t->order)
    if (t->dirty)
      all[n++] = t;
  qsort(all, n, sizeof *all, by_level);
  for (size_t i = 0; i < n; i++) {
    if (i == 0 || all[i]->level != all[i - 1]->level)
      printf("level %d\n", all[i]->level);
    for (size_t k = 0; k < all[i]->n_cmds; k++)
      printf("  %s: %s\n", all[i]->name, all[i]->cmds[k]);
    all[i]->dirty = false;
  }
  free(all);
}
static void edges_free(struct edge *e) {
  while (e) {
    struct edge *next = e->next;
    free(e);
    e = next;
  }
}
static void graph_free(struct graph *g) {
  for (int i = 0; i < 16; i++)
    while (g->table[i]) {
      struct target *t = g->table[i];
      g->table[i] = t->next;
      edges_free(t->deps);
      edges_free(t->users);
      for (size_t k = 0; k < t->n_cmds; k++)
        free(t->cmds[k]);
      free(t->cmds);
      free(t->name);
      free(t);
    }
  g->first = NULL;
  g->last = &g->first;
}

int main(void) {
  struct graph g = {.last = &g.first};
  parse(
      &g,
      "app: main.o util.o lib.a\n\tld app\nmain.o: main.c util.h\n\tcc "
      "main.c\nutil.o: util.c util.h\n\tcc util.c\nlib.a: x.o y.o\n\tar "
      "lib.a\n\tranlib lib.a\nx.o: x.c\n\tcc x.c\ny.o: y.c util.h\n\tcc y.c\n");
  char *cycle = sort(&g);
  printf("%zu targets, %s\n", g.n, cycle ? cycle : "no cycle");
  free(cycle);
  touch(intern(&g, "util.h", 6));
  build(&g);
  puts("--");
  touch(intern(&g, "x.c", 3));
  build(&g);
  parse(&g, "x.c: app\n");
  cycle = sort(&g);
  printf("%s\n", cycle ? "a cycle" : "no cycle");
  free(cycle);
  graph_free(&g);
  return 0;
}
