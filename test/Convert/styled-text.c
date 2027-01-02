// Styled text as a list of runs: a run is cut in two, put after another,
// joined with its neighbor and taken out.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BOLD = 1, ITALIC = 2, CODE = 4 };
typedef struct run {
  struct run *prev, *next;
  char *text;
  size_t len;
  unsigned style;
} run;
typedef struct line {
  run *first, *last;
  size_t len;
} line;

static run *run_new(const char *text, size_t n, unsigned style) {
  run *r = calloc(1, sizeof *r);
  if (!r || !(r->text = malloc(n + 1))) {
    free(r);
    return NULL;
  }
  memcpy(r->text, text, n);
  r->text[n] = '\0';
  r->len = n;
  r->style = style;
  return r;
}
static void run_free(run *r) {
  if (r) {
    free(r->text);
    free(r);
  }
}
static void insert_after(line *l, run *at, run *r) {
  r->prev = at;
  r->next = at ? at->next : l->first;
  if (r->next)
    r->next->prev = r;
  else
    l->last = r;
  if (at)
    at->next = r;
  else
    l->first = r;
  l->len += r->len;
}
static void remove_run(line *l, run *r) {
  if (r->prev)
    r->prev->next = r->next;
  else
    l->first = r->next;
  if (r->next)
    r->next->prev = r->prev;
  else
    l->last = r->prev;
  l->len -= r->len;
  run_free(r);
}
/* Makes a run start at `at`; gives the one before it, or null at the start. */
static bool split_at(line *l, size_t at, run **before) {
  run *r = l->first, *prev = NULL;
  while (r && at >= r->len) {
    at -= r->len;
    prev = r;
    r = r->next;
  }
  if (r && at > 0) {
    run *rest = run_new(r->text + at, r->len - at, r->style);
    if (!rest)
      return false;
    l->len -= rest->len;
    r->len = at;
    r->text[at] = '\0';
    insert_after(l, r, rest);
    prev = r;
  }
  *before = prev;
  return true;
}
static void merge(line *l) {
  for (run *r = l->first; r && r->next;) {
    run *n = r->next;
    if (n->style != r->style && n->len > 0) {
      r = n;
      continue;
    }
    char *text = realloc(r->text, r->len + n->len + 1);
    if (!text)
      return;
    memcpy(text + r->len, n->text, n->len + 1);
    r->text = text;
    r->len += n->len;
    l->len += n->len;
    remove_run(l, n);
  }
}
static bool insert_text(line *l, size_t at, const char *text, unsigned style) {
  run *before;
  if (at > l->len || !split_at(l, at, &before))
    return false;
  run *r = run_new(text, strlen(text), style);
  if (!r)
    return false;
  insert_after(l, before, r);
  merge(l);
  return true;
}
static bool erase(line *l, size_t from, size_t to) {
  run *before, *last;
  if (from >= to || to > l->len || !split_at(l, from, &before) ||
      !split_at(l, to, &last))
    return false;
  /* The second split may have cut the run that the first one named. */
  size_t left = to - from;
  run *r = l->first;
  for (size_t skip = from; skip > 0; r = r->next)
    skip -= r->len;
  while (left > 0) {
    run *next = r->next;
    left -= r->len;
    remove_run(l, r);
    r = next;
  }
  merge(l);
  return true;
}
static bool toggle(line *l, size_t from, size_t to, unsigned style) {
  run *a, *b;
  if (from >= to || to > l->len || !split_at(l, to, &b) ||
      !split_at(l, from, &a))
    return false;
  size_t at = 0;
  bool all = true;
  for (run *r = l->first; r; at += r->len, r = r->next)
    if (at >= from && at < to)
      all = all && (r->style & style);
  at = 0;
  for (run *r = l->first; r; at += r->len, r = r->next)
    if (at >= from && at < to)
      r->style = all ? r->style & ~style : r->style | style;
  merge(l);
  return true;
}
static void render(const line *l) {
  static const char marks[] = {'*', '/', '`'};
  unsigned on = 0;
  for (const run *r = l->first; r; r = r->next) {
    for (int i = 2; i >= 0; i--)
      if ((on & ~r->style) >> i & 1)
        putchar(marks[i]);
    for (int i = 0; i < 3; i++)
      if ((r->style & ~on) >> i & 1)
        putchar(marks[i]);
    on = r->style;
    fputs(r->text, stdout);
  }
  for (int i = 2; i >= 0; i--)
    if (on >> i & 1)
      putchar(marks[i]);
  int n = 0;
  for (const run *r = l->last; r; r = r->prev)
    n++;
  printf("  (%zu in %d)\n", l->len, n);
}
static void line_free(line *l) {
  while (l->first)
    remove_run(l, l->first);
}

int main(void) {
  line l = {0};
  insert_text(&l, 0, "the quick fox", 0);
  render(&l);
  insert_text(&l, 10, "brown ", BOLD);
  render(&l);
  toggle(&l, 4, 16, ITALIC);
  render(&l);
  toggle(&l, 0, 9, BOLD);
  render(&l);
  printf("%d %d\n", erase(&l, 2, 12), erase(&l, 5, 50));
  render(&l);
  toggle(&l, 0, l.len, CODE);
  toggle(&l, 0, l.len, CODE);
  render(&l);
  while (l.len > 4)
    erase(&l, 1, 4);
  render(&l);
  line_free(&l);
  return 0;
}
