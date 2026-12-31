// A table that owns airports which routes refer to, a heap of values, and a
// path as a list.
// RUN: %convert %s
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct route {
  struct airport *to;
  int cost;
};

struct airport {
  char *code;
  struct route *routes;
  int count, capacity;
  int best;
  struct airport *via;
  bool done;
};

struct atlas {
  struct airport **airports;
  int count, capacity;
};

struct step {
  const struct airport *at;
  struct step *next;
};

struct candidate {
  int cost;
  struct airport *at;
};

struct heap {
  struct candidate *items;
  int count, capacity;
};

static bool heap_push(struct heap *h, struct candidate c) {
  if (h->count == h->capacity) {
    int capacity = h->capacity ? h->capacity * 2 : 8;
    struct candidate *items =
        realloc(h->items, (size_t)capacity * sizeof *items);
    if (!items)
      return false;
    h->items = items;
    h->capacity = capacity;
  }
  int i = h->count++;
  while (i > 0 && h->items[(i - 1) / 2].cost > c.cost) {
    h->items[i] = h->items[(i - 1) / 2];
    i = (i - 1) / 2;
  }
  h->items[i] = c;
  return true;
}

static struct candidate heap_pop(struct heap *h) {
  struct candidate top = h->items[0], last = h->items[--h->count];
  int i = 0;
  for (;;) {
    int child = 2 * i + 1;
    if (child >= h->count)
      break;
    if (child + 1 < h->count && h->items[child + 1].cost < h->items[child].cost)
      child++;
    if (last.cost <= h->items[child].cost)
      break;
    h->items[i] = h->items[child];
    i = child;
  }
  h->items[i] = last;
  return top;
}

static struct airport *airport(struct atlas *a, const char *code) {
  for (int i = 0; i < a->count; i++)
    if (strcmp(a->airports[i]->code, code) == 0)
      return a->airports[i];
  if (a->count == a->capacity) {
    int capacity = a->capacity ? 2 * a->capacity : 4;
    struct airport **airports =
        realloc(a->airports, (size_t)capacity * sizeof *airports);
    if (!airports)
      return NULL;
    a->airports = airports;
    a->capacity = capacity;
  }
  struct airport *made = calloc(1, sizeof *made);
  if (!made)
    return NULL;
  made->code = strdup(code);
  if (!made->code) {
    free(made);
    return NULL;
  }
  return a->airports[a->count++] = made;
}

static bool connect(struct airport *from, struct airport *to, int cost) {
  if (!from || !to)
    return false;
  for (int i = 0; i < from->count; i++)
    if (from->routes[i].to == to) {
      if (cost < from->routes[i].cost)
        from->routes[i].cost = cost;
      return true;
    }
  if (from->count == from->capacity) {
    int capacity = from->capacity ? 2 * from->capacity : 2;
    struct route *routes =
        realloc(from->routes, (size_t)capacity * sizeof *routes);
    if (!routes)
      return false;
    from->routes = routes;
    from->capacity = capacity;
  }
  from->routes[from->count++] = (struct route){.to = to, .cost = cost};
  return true;
}

static struct step *plan(struct atlas *a, struct airport *from,
                         struct airport *to, int *cost) {
  for (int i = 0; i < a->count; i++) {
    a->airports[i]->best = INT_MAX;
    a->airports[i]->via = NULL;
    a->airports[i]->done = false;
  }
  struct heap h = {0};
  from->best = 0;
  heap_push(&h, (struct candidate){.cost = 0, .at = from});
  while (h.count > 0) {
    struct candidate c = heap_pop(&h);
    if (c.at->done)
      continue;
    c.at->done = true;
    if (c.at == to)
      break;
    for (int i = 0; i < c.at->count; i++) {
      const struct route *r = &c.at->routes[i];
      int total = c.cost + r->cost;
      if (total < r->to->best) {
        r->to->best = total;
        r->to->via = c.at;
        heap_push(&h, (struct candidate){.cost = total, .at = r->to});
      }
    }
  }
  free(h.items);
  *cost = to->best;
  struct step *path = NULL;
  if (to->best == INT_MAX)
    return NULL;
  for (struct airport *at = to; at; at = at->via) {
    struct step *s = malloc(sizeof *s);
    if (!s)
      break;
    s->at = at;
    s->next = path;
    path = s;
  }
  return path;
}

static void step_free(struct step *s) {
  while (s) {
    struct step *next = s->next;
    free(s);
    s = next;
  }
}

static void close_airport(struct atlas *a, const char *code) {
  for (int i = 0; i < a->count; i++) {
    struct airport *gone = a->airports[i];
    if (strcmp(gone->code, code) != 0)
      continue;
    for (int j = 0; j < a->count; j++) {
      struct airport *other = a->airports[j];
      int kept = 0;
      for (int k = 0; k < other->count; k++)
        if (other->routes[k].to != gone)
          other->routes[kept++] = other->routes[k];
      other->count = kept;
    }
    a->airports[i] = a->airports[--a->count];
    free(gone->routes);
    free(gone->code);
    free(gone);
    return;
  }
}

static void atlas_free(struct atlas *a) {
  for (int i = 0; i < a->count; i++) {
    free(a->airports[i]->routes);
    free(a->airports[i]->code);
    free(a->airports[i]);
  }
  free(a->airports);
}

static void report(struct atlas *a, const char *from, const char *to) {
  struct airport *x = airport(a, from), *y = airport(a, to);
  if (!x || !y)
    return;
  int cost;
  struct step *path = plan(a, x, y, &cost);
  if (!path) {
    printf("%s to %s: no way\n", from, to);
    return;
  }
  printf("%s to %s: %d,", from, to, cost);
  for (const struct step *s = path; s; s = s->next)
    printf(" %s", s->at->code);
  printf("\n");
  step_free(path);
}

int main(void) {
  static const struct {
    const char *from, *to;
    int cost;
  } table[] = {{"OSL", "CPH", 90},  {"CPH", "FRA", 110}, {"OSL", "FRA", 260},
               {"FRA", "LIS", 220}, {"CPH", "LIS", 400}, {"LIS", "GIG", 700},
               {"OSL", "CPH", 80}};
  struct atlas a = {0};
  for (size_t i = 0; i < sizeof table / sizeof *table; i++) {
    struct airport *from = airport(&a, table[i].from);
    struct airport *to = airport(&a, table[i].to);
    connect(from, to, table[i].cost);
    connect(to, from, table[i].cost + 5);
  }
  report(&a, "OSL", "GIG");
  report(&a, "GIG", "OSL");
  close_airport(&a, "CPH");
  report(&a, "OSL", "GIG");
  close_airport(&a, "FRA");
  report(&a, "OSL", "GIG");
  report(&a, "OSL", "OSL");
  printf("%d airports\n", a.count);
  atlas_free(&a);
  return 0;
}
