// Modules with ports in a list, wired to each other, where a module takes
// its wires along.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct module;
struct wire {
  struct module *from, *to;
  int out, in;
  struct wire *next;
};
struct module {
  char *name;
  float (*run)(struct module *self, const float *in, int n);
  float state, last;
  int n_in;
  struct module *next;
};
struct rack {
  struct module *modules;
  struct wire *wires;
};

static float osc(struct module *self, const float *in, int n) {
  (void)n;
  self->state += 0.25f + in[0];
  if (self->state >= 1)
    self->state -= 1;
  return self->state * 2 - 1;
}
static float gain(struct module *self, const float *in, int n) {
  (void)self;
  (void)n;
  return in[0] * (in[1] + 0.5f);
}
static float sum(struct module *self, const float *in, int n) {
  (void)self;
  float s = 0;
  for (int i = 0; i < n; i++)
    s += in[i];
  return s;
}
static struct module *
rack_add(struct rack *r, const char *name,
         float (*run)(struct module *, const float *, int), int n_in) {
  struct module *m = calloc(1, sizeof(struct module));
  if (!m)
    return NULL;
  if (!(m->name = strdup(name))) {
    free(m);
    return NULL;
  }
  m->run = run;
  m->n_in = n_in;
  struct module **end = &r->modules;
  while (*end)
    end = &(*end)->next;
  return *end = m;
}
static struct module *rack_find(struct rack *r, const char *name) {
  struct module *m = r->modules;
  while (m && strcmp(m->name, name))
    m = m->next;
  return m;
}
static bool rack_wire(struct rack *r, const char *from, const char *to,
                      int in) {
  struct module *a = rack_find(r, from), *b = rack_find(r, to);
  if (!a || !b || in >= b->n_in)
    return false;
  for (struct wire *w = r->wires; w; w = w->next)
    if (w->to == b && w->in == in) {
      w->from = a;
      return true;
    }
  struct wire *w = malloc(sizeof *w);
  if (!w)
    return false;
  *w = (struct wire){.from = a, .to = b, .in = in, .next = r->wires};
  r->wires = w;
  return true;
}
static int rack_remove(struct rack *r, const char *name) {
  struct module *m = rack_find(r, name);
  if (!m)
    return -1;
  int n = 0;
  for (struct wire **at = &r->wires; *at;) {
    struct wire *w = *at;
    if (w->from == m || w->to == m) {
      *at = w->next;
      free(w);
      n++;
    } else {
      at = &w->next;
    }
  }
  struct module **at = &r->modules;
  while (*at != m)
    at = &(*at)->next;
  *at = m->next;
  free(m->name);
  free(m);
  return n;
}
static void rack_tick(struct rack *r) {
  for (struct module *m = r->modules; m; m = m->next) {
    float in[4] = {0};
    for (const struct wire *w = r->wires; w; w = w->next)
      if (w->to == m)
        in[w->in] += w->from->last;
    m->last = m->run(m, in, m->n_in);
  }
}
static void rack_clear(struct rack *r) {
  struct wire *w = r->wires;
  while (w) {
    struct wire *dead = w;
    w = w->next;
    free(dead);
  }
  r->wires = NULL;
  while (r->modules) {
    struct module *m = r->modules;
    r->modules = m->next;
    free(m->name);
    free(m);
  }
}

int main(void) {
  struct rack r = {0};
  rack_add(&r, "slow", osc, 1);
  rack_add(&r, "fast", osc, 1);
  rack_add(&r, "amp", gain, 2);
  rack_add(&r, "out", sum, 2);
  printf("%d%d%d%d%d\n", rack_wire(&r, "slow", "amp", 0),
         rack_wire(&r, "fast", "amp", 1), rack_wire(&r, "amp", "out", 0),
         rack_wire(&r, "slow", "out", 1), rack_wire(&r, "out", "slow", 7));
  for (int i = 0; i < 4; i++) {
    rack_tick(&r);
    const struct module *out = rack_find(&r, "out");
    printf("%.3f ", out ? out->last : 0.0f);
  }
  printf("| gone %d ", rack_remove(&r, "amp"));
  printf("%d\n", rack_remove(&r, "amp"));
  rack_tick(&r);
  const struct module *out = rack_find(&r, "out");
  printf("%.3f\n", out ? out->last : 0.0f);
  rack_clear(&r);
  return 0;
}
