// Objects of several kinds behind a table of functions, in one list, with
// string views, flexible arrays and typed vectors made by macros.
// RUN: %convert %s
#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define VEC(T, Name)                                                           \
  typedef struct {                                                             \
    T *data;                                                                   \
    size_t len, cap;                                                           \
  } Name;                                                                      \
  static bool Name##_push(Name *v, T x) {                                      \
    if (v->len == v->cap) {                                                    \
      size_t cap = v->cap ? 2 * v->cap : 4;                                    \
      T *data = realloc(v->data, cap * sizeof *data);                          \
      if (!data)                                                               \
        return false;                                                          \
      v->data = data;                                                          \
      v->cap = cap;                                                            \
    }                                                                          \
    v->data[v->len++] = x;                                                     \
    return true;                                                               \
  }
#define COLORS(X)                                                              \
  X(RED, 255, 0, 0) X(GREEN, 0, 255, 0) X(BLUE, 0, 0, 255) X(GRAY, 90, 90, 90)
enum color {
#define X(name, r, g, b) name,
  COLORS(X)
#undef X
      COLOR_COUNT
};
static const struct {
  const char *name;
  uint8_t r, g, b;
} colors[COLOR_COUNT] = {
#define X(name, r, g, b) [name] = {#name, r, g, b},
    COLORS(X)
#undef X
};
typedef struct {
  const char *at;
  size_t len;
} Sv;
static Sv sv_trim(Sv s) {
  while (s.len && *s.at == ' ') {
    s.at++;
    s.len--;
  }
  while (s.len && s.at[s.len - 1] == ' ')
    s.len--;
  return s;
}
static Sv sv_split(Sv *s, char by) {
  size_t i = 0;
  while (i < s->len && s->at[i] != by)
    i++;
  Sv head = {s->at, i};
  if (i < s->len)
    i++;
  s->at += i;
  s->len -= i;
  return head;
}
static bool sv_is(Sv s, const char *t) {
  return strlen(t) == s.len && memcmp(s.at, t, s.len) == 0;
}
struct shape;
struct shape_ops {
  const char *name;
  double (*area)(const struct shape *s);
  void (*scale)(struct shape *s, double by);
  void (*print)(const struct shape *s, FILE *out);
  void (*destroy)(struct shape *s);
};
struct shape {
  const struct shape_ops *ops;
  struct shape *next;
  enum color color;
};
struct circle {
  struct shape base;
  double r;
};
struct rect {
  struct shape base;
  double w, h;
};
struct poly {
  struct shape base;
  char *label;
  size_t n;
  struct {
    double x, y;
  } p[];
};
static double circle_area(const struct shape *s) {
  const struct circle *c = (const struct circle *)s;
  return 3.14159265 * c->r * c->r;
}
static void circle_scale(struct shape *s, double by) {
  ((struct circle *)s)->r *= by;
}
static void circle_print(const struct shape *s, FILE *out) {
  fprintf(out, "r=%.2f", ((const struct circle *)s)->r);
}
static void plain_destroy(struct shape *s) { free(s); }
static const struct shape_ops circle_ops = {"circle", circle_area, circle_scale,
                                            circle_print, plain_destroy};
static double rect_area(const struct shape *s) {
  const struct rect *r = (const struct rect *)s;
  return r->w * r->h;
}
static void rect_scale(struct shape *s, double by) {
  struct rect *r = (struct rect *)s;
  r->w *= by;
  r->h *= by;
}
static void rect_print(const struct shape *s, FILE *out) {
  const struct rect *r = (const struct rect *)s;
  fprintf(out, "%.2fx%.2f", r->w, r->h);
}
static const struct shape_ops rect_ops = {.name = "rect",
                                          .area = rect_area,
                                          .scale = rect_scale,
                                          .print = rect_print,
                                          .destroy = plain_destroy};
static double poly_area(const struct shape *s) {
  const struct poly *p = (const struct poly *)s;
  double sum = 0;
  for (size_t i = 0; i < p->n; i++) {
    size_t j = (i + 1) % p->n;
    sum += p->p[i].x * p->p[j].y - p->p[j].x * p->p[i].y;
  }
  return fabs(sum) / 2;
}
static void poly_scale(struct shape *s, double by) {
  struct poly *p = (struct poly *)s;
  for (size_t i = 0; i < p->n; i++) {
    p->p[i].x *= by;
    p->p[i].y *= by;
  }
}
static void poly_print(const struct shape *s, FILE *out) {
  const struct poly *p = (const struct poly *)s;
  fprintf(out, "%s:%zu", p->label ? p->label : "?", p->n);
}
static void poly_destroy(struct shape *s) {
  struct poly *p = (struct poly *)s;
  free(p->label);
  free(p);
}
static const struct shape_ops poly_ops = {"poly", poly_area, poly_scale,
                                          poly_print, poly_destroy};
