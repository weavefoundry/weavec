// Plugins that start what they need first: a table of functions, one of
// which may change only what it is given (RFC 0061, amendment 96).
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct host;
struct plugin;
struct plugin_ops {
  const char *name;
  const char *const *needs;
  int (*start)(struct host *h, struct plugin *self);
  void (*stop)(struct plugin *self);
  int (*command)(struct plugin *self, const char *line, char **reply);
};
struct plugin {
  const struct plugin_ops *ops;
  void *data;
  enum { LOADED, STARTING, RUNNING, FAILED } state;
  struct plugin *next;          /* as loaded */
  struct plugin *started_after; /* the one started before it */
};
struct setting {
  char *key, *value;
  struct setting *next;
};
struct host {
  struct plugin *plugins;
  struct plugin *last_started;
  struct setting *settings;
};

static char *copy(const char *s) {
  size_t n = strlen(s) + 1;
  char *c = malloc(n);
  if (c)
    memcpy(c, s, n);
  return c;
}
static int host_set(struct host *h, const char *key, const char *value) {
  char *v = copy(value);
  if (!v)
    return -1;
  for (struct setting *s = h->settings; s; s = s->next)
    if (strcmp(s->key, key) == 0) {
      free(s->value);
      s->value = v;
      return 0;
    }
  struct setting *s = malloc(sizeof *s);
  char *k = copy(key);
  if (!s || !k) {
    free(s);
    free(k);
    free(v);
    return -1;
  }
  s->key = k;
  s->value = v;
  s->next = h->settings;
  h->settings = s;
  return 0;
}
static const char *host_get(const struct host *h, const char *key,
                            const char *otherwise) {
  for (const struct setting *s = h->settings; s; s = s->next)
    if (strcmp(s->key, key) == 0)
      return s->value;
  return otherwise;
}
static int host_load(struct host *h, const struct plugin_ops *ops) {
  struct plugin *p = calloc(1, sizeof *p);
  if (!p)
    return -1;
  p->ops = ops;
  struct plugin **at = &h->plugins;
  while (*at)
    at = &(*at)->next;
  *at = p;
  return 0;
}
static struct plugin *host_find(struct host *h, const char *name) {
  for (struct plugin *p = h->plugins; p; p = p->next)
    if (strcmp(p->ops->name, name) == 0)
      return p;
  return NULL;
}
static int host_start(struct host *h, struct plugin *p) {
  if (p->state == RUNNING)
    return 0;
  if (p->state != LOADED) {
    printf("%s: %s\n", p->ops->name,
           p->state == STARTING ? "a cycle" : "failed before");
    return -1;
  }
  p->state = STARTING;
  for (const char *const *need = p->ops->needs; need && *need; need++) {
    struct plugin *other = host_find(h, *need);
    if (!other || host_start(h, other) != 0) {
      printf("%s: needs %s\n", p->ops->name, *need);
      p->state = FAILED;
      return -1;
    }
  }
  if (p->ops->start && p->ops->start(h, p) != 0) {
    p->state = FAILED;
    return -1;
  }
  p->state = RUNNING;
  p->started_after = h->last_started;
  h->last_started = p;
  return 0;
}
static void host_end(struct host *h) {
  for (struct plugin *p = h->last_started; p; p = p->started_after) {
    printf("stop %s\n", p->ops->name);
    if (p->ops->stop)
      p->ops->stop(p);
  }
  while (h->plugins) {
    struct plugin *p = h->plugins;
    h->plugins = p->next;
    if (p->data)
      abort();
    free(p);
  }
  while (h->settings) {
    struct setting *s = h->settings;
    h->settings = s->next;
    free(s->key);
    free(s->value);
    free(s);
  }
}
static void host_command(struct host *h, const char *name, const char *line) {
  struct plugin *p = host_find(h, name);
  if (!p || p->state != RUNNING || !p->ops->command) {
    printf("%s> no such plugin\n", name);
    return;
  }
  char *reply = NULL;
  int status = p->ops->command(p, line, &reply);
  printf("%s> %s (%d)\n", name, reply ? reply : "-", status);
  free(reply);
}

