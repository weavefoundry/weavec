// A small URL router: a tree of path segments with parameters, handlers with
// a context, and responses in a growing buffer.
// RUN: %convert %s
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
  char *data;
  size_t len, cap;
} Text;
static void text_add(Text *t, const char *s, size_t n) {
  if (t->len + n + 1 > t->cap) {
    size_t cap = t->cap ? t->cap * 2 : 64;
    while (cap < t->len + n + 1)
      cap *= 2;
    char *data = realloc(t->data, cap);
    if (!data)
      abort();
    t->data = data;
    t->cap = cap;
  }
  memcpy(t->data + t->len, s, n);
  t->len += n;
  t->data[t->len] = '\0';
}
static void text_addf(Text *t, const char *format, ...) {
  char line[256];
  va_list args;
  va_start(args, format);
  int n = vsnprintf(line, sizeof line, format, args);
  va_end(args);
  if (n > 0)
    text_add(t, line, (size_t)n < sizeof line ? (size_t)n : sizeof line - 1);
}
typedef struct {
  const char *name, *value;
  size_t len;
} Param;
typedef struct Request {
  const char *method, *path;
  Param params[4];
  int nparams;
  Text *out;
  int status;
} Request;
typedef void Handler(Request *r, void *context);
typedef struct Route {
  char *method;
  Handler *run;
  void *context;
  struct Route *next;
} Route;
typedef struct Segment {
  char *name;
  bool parameter;
  struct Segment *children, *sibling;
  Route *routes;
} Segment;
typedef struct {
  Segment root;
  int count;
} Router;

