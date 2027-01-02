// A suffix automaton with arena-less nodes, substring queries, longest
// common * substring, and occurrence counts.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef struct {
  int len, link;
  int next[26];
  long count;
  bool clone;
} State;
typedef struct {
  State *states;
  int used, size, last;
} Automaton;
static int state(Automaton *a, int len) {
  if (a->used == a->size) {
    a->size = a->size ? a->size * 2 : 8;
    State *s = realloc(a->states, sizeof *s * (size_t)a->size);
    if (!s) {
      perror("realloc");
      exit(1);
    }
    a->states = s;
  }
  State *s = &a->states[a->used];
  memset(s, 0, sizeof *s);
  for (int i = 0; i < 26; i++)
    s->next[i] = -1;
  s->len = len;
  s->link = -1;
  return a->used++;
}
static void extend(Automaton *a, int c) {
  int cur = state(a, a->states[a->last].len + 1);
  a->states[cur].count = 1;
  int p = a->last;
  for (; p >= 0 && a->states[p].next[c] < 0; p = a->states[p].link)
    a->states[p].next[c] = cur;
  if (p < 0)
    a->states[cur].link = 0;
  else {
    int q = a->states[p].next[c];
    if (a->states[p].len + 1 == a->states[q].len)
      a->states[cur].link = q;
    else {
      int clone = state(a, a->states[p].len + 1);
      State *to = &a->states[clone];
      const State *from = &a->states[q];
      memcpy(to->next, from->next, sizeof to->next);
      to->link = from->link;
      to->clone = true;
      for (; p >= 0 && a->states[p].next[c] == q; p = a->states[p].link)
        a->states[p].next[c] = clone;
      a->states[q].link = a->states[cur].link = clone;
    }
  }
  a->last = cur;
}
static int by_length(const void *x, const void *y) {
  const State *const *a = x, *const *b = y;
  return (*b)->len - (*a)->len;
}
static void finish(Automaton *a) {
  State **order = malloc(sizeof *order * (size_t)a->used);
  if (!order)
    exit(1);
  for (int i = 0; i < a->used; i++)
    order[i] = &a->states[i];
  qsort(order, (size_t)a->used, sizeof *order, by_length);
  for (int i = 0; i < a->used; i++)
    if (order[i]->link >= 0)
      a->states[order[i]->link].count += order[i]->count;
  free(order);
}
static long occurrences(const Automaton *a, const char *s) {
  int at = 0;
  for (; *s; s++) {
    if (*s < 'a' || *s > 'z')
      return 0;
    at = a->states[at].next[*s - 'a'];
    if (at < 0)
      return 0;
  }
  return a->states[at].count;
}
static char *common(const Automaton *a, const char *t) {
  int at = 0, len = 0, best = 0, end = 0;
  for (int i = 0; t[i]; i++) {
    int c = t[i] - 'a';
    while (at && a->states[at].next[c] < 0) {
      at = a->states[at].link;
      len = a->states[at].len;
    }
    if (a->states[at].next[c] >= 0) {
      at = a->states[at].next[c];
      len++;
    }
    if (len > best) {
      best = len;
      end = i + 1;
    }
  }
  char *out = malloc((size_t)best + 1);
  if (!out)
    exit(1);
  memcpy(out, t + end - best, (size_t)best);
  out[best] = '\0';
  return out;
}
int main(void) {
  Automaton a = {0};
  a.last = state(&a, 0);
  for (const char *s = "mississippiandmissouri"; *s; s++)
    extend(&a, *s - 'a');
  finish(&a);
  printf("%d states\n", a.used);
  const char *q[] = {"iss", "miss", "ss", "x", "i", "sourian"};
  for (size_t i = 0; i < sizeof q / sizeof q[0]; i++)
    printf("%s: %ld\n", q[i], occurrences(&a, q[i]));
  char *c = common(&a, "themissingpippin");
  printf("common: %s\n", c);
  free(c);
  free(a.states);
}
