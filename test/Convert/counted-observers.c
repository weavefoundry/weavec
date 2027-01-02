// Observers with reference counts, which unsubscribe while they are
// notified.
// RUN: %convert %s
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct subscriber;
typedef void (*handler)(struct subscriber *self, const char *topic, int value);

struct subscriber {
  int refs;
  bool closed;
  int seen;
  int sum;
  handler handle;
  char name[16];
};

struct link {
  struct subscriber *to;
  struct link *next;
};

struct topic {
  char *name;
  struct link *links;
  int depth;
  struct topic *next;
};

struct hub {
  struct topic *topics;
};

static struct subscriber *subscriber_new(const char *name, handler handle) {
  struct subscriber *s = calloc(1, sizeof *s);
  if (!s)
    return NULL;
  s->refs = 1;
  s->handle = handle;
  snprintf(s->name, sizeof s->name, "%s", name);
  return s;
}

static struct subscriber *retain(struct subscriber *s) {
  s->refs++;
  return s;
}

static void release(struct subscriber *s) {
  if (--s->refs == 0) {
    printf("%s ends: %d seen, %d in all\n", s->name, s->seen, s->sum);
    free(s);
  }
}

static struct topic *topic(struct hub *h, const char *name) {
  for (struct topic *t = h->topics; t; t = t->next)
    if (strcmp(t->name, name) == 0)
      return t;
  struct topic *t = calloc(1, sizeof *t);
  if (!t)
    return NULL;
  t->name = strdup(name);
  if (!t->name) {
    free(t);
    return NULL;
  }
  t->next = h->topics;
  h->topics = t;
  return t;
}

static bool subscribe(struct hub *h, const char *name, struct subscriber *s) {
  struct topic *t = topic(h, name);
  struct link *l = t ? malloc(sizeof *l) : NULL;
  if (!l)
    return false;
  l->to = retain(s);
  l->next = t->links;
  t->links = l;
  return true;
}

static void sweep(struct topic *t) {
  struct link **at = &t->links;
  while (*at) {
    struct link *l = *at;
    if (l->to->closed) {
      *at = l->next;
      release(l->to);
      free(l);
    } else {
      at = &l->next;
    }
  }
}

static void publish(struct hub *h, const char *name, int value) {
  struct topic *t = topic(h, name);
  if (!t)
    return;
  t->depth++;
  for (struct link *l = t->links; l; l = l->next)
    if (!l->to->closed) {
      l->to->seen++;
      l->to->handle(l->to, t->name, value);
    }
  if (--t->depth == 0)
    sweep(t);
}

static void hub_clear(struct hub *h) {
  while (h->topics) {
    struct topic *t = h->topics;
    h->topics = t->next;
    while (t->links) {
      struct link *l = t->links;
      t->links = l->next;
      release(l->to);
      free(l);
    }
    free(t->name);
    free(t);
  }
}

static void adds(struct subscriber *self, const char *topic, int value) {
  (void)topic;
  self->sum += value;
}

static void once(struct subscriber *self, const char *topic, int value) {
  printf("%s got %s=%d\n", self->name, topic, value);
  self->sum = value;
  self->closed = true;
}

int main(void) {
  struct hub hub = {0};
  struct subscriber *a = subscriber_new("adder", adds);
  struct subscriber *b = subscriber_new("once", once);
  if (!a || !b)
    return 1;
  subscribe(&hub, "temp", a);
  subscribe(&hub, "temp", b);
  subscribe(&hub, "wind", b);
  subscribe(&hub, "wind", a);
  release(b);
  publish(&hub, "temp", 20);
  publish(&hub, "temp", 22);
  publish(&hub, "wind", 5);
  printf("adder %d after %d, %d refs\n", a->sum, a->seen, a->refs);
  a->closed = true;
  publish(&hub, "temp", 1);
  release(a);
  hub_clear(&hub);
}