static char *copy(const char *s, size_t n) {
  char *c = malloc(n + 1);
  if (!c)
    abort();
  memcpy(c, s, n);
  c[n] = '\0';
  return c;
}
static Segment *child(Segment *s, const char *name, size_t n, bool parameter) {
  Segment **at = &s->children;
  for (; *at; at = &(*at)->sibling)
    if ((*at)->parameter == parameter && strlen((*at)->name) == n &&
        memcmp((*at)->name, name, n) == 0)
      return *at;
  Segment *made = calloc(1, sizeof *made);
  if (!made)
    abort();
  made->name = copy(name, n);
  made->parameter = parameter;
  *at = made;
  return made;
}
static bool router_add(Router *r, const char *method, const char *path,
                       Handler *run, void *context) {
  Segment *at = &r->root;
  while (*path == '/')
    path++;
  while (*path) {
    size_t n = strcspn(path, "/");
    bool parameter = *path == ':';
    at = child(at, path + parameter, n - parameter, parameter);
    path += n;
    while (*path == '/')
      path++;
  }
  for (Route *each = at->routes; each; each = each->next)
    if (strcmp(each->method, method) == 0)
      return false;
  Route *made = calloc(1, sizeof *made);
  if (!made)
    abort();
  made->method = copy(method, strlen(method));
  made->run = run;
  made->context = context;
  made->next = at->routes;
  at->routes = made;
  r->count++;
  return true;
}
static const Segment *match(const Segment *s, const char *path, Request *r) {
  while (*path == '/')
    path++;
  if (!*path)
    return s->routes ? s : NULL;
  size_t n = strcspn(path, "/");
  for (const Segment *c = s->children; c; c = c->sibling) {
    if (c->parameter) {
      if (r->nparams == 4)
        continue;
      r->params[r->nparams++] = (Param){c->name, path, n};
      const Segment *found = match(c, path + n, r);
      if (found)
        return found;
      r->nparams--;
    } else if (strlen(c->name) == n && strncmp(c->name, path, n) == 0) {
      const Segment *found = match(c, path + n, r);
      if (found)
        return found;
    }
  }
  return NULL;
}
static void router_run(const Router *router, const char *method,
                       const char *path, Text *out) {
  Request r = {.method = method, .path = path, .out = out, .status = 200};
  const Segment *s = match(&router->root, path, &r);
  if (!s)
    r.status = 404;
  else {
    const Route *route = s->routes;
    while (route && strcmp(route->method, method) != 0)
      route = route->next;
    if (route)
      route->run(&r, route->context);
    else
      r.status = 405;
  }
  if (r.status != 200)
    text_addf(out, "%d %s\n", r.status, path);
}
static const Param *param(const Request *r, const char *name) {
  for (int i = 0; i < r->nparams; i++)
    if (strcmp(r->params[i].name, name) == 0)
      return &r->params[i];
  return NULL;
}
static void segment_free(Segment *s) {
  Segment *next;
  for (Segment *c = s->children; c; c = next) {
    next = c->sibling;
    segment_free(c);
    free(c);
  }
  Route *after;
  for (Route *r = s->routes; r; r = after) {
    after = r->next;
    free(r->method);
    free(r);
  }
  free(s->name);
}
/* The program. */
typedef struct {
  char **names;
  int count, cap;
  int hits;
} Users;
static void users_list(Request *r, void *context) {
  Users *u = context;
  u->hits++;
  for (int i = 0; i < u->count; i++)
    text_addf(r->out, "%d:%s ", i, u->names[i]);
  text_addf(r->out, "\n");
}
static void users_show(Request *r, void *context) {
  Users *u = context;
  const Param *id = param(r, "id");
  u->hits++;
  char number[12];
  if (!id || id->len >= sizeof number) {
    r->status = 400;
    return;
  }
  memcpy(number, id->value, id->len);
  number[id->len] = '\0';
  char *end;
  long n = strtol(number, &end, 10);
  if (*end || n < 0 || n >= u->count) {
    r->status = 404;
    return;
  }
  text_addf(r->out, "user %s\n", u->names[n]);
}
static void users_add(Request *r, void *context) {
  Users *u = context;
  const Param *name = param(r, "name");
  u->hits++;
  if (!name || !isalpha((unsigned char)name->value[0])) {
    r->status = 400;
    return;
  }
  if (u->count == u->cap) {
    int cap = u->cap ? u->cap * 2 : 2;
    char **names = realloc(u->names, (size_t)cap * sizeof *names);
    if (!names)
      abort();
    u->names = names;
    u->cap = cap;
  }
  u->names[u->count++] = copy(name->value, name->len);
  text_addf(r->out, "added %.*s\n", (int)name->len, name->value);
}
static void about(Request *r, void *context) {
  text_addf(r->out, "%s %s\n", (const char *)context, r->path);
}
int main(void) {
  Router router = {0};
  Users users = {0};
  Text out = {0};
  static char title[] = "router";
  router_add(&router, "GET", "/users", users_list, &users);
  router_add(&router, "GET", "/users/:id", users_show, &users);
  router_add(&router, "PUT", "/users/:name", users_add, &users);
  router_add(&router, "GET", "/about/", about, title);
  router_add(&router, "GET", "/:any/about", about, title);
  printf("%d %d\n", router_add(&router, "GET", "users", about, title),
         router.count);
  static const char *const calls[][2] = {{"PUT", "/users/ann"},
                                         {"PUT", "/users/bob"},
                                         {"PUT", "/users/7up"},
                                         {"PUT", "/users/cleo"},
                                         {"GET", "/users"},
                                         {"GET", "/users/2"},
                                         {"GET", "/users/9"},
                                         {"GET", "/users/x"},
                                         {"DELETE", "/users"},
                                         {"GET", "/about"},
                                         {"GET", "/users/about"},
                                         {"GET", "/x/y"},
                                         {"GET", "/"}};
  for (size_t i = 0; i < sizeof calls / sizeof *calls; i++)
    router_run(&router, calls[i][0], calls[i][1], &out);
  fputs(out.data, stdout);
  printf("%d hits, %zu bytes\n", users.hits, out.len);
  segment_free(&router.root);
  for (int i = 0; i < users.count; i++)
    free(users.names[i]);
  free(users.names);
  free(out.data);
}