VEC(double, Doubles)
static bool parse_numbers(Sv s, Doubles *out) {
  char *text = malloc(s.len + 1);
  if (!text)
    return false;
  memcpy(text, s.at, s.len);
  text[s.len] = '\0';
  bool ok = true;
  char *p = text;
  while (*p) {
    char *end;
    double v = strtod(p, &end);
    if (end == p || !Doubles_push(out, v)) {
      ok = false;
      break;
    }
    p = end;
    while (*p == ' ' || *p == ',')
      p++;
  }
  free(text);
  return ok;
}
static struct shape *shape_parse(Sv line, const char **error) {
  struct shape *made = NULL;
  Doubles d = {0};
  Sv kind = sv_trim(sv_split(&line, ' ')),
     color = sv_trim(sv_split(&line, ':'));
  enum color c = COLOR_COUNT;
  for (int i = 0; i < COLOR_COUNT; i++)
    if (sv_is(color, colors[i].name))
      c = (enum color)i;
  if (c == COLOR_COUNT) {
    *error = "no such color";
    goto out;
  }
  if (!parse_numbers(line, &d)) {
    *error = "bad number";
    goto out;
  }
  if (sv_is(kind, "circle") && d.len == 1) {
    struct circle *s = malloc(sizeof *s);
    if (!s)
      goto out;
    *s = (struct circle){{&circle_ops, NULL, c}, d.data[0]};
    made = &s->base;
  } else if (sv_is(kind, "rect") && d.len == 2) {
    struct rect *s = malloc(sizeof *s);
    if (!s)
      goto out;
    *s = (struct rect){
        .base = {.ops = &rect_ops, .color = c}, .w = d.data[0], .h = d.data[1]};
    made = &s->base;
  } else if (sv_is(kind, "poly") && d.len >= 6 && d.len % 2 == 0) {
    size_t n = d.len / 2;
    struct poly *s = calloc(1, sizeof *s + n * sizeof s->p[0]);
    if (!s)
      goto out;
    s->base.ops = &poly_ops;
    s->base.color = c;
    s->n = n;
    s->label = strdup(colors[c].name);
    for (size_t i = 0; i < n; i++) {
      s->p[i].x = d.data[2 * i];
      s->p[i].y = d.data[2 * i + 1];
    }
    made = &s->base;
  } else {
    *error = "bad shape";
  }
out:
  free(d.data);
  return made;
}
static struct shape **shapes_end(struct shape **at) {
  while (*at)
    at = &(*at)->next;
  return at;
}
static double total(const struct shape *s, enum color c) {
  double sum = 0;
  for (; s; s = s->next)
    if (s->color == c)
      sum += s->ops->area(s);
  return sum;
}
static int drop_small(struct shape **at, double under) {
  int n = 0;
  while (*at) {
    struct shape *s = *at;
    if (s->ops->area(s) < under) {
      *at = s->next;
      s->ops->destroy(s);
      n++;
    } else
      at = &s->next;
  }
  return n;
}
int main(void) {
  const char *text = "circle RED: 2\nrect  GREEN : 3, 4\npoly BLUE: 0 0 4 0 4 "
                     "3\nrect PINK: 1 1\ncircle GRAY: x\npoly RED: 1 2 3\nrect "
                     "RED: 1 0.5\ncircle GRAY: 0.25\n";
  struct shape *all = NULL;
  Sv rest = {text, strlen(text)};
  for (int n = 1; rest.len; n++) {
    const char *error = "out of memory";
    struct shape *s = shape_parse(sv_split(&rest, '\n'), &error);
    if (!s) {
      printf("%d: %s\n", n, error);
      continue;
    }
    *shapes_end(&all) = s;
  }
  for (struct shape *s = all; s; s = s->next) {
    s->ops->scale(s, 2);
    printf("%-6s %-5s ", s->ops->name, colors[s->color].name);
    s->ops->print(s, stdout);
    printf(" %.3f\n", s->ops->area(s));
  }
  for (int c = 0; c < COLOR_COUNT; c++)
    printf("%s %.2f #%02x%02x%02x\n", colors[c].name, total(all, (enum color)c),
           colors[c].r, colors[c].g, colors[c].b);
  printf("dropped %d\n", drop_small(&all, 5));
  while (all) {
    struct shape *next = all->next;
    printf("%s ", all->ops->name);
    all->ops->destroy(all);
    all = next;
  }
  putchar('\n');
  return 0;
}
