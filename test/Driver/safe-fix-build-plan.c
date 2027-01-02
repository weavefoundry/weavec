// Targets that depend on each other: one is taken out of its list, told to
// those beside it in another file, and released (RFC 0061, amendment 104)
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/deps.c %t/main.c %t/plan.c %t/read.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/deps.h --check-prefix=DEPS_H
// RUN: FileCheck %s --input-file=%t/plan.c --check-prefix=PLAN_C
// RUN: %weavec_cc -O1 -fno-weavec %t/deps.c %t/main.c %t/plan.c %t/read.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/deps.c %t/main.c %t/plan.c %t/read.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}main.o: cc -c main.c{{$}}
// OUT-NEXT: {{^}}util.o: cc -c util.c{{$}}
// OUT-NEXT: {{^}}app: cc -o app main.o util.o{{$}}
// OUT-NEXT: {{^}}app: strip app{{$}}
// OUT-NEXT: {{^}}6 of 6, 4 commands, fine{{$}}
// OUT-NEXT: {{^}}main.o: cc -c main.c{{$}}
// OUT-NEXT: {{^}}util.o: cc -c util.c{{$}}
// OUT-NEXT: {{^}}4 of 6, 2 commands, failed: util.o{{$}}
// OUT-NEXT: {{^}}without util.h: 1{{$}}
// OUT-NEXT: {{^}}main.o: cc -c main.c{{$}}
// OUT-NEXT: {{^}}util.o: cc -c util.c{{$}}
// OUT-NEXT: {{^}}app: cc -o app main.o util.o{{$}}
// OUT-NEXT: {{^}}app: strip app{{$}}
// OUT-NEXT: {{^}}5 of 5, 4 commands, fine{{$}}
// OUT-NEXT: {{^}}without main.o: 1{{$}}
// OUT-NEXT: {{^}}util.o: cc -c util.c{{$}}
// OUT-NEXT: {{^}}app: cc -o app main.o util.o{{$}}
// OUT-NEXT: {{^}}app: strip app{{$}}
// OUT-NEXT: {{^}}5 of 5, 3 commands, fine{{$}}
// OUT-NEXT: {{^}}cycle: a{{$}}
// OUT-NEXT: {{^}}cannot read it{{$}}
// PLAN_C: *at = t->next;
// PLAN_C-NEXT: t->next = NULL;
// DEPS_H: bool deps_add(deps *d, target *WEAVEC_ESCAPES t);
//--- deps.h
#ifndef DEPS_H
#define DEPS_H
#include "plan.h"
bool deps_add(deps *d, target *t);
void deps_remove(deps *d, const target *t);
void deps_free(deps *d);
#endif
//--- plan.h
#ifndef PLAN_H
#define PLAN_H
#include <stdbool.h>
#include <stddef.h>
/* Targets with dependencies, built in the right order. */
enum state { WAITING, VISITING, READY, DONE, FAILED };
struct target;
typedef struct deps {
  struct target **items;
  size_t n, cap;
} deps;
typedef struct target {
  char *name;
  char **commands;
  size_t n_commands;
  deps needs, needed_by;
  size_t left;
  enum state state;
  struct target *next_ready;
  struct target *next; /* in its bucket */
} target;
enum { BUCKETS = 16 };
typedef struct plan {
  target *buckets[BUCKETS];
  size_t count;
  target *ready, *last_ready;
  char *error;
} plan;
plan *plan_new(void);
void plan_free(plan *p);
target *plan_target(plan *p, const char *name);
bool target_command(target *t, const char *command);
bool target_needs(target *t, target *other);
bool plan_remove(plan *p, const char *name);
bool plan_check(plan *p);
typedef bool (*runner)(void *context, const target *t, const char *command);
size_t plan_run(plan *p, runner run, void *context);
plan *plan_read(const char *text);
#endif
//--- deps.c
#include "deps.h"
#include <stdlib.h>
#include <string.h>
bool deps_add(deps *d, target *t) {
  for (size_t i = 0; i < d->n; i++)
    if (d->items[i] == t)
      return true;
  if (d->n == d->cap) {
    size_t cap = d->cap ? d->cap * 2 : 4;
    target **more = realloc(d->items, cap * sizeof *more);
    if (!more)
      return false;
    d->items = more;
    d->cap = cap;
  }
  d->items[d->n++] = t;
  return true;
}
void deps_remove(deps *d, const target *t) {
  size_t to = 0;
  for (size_t i = 0; i < d->n; i++)
    if (d->items[i] != t)
      d->items[to++] = d->items[i];
  d->n = to;
}
void deps_free(deps *d) {
  free(d->items);
  *d = (deps){0};
}
//--- main.c
#include "plan.h"
#include <stdio.h>
#include <string.h>
struct log {
  int ran;
  const char *bad;
};
static bool run(void *context, const target *t, const char *command) {
  struct log *log = context;
  log->ran++;
  printf("%s: %s\n", t->name, command);
  return !log->bad || !strstr(command, log->bad);
}
static void build(const char *text, const char *bad, const char *without) {
  plan *p = plan_read(text);
  if (!p) {
    printf("cannot read it\n");
    return;
  }
  if (without)
    printf("without %s: %d\n", without, plan_remove(p, without));
  struct log log = {0, bad};
  if (!plan_check(p))
    printf("%s\n", p->error);
  else {
    size_t done = plan_run(p, run, &log);
    printf("%zu of %zu, %d commands, %s\n", done, p->count, log.ran,
           p->error ? p->error : "fine");
  }
  plan_free(p);
}
int main(void) {
  const char *text =
      "app: main.o util.o\n  cc -o app main.o util.o\n  strip app\n"
      "main.o: main.c util.h\n  cc -c main.c\n"
      "util.o: util.c util.h\n  cc -c util.c\n\n";
  build(text, NULL, NULL);
  build(text, "util.c", NULL);
  build(text, NULL, "util.h");
  build(text, NULL, "main.o");
  build("a: b\nb: c\nc: a\n", NULL, NULL);
  build("  what\n", NULL, NULL);
  return 0;
}
//--- plan.c
#include "plan.h"
#include "deps.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static size_t hash(const char *s) {
  size_t h = 5381;
  while (*s)
    h = h * 33 ^ (unsigned char)*s++;
  return h % BUCKETS;
}
plan *plan_new(void) { return calloc(1, sizeof(plan)); }
static void target_free(target *t) {
  for (size_t i = 0; i < t->n_commands; i++)
    free(t->commands[i]);
  free(t->commands);
  deps_free(&t->needs);
  deps_free(&t->needed_by);
  free(t->name);
  free(t);
}
void plan_free(plan *p) {
  if (!p)
    return;
  for (size_t i = 0; i < BUCKETS; i++)
    while (p->buckets[i]) {
      target *t = p->buckets[i];
      p->buckets[i] = t->next;
      target_free(t);
    }
  free(p->error);
  free(p);
}
target *plan_target(plan *p, const char *name) {
  target **at = &p->buckets[hash(name)];
  for (; *at; at = &(*at)->next)
    if (strcmp((*at)->name, name) == 0)
      return *at;
  target *t = calloc(1, sizeof *t);
  if (!t)
    return NULL;
  t->name = strdup(name);
  if (!t->name) {
    free(t);
    return NULL;
  }
  *at = t;
  p->count++;
  return t;
}
bool target_command(target *t, const char *command) {
  char *copy = strdup(command);
  char **more = realloc(t->commands, (t->n_commands + 1) * sizeof *more);
  if (more)
    t->commands = more;
  if (!copy || !more) {
    free(copy);
    return false;
  }
  t->commands[t->n_commands++] = copy;
  return true;
}
bool target_needs(target *t, target *other) {
  return deps_add(&t->needs, other) && deps_add(&other->needed_by, t);
}
bool plan_remove(plan *p, const char *name) {
  target **at = &p->buckets[hash(name)];
  while (*at && strcmp((*at)->name, name) != 0)
    at = &(*at)->next;
  if (!*at)
    return false;
  target *t = *at;
  *at = t->next;
  for (size_t i = 0; i < t->needs.n; i++)
    deps_remove(&t->needs.items[i]->needed_by, t);
  for (size_t i = 0; i < t->needed_by.n; i++)
    deps_remove(&t->needed_by.items[i]->needs, t);
  target_free(t);
  p->count--;
  return true;
}
static void complain(plan *p, const char *what, const char *name) {
  size_t size = strlen(what) + strlen(name) + 3;
  char *text = malloc(size);
  if (text)
    snprintf(text, size, "%s: %s", what, name);
  free(p->error);
  p->error = text;
}
static bool visit(plan *p, target *t) {
  if (t->state == READY)
    return true;
  if (t->state == VISITING) {
    complain(p, "cycle", t->name);
    return false;
  }
  t->state = VISITING;
  for (size_t i = 0; i < t->needs.n; i++)
    if (!visit(p, t->needs.items[i]))
      return false;
  t->state = READY;
  return true;
}
bool plan_check(plan *p) {
  for (size_t i = 0; i < BUCKETS; i++)
    for (target *t = p->buckets[i]; t; t = t->next)
      if (!visit(p, t))
        return false;
  return true;
}
static void push(plan *p, target *t) {
  t->next_ready = NULL;
  if (p->last_ready)
    p->last_ready->next_ready = t;
  else
    p->ready = t;
  p->last_ready = t;
}
static target *pop(plan *p) {
  target *t = p->ready;
  if (t) {
    p->ready = t->next_ready;
    if (!p->ready)
      p->last_ready = NULL;
  }
  return t;
}
size_t plan_run(plan *p, runner run, void *context) {
  size_t done = 0;
  for (size_t i = 0; i < BUCKETS; i++)
    for (target *t = p->buckets[i]; t; t = t->next) {
      t->left = t->needs.n;
      t->state = WAITING;
      if (t->left == 0)
        push(p, t);
    }
  target *t;
  while ((t = pop(p))) {
    bool ok = true;
    for (size_t i = 0; ok && i < t->n_commands; i++)
      ok = run(context, t, t->commands[i]);
    t->state = ok ? DONE : FAILED;
    if (!ok) {
      complain(p, "failed", t->name);
      continue;
    }
    done++;
    for (size_t i = 0; i < t->needed_by.n; i++) {
      target *next = t->needed_by.items[i];
      if (--next->left == 0)
        push(p, next);
    }
  }
  return done;
}
//--- read.c
#include "plan.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
static char *trim(char *s) {
  while (isspace((unsigned char)*s))
    s++;
  char *end = s + strlen(s);
  while (end > s && isspace((unsigned char)end[-1]))
    end--;
  *end = 0;
  return s;
}
static bool line(plan *p, target **current, char *text) {
  if (text[0] == ' ' || text[0] == '\t') {
    char *command = trim(text);
    return !*command || (*current && target_command(*current, command));
  }
  char *colon = strchr(text, ':');
  if (!colon)
    return *trim(text) == 0;
  *colon = 0;
  *current = plan_target(p, trim(text));
  if (!*current)
    return false;
  char *save = NULL;
  for (char *name = strtok_r(colon + 1, " \t", &save); name;
       name = strtok_r(NULL, " \t", &save)) {
    target *other = plan_target(p, name);
    if (!other || !target_needs(*current, other))
      return false;
  }
  return true;
}
plan *plan_read(const char *text) {
  plan *p = plan_new();
  char *copy = strdup(text);
  target *current = NULL;
  bool ok = p && copy;
  char *at = copy;
  while (ok && at) {
    char *end = strchr(at, '\n');
    if (end)
      *end++ = 0;
    ok = line(p, &current, at);
    at = end;
  }
  free(copy);
  if (!ok) {
    plan_free(p);
    return NULL;
  }
  return p;
}
