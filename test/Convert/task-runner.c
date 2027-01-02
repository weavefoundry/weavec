// RFC 0061: a task runner: a configuration read into tables of owned text, a
// graph of dependencies, and a scheduler over it.
//
// RUN: %convert %s

/* A task runner: reads a config with sections, builds a dependency graph,
 * detects cycles, schedules on workers (simulated), keeps a ring log and prints
 * a report. */
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Str {
  char *data;
  size_t len, cap;
} Str;
static void str_grow(Str *s, size_t extra) {
  if (s->len + extra + 1 <= s->cap)
    return;
  size_t cap = s->cap ? s->cap : 16;
  while (cap < s->len + extra + 1)
    cap *= 2;
  char *p = realloc(s->data, cap);
  if (!p)
    abort();
  s->data = p;
  s->cap = cap;
}
static void str_put(Str *s, const char *text) {
  size_t n = strlen(text);
  str_grow(s, n);
  memcpy(s->data + s->len, text, n + 1);
  s->len += n;
}
static void str_fmt(Str *s, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char buf[256];
  int n = vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  if (n > 0)
    str_put(s, buf);
}
static char *str_take(Str *s) {
  char *d = s->data;
  *s = (Str){0};
  return d;
}

typedef struct Env {
  char *key, *value;
  struct Env *next;
} Env;
typedef struct Task {
  char *name, *command;
  char **deps;
  int ndeps, cdeps;
  Env *env;
  int cost, state, started, worker;
  struct Task *next;
} Task;
typedef struct {
  Task *head, *tail;
  int count;
} Plan;
typedef struct {
  char *lines[8];
  int at, n;
} Log;

static void log_add(Log *l, char *line) {
  free(l->lines[l->at]);
  l->lines[l->at] = line;
  l->at = (l->at + 1) % 8;
  if (l->n < 8)
    l->n++;
}
static void log_free(Log *l) {
  for (int i = 0; i < 8; i++)
    free(l->lines[i]);
}

static char *copy(const char *s, size_t n) {
  char *d = malloc(n + 1);
  if (!d)
    abort();
  memcpy(d, s, n);
  d[n] = 0;
  return d;
}
static char *trim(char *s) {
  while (isspace((unsigned char)*s))
    s++;
  size_t n = strlen(s);
  while (n > 0 && isspace((unsigned char)s[n - 1]))
    s[--n] = 0;
  return s;
}
static void env_set(Env **list, const char *key, const char *value) {
  for (Env *e = *list; e; e = e->next)
    if (strcmp(e->key, key) == 0) {
      free(e->value);
      e->value = copy(value, strlen(value));
      return;
    }
  Env *e = malloc(sizeof *e);
  if (!e)
    abort();
  e->key = copy(key, strlen(key));
  e->value = copy(value, strlen(value));
  e->next = *list;
  *list = e;
}
static const char *env_get(const Env *e, const char *key, size_t n) {
  for (; e; e = e->next)
    if (strncmp(e->key, key, n) == 0 && e->key[n] == 0)
      return e->value;
  return "";
}
static void env_free(Env *e) {
  while (e) {
    Env *n = e->next;
    free(e->key);
    free(e->value);
    free(e);
    e = n;
  }
}
static Task *plan_find(Plan *p, const char *name) {
  for (Task *t = p->head; t; t = t->next)
    if (strcmp(t->name, name) == 0)
      return t;
  return NULL;
}
static Task *plan_add(Plan *p, const char *name) {
  Task *t = calloc(1, sizeof *t);
  if (!t)
    abort();
  t->name = copy(name, strlen(name));
  t->cost = 1;
  if (p->tail)
    p->tail->next = t;
  else
    p->head = t;
  p->tail = t;
  p->count++;
  return t;
}
static void task_dep(Task *t, const char *name) {
  if (t->ndeps == t->cdeps) {
    int cap = t->cdeps ? t->cdeps * 2 : 2;
    char **d = realloc(t->deps, (size_t)cap * sizeof *d);
    if (!d)
      abort();
    t->deps = d;
    t->cdeps = cap;
  }
  t->deps[t->ndeps++] = copy(name, strlen(name));
}
static void task_free(Task *t) {
  for (int i = 0; i < t->ndeps; i++)
    free(t->deps[i]);
  free(t->deps);
  env_free(t->env);
  free(t->name);
  free(t->command);
  free(t);
}
static void plan_free(Plan *p) {
  Task *t = p->head;
  while (t) {
    Task *n = t->next;
    task_free(t);
    t = n;
  }
  p->head = p->tail = NULL;
}

