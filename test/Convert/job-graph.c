// A graph of jobs from text: owned arrays, string buffers, waves in
// topological order and a journal in a ring.
// RUN: %convert %s
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
typedef struct {
  char *data;
  size_t len, cap;
} StrBuf;
static void sb_reserve(StrBuf *b, size_t extra) {
  if (b->len + extra + 1 <= b->cap)
    return;
  size_t cap = b->cap ? b->cap : 16;
  while (cap < b->len + extra + 1)
    cap *= 2;
  char *data = realloc(b->data, cap);
  if (!data) {
    perror("realloc");
    exit(1);
  }
  b->data = data;
  b->cap = cap;
}
static void sb_printf(StrBuf *b, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));
static void sb_printf(StrBuf *b, const char *fmt, ...) {
  va_list ap, copy;
  va_start(ap, fmt);
  va_copy(copy, ap);
  int n = vsnprintf(NULL, 0, fmt, copy);
  va_end(copy);
  if (n > 0) {
    sb_reserve(b, (size_t)n);
    vsnprintf(b->data + b->len, b->cap - b->len, fmt, ap);
    b->len += (size_t)n;
  }
  va_end(ap);
}
static char *sb_take(StrBuf *b) {
  sb_reserve(b, 0);
  b->data[b->len] = '\0';
  char *s = b->data;
  *b = (StrBuf){0};
  return s;
}
typedef struct {
  int *items;
  size_t len, cap;
} Ints;
static void ints_push(Ints *v, int x) {
  if (v->len == v->cap) {
    size_t cap = v->cap ? v->cap * 2 : 4;
    int *items = realloc(v->items, cap * sizeof *items);
    if (!items)
      exit(1);
    v->items = items;
    v->cap = cap;
  }
  v->items[v->len++] = x;
}
static bool ints_has(const Ints *v, int x) {
  for (size_t i = 0; i < v->len; i++)
    if (v->items[i] == x)
      return true;
  return false;
}
typedef struct {
  char *name;
  long cost;
  Ints needs, needed_by;
  int waiting, wave;
} Job;
typedef struct {
  Job *jobs;
  size_t len, cap;
  char *errors[8];
  size_t error_count, dropped;
} Graph;
static void graph_error(Graph *g, int line, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
static void graph_error(Graph *g, int line, const char *fmt, ...) {
  if (g->error_count == ARRAY_LEN(g->errors)) {
    g->dropped++;
    return;
  }
  char text[128];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof text, fmt, ap);
  va_end(ap);
  StrBuf b = {0};
  sb_printf(&b, "%d: %s", line, text);
  g->errors[g->error_count++] = sb_take(&b);
}
static int graph_find(const Graph *g, const char *name) {
  for (size_t i = 0; i < g->len; i++)
    if (strcmp(g->jobs[i].name, name) == 0)
      return (int)i;
  return -1;
}
static int graph_job(Graph *g, const char *name) {
  int at = graph_find(g, name);
  if (at >= 0)
    return at;
  if (g->len == g->cap) {
    g->cap = g->cap ? g->cap * 2 : 2;
    Job *jobs = realloc(g->jobs, g->cap * sizeof *jobs);
    if (!jobs)
      exit(1);
    g->jobs = jobs;
  }
  Job *j = &g->jobs[g->len];
  memset(j, 0, sizeof *j);
  j->name = strdup(name);
  j->cost = -1;
  j->wave = -1;
  return (int)g->len++;
}
static char *next_word(char **at) {
  char *p = *at;
  while (*p == ' ' || *p == '\t')
    p++;
  if (!*p || *p == '#')
    return NULL;
  char *start = p;
  while (*p && !isspace((unsigned char)*p))
    p++;
  if (*p)
    *p++ = '\0';
  *at = p;
  return start;
}
static void graph_parse(Graph *g, const char *text) {
  char *copy = strdup(text);
  if (!copy)
    exit(1);
  int line = 0;
  for (char *p = copy, *next; p && *p; p = next) {
    next = strchr(p, '\n');
    if (next)
      *next++ = '\0';
    line++;
    char *word = next_word(&p);
    if (!word)
      continue;
    size_t n = strlen(word);
    if (n < 2 || word[n - 1] != ':') {
      graph_error(g, line, "expected 'name:', got '%s'", word);
      continue;
    }
    word[n - 1] = '\0';
    int id = graph_job(g, word);
    char *cost = next_word(&p);
    if (!cost) {
      graph_error(g, line, "'%s' has no cost", word);
      continue;
    }
    char *end;
    errno = 0;
    long v = strtol(cost, &end, 10);
    if (*end || end == cost || v < 0 || errno == ERANGE) {
      graph_error(g, line, "bad cost '%s'", cost);
      continue;
    }
    if (g->jobs[id].cost >= 0) {
      graph_error(g, line, "'%s' again", word);
      continue;
    }
    g->jobs[id].cost = v;
    for (char *need; (need = next_word(&p));) {
      int other = graph_job(g, need);
      if (other == id) {
        graph_error(g, line, "'%s' needs itself", need);
        continue;
      }
      if (ints_has(&g->jobs[id].needs, other))
        continue;
      ints_push(&g->jobs[id].needs, other);
      ints_push(&g->jobs[other].needed_by, id);
    }
  }
  for (size_t i = 0; i < g->len; i++)
    if (g->jobs[i].cost < 0) {
      graph_error(g, 0, "'%s' is not defined", g->jobs[i].name);
      g->jobs[i].cost = 0;
    }
  free(copy);
}
enum { LOG = 5 };
typedef struct {
  char *lines[LOG];
  unsigned next;
} Journal;
static void journal_add(Journal *j, char *line) {
  unsigned at = j->next++ % LOG;
  free(j->lines[at]);
  j->lines[at] = line;
}
static void journal_print(const Journal *j) {
  unsigned from = j->next > LOG ? j->next - LOG : 0;
  for (unsigned i = from; i < j->next; i++)
    printf("  [%u] %s\n", i, j->lines[i % LOG]);
}
static void journal_free(Journal *j) {
  for (size_t i = 0; i < LOG; i++)
    free(j->lines[i]);
  memset(j, 0, sizeof *j);
}
static size_t graph_run(Graph *g, Journal *log, long *total) {
  Ints ready = {0}, later = {0};
  size_t done = 0;
  *total = 0;
  for (size_t i = 0; i < g->len; i++) {
    g->jobs[i].waiting = (int)g->jobs[i].needs.len;
    if (!g->jobs[i].waiting)
      ints_push(&ready, (int)i);
  }
  for (int wave = 0; ready.len; wave++) {
    long longest = 0;
    StrBuf names = {0};
    for (size_t i = 0; i < ready.len; i++) {
      Job *j = &g->jobs[ready.items[i]];
      j->wave = wave;
      if (j->cost > longest)
        longest = j->cost;
      sb_printf(&names, "%s%s", i ? " " : "", j->name);
      done++;
      for (size_t k = 0; k < j->needed_by.len; k++) {
        Job *n = &g->jobs[j->needed_by.items[k]];
        if (--n->waiting == 0)
          ints_push(&later, j->needed_by.items[k]);
      }
    }
    *total += longest;
    char *list = sb_take(&names);
    StrBuf line = {0};
    sb_printf(&line, "wave %d (%ld): %s", wave, longest, list);
    free(list);
    journal_add(log, sb_take(&line));
    Ints t = ready;
    ready = later;
    later = t;
    later.len = 0;
  }
  free(ready.items);
  free(later.items);
  return done;
}
static int by_cost(const void *a, const void *b) {
  const Job *const *x = a, *const *y = b;
  if ((*x)->cost != (*y)->cost)
    return (*x)->cost < (*y)->cost ? 1 : -1;
  return strcmp((*x)->name, (*y)->name);
}
static void graph_report(const Graph *g) {
  const Job **sorted = malloc((g->len ? g->len : 1) * sizeof *sorted);
  if (!sorted)
    exit(1);
  for (size_t i = 0; i < g->len; i++)
    sorted[i] = &g->jobs[i];
  qsort(sorted, g->len, sizeof *sorted, by_cost);
  for (size_t i = 0; i < g->len; i++) {
    printf("%-8s %5ld wave %2d <-", sorted[i]->name, sorted[i]->cost,
           sorted[i]->wave);
    for (size_t k = 0; k < sorted[i]->needs.len; k++)
      printf(" %s", g->jobs[sorted[i]->needs.items[k]].name);
    putchar('\n');
  }
  free(sorted);
}
static void graph_free(Graph *g) {
  for (size_t i = 0; i < g->len; i++) {
    free(g->jobs[i].name);
    free(g->jobs[i].needs.items);
    free(g->jobs[i].needed_by.items);
  }
  free(g->jobs);
  for (size_t i = 0; i < g->error_count; i++)
    free(g->errors[i]);
  *g = (Graph){0};
}
int main(void) {
  static const char *const files[] = {
      "# build\nlex: 3\nparse: 5 lex ast\nast: 2\ncheck: 9 parse ast "
      "parse\ncode: 7 check\nlink: 1 code rt\nrt: 4\n",
      "a: 1 b\nb: 2 c\nc: 3 a\nd: x\ne 5\nf: 2 f g\na: 4\nh:\n: 3\ni: -4\nj: "
      "99999999999999999999\nk: 1 zz\nl: q\n",
      "",
  };
  Journal log = {0};
  for (size_t i = 0; i < ARRAY_LEN(files); i++) {
    Graph g = {0};
    graph_parse(&g, files[i]);
    for (size_t e = 0; e < g.error_count; e++)
      printf("error %s\n", g.errors[e]);
    if (g.dropped)
      printf("%zu more\n", g.dropped);
    long total;
    size_t done = graph_run(&g, &log, &total);
    printf("%zu of %zu done in %ld\n", done, g.len, total);
    graph_report(&g);
    graph_free(&g);
  }
  journal_print(&log);
  journal_free(&log);
  return 0;
}
