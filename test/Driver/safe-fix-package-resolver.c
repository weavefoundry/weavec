// A package resolver whose vectors own void pointers and release them with
// a function (RFC 0061, amendment 106; RFC 0066, amendment 11).
// RUN: rm -rf %t && split-file %s %t
// RUN: %weavec_cc -O1 %t/main.c %t/package.c %t/registry.c %t/resolve.c %t/vec.c -o %t/before && %t/before | FileCheck %s --check-prefix=OUT
// RUN: cd %t && env WEAVEC_CACHE_DIR=%t/cache %weavec fix . | FileCheck %s --check-prefix=FIX
// RUN: FileCheck %s --input-file=%t/package.h --check-prefix=PACKAGE_H
// RUN: FileCheck %s --input-file=%t/vec.h --check-prefix=VEC_H
// RUN: %weavec_cc -O1 -fno-weavec %t/main.c %t/package.c %t/registry.c %t/resolve.c %t/vec.c -o %t/plain && %t/plain | FileCheck %s --check-prefix=OUT
// RUN: %weavec_cc -O1 -fweavec-safe %t/main.c %t/package.c %t/registry.c %t/resolve.c %t/vec.c -o %t/after && %t/after | FileCheck %s --check-prefix=OUT
// FIX: errors before, 0 after
// OUT: {{^}}app: draw@4.4.4 ui@2.0.0 log@0.3.1 net@1.2.5 app@1.0.0{{$}}
// OUT-NEXT: {{^}}net: log@0.3.1 net@1.2.5{{$}}
// OUT-NEXT: {{^}}error: 'old' needs it: 'app' needs it: 'net' is needed in two versions{{$}}
// OUT-NEXT: {{^}}error: 'lost' needs it: nothing provides 'nowhere'{{$}}
// OUT-NEXT: {{^}}error: line 1: 'more' needs a bad version 'x'{{$}}
// OUT-NEXT: {{^}}error: line 2: no version in 'broken'{{$}}
// OUT-NEXT: {{^}}error: nothing provides 'app'{{$}}
// OUT-NEXT: {{^}}10 packages{{$}}
// VEC_H: void *WEAVEC_OWNED *WEAVEC_OWNED items;
// VEC_H: void (*release)(void *WEAVEC_OWNED item);
// VEC_H: void vec_init(vec *v, void (*release)(void *WEAVEC_OWNED item));
// VEC_H: bool vec_push(vec *v, void *WEAVEC_OWNED_IF(return) item);
// VEC_H: void *vec_at(const vec *v WEAVEC_LIFETIMEBOUND, size_t i);
// VEC_H: void vec_done(vec *WEAVEC_DROPS v);
// PACKAGE_H: const package *registry_best(const registry *r WEAVEC_LIFETIMEBOUND,
//--- package.h
#ifndef PACKAGE_H
#define PACKAGE_H
#include "vec.h"
typedef struct version {
  int major, minor, patch;
} version;
typedef struct need {
  char *name;
  version least;
  bool exact;
} need;
typedef struct package {
  char *name;
  version at;
  vec needs;
} package;
typedef struct error {
  char *message;
  struct error *cause;
} error;
typedef struct registry {
  vec packages;
} registry;
typedef struct lock {
  char *name;
  const package *chosen;
  struct lock *next;
} lock;
error *error_new(const char *format, const char *a, const char *b);
error *error_wrap(error *cause, const char *format, const char *a,
                  const char *b);