struct log {
  char **lines;
  int count, max;
};
static int log_start(struct host *h, struct plugin *self) {
  struct log *l = calloc(1, sizeof *l);
  if (!l)
    return -1;
  l->max = atoi(host_get(h, "log.max", "3"));
  l->lines = calloc(l->max, sizeof *l->lines);
  if (!l->lines) {
    free(l);
    return -1;
  }
  if (self->data)
    abort();
  self->data = l;
  return 0;
}
static void log_stop(struct plugin *self) {
  struct log *l = self->data;
  for (int i = 0; i < l->count; i++)
    free(l->lines[i]);
  free(l->lines);
  free(l);
  self->data = NULL;
}
static int log_command(struct plugin *self, const char *line, char **reply) {
  struct log *l = self->data;
  if (strcmp(line, "first") == 0) {
    *reply = l->count ? copy(l->lines[0]) : NULL;
    return l->count;
  }
  if (l->count == l->max) {
    free(l->lines[0]);
    memmove(l->lines, l->lines + 1, (l->count - 1) * sizeof *l->lines);
    l->lines[--l->count] = NULL;
  }
  char *kept = copy(line);
  if (!kept)
    return -1;
  l->lines[l->count++] = kept;
  return l->count;
}
struct counter {
  int total;
};
static int counter_start(struct host *h, struct plugin *self) {
  struct counter *c = malloc(sizeof *c);
  if (!c)
    return -1;
  c->total = atoi(host_get(h, "counter.from", "0"));
  if (self->data)
    abort();
  self->data = c;
  return 0;
}
static void counter_stop(struct plugin *self) {
  free(self->data);
  self->data = NULL;
}
static int counter_command(struct plugin *self, const char *line,
                           char **reply) {
  struct counter *c = self->data;
  c->total += atoi(line);
  char text[32];
  snprintf(text, sizeof text, "total %d", c->total);
  *reply = copy(text);
  return *reply ? 0 : -1;
}
static int bad_start(struct host *h, struct plugin *self) {
  (void)h;
  (void)self;
  return -1;
}

static const char *const counter_needs[] = {"log", NULL};
static const char *const shell_needs[] = {"counter", "log", NULL};
static const char *const late_needs[] = {"broken", NULL};
static const struct plugin_ops shell_ops = {"shell", shell_needs, NULL, NULL,
                                            NULL};
static const struct plugin_ops counter_ops = {
    "counter", counter_needs, counter_start, counter_stop, counter_command};
static const struct plugin_ops log_ops = {"log", NULL, log_start, log_stop,
                                          log_command};
static const struct plugin_ops broken_ops = {"broken", NULL, bad_start, NULL,
                                             NULL};
static const struct plugin_ops late_ops = {"late", late_needs, NULL, NULL,
                                           NULL};

int main(void) {
  struct host h = {0};
  const struct plugin_ops *const all[] = {&shell_ops, &counter_ops, &late_ops,
                                          &log_ops, &broken_ops};
  for (size_t i = 0; i < sizeof all / sizeof *all; i++)
    if (host_load(&h, all[i]) != 0) {
      host_end(&h);
      return 1;
    }
  host_set(&h, "counter.from", "5");
  host_set(&h, "log.max", "9");
  host_set(&h, "log.max", "2");
  for (struct plugin *p = h.plugins; p; p = p->next)
    printf("%s: %d\n", p->ops->name, host_start(&h, p));
  host_command(&h, "counter", "4");
  host_command(&h, "log", "one");
  host_command(&h, "log", "two");
  host_command(&h, "log", "three");
  host_command(&h, "log", "first");
  host_command(&h, "late", "x");
  host_end(&h);
  return 0;
}