static char *expand(const Task *t, const char *text) {
  Str out = {0};
  str_put(&out, "");
  while (*text) {
    if (text[0] == '$' && text[1] == '{') {
      const char *end = strchr(text, '}');
      if (!end)
        break;
      str_put(&out, env_get(t->env, text + 2, (size_t)(end - text - 2)));
      text = end + 1;
    } else {
      char c[2] = {*text++, 0};
      str_put(&out, c);
    }
  }
  return str_take(&out);
}
static bool plan_read(Plan *p, const char *text, char **error) {
  Task *current = NULL;
  char *all = copy(text, strlen(text));
  int number = 0;
  for (char *line = all, *next; line; line = next) {
    next = strchr(line, '\n');
    if (next)
      *next++ = 0;
    number++;
    line = trim(line);
    if (*line == 0 || *line == '#')
      continue;
    Str e = {0};
    if (*line == '[') {
      char *end = strchr(line, ']');
      if (!end) {
        str_fmt(&e, "line %d: missing ]", number);
        *error = str_take(&e);
        free(all);
        return false;
      }
      *end = 0;
      if (plan_find(p, line + 1)) {
        str_fmt(&e, "line %d: task %s twice", number, line + 1);
        *error = str_take(&e);
        free(all);
        return false;
      }
      current = plan_add(p, line + 1);
      continue;
    }
    char *eq = strchr(line, '=');
    if (!eq || !current) {
      str_fmt(&e, "line %d: bad line '%s'", number, line);
      *error = str_take(&e);
      free(all);
      return false;
    }
    *eq = 0;
    char *key = trim(line), *value = trim(eq + 1);
    if (strcmp(key, "run") == 0) {
      free(current->command);
      current->command = expand(current, value);
    } else if (strcmp(key, "cost") == 0)
      current->cost = atoi(value);
    else if (strcmp(key, "needs") == 0) {
      for (char *w = strtok(value, " ,"); w; w = strtok(NULL, " ,"))
        task_dep(current, w);
    } else
      env_set(&current->env, key, value);
  }
  free(all);
  return true;
}
static bool visit(Plan *p, Task *t, Str *path) {
  if (t->state == 2)
    return true;
  size_t mark = path->len;
  str_put(path, t->name);
  if (t->state == 1)
    return false;
  t->state = 1;
  str_put(path, " > ");
  for (int i = 0; i < t->ndeps; i++) {
    Task *d = plan_find(p, t->deps[i]);
    if (!d) {
      str_fmt(path, "%s?", t->deps[i]);
      return false;
    }
    if (!visit(p, d, path))
      return false;
  }
  t->state = 2;
  path->len = mark;
  path->data[mark] = 0;
  return true;
}
static bool ready(Plan *p, const Task *t) {
  for (int i = 0; i < t->ndeps; i++) {
    Task *d = plan_find(p, t->deps[i]);
    if (!d || d->state != 4)
      return false;
  }
  return true;
}
static int run(Plan *p, int workers, Log *log) {
  Task **busy = calloc((size_t)workers, sizeof *busy);
  if (!busy)
    abort();
  int now = 0, done = 0;
  while (done < p->count) {
    for (int w = 0; w < workers; w++) {
      if (busy[w] && busy[w]->started + busy[w]->cost <= now) {
        Str s = {0};
        str_fmt(&s, "%3d worker %d done %s", now, w, busy[w]->name);
        log_add(log, str_take(&s));
        busy[w]->state = 4;
        busy[w] = NULL;
        done++;
      }
    }
    for (int w = 0; w < workers; w++) {
      if (busy[w])
        continue;
      Task *best = NULL;
      for (Task *t = p->head; t; t = t->next)
        if (t->state == 2 && ready(p, t) && (!best || t->cost > best->cost))
          best = t;
      if (!best)
        break;
      best->state = 3;
      best->started = now;
      best->worker = w;
      busy[w] = best;
      Str s = {0};
      str_fmt(&s, "%3d worker %d runs %s: %s", now, w, best->name,
              best->command ? best->command : "-");
      log_add(log, str_take(&s));
    }
    now++;
  }
  free(busy);
  return now - 1;
}
static void try_plan(const char *text, int workers) {
  Plan p = {0};
  Log log = {0};
  char *error = NULL;
  Str path = {0};
  if (!plan_read(&p, text, &error)) {
    printf("error: %s\n", error);
    free(error);
    plan_free(&p);
    return;
  }
  for (Task *t = p.head; t; t = t->next)
    if (!visit(&p, t, &path)) {
      printf("cannot order: %s\n", path.data);
      free(path.data);
      plan_free(&p);
      return;
    }
  free(path.data);
  int end = run(&p, workers, &log);
  printf("%d tasks, %d workers, done at %d\n", p.count, workers, end);
  for (int i = 0; i < log.n; i++) {
    int k = (log.at + 8 - log.n + i) % 8;
    puts(log.lines[k]);
  }
  for (Task *t = p.head; t; t = t->next)
    printf("  %-6s %d..%d on %d\n", t->name, t->started, t->started + t->cost,
           t->worker);
  log_free(&log);
  plan_free(&p);
}
int main(void) {
  try_plan("[lib]\ncc = gcc\nflags = -O2\nrun = ${cc} ${flags} -c lib.c\ncost "
           "= 3\n\n[app]\nneeds = lib, gen\ncc=clang\ncc=weavec-cc\nrun = "
           "${cc} app.c\ncost=2\n[gen]\nrun = python gen.py ${none}\n# "
           "last\n[test]\nneeds = app\ncost = 4\n[lint]\ncost=5\nrun=lint .\n",
           2);
  try_plan("[a]\nneeds=b\n[b]\nneeds = c\n[c]\nneeds = a\n", 1);
  try_plan("[a]\nneeds=x\n", 1);
  try_plan("[a]\n[a]\n", 1);
  try_plan("run = 1\n", 1);
  try_plan("[a\n", 1);
}