void error_free(error *e);
bool version_parse(const char *text, version *out);
int version_compare(version a, version b);
package *package_new(const char *name, version at);
void package_free(void *p);
bool package_needs(package *p, const char *name, version least, bool exact);
void registry_init(registry *r);
void registry_done(registry *r);
error *registry_load(registry *r, const char *text);
const package *registry_best(const registry *r, const need *n);
error *resolve(const registry *r, const char *root, lock **out);
void lock_free(lock *l);
#endif
//--- vec.h
#ifndef VEC_H
#define VEC_H
#include <stdbool.h>
#include <stddef.h>
/* A vector of pointers, which it releases with `release` if it has one. */
typedef struct vec {
  void **items;
  size_t len, cap;
  void (*release)(void *item);
} vec;
void vec_init(vec *v, void (*release)(void *item));
bool vec_push(vec *v, void *item);
void *vec_at(const vec *v, size_t i);
void vec_remove(vec *v, size_t i);
void vec_done(vec *v);
#endif
//--- main.c
#include "package.h"
#include <stdio.h>
static void report(const error *e) {
  for (const char *sep = "error: "; e; e = e->cause, sep = ": ")
    printf("%s%s", sep, e->message);
  printf("\n");
}
static void try(const registry *r, const char *root) {
  lock *locks = NULL;
  error *e = resolve(r, root, &locks);
  if (e) {
    report(e);
    error_free(e);
    return;
  }
  printf("%s:", root);
  for (const lock *l = locks; l; l = l->next)
    printf(" %s@%d.%d.%d", l->name, l->chosen->at.major, l->chosen->at.minor,
           l->chosen->at.patch);
  printf("\n");
  lock_free(locks);
}
int main(void) {
  registry r;
  registry_init(&r);
  error *e = registry_load(&r, "app 1.0.0: net>=1.1 ui=2.0.0\n"
                               "net 1.0.0:\n"
                               "net 1.2.5: log>=0.1\n"
                               "ui 2.0.0: log>=0.3 draw\n"
                               "ui 2.1.0: draw>=9\n"
                               "log 0.3.1:\n"
                               "log 0.2.0\n"
                               "draw 4.4.4: app\n"
                               "old 1.0.0: net=1.0.0 app\n"
                               "lost 1.0.0: nowhere");
  if (e) {
    report(e);
    error_free(e);
  }
  try(&r, "app");
  try(&r, "net");
  try(&r, "old");
  try(&r, "lost");
  e = registry_load(&r, "more 1.0: app>=x");
  report(e);
  error_free(e);
  e = registry_load(&r, "none 1.0.0\nbroken");
  report(e);
  error_free(e);
  vec_remove(&r.packages, 0);
  try(&r, "app");
  printf("%zu packages\n", r.packages.len);
  registry_done(&r);
  return 0;
}
//--- package.c
#include "package.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
error *error_new(const char *format, const char *a, const char *b) {
  error *e = calloc(1, sizeof *e);
  if (!e)
    abort();
  size_t n = strlen(format) + strlen(a) + strlen(b) + 1;
  e->message = malloc(n);
  if (!e->message)
    abort();
  char *to = e->message;
  const char *args[] = {a, b};
  int next = 0;
  for (const char *c = format; *c; c++) {
    if (*c == '%' && next < 2) {
      size_t len = strlen(args[next]);
      memcpy(to, args[next++], len);
      to += len;
    } else {
      *to++ = *c;
    }
  }
  *to = '\0';
  return e;
}
error *error_wrap(error *cause, const char *format, const char *a,
                  const char *b) {
  error *e = error_new(format, a, b);
  e->cause = cause;
  return e;
}
void error_free(error *e) {
  while (e) {
    error *cause = e->cause;
    free(e->message);
    free(e);
    e = cause;
  }
}
bool version_parse(const char *text, version *out) {
  version v = {0, 0, 0};
  int got = sscanf(text, "%d.%d.%d", &v.major, &v.minor, &v.patch);
  if (got < 1)
    return false;
  *out = v;
  return true;
}
int version_compare(version a, version b) {
  if (a.major != b.major)
    return a.major < b.major ? -1 : 1;
  if (a.minor != b.minor)
    return a.minor < b.minor ? -1 : 1;
  return (a.patch > b.patch) - (a.patch < b.patch);
}
static void need_free(void *p) {
  need *n = p;
  if (n)
    free(n->name);
  free(n);
}
package *package_new(const char *name, version at) {
  package *p = malloc(sizeof *p);
  if (!p)
    return NULL;
  p->name = strdup(name);
  p->at = at;
  vec_init(&p->needs, need_free);
  if (!p->name) {
    package_free(p);
    return NULL;
  }
  return p;
}
void package_free(void *p) {
  package *self = p;
  if (!self)
    return;
  vec_done(&self->needs);
  free(self->name);
  free(self);
}
bool package_needs(package *p, const char *name, version least, bool exact) {
  need *n = malloc(sizeof *n);
  if (!n)
    return false;
  n->name = strdup(name);
  n->least = least;
  n->exact = exact;
  if (!n->name || !vec_push(&p->needs, n)) {
    need_free(n);
    return false;
  }
  return true;
}
//--- registry.c
#include "package.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void registry_init(registry *r) { vec_init(&r->packages, package_free); }
void registry_done(registry *r) { vec_done(&r->packages); }
/* `name 1.2.3: other>=1.0 third=2.1.0` */
static error *load_line(registry *r, char *line) {
  char *colon = strchr(line, ':');
  if (colon)
    *colon++ = '\0';
  char *space = strchr(line, ' ');
  if (!space)
    return error_new("no version in '%'%", line, "");
  *space++ = '\0';
  version at;
  if (!version_parse(space, &at))
    return error_new("bad version '%' of '%'", space, line);
  package *p = package_new(line, at);
  if (!p)
    return error_new("out of memory%%", "", "");
  char *save = NULL;
  for (char *word = colon ? strtok_r(colon, " ", &save) : NULL; word;
       word = strtok_r(NULL, " ", &save)) {
    char *op = strpbrk(word, ">=");
    bool exact = op && *op == '=';
    version least = {0, 0, 0};
    if (op) {
      char *number = op + (exact ? 1 : 2);
      *op = '\0';
      if (!version_parse(number, &least)) {
        error *e = error_new("'%' needs a bad version '%'", line, number);
        package_free(p);
        return e;
      }
    }
    if (!package_needs(p, word, least, exact)) {
      package_free(p);
      return error_new("out of memory%%", "", "");
    }
  }
  if (!vec_push(&r->packages, p)) {
    package_free(p);
    return error_new("out of memory%%", "", "");
  }
  return NULL;
}
error *registry_load(registry *r, const char *text) {
  char *copy = strdup(text);
  if (!copy)
    return error_new("out of memory%%", "", "");
  error *e = NULL;
  int number = 1;
  char *save = NULL;
  for (char *line = strtok_r(copy, "\n", &save); line;
       line = strtok_r(NULL, "\n", &save), number++) {
    e = load_line(r, line);
    if (e) {
      char at[32];
      snprintf(at, sizeof at, "%d", number);
      e = error_wrap(e, "line %%", at, "");
      break;
    }
  }
  free(copy);
  return e;
}
const package *registry_best(const registry *r, const need *n) {
  const package *best = NULL;
  for (size_t i = 0; i < r->packages.len; i++) {
    const package *p = vec_at(&r->packages, i);
    if (strcmp(p->name, n->name) != 0)
      continue;
    int order = version_compare(p->at, n->least);
    if (n->exact ? order != 0 : order < 0)
      continue;
    if (!best || version_compare(p->at, best->at) > 0)
      best = p;
  }
  return best;
}
//--- resolve.c
#include "package.h"
#include <stdlib.h>
#include <string.h>
void lock_free(lock *l) {
  while (l) {
    lock *next = l->next;
    free(l->name);
    free(l);
    l = next;
  }
}
static lock *find(lock *l, const char *name) {
  for (; l; l = l->next)
    if (strcmp(l->name, name) == 0)
      return l;
  return NULL;
}
static error *visit(const registry *r, const need *n, lock **locks) {
  lock *known = find(*locks, n->name);
  if (known) {
    int order = version_compare(known->chosen->at, n->least);
    if (n->exact ? order == 0 : order >= 0)
      return NULL;
    return error_new("'%' is needed in two versions%", n->name, "");
  }
  const package *best = registry_best(r, n);
  if (!best)
    return error_new("nothing provides '%'%", n->name, "");
  lock *l = calloc(1, sizeof *l);
  if (!l)
    return error_new("out of memory%%", "", "");
  l->name = strdup(n->name);
  if (!l->name) {
    lock_free(l);
    return error_new("out of memory%%", "", "");
  }
  l->chosen = best;
  l->next = *locks;
  *locks = l;
  for (size_t i = 0; i < best->needs.len; i++) {
    error *e = visit(r, vec_at(&best->needs, i), locks);
    if (e)
      return error_wrap(e, "'%' needs it%", best->name, "");
  }
  return NULL;
}
error *resolve(const registry *r, const char *root, lock **out) {
  need top = {.name = strdup(root)};
  if (!top.name)
    return error_new("out of memory%%", "", "");
  lock *locks = NULL;
  error *e = visit(r, &top, &locks);
  free(top.name);
  if (e) {
    lock_free(locks);
    *out = NULL;
    return e;
  }
  *out = locks;
  return NULL;
}
//--- vec.c
#include "vec.h"
#include <stdlib.h>
#include <string.h>
void vec_init(vec *v, void (*release)(void *item)) {
  v->items = NULL;
  v->len = v->cap = 0;
  v->release = release;
}
bool vec_push(vec *v, void *item) {
  if (v->len == v->cap) {
    size_t cap = v->cap ? v->cap * 2 : 4;
    void **items = realloc(v->items, cap * sizeof *items);
    if (!items)
      return false;
    v->items = items;
    v->cap = cap;
  }
  v->items[v->len++] = item;
  return true;
}
void *vec_at(const vec *v, size_t i) { return i < v->len ? v->items[i] : NULL; }
void vec_remove(vec *v, size_t i) {
  if (i >= v->len)
    return;
  if (v->release)
    v->release(v->items[i]);
  memmove(v->items + i, v->items + i + 1, (v->len - i - 1) * sizeof *v->items);
  v->len--;
}
void vec_done(vec *v) {
  if (v->release)
    for (size_t i = 0; i < v->len; i++)
      v->release(v->items[i]);
  free(v->items);
  v->items = NULL;
  v->len = v->cap = 0;
}
