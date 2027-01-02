// The earliest arrival over a timetable of trains, with a heap of events.
// RUN: %convert %s
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct station station;
typedef struct leg {
  station *from, *to;
  int leaves, arrives;
  const char *line;
  struct leg *next;
} leg;
struct station {
  char name[16];
  leg *legs;
  int best;
  const leg *by;
  int place;
};
typedef struct {
  station **at;
  int n, cap;
} network;
typedef struct {
  station **at;
  int n;
} heap;

static station *get(network *net, const char *name) {
  for (int i = 0; i < net->n; i++)
    if (!strcmp(net->at[i]->name, name))
      return net->at[i];
  if (net->n == net->cap) {
    net->cap = net->cap ? net->cap * 2 : 2;
    net->at = realloc(net->at, net->cap * sizeof *net->at);
    if (!net->at)
      abort();
  }
  station *s = calloc(1, sizeof *s);
  if (!s)
    abort();
  strncpy(s->name, name, sizeof s->name - 1);
  return net->at[net->n++] = s;
}
static void connect(network *net, const char *line, const char *from,
                    int leaves, const char *to, int arrives) {
  leg *l = malloc(sizeof *l);
  if (!l)
    abort();
  *l = (leg){get(net, from), get(net, to), leaves, arrives, line, NULL};
  leg **at = &l->from->legs;
  while (*at && (*at)->leaves <= leaves)
    at = &(*at)->next;
  l->next = *at;
  *at = l;
}
static void swap(heap *h, int i, int j) {
  station *s = h->at[i];
  h->at[i] = h->at[j];
  h->at[j] = s;
  h->at[i]->place = i;
  h->at[j]->place = j;
}
static void up(heap *h, int i) {
  for (; i > 0 && h->at[i]->best < h->at[(i - 1) / 2]->best; i = (i - 1) / 2)
    swap(h, i, (i - 1) / 2);
}
static void down(heap *h, int i) {
  for (;;) {
    int least = i, l = 2 * i + 1, r = l + 1;
    if (l < h->n && h->at[l]->best < h->at[least]->best)
      least = l;
    if (r < h->n && h->at[r]->best < h->at[least]->best)
      least = r;
    if (least == i)
      return;
    swap(h, i, least);
    i = least;
  }
}
static station *pop(heap *h) {
  station *s = h->at[0];
  swap(h, 0, --h->n);
  s->place = -1;
  if (h->n)
    down(h, 0);
  return s;
}
static bool route(network *net, station *from, station *to, int when) {
  heap h = {malloc((net->n ? net->n : 1) * sizeof *h.at), net->n};
  if (!h.at)
    abort();
  for (int i = 0; i < net->n; i++) {
    h.at[i] = net->at[i];
    h.at[i]->place = i;
    h.at[i]->best = INT_MAX;
    h.at[i]->by = NULL;
  }
  from->best = when;
  up(&h, from->place);
  while (h.n && h.at[0]->best < INT_MAX) {
    station *s = pop(&h);
    if (s == to)
      break;
    for (const leg *l = s->legs; l; l = l->next) {
      if (l->leaves < s->best || l->arrives >= l->to->best || l->to->place < 0)
        continue;
      l->to->best = l->arrives;
      l->to->by = l;
      up(&h, l->to->place);
    }
  }
  free(h.at);
  return to->best < INT_MAX;
}
static void print(const station *s) {
  if (!s->by)
    return;
  print(s->by->from);
  printf("  %02d:%02d %s -%s-> %s %02d:%02d\n", s->by->leaves / 60,
         s->by->leaves % 60, s->by->from->name, s->by->line, s->name,
         s->by->arrives / 60, s->by->arrives % 60);
}
static void ask(network *net, const char *from, const char *to, int when) {
  station *a = get(net, from);
  station *b = get(net, to);
  printf("%s to %s after %02d:%02d:\n", from, to, when / 60, when % 60);
  if (route(net, a, b, when))
    print(b);
  else
    printf("  none today\n");
}
static void clear(network *net) {
  for (int i = 0; i < net->n; i++) {
    for (leg *l = net->at[i]->legs, *next; l; l = next) {
      next = l->next;
      free(l);
    }
    free(net->at[i]);
  }
  free(net->at);
  *net = (network){0};
}
int main(void) {
  network net = {0};
  for (int h = 8; h < 12; h++) {
    connect(&net, "ICE", "Bern", h * 60 + 2, "Basel", h * 60 + 57);
    connect(&net, "IC", "Bern", h * 60 + 32, "Zurich", h * 60 + 88);
    connect(&net, "RE", "Basel", h * 60 + 10, "Zurich", h * 60 + 75);
    connect(&net, "S8", "Zurich", h * 60 + 5, "Chur", h * 60 + 80);
  }
  connect(&net, "bus", "Chur", 700, "Arosa", 760);
  ask(&net, "Bern", "Chur", 8 * 60);
  ask(&net, "Basel", "Arosa", 9 * 60);
  ask(&net, "Basel", "Arosa", 11 * 60);
  ask(&net, "Arosa", "Bern", 0);
  clear(&net);
  printf("%d\n", net.n);
  return 0;
}
