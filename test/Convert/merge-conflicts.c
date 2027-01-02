// two edits of one file merged: hunks as lists of lines, joined or in
// conflict.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char *text;
  char **lines;
  int n;
} document;
typedef struct {
  int a, b, n;
} match;
typedef struct {
  match *at;
  int n, cap;
} matches;
typedef struct {
  char *data;
  size_t n, cap;
  int conflicts;
} output;

static void *check(void *p) {
  if (!p) {
    perror("memory");
    exit(1);
  }
  return p;
}
static document load(const char *text) {
  document d = {check(strdup(text)), NULL, 0};
  int cap = 0;
  for (char *s = d.text; *s;) {
    char *end = strchr(s, '\n');
    if (d.n == cap) {
      cap = cap ? 2 * cap : 4;
      d.lines = check(realloc(d.lines, cap * sizeof *d.lines));
    }
    d.lines[d.n++] = s;
    if (!end)
      break;
    *end = '\0';
    s = end + 1;
  }
  return d;
}
static void unload(document *d) {
  free(d->lines);
  free(d->text);
  *d = (document){0};
}
static void add(matches *m, int a, int b) {
  if (m->n) {
    match *last = &m->at[m->n - 1];
    if (last->a + last->n == a && last->b + last->n == b) {
      last->n++;
      return;
    }
  }
  if (m->n == m->cap) {
    m->cap = m->cap ? 2 * m->cap : 4;
    m->at = check(realloc(m->at, m->cap * sizeof *m->at));
  }
  m->at[m->n++] = (match){a, b, 1};
}
static matches common(const document *a, const document *b) {
  int w = b->n + 1;
  int *t = check(calloc((size_t)(a->n + 1) * w, sizeof *t));
  for (int i = a->n - 1; i >= 0; i--)
    for (int j = b->n - 1; j >= 0; j--) {
      int *cell = &t[i * w + j];
      if (!strcmp(a->lines[i], b->lines[j]))
        *cell = cell[w + 1] + 1;
      else
        *cell = cell[w] > cell[1] ? cell[w] : cell[1];
    }
  matches m = {0};
  for (int i = 0, j = 0; i < a->n && j < b->n;) {
    if (!strcmp(a->lines[i], b->lines[j]))
      add(&m, i++, j++);
    else if (t[(i + 1) * w + j] >= t[i * w + j + 1])
      i++;
    else
      j++;
  }
  free(t);
  add(&m, a->n + 1, b->n + 1);
  m.at[m.n - 1] = (match){a->n, b->n, 0};
  return m;
}
static int where(const matches *m, int a) {
  for (int i = 0; i < m->n; i++)
    if (a >= m->at[i].a && a < m->at[i].a + m->at[i].n)
      return m->at[i].b + a - m->at[i].a;
  return -1;
}
static void put(output *o, const char *line) {
  size_t n = strlen(line);
  if (o->n + n + 2 > o->cap) {
    o->cap = (o->n + n + 2) * 2;
    o->data = check(realloc(o->data, o->cap));
  }
  memcpy(o->data + o->n, line, n);
  o->n += n;
  o->data[o->n++] = '\n';
  o->data[o->n] = '\0';
}
static void put_range(output *o, const document *d, int from, int to) {
  while (from < to)
    put(o, d->lines[from++]);
}
static bool same(const document *x, int a, int b, const document *y, int c,
                 int d) {
  if (b - a != d - c)
    return false;
  while (a < b)
    if (strcmp(x->lines[a++], y->lines[c++]))
      return false;
  return true;
}
static output merge(const document *base, const document *ours,
                    const document *theirs) {
  matches m = common(base, ours), w = common(base, theirs);
  output out = {0};
  int b = 0, x = 0, y = 0;
  while (b < base->n || x < ours->n || y < theirs->n) {
    int next = b;
    while (next < base->n && (where(&m, next) < 0 || where(&w, next) < 0))
      next++;
    int ex = next < base->n ? where(&m, next) : ours->n;
    int ey = next < base->n ? where(&w, next) : theirs->n;
    if (next == b && ex == x && ey == y) {
      put(&out, base->lines[b]);
      b++, x++, y++;
      continue;
    }
    if (same(base, b, next, ours, x, ex) || same(ours, x, ex, theirs, y, ey)) {
      put_range(&out, theirs, y, ey);
    } else if (same(base, b, next, theirs, y, ey)) {
      put_range(&out, ours, x, ex);
    } else {
      put(&out, "<<<<<<<");
      put_range(&out, ours, x, ex);
      put(&out, "=======");
      put_range(&out, theirs, y, ey);
      put(&out, ">>>>>>>");
      out.conflicts++;
    }
    b = next, x = ex, y = ey;
  }
  free(m.at);
  free(w.at);
  return out;
}
static void show(const char *base, const char *ours, const char *theirs) {
  document d[3] = {load(base), load(ours), load(theirs)};
  output o = merge(&d[0], &d[1], &d[2]);
  printf("-- %d conflicts\n%s", o.conflicts, o.data ? o.data : "(empty)\n");
  free(o.data);
  for (int i = 0; i < 3; i++)
    unload(&d[i]);
}
int main(void) {
  show("a\nb\nc\nd\ne\n", "a\nB\nc\nd\ne\n", "a\nb\nc\nd\nE\nf\n");
  show("a\nb\nc\n", "a\nx\nc\n", "a\ny\nz\nc\n");
  show("one\ntwo\n", "one\ntwo\n", "");
  show("", "", "");
  show("p\nq\nr\n", "p\nr\n", "p\nr\n");
  return 0;
}
