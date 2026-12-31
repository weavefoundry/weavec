// A playlist: doubly linked, with a cursor; move up, sort,
// remove, search.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct Song {
  char *title;
  int seconds;
  struct Song *prev, *next;
} Song;
typedef struct {
  Song *first, *last, *now;
  int count;
} Playlist;
static Song *song_new(const char *title, int seconds) {
  Song *s = malloc(sizeof *s);
  if (!s)
    abort();
  *s = (Song){.title = strdup(title), .seconds = seconds};
  return s;
}
static void append(Playlist *p, Song *s) {
  s->prev = p->last;
  s->next = NULL;
  if (p->last)
    p->last->next = s;
  else
    p->first = s;
  p->last = s;
  p->count++;
}
static Song *detach(Playlist *p, Song *s) {
  if (s->prev)
    s->prev->next = s->next;
  else
    p->first = s->next;
  if (s->next)
    s->next->prev = s->prev;
  else
    p->last = s->prev;
  if (p->now == s)
    p->now = s->next;
  s->prev = s->next = NULL;
  p->count--;
  return s;
}
static void insert_before(Playlist *p, Song *at, Song *s) {
  s->next = at;
  s->prev = at->prev;
  if (at->prev)
    at->prev->next = s;
  else
    p->first = s;
  at->prev = s;
  p->count++;
}
static Song *find(const Playlist *p, const char *title) {
  for (Song *s = p->first; s; s = s->next)
    if (!strcmp(s->title, title))
      return s;
  return NULL;
}
static bool up(Playlist *p, const char *title) {
  Song *s = find(p, title);
  if (!s || !s->prev)
    return false;
  Song *before = s->prev;
  bool now = p->now == s;
  s = detach(p, s);
  insert_before(p, before, s);
  if (now)
    p->now = s;
  return true;
}
static bool drop(Playlist *p, const char *title) {
  Song *s = find(p, title);
  if (!s)
    return false;
  s = detach(p, s);
  free(s->title);
  free(s);
  return true;
}
static void sort(Playlist *p) {
  Playlist sorted = {0};
  while (p->first) {
    Song *s = detach(p, p->first);
    Song *at = sorted.first;
    while (at && strcmp(at->title, s->title) <= 0)
      at = at->next;
    if (at)
      insert_before(&sorted, at, s);
    else
      append(&sorted, s);
  }
  *p = sorted;
}
static void clear(Playlist *p) {
  Song *s = p->first;
  while (s) {
    Song *next = s->next;
    free(s->title);
    free(s);
    s = next;
  }
  memset(p, 0, sizeof *p);
}
static void show(const Playlist *p) {
  printf("%d:", p->count);
  for (const Song *s = p->first; s; s = s->next)
    printf(" %s%s", p->now == s ? ">" : "", s->title);
  printf(" |");
  for (const Song *s = p->last; s; s = s->prev)
    printf(" %d", s->seconds);
  puts("");
}
int main(void) {
  Playlist p = {0};
  const char *names[] = {"delta", "alpha", "echo", "bravo", "charlie"};
  for (int i = 0; i < 5; i++)
    append(&p, song_new(names[i], 100 + i));
  p.now = find(&p, "echo");
  show(&p);
  up(&p, "echo");
  up(&p, "echo");
  up(&p, "echo");
  show(&p);
  drop(&p, "echo");
  show(&p);
  sort(&p);
  show(&p);
  printf("%d %d\n", up(&p, "alpha"), drop(&p, "zulu"));
  drop(&p, "delta");
  show(&p);
  clear(&p);
  show(&p);
}
